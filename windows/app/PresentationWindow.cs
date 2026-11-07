using System.Runtime.InteropServices;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.UI.Xaml;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Waddle.Engine;
using Windows.Foundation;
using Windows.Graphics.DirectX;
using Windows.System;
using Windows.UI;

namespace Waddle;

/// <summary>Full screen, one page at a time, on a chosen display.</summary>
public sealed partial class PresentationWindow : Window
{
    private readonly PresentationView _view;

    public PresentationWindow(PdfDocument document, PageBounds[] pages, int startPage, long version, bool dark, DisplayArea display)
    {
        _view = new PresentationView(document, pages, startPage, version, dark);
        _view.ExitRequested += Close;
        Content = _view;
        Title = "Waddle presentation";

        AppWindow.Move(new Windows.Graphics.PointInt32(display.OuterBounds.X, display.OuterBounds.Y));
        AppWindow.SetPresenter(AppWindowPresenterKind.FullScreen);
        KeepScreenAwake(true);
        Closed += (_, _) => {
            KeepScreenAwake(false);
            Finished?.Invoke(_view.CurrentPage);
        };
        Activated += (_, _) => _view.Focus(FocusState.Programmatic);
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

internal sealed partial class PresentationView : UserControl
{
    private enum Blank
    {
        None,
        Black,
        White,
    }

    private readonly PdfDocument _document;
    private readonly PageBounds[] _pages;
    private readonly long _version;
    private readonly bool _dark;
    private readonly CanvasControl _canvas;
    private readonly RenderGeneration _generation = new();
    private readonly HashSet<RenderRequest> _inFlight = [];
    private readonly Microsoft.UI.Dispatching.DispatcherQueue _dispatcher;
    private Blank _blank;
    private string _digits = "";

    public PresentationView(PdfDocument document, PageBounds[] pages, int startPage, long version, bool dark)
    {
        _document = document;
        _pages = pages;
        _version = version;
        _dark = dark;
        CurrentPage = Math.Clamp(startPage, 0, pages.Length - 1);
        _dispatcher = DispatcherQueue;
        IsTabStop = true;

        _canvas = new CanvasControl { ClearColor = Colors.Black };
        _canvas.Draw += OnDraw;
        Content = _canvas;
        KeyDown += OnKeyDown;
        PointerPressed += OnPointerPressed;
        PointerWheelChanged += OnWheel;
    }

    public event Action? ExitRequested;

    public int CurrentPage { get; private set; }

    private void SetPage(int page)
    {
        var target = Math.Clamp(page, 0, _pages.Length - 1);
        if (target == CurrentPage) return;
        CurrentPage = target;
        _blank = Blank.None;
        _canvas.Invalidate();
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
    }

    private RenderRequest Request(int page, double scale) =>
        new(_document.Uid, page, _pages[page], scale, 0, _dark, Version: _version);

    private void Enqueue(RenderRequest request, RenderPriority priority, float dpi)
    {
        if (!_inFlight.Add(request)) return;
        RenderQueue.Shared.Enqueue(_document, request, priority, _generation,
            image => _dispatcher.TryEnqueue(() => {
                _inFlight.Remove(request);
                if (image == null || !_canvas.ReadyToDraw) return;
                BitmapCache.Add(request, CanvasBitmap.CreateFromBytes(_canvas, image.Pixels, image.Width, image.Height,
                                                                      DirectXPixelFormat.B8G8R8A8UIntNormalized, dpi,
                                                                      CanvasAlphaMode.Premultiplied));
                _canvas.Invalidate();
            }),
            () => _dispatcher.TryEnqueue(() => _inFlight.Remove(request)));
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
            return;
        }
        if (key is >= VirtualKey.NumberPad0 and <= VirtualKey.NumberPad9) {
            _digits += (char)('0' + (key - VirtualKey.NumberPad0));
            return;
        }

        switch (key) {
        case VirtualKey.Enter:
            if (_digits.Length > 0 && int.TryParse(_digits, out var number)) SetPage(number - 1);
            else SetPage(CurrentPage + 1);
            _digits = "";
            break;
        case VirtualKey.Right or VirtualKey.Down or VirtualKey.Space or VirtualKey.PageDown or VirtualKey.N:
            SetPage(CurrentPage + 1);
            break;
        case VirtualKey.Back when _digits.Length > 0:
            _digits = _digits[..^1];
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

    private void OnPointerPressed(object sender, PointerRoutedEventArgs e)
    {
        var properties = e.GetCurrentPoint(this).Properties;
        if (properties.IsRightButtonPressed) SetPage(CurrentPage - 1);
        else if (properties.IsLeftButtonPressed) SetPage(CurrentPage + 1);
    }

    private void OnWheel(object sender, PointerRoutedEventArgs e) =>
        SetPage(CurrentPage + (e.GetCurrentPoint(this).Properties.MouseWheelDelta > 0 ? -1 : 1));
}
