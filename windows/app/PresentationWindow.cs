using System.Runtime.InteropServices;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Text;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Waddle.Engine;
using Windows.Foundation;
using Windows.System;
using Windows.UI;

namespace Waddle;

/// <summary>Full screen, one page at a time, on a chosen display.</summary>
public sealed partial class PresentationWindow : Window
{
    private readonly PresentationView _view;

    public PresentationWindow(DocumentView source, int startPage, DisplayArea display)
    {
        Source = source;
        source.PagesChanged += OnPagesChanged;
        _view = new PresentationView(source.Document, source.Pages, startPage, source.DarkPages);
        _view.ExitRequested += End;
        Content = _view;
        Title = "Waddle presentation";

        AppWindow.Move(new Windows.Graphics.PointInt32(display.OuterBounds.X, display.OuterBounds.Y));
        AppWindow.SetPresenter(AppWindowPresenterKind.FullScreen);
        KeepScreenAwake(true);
        AppWindow.Closing += OnClosing;
        Activated += OnActivated;
    }

    /// <summary>The view whose document is being presented.</summary>
    public DocumentView Source { get; }

    private void OnPagesChanged() => _view.SetPages(Source.Pages);

    private void OnActivated(object sender, WindowActivatedEventArgs args) => _view.Focus(FocusState.Programmatic);

    private void OnClosing(AppWindow sender, AppWindowClosingEventArgs args)
    {
        args.Cancel = true;
        End();
    }

    /// <summary>
    /// Closes the window. Use this instead of Close(), which would leave the window, the view and the canvas in
    /// memory: the garbage collector can't see that native objects hold what is taken off here.
    /// </summary>
    public void End()
    {
        KeepScreenAwake(false);
        Source.PagesChanged -= OnPagesChanged;
        Activated -= OnActivated;
        AppWindow.Closing -= OnClosing;
        _view.ExitRequested -= End;
        _view.Dispose();
        Close();
        Finished?.Invoke(_view.CurrentPage);
    }

    /// <summary>The presentation ended on this page.</summary>
    public event Action<int>? Finished;

    private const uint EsContinuous = 0x80000000;
    private const uint EsSystemRequired = 0x00000001;
    private const uint EsDisplayRequired = 0x00000002;

    private static void KeepScreenAwake(bool on) =>
        SetThreadExecutionState(on ? EsContinuous | EsSystemRequired | EsDisplayRequired : EsContinuous);

    [LibraryImport("kernel32.dll")]
    private static partial uint SetThreadExecutionState(uint flags);
}

internal sealed partial class PresentationView : UserControl, IDisposable
{
    private const int WheelNotch = 120;
    private const double CursorSlack = 4;   // DIPs that a hidden cursor can move unseen
    private const float CounterFontSize = 22;
    private const float CounterMargin = 24;
    private const float CounterPaddingX = 14;
    private const float CounterPaddingY = 8;
    private const float CounterRadius = 8;

    private static readonly TimeSpan s_counterTime = TimeSpan.FromSeconds(2);
    private static readonly TimeSpan s_cursorTime = TimeSpan.FromSeconds(2);
    private static readonly Color s_counterBackground = Color.FromArgb(170, 0, 0, 0);

    private enum Blank
    {
        None,
        Black,
        White,
    }

    private readonly PdfDocument _document;
    private PageBounds[] _pages = [];
    private long _version;
    private readonly bool _dark;
    private CanvasControl _canvas;
    private readonly RenderGeneration _generation = new();
    private readonly HashSet<RenderRequest> _inFlight = [];
    private readonly Microsoft.UI.Dispatching.DispatcherQueue _dispatcher;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _counterTimer;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _cursorTimer;
    private Point? _pointerAt;
    private bool _cursorHidden;
    private readonly CanvasTextFormat _counterFormat = new() { FontSize = CounterFontSize };
    private Blank _blank;
    private string _digits = "";
    private bool _showCounter;
    private int _wheel;
    private bool _disposed;

    public PresentationView(PdfDocument document, PageBounds[] pages, int startPage, bool dark)
    {
        _document = document;
        _dark = dark;
        _canvas = new CanvasControl { ClearColor = Colors.Black };
        CurrentPage = startPage;
        SetPages(pages);
        _dispatcher = DispatcherQueue;
        IsTabStop = true;
        _counterTimer = _dispatcher.CreateTimer();
        _counterTimer.Interval = s_counterTime;
        _counterTimer.IsRepeating = false;
        _counterTimer.Tick += OnCounterTick;
        _cursorTimer = _dispatcher.CreateTimer();
        _cursorTimer.Interval = s_cursorTime;
        _cursorTimer.IsRepeating = false;
        _cursorTimer.Tick += OnCursorTick;
        _cursorTimer.Start();   // the mouse may not move at all
        _canvas.Draw += OnDraw;
        Content = _canvas;
#if DEBUG
        Active = this;
#endif
        KeyDown += OnKeyDown;
        PointerPressed += OnPointerPressed;
        PointerMoved += OnPointerMoved;
        PointerExited += OnPointerExited;
        PointerWheelChanged += OnWheel;
    }

