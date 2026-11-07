using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.UI;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Microsoft.UI;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Waddle.Engine;
using Windows.Foundation;
using Windows.Graphics.DirectX;
using Windows.System;
using Windows.UI;
using ZoomMode = Waddle.Engine.ZoomMode;

namespace Waddle;

/// <summary>
/// One document's pages. This draws a viewport-sized canvas and does its own scrolling, like
/// DocumentView in the Linux app, because a canvas as big as the whole document wouldn't fit in a
/// GPU surface at high zoom. Everything here runs on the UI thread except the render jobs.
/// </summary>
public sealed partial class DocumentView : UserControl, IDisposable
{
    private const int TileThreshold = 4096;   // physical pixels; bigger pages render in tiles
    private const int TileSize = 1024;
    private const int TileBaseSize = 2048;    // the long side of the blurry image under the tiles
    private const double WheelNotch = 120;
    private const double WheelStep = 100;     // DIPs per wheel notch
    private const double LineStep = 40;       // DIPs per arrow key
    private const double WheelZoomFactor = 1.1;

    private static readonly Color s_lightBackground = Color.FromArgb(255, 0xE6, 0xE6, 0xE6);
    private static readonly Color s_darkBackground = Color.FromArgb(255, 0x20, 0x20, 0x20);
    private static readonly Color s_darkPage = Colors.Black;

    private readonly PdfDocument _document;
    private readonly Microsoft.UI.Dispatching.DispatcherQueue _dispatcher;
    private readonly RenderGeneration _generation = new();
    private readonly HashSet<RenderRequest> _inFlight = [];
    private readonly HashSet<RenderRequest> _failed = [];

    private PageBounds[] _pages;
    private PageLayout? _layout;
    private Engine.Size _layoutViewport;   // the viewport _layout was computed for
    private ZoomMode _zoomMode = ZoomMode.FitWidth;
    private double _zoom = 1;
    private int _rotation;
    private bool _twoPage;
    private bool _dark;
    private double _scrollX;
    private double _scrollY;
    private int _firstRequested = -1;
    private int _lastRequested = -1;
    private bool _updatingBars;
    private bool _disposed;
    private Point? _panStart;
    private (double X, double Y) _panScrollStart;

    public DocumentView(PdfDocument document, PageBounds[] pages)
    {
        _document = document;
        _pages = pages;
        _dispatcher = DispatcherQueue;   // kept because workers can't read the property
        InitializeComponent();
        ActualThemeChanged += (_, _) => UpdateBackground();
        UpdateBackground();
    }

    /// <summary>The page, zoom or view options changed, so the window should update its controls.</summary>
    public event Action? StateChanged;

    public string FilePath => _document.Path;
    public int PageCount => _pages.Length;
    public int CurrentPage { get; private set; }
    public double Zoom => _zoom;
    public bool TwoPage => _twoPage;
    public bool DarkPages => _dark;

    public void ZoomIn() => SetZoom(PageLayout.NextZoomStep(_zoom));
    public void ZoomOut() => SetZoom(PageLayout.PreviousZoomStep(_zoom));
    public void ZoomToActualSize() => SetZoom(1);

    public void FitWidth() => SetZoomMode(ZoomMode.FitWidth);
    public void FitPage() => SetZoomMode(ZoomMode.FitPage);

    public void Rotate(int degrees)
    {
        _rotation = (_rotation + degrees + 360) % 360;
        ViewOptionsChanged();
    }

    public void SetTwoPage(bool on)
    {
        _twoPage = on;
        ViewOptionsChanged();
    }

    public void SetDarkPages(bool on)
    {
        _dark = on;
        ViewOptionsChanged();
    }

    public void GoToPage(int page)
    {
        if (_layout == null || _layout.PageCount == 0) return;
        ScrollTo(_scrollX, _layout[Math.Clamp(page, 0, _pages.Length - 1)].Y - PageLayout.Gap / 2);
    }

    public void GoToFirstPage() => GoToPage(0);
    public void GoToLastPage() => GoToPage(_pages.Length - 1);

    /// <summary>Takes the real sizes of a big document, which are measured in the background.</summary>
    public void UpdatePageSizes(PageBounds[] pages)
    {
        if (_disposed || pages.Length != _pages.Length) return;
        _pages = pages;
        ViewOptionsChanged();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _generation.Advance();
        Canvas.RemoveFromVisualTree();
        _document.Dispose();
    }

