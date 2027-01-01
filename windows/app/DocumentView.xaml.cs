using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Waddle.Engine;
using Windows.Foundation;
using Windows.UI;
using ZoomMode = Waddle.Engine.ZoomMode;

namespace Waddle;

/// <summary>
/// One document's pages. This draws a viewport-sized canvas and does its own scrolling, like
/// DocumentView in the Linux app, because a canvas as big as the whole document wouldn't fit in a
/// GPU surface at high zoom. Everything here runs on the UI thread except the render and
/// link-loading jobs.
/// This file is layout and scrolling; drawing, input and annotations are in the other partial files.
/// </summary>
public sealed partial class DocumentView : UserControl, IDisposable
{
    private const double LineStep = 40;       // DIPs per arrow key

    private static readonly Color s_lightBackground = Color.FromArgb(255, 0xE6, 0xE6, 0xE6);
    private static readonly Color s_darkBackground = Color.FromArgb(255, 0x20, 0x20, 0x20);

    private readonly PdfDocument _document;
    private readonly Microsoft.UI.Dispatching.DispatcherQueue _dispatcher;
    private readonly RenderGeneration _generation = new();
    private readonly NavigationHistory _history = new();

    private PageBounds[] _pages;
    private long[] _versions;
    private long _nextVersion;
    private PageLayout? _layout;
    private Engine.Size _layoutViewport;   // the viewport _layout was computed for
    private ZoomMode _zoomMode = ZoomMode.FitWidth;
    private double _zoom = 1;
    private int _rotation;
    private bool _twoPage;
    private bool _dark;
    private double _scrollX;
    private double _scrollY;
    private int _pendingPage = -1;         // shown once the first layout exists
    private readonly SmoothScroller _glide = new();
    private bool _gliding;
    private long _lastFrameTicks;
    private bool _updatingBars;
    private bool _disposed;

    public DocumentView(PdfDocument document, PageBounds[] pages, bool isPdf)
    {
        _document = document;
        _pages = pages;
        _versions = new long[pages.Length];
        Array.Fill(_versions, _nextVersion = 1);
        IsPdf = isPdf;
        _dispatcher = DispatcherQueue;
        InitializeComponent();
        ActualThemeChanged += (_, _) => UpdateBackground();
        UpdateBackground();
        Search = new DocumentSearch(document, () => _pages.Length, action => _dispatcher.TryEnqueue(() => action()));
        Search.ResultsChanged += () => { if (!_disposed) PageCanvas.Invalidate(); };
        Search.CurrentChanged += ShowCurrentMatch;
    }

    /// <summary>The page, zoom or view options changed, so the window should update its controls.</summary>
    public event Action? StateChanged;

    /// <summary>There are new page sizes, and perhaps another number of pages.</summary>
    public event Action? PagesChanged;

    /// <summary>A page's annotations changed. -1 means every page.</summary>
    public event Action<int>? AnnotationsChanged;

#if DEBUG
    /// <summary>For measuring smoothness from the test driver.</summary>
    internal double LongestGlideFrameSeconds { get; set; }
    internal bool IsGliding => _gliding;
    internal void TestGlide(double dy) => GlideBy(0, dy);
    internal void TestZoom(double zoom) => SetZoom(zoom);
    internal string TestVisiblePart(int page)
    {
        var transform = Transform(page);
        double Across(double x) => Math.Clamp((x - transform.Left) / transform.Width, 0, 1);
        double Down(double y) => Math.Clamp((y - transform.Top) / transform.Height, 0, 1);
        return FormattableString.Invariant($"{Across(0):F5} {Down(0):F5} {Across(ViewportWidth):F5} {Down(ViewportHeight):F5}");
    }
#endif