    public event Action? ExitRequested;

    public int CurrentPage { get; private set; }

#if DEBUG
    public static PresentationView? Active { get; private set; }
    public void TestGoTo(int page) => SetPage(page);
#endif

    /// <summary>The pages as they are now: a long document's sizes were guesses at first, and a reload can change everything.</summary>
    public void SetPages(PageBounds[] pages)
    {
        _pages = pages;
        _version = DateTime.UtcNow.Ticks;   // unlike the view's own versions, and never repeated
        CurrentPage = Math.Clamp(CurrentPage, 0, pages.Length - 1);
        _canvas.Invalidate();
    }

    /// <summary>The garbage collector can't see that the canvas and the timer hold this view, and it holds them.</summary>
    public void Dispose()
    {
        _disposed = true;
        _counterTimer.Stop();
        _counterTimer.Tick -= OnCounterTick;
        _cursorTimer.Stop();
        _cursorTimer.Tick -= OnCursorTick;
        _canvas.Draw -= OnDraw;
        _canvas.RemoveFromVisualTree();
        _canvas = null!;   // it goes on holding this view, as its last parent
#if DEBUG
        Active = null;
#endif
    }

    private void SetPage(int page)
    {
        var target = Math.Clamp(page, 0, _pages.Length - 1);
        if (target == CurrentPage) return;
        CurrentPage = target;
        _blank = Blank.None;
        ShowCounter();
    }

    private void OnCounterTick(Microsoft.UI.Dispatching.DispatcherQueueTimer sender, object args)
    {
        _showCounter = false;
        _canvas.Invalidate();
    }

    /// <summary>Shows "current / total" for a moment.</summary>
    private void ShowCounter()
    {
        _showCounter = true;
        _counterTimer.Stop();
        _counterTimer.Start();
        _canvas.Invalidate();
    }

    private void DrawCounter(CanvasDrawingSession session, CanvasControl canvas)
    {
        if (!_showCounter && _digits.Length == 0) return;
        var text = _digits.Length > 0 ? $"Go to page: {_digits}" : $"{CurrentPage + 1} / {_pages.Length}";
        using var layout = new CanvasTextLayout(session, text, _counterFormat, float.MaxValue, float.MaxValue);
        var width = (float)layout.LayoutBounds.Width + 2 * CounterPaddingX;
        var height = (float)layout.LayoutBounds.Height + 2 * CounterPaddingY;
        var left = (float)canvas.ActualWidth - width - CounterMargin;
        var top = (float)canvas.ActualHeight - height - CounterMargin;
        session.FillRoundedRectangle(left, top, width, height, CounterRadius, CounterRadius, s_counterBackground);
        session.DrawTextLayout(layout, left + CounterPaddingX, top + CounterPaddingY, Colors.White);
    }

    private void OnDraw(CanvasControl sender, CanvasDrawEventArgs args)
    {
        var session = args.DrawingSession;
        if (_blank != Blank.None) {
            session.Clear(_blank == Blank.Black ? Colors.Black : Colors.White);
            return;
        }

        var dpiScale = sender.Dpi / 96;
        var bounds = _pages[CurrentPage];
        var fit = Math.Min(sender.ActualWidth / bounds.Width, sender.ActualHeight / bounds.Height);
        if (fit <= 0) return;
        var width = bounds.Width * fit;
        var height = bounds.Height * fit;
        var left = Math.Round((sender.ActualWidth - width) / 2 * dpiScale) / dpiScale;
        var top = Math.Round((sender.ActualHeight - height) / 2 * dpiScale) / dpiScale;

        var request = Request(CurrentPage, fit * dpiScale);
        var destination = new Rect(left, top, width, height);
        session.FillRectangle(destination, _dark ? Colors.Black : Colors.White);
        if (BitmapCache.Sharp(request) is { } bitmap) {
            var size = new Rect(left, top, bitmap.SizeInPixels.Width / dpiScale, bitmap.SizeInPixels.Height / dpiScale);
            session.DrawImage(bitmap, size, bitmap.Bounds, 1, CanvasImageInterpolation.NearestNeighbor);
        } else {
            if (BitmapCache.Fallback(request) is { } fallback)
                session.DrawImage(fallback, destination, fallback.Bounds, 1, CanvasImageInterpolation.Linear);
            Enqueue(request, RenderPriority.Visible, sender.Dpi);
        }

        // The next slide, so advancing is instant.
        if (CurrentPage + 1 < _pages.Length) {
            var next = _pages[CurrentPage + 1];
            var nextFit = Math.Min(sender.ActualWidth / next.Width, sender.ActualHeight / next.Height);
            var nextRequest = Request(CurrentPage + 1, nextFit * dpiScale);
            if (BitmapCache.Sharp(nextRequest) == null) Enqueue(nextRequest, RenderPriority.Nearby, sender.Dpi);
        }
        DrawCounter(session, sender);
    }