    private void ViewOptionsChanged()
    {
        _generation.Advance();
        _failed.Clear();
        Relayout();
        Canvas.Invalidate();
    }

    private void SetZoomMode(ZoomMode mode)
    {
        _zoomMode = mode;
        ViewOptionsChanged();
    }

    private void SetZoom(double zoom, Point? anchor = null)
    {
        _zoomMode = ZoomMode.Custom;
        _zoom = Math.Clamp(zoom, PageLayout.MinZoom, PageLayout.MaxZoom);
        _generation.Advance();
        Relayout(anchor);
        Canvas.Invalidate();
    }

    private double ViewportWidth => Canvas.ActualWidth;
    private double ViewportHeight => Canvas.ActualHeight;
    private Engine.Size Viewport => new(ViewportWidth, ViewportHeight);

    private double OffsetX => _layout?.ContentOffset(Viewport).X ?? 0;
    private double OffsetY => _layout?.ContentOffset(Viewport).Y ?? 0;

    /// <param name="anchor">Stays over the same spot of its page. The default is the middle of the view.</param>
    private void Relayout(Point? anchor = null)
    {
        if (ViewportWidth <= 0 || ViewportHeight <= 0 || _pages.Length == 0) return;

        if (_zoomMode != ZoomMode.Custom)
            _zoom = PageLayout.FitZoom(_pages, _zoomMode, _rotation, _twoPage, ViewportWidth, ViewportHeight, CurrentPage);
        var before = _layout;
        _layout = PageLayout.Compute(_pages, _zoom, _rotation, _twoPage);

        var scroll = before == null
            ? (0, 0)
            : _layout.KeepPosition(before, _layoutViewport, (_scrollX, _scrollY), Viewport,
                                   anchor is { } point ? (point.X, point.Y) : null);
        _layoutViewport = Viewport;
        ScrollTo(scroll.X, scroll.Y);
        NotifyState();
    }

    private void ScrollTo(double x, double y)
    {
        if (_layout == null) return;
        (_scrollX, _scrollY) = _layout.ClampScroll((x, y), Viewport);
        UpdateBars();

        var page = _layout.PageAtCentre(_scrollY - OffsetY, ViewportHeight);
        if (page != CurrentPage) {
            CurrentPage = page;
            NotifyState();
        }
        Canvas.Invalidate();
    }

    private void UpdateBars()
    {
        if (_layout == null) return;
        _updatingBars = true;
        Configure(VerticalBar, _layout.ContentHeight, ViewportHeight, _scrollY);
        Configure(HorizontalBar, _layout.ContentWidth, ViewportWidth, _scrollX);
        _updatingBars = false;
    }

    private static void Configure(ScrollBar bar, double content, double viewport, double value)
    {
        var range = Math.Max(0, content - viewport);
        // Rounded page sizes can overshoot a fitted view by under a DIP, which isn't worth a bar.
        bar.Visibility = range >= 1 ? Visibility.Visible : Visibility.Collapsed;
        bar.Maximum = range;
        bar.ViewportSize = viewport;
        bar.LargeChange = viewport * 0.9;
        bar.SmallChange = LineStep;
        bar.Value = value;
    }

    private void NotifyState() => StateChanged?.Invoke();

    private void UpdateBackground() =>
        Canvas.ClearColor = ActualTheme == ElementTheme.Dark ? s_darkBackground : s_lightBackground;

    private void OnCreateResources(CanvasControl sender, CanvasCreateResourcesEventArgs args)
    {
        if (args.Reason == CanvasCreateResourcesReason.NewDevice) BitmapCache.Clear();
        // A new DPI means new pixel sizes, so queued renders are for the wrong size.
        if (args.Reason != CanvasCreateResourcesReason.FirstTime) _generation.Advance();
    }