    public PdfDocument Document => _document;
    public DocumentSearch Search { get; }
    public bool IsPdf { get; }
    internal PageBounds[] Pages => _pages;   // internal, or the XAML compiler tries to generate setters for it
    public int CurrentPage { get; private set; }
    public double Zoom => _zoom;
    public bool TwoPage => _twoPage;
    public bool DarkPages => _dark;
    public bool CanGoBack => _history.CanGoBack;
    public bool CanGoForward => _history.CanGoForward;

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
        RefreshTextBox();   // in the colour it has now
    }

    /// <summary>Restores how a file was being read. Safe to call before the first layout.</summary>
    public void ApplyState(FileState state)
    {
        _twoPage = state.TwoPage;
        _rotation = state.Rotation;
        _zoomMode = state.ZoomMode;
        _zoom = state.Zoom;
        _pendingPage = state.Page;
        if (_layout != null) {
            ViewOptionsChanged();
            ShowPendingPage();
        }
    }

    public void StoreState(FileState state)
    {
        state.Page = _pendingPage >= 0 ? _pendingPage : CurrentPage;   // a tab may close before it was ever laid out
        state.ZoomMode = _zoomMode;
        state.Zoom = _zoom;
        state.Rotation = _rotation;
        state.TwoPage = _twoPage;
    }

    private void ShowPendingPage()
    {
        if (_pendingPage < 0) return;
        var page = _pendingPage;
        _pendingPage = -1;
        GoToPage(page);
    }

    public void GoToPage(int page)
    {
        if (_layout == null) {
            _pendingPage = page;
            return;
        }
        page = Math.Clamp(page, 0, _pages.Length - 1);
        ScrollTo(_scrollX, _layout[page].Y - PageLayout.Gap / 2, page);
    }

    /// <summary>Puts a spot of a page at the top of the view. A NaN coordinate means "wherever".</summary>
    public void GoToLocation(int page, float x, float y)
    {
        if (page < 0 || page >= _pages.Length) return;
        if (_layout == null || float.IsNaN(y)) {
            GoToPage(page);
            return;
        }
        var rect = _layout[page];
        var bounds = _pages[page];
        var transform = new PageTransform(bounds, _rotation, rect.X, rect.Y, rect.Width, rect.Height);
        var at = transform.ToView(new PagePoint(float.IsNaN(x) ? bounds.X0 : x, y));
        ScrollTo(float.IsNaN(x) ? _scrollX : at.X - PageLayout.Gap, at.Y - PageLayout.Gap);
    }

    public void GoToFirstPage() => JumpToPage(0);
    public void GoToLastPage() => JumpToPage(_pages.Length - 1);
    public void GoToNextPage() => GoToPage(CurrentPage + (_twoPage ? 2 : 1));
    public void GoToPreviousPage() => GoToPage(CurrentPage - (_twoPage ? 2 : 1));

    /// <summary>A jump the user may want to come back from with Alt+Left.</summary>
    public void JumpToPage(int page)
    {
        RecordPosition();
        GoToPage(page);
    }

    public void JumpToLocation(int page, float x, float y)
    {
        RecordPosition();
        GoToLocation(page, x, y);
    }

    private DocumentPosition Position
    {
        get {
            if (_layout == null) return new DocumentPosition(CurrentPage, 0);
            var page = _layout.FirstPageAt(_scrollY - OffsetY + PageLayout.Gap);
            var rect = _layout[page];
            return new DocumentPosition(page, (_scrollY - OffsetY - rect.Y) / rect.Height);
        }
    }

    private void RecordPosition()
    {
        _history.Record(Position);
        NotifyState();
    }

    private void Restore(DocumentPosition? position)
    {
        if (position is not { } target || _layout == null) return;
        var rect = _layout[Math.Clamp(target.Page, 0, _pages.Length - 1)];
        ScrollTo(_scrollX, rect.Y + target.Fraction * rect.Height);
        NotifyState();
    }

    public void GoBack() => Restore(_history.GoBack(Position));
    public void GoForward() => Restore(_history.GoForward(Position));

    /// <summary>Takes new page sizes, either from the background measuring or after a reload.</summary>
    public void UpdatePageSizes(PageBounds[] pages)
    {
        if (_disposed) return;
        if (pages.Length != _pages.Length) {
            _versions = new long[pages.Length];
            if (ViewportWidth <= 0 || ViewportHeight <= 0) _layout = null;   // Relayout can't replace it yet
        }
        _pages = pages;
        CurrentPage = Math.Clamp(CurrentPage, 0, pages.Length - 1);
        AllPagesChanged();
        ViewOptionsChanged();
        PagesChanged?.Invoke();
    }

    /// <summary>The file was read again. The view stays where it is, but nothing selected may point into the old pages.</summary>
    public void DocumentReloaded(PageBounds[] pages)
    {
        ClearSelections();
        ForgetMarks(_ => true);   // they were in the old file
        UpdatePageSizes(pages);
    }

    public void ClearSelections()
    {
        ClearSelection();
        ClearAnnotationSelection();
    }

    /// <summary>Everything on the pages may have changed, as after undo, saving or a reload.</summary>
    public void AllPagesChanged()
    {
        for (var i = 0; i < _versions.Length; ++i) _versions[i] = ++_nextVersion;
        _failed.Clear();
        _links.Clear();
        _linksLoading.Clear();
        PageCanvas.Invalidate();
    }

    private void PageChanged(int page)
    {
        _versions[page] = ++_nextVersion;
        _links.Remove(page);
        PageCanvas.Invalidate();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        StopGliding();
        _caretTimer?.Stop();
        _box?.Dispose();
        _generation.Advance();
        Search.Dispose();
        PageCanvas.RemoveFromVisualTree();
        InkCanvas.RemoveFromVisualTree();
        BitmapCache.Forget(_document.Uid);
        _document.Dispose();
    }

    private void ViewOptionsChanged(Point? anchor = null)
    {
        _generation.Advance();
        _failed.Clear();
        Relayout(anchor);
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
        ViewOptionsChanged(anchor);
    }

    private double ViewportWidth => PageCanvas.ActualWidth;
    private double ViewportHeight => PageCanvas.ActualHeight;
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
        // After GoToPage a short page is current without being in the middle. It stays current while it's in view.
        var (first, last) = _layout.VisibleRange(scroll.Y - OffsetY, scroll.Y - OffsetY + ViewportHeight);
        var keepPage = anchor == null && CurrentPage >= first && CurrentPage <= last;
        ScrollTo(scroll.X, scroll.Y, keepPage ? CurrentPage : null);
        UpdateBars();
        if (before == null) ShowPendingPage();
        NotifyState();
    }

    /// <summary>Jumps straight there. Use <see cref="GlideBy"/> for wheel and key scrolling.</summary>
    /// <param name="page">Becomes the current page. The default is the one in the middle of the view.</param>
    private void ScrollTo(double x, double y, int? page = null)
    {
        StopGliding();
        SetScroll(x, y, page);
    }

    /// <summary>Moves the view smoothly. Further calls while it moves just extend the trip.</summary>
    private void GlideBy(double dx, double dy)
    {
        if (_layout == null) return;
        (double X, double Y) from = _glide.Active ? _glide.Target : (_scrollX, _scrollY);
        _glide.Start(_layout.ClampScroll((from.X + dx, from.Y + dy), Viewport));
        if (_gliding) return;
        _gliding = true;
        _lastFrameTicks = Stopwatch.GetTimestamp();
        CompositionTarget.Rendering += OnGlideFrame;
    }

    private void OnGlideFrame(object? sender, object e)
    {
        var now = Stopwatch.GetTimestamp();
        var seconds = (double)(now - _lastFrameTicks) / Stopwatch.Frequency;
        _lastFrameTicks = now;
#if DEBUG
        LongestGlideFrameSeconds = Math.Max(LongestGlideFrameSeconds, seconds);
#endif
        var next = _glide.Step((_scrollX, _scrollY), seconds);
        SetScroll(next.X, next.Y);
        if (!_glide.Active) StopGliding();
    }

    private void StopGliding()
    {
        _glide.Stop();
        if (!_gliding) return;
        _gliding = false;
        CompositionTarget.Rendering -= OnGlideFrame;
    }

    private void SetScroll(double x, double y, int? currentPage = null)
    {
        if (_layout == null) return;
        (_scrollX, _scrollY) = _layout.ClampScroll((x, y), Viewport);
        // Only the values here: this runs every frame while gliding, and setting a bar's
        // range or visibility would trigger a layout pass each time.
        _updatingBars = true;
        VerticalBar.Value = _scrollY;
        HorizontalBar.Value = _scrollX;
        _updatingBars = false;
        PositionTextBox();
        PositionMarkupBar();
        if (_selecting && _dragged) ExtendSelection(_selectionPointer);   // scrolling under a stationary pointer
        if (_inkPage >= 0) InkCanvas.Invalidate();

        var page = currentPage ?? _layout.PageAtCentre(_scrollY - OffsetY, ViewportHeight);
        if (page != CurrentPage) {
            CurrentPage = page;
            NotifyState();
        }
        PageCanvas.Invalidate();
    }

    private void UpdateBars()
    {
        _updatingBars = true;
        Configure(VerticalBar, _layout!.ContentHeight, ViewportHeight, _scrollY);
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
        PageCanvas.ClearColor = ActualTheme == ElementTheme.Dark ? s_darkBackground : s_lightBackground;

    private void OnCanvasSizeChanged(object sender, SizeChangedEventArgs e)
    {
        Overlay.Clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };   // nothing over the toolbar
        if (_zoomMode != ZoomMode.Custom) _generation.Advance();
        Relayout();
    }

    private void OnScrollBarChanged(object sender, RangeBaseValueChangedEventArgs e)
    {
        if (!_updatingBars) ScrollTo(HorizontalBar.Value, VerticalBar.Value);
    }

    private PageTransform Transform(int page)
    {
        var rect = _layout![page];
        return PageTransform.OfImage(_pages[page], _rotation, DipsPerPagePoint, PageCanvas.Dpi / 96, rect.X - _scrollX + OffsetX, rect.Y - _scrollY + OffsetY);
    }

    private void ShowCurrentMatch()
    {
        if (Search.Current is not { } match || _layout == null) return;
        var transform = Transform(match.Page);
        var bounds = match.Quads[0].Bounds;
        var (x, y) = transform.ToView(new PagePoint(bounds.X0, bounds.Y0));
        // Only scroll when the match isn't already comfortably on screen.
        if (y < LineStep || y > ViewportHeight - LineStep || x < 0 || x > ViewportWidth)
            ScrollTo(_scrollX + Math.Min(0, x - LineStep) + Math.Max(0, x + LineStep - ViewportWidth), _scrollY + y - ViewportHeight / 3);
    }

    internal static Color ToColor(string hex)
    {
        var color = RgbColor.Parse(hex);
        return Color.FromArgb(255, (byte)(color.R * 255), (byte)(color.G * 255), (byte)(color.B * 255));
    }
}