    private RenderRequest Request(int page, double scale) =>
        new(_document.Uid, page, _pages[page], scale, 0, _dark, Version: _version);

    private void Enqueue(RenderRequest request, RenderPriority priority, float dpi)
    {
        if (!_inFlight.Add(request)) return;
        RenderQueue.Shared.Enqueue(_document, request, priority, _generation,
            image => _dispatcher.TryEnqueue(() => {
                _inFlight.Remove(request);
                if (image == null || _disposed || !_canvas.ReadyToDraw) return;
                BitmapCache.Add(request, image, _canvas, dpi);
                _canvas.Invalidate();
            }),
            () => { });   // never skipped, because the generation never advances
    }

    private void Toggle(Blank blank)
    {
        _blank = _blank == blank ? Blank.None : blank;
        _canvas.Invalidate();
    }

    private void OnKeyDown(object sender, KeyRoutedEventArgs e)
    {
        var key = e.Key;
        if (key is >= VirtualKey.Number0 and <= VirtualKey.Number9) {
            _digits += (char)('0' + (key - VirtualKey.Number0));
            _canvas.Invalidate();
            return;
        }
        if (key is >= VirtualKey.NumberPad0 and <= VirtualKey.NumberPad9) {
            _digits += (char)('0' + (key - VirtualKey.NumberPad0));
            _canvas.Invalidate();
            return;
        }

        switch (key) {
        case VirtualKey.Enter:
            if (int.TryParse(_digits, out var number)) SetPage(number - 1);
            else SetPage(CurrentPage + 1);
            _digits = "";
            _canvas.Invalidate();
            break;
        case VirtualKey.Right or VirtualKey.Down or VirtualKey.Space or VirtualKey.PageDown or VirtualKey.N:
            SetPage(CurrentPage + 1);
            break;
        case VirtualKey.Back when _digits.Length > 0:
            _digits = _digits[..^1];
            _canvas.Invalidate();
            break;
        case VirtualKey.Left or VirtualKey.Up or VirtualKey.Back or VirtualKey.PageUp or VirtualKey.P:
            SetPage(CurrentPage - 1);
            break;
        case VirtualKey.Home: SetPage(0); break;
        case VirtualKey.End: SetPage(_pages.Length - 1); break;
        case VirtualKey.B or (VirtualKey)190: Toggle(Blank.Black); break;   // 190 is the period key
        case VirtualKey.W or (VirtualKey)188: Toggle(Blank.White); break;   // 188 is the comma key
        case VirtualKey.Escape: ExitRequested?.Invoke(); break;
        default: return;
        }
        e.Handled = true;
    }

    // ---- The mouse cursor, which is only there while the mouse moves ----------------------

    private void SetCursorHidden(bool hidden)
    {
        if (_cursorHidden == hidden) return;
        _cursorHidden = hidden;
        ProtectedCursor = hidden ? BlankCursor.Create() : null;
        // WinUI only uses that once the mouse moves.
        if (hidden) BlankCursor.ShowNow(XamlRoot.ContentIslandEnvironment.AppWindowId);
    }

    private void OnCursorTick(Microsoft.UI.Dispatching.DispatcherQueueTimer sender, object args) => SetCursorHidden(true);

    private void OnPointerExited(object sender, PointerRoutedEventArgs e)
    {
        _cursorTimer.Stop();
        _pointerAt = null;
        SetCursorHidden(false);
    }

    private void OnPointerMoved(object sender, PointerRoutedEventArgs e)
    {
        // A new page under a mouse that lies still also counts as a move.
        var at = e.GetCurrentPoint(this).Position;
        var from = _pointerAt ?? at;
        if (_cursorHidden && Math.Abs(at.X - from.X) + Math.Abs(at.Y - from.Y) < CursorSlack) {
            _pointerAt = from;
            return;
        }
        if (at == _pointerAt) return;
        _pointerAt = at;
        SetCursorHidden(false);
        _cursorTimer.Stop();
        _cursorTimer.Start();
    }

    private void OnPointerPressed(object sender, PointerRoutedEventArgs e)
    {
        var properties = e.GetCurrentPoint(this).Properties;
        if (properties.IsRightButtonPressed) SetPage(CurrentPage - 1);
        else if (properties.IsLeftButtonPressed) SetPage(CurrentPage + 1);
    }

    private void OnWheel(object sender, PointerRoutedEventArgs e)
    {
        e.Handled = true;
        var properties = e.GetCurrentPoint(this).Properties;
        if (properties.IsHorizontalMouseWheel) return;
        // A touchpad sends many small steps, so a page takes as many as a mouse wheel's notch.
        if (Math.Sign(properties.MouseWheelDelta) != Math.Sign(_wheel)) _wheel = 0;
        _wheel += properties.MouseWheelDelta;
        if (Math.Abs(_wheel) < WheelNotch) return;
        SetPage(CurrentPage - Math.Sign(_wheel));
        _wheel = 0;
    }
}