    private void OnCanvasSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (_zoomMode != ZoomMode.Custom) _generation.Advance();
        Relayout();
    }

    private void OnDraw(CanvasControl sender, CanvasDrawEventArgs args)
    {
        if (_layout == null) return;
        var session = args.DrawingSession;
        var dpiScale = sender.Dpi / 96;
        var top = _scrollY - OffsetY;
        var (first, last) = _layout.VisibleRange(top, top + ViewportHeight);

        // Scrolled to a different part of the document: what's queued is no use any more.
        if (first > _lastRequested || last < _firstRequested) _generation.Advance();
        _firstRequested = first;
        _lastRequested = last;

        for (var page = first; page <= last; ++page) DrawPage(session, page, dpiScale);

        // Render the neighbours too, so scrolling to them shows sharp pages at once.
        if (first > 0) Prepare(first - 1, dpiScale);
        if (last + 1 < _pages.Length) Prepare(last + 1, dpiScale);
    }

    private RenderRequest PageRequest(int page, double dpiScale) =>
        new(_document.Uid, page, _pages[page], _zoom * PageLayout.DipsPerPoint * dpiScale, _rotation, _dark);

    private void DrawPage(CanvasDrawingSession session, int page, double dpiScale)
    {
        var rect = _layout![page];
        // Snapped to physical pixels, so text stays sharp at 125% and 150%.
        var x = Snap(rect.X - _scrollX + OffsetX, dpiScale);
        var y = Snap(rect.Y - _scrollY + OffsetY, dpiScale);
        var destination = new Rect(x, y, rect.Width, rect.Height);
        session.FillRectangle(destination, _dark ? s_darkPage : Colors.White);

        var request = PageRequest(page, dpiScale);
        var (width, height) = PdfDocument.PagePixelSize(request.Bounds, request.Scale, request.Rotation);
        if (Math.Max(width, height) > TileThreshold) {
            DrawTiles(session, request, width, height, x, y, destination, dpiScale);
            return;
        }

        if (BitmapCache.Sharp(request) is { } sharp) {
            // Pixel for pixel, so nothing is resampled.
            var size = new Rect(x, y, sharp.SizeInPixels.Width / dpiScale, sharp.SizeInPixels.Height / dpiScale);
            session.DrawImage(sharp, size, sharp.Bounds, 1, CanvasImageInterpolation.NearestNeighbor);
            return;
        }
        if (BitmapCache.Fallback(request) is { } fallback)
            session.DrawImage(fallback, destination, fallback.Bounds, 1, CanvasImageInterpolation.Linear);
        Request(request, RenderPriority.Visible, dpiScale);
    }

    private void DrawTiles(CanvasDrawingSession session, RenderRequest whole, int width, int height,
                           double x, double y, Rect destination, double dpiScale)
    {
        var baseRequest = whole with { Scale = whole.Scale * TileBaseSize / Math.Max(width, height) };
        if (BitmapCache.Sharp(baseRequest) is { } image)
            session.DrawImage(image, destination, image.Bounds, 1, CanvasImageInterpolation.Linear);
        else
            Request(baseRequest, RenderPriority.Visible, dpiScale);

        var visibleLeft = Math.Max(0, -x * dpiScale);
        var visibleTop = Math.Max(0, -y * dpiScale);
        var visibleRight = Math.Min(width, (ViewportWidth - x) * dpiScale);
        var visibleBottom = Math.Min(height, (ViewportHeight - y) * dpiScale);

        for (var row = (int)(visibleTop / TileSize); row * TileSize < visibleBottom; ++row) {
            for (var column = (int)(visibleLeft / TileSize); column * TileSize < visibleRight; ++column) {
                var tile = new PixelRect(column * TileSize, row * TileSize, TileSize, TileSize);
                var request = whole with { Tile = tile };
                if (BitmapCache.Sharp(request) is { } bitmap) {
                    var size = new Rect(x + tile.X / dpiScale, y + tile.Y / dpiScale,
                                        bitmap.SizeInPixels.Width / dpiScale, bitmap.SizeInPixels.Height / dpiScale);
                    session.DrawImage(bitmap, size, bitmap.Bounds, 1, CanvasImageInterpolation.NearestNeighbor);
                } else {
                    Request(request, RenderPriority.Visible, dpiScale);
                }
            }
        }
    }

    private void Prepare(int page, double dpiScale)
    {
        var request = PageRequest(page, dpiScale);
        var (width, height) = PdfDocument.PagePixelSize(request.Bounds, request.Scale, request.Rotation);
        if (Math.Max(width, height) > TileThreshold) return;
        if (BitmapCache.Sharp(request) == null) Request(request, RenderPriority.Nearby, dpiScale);
    }

    private void Request(RenderRequest request, RenderPriority priority, double dpiScale)
    {
        if (_failed.Contains(request) || !_inFlight.Add(request)) return;
        var dpi = (float)(dpiScale * 96);
        RenderQueue.Shared.Enqueue(_document, request, priority, _generation,
            image => _dispatcher.TryEnqueue(() => OnRendered(request, image, dpi)),
            () => _dispatcher.TryEnqueue(() => OnSkipped(request)));
    }

    private void OnSkipped(RenderRequest request)
    {
        _inFlight.Remove(request);
        if (!_disposed) Canvas.Invalidate();   // the page may still be on screen
    }

    private void OnRendered(RenderRequest request, RenderedImage? image, float dpi)
    {
        _inFlight.Remove(request);
        if (_disposed) return;
        if (image == null) {
            _failed.Add(request);   // don't ask again on every paint
            return;
        }
        if (!Canvas.ReadyToDraw) return;
        BitmapCache.Add(request, CanvasBitmap.CreateFromBytes(Canvas, image.Pixels, image.Width, image.Height,
                                                              DirectXPixelFormat.B8G8R8A8UIntNormalized, dpi,
                                                              CanvasAlphaMode.Premultiplied));
        Canvas.Invalidate();
    }

    private static double Snap(double value, double dpiScale) => Math.Round(value * dpiScale) / dpiScale;

    private void OnScrollBarChanged(object sender, RangeBaseValueChangedEventArgs e)
    {
        if (!_updatingBars) ScrollTo(HorizontalBar.Value, VerticalBar.Value);
    }

    private void OnPointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        var point = e.GetCurrentPoint(Canvas);
        var notches = point.Properties.MouseWheelDelta / WheelNotch;
        if (e.KeyModifiers.HasFlag(VirtualKeyModifiers.Control))
            SetZoom(_zoom * Math.Pow(WheelZoomFactor, notches), point.Position);
        else if (point.Properties.IsHorizontalMouseWheel)
            ScrollTo(_scrollX + notches * WheelStep, _scrollY);
        else if (e.KeyModifiers.HasFlag(VirtualKeyModifiers.Shift))
            ScrollTo(_scrollX - notches * WheelStep, _scrollY);
        else
            ScrollTo(_scrollX, _scrollY - notches * WheelStep);
        e.Handled = true;
    }

    private void OnPointerPressed(object sender, PointerRoutedEventArgs e)
    {
        Focus(FocusState.Pointer);
        if (e.Pointer.PointerDeviceType != PointerDeviceType.Touch) return;
        _panStart = e.GetCurrentPoint(Canvas).Position;
        _panScrollStart = (_scrollX, _scrollY);
        Canvas.CapturePointer(e.Pointer);
    }

    private void OnPointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (_panStart is not { } start) return;
        var position = e.GetCurrentPoint(Canvas).Position;
        ScrollTo(_panScrollStart.X + start.X - position.X, _panScrollStart.Y + start.Y - position.Y);
    }

    private void OnPointerReleased(object sender, PointerRoutedEventArgs e)
    {
        _panStart = null;
        Canvas.ReleasePointerCapture(e.Pointer);
    }

    private void OnKeyDown(object sender, KeyRoutedEventArgs e)
    {
        var page = ViewportHeight - LineStep;
        var shift = InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Shift)
                                       .HasFlag(Windows.UI.Core.CoreVirtualKeyStates.Down);
        switch (e.Key) {
        case VirtualKey.Up: ScrollTo(_scrollX, _scrollY - LineStep); break;
        case VirtualKey.Down: ScrollTo(_scrollX, _scrollY + LineStep); break;
        case VirtualKey.Left: ScrollTo(_scrollX - LineStep, _scrollY); break;
        case VirtualKey.Right: ScrollTo(_scrollX + LineStep, _scrollY); break;
        case VirtualKey.PageUp: ScrollTo(_scrollX, _scrollY - page); break;
        case VirtualKey.PageDown: ScrollTo(_scrollX, _scrollY + page); break;
        case VirtualKey.Space: ScrollTo(_scrollX, _scrollY + (shift ? -page : page)); break;
        case VirtualKey.Home: GoToFirstPage(); break;
        case VirtualKey.End: GoToLastPage(); break;
        default: return;
        }
        e.Handled = true;
    }
}
