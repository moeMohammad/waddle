using System.Runtime.InteropServices;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Waddle.Engine;
using Windows.ApplicationModel.DataTransfer;
using Windows.Foundation;
using Windows.System;
using Windows.UI.Core;

namespace Waddle;

public sealed partial class DocumentView
{
    private const double WheelNotch = 120;
    private const double WheelStep = 100;     // DIPs per wheel notch at the usual speed
    private const double WheelZoomFactor = 1.1;
    private const int MultiClickMs = 450;
    private const double MultiClickDistance = 5;
    private const double DragThreshold = 4;
    private const double HitToleranceDips = 6;
    private const double EraserToleranceDips = 8;

    private readonly Dictionary<int, LinkInfo[]> _links = [];
    private readonly HashSet<int> _linksLoading = [];

    private ToolMode _tool = ToolMode.Select;
    private Point? _panStart;
    private (double X, double Y) _panScrollStart;
    private Point _pressPosition;
    private bool _dragged;
    private bool _pressed;
    private long _lastClickTicks;
    private Point _lastClickPosition;
    private int _clickCount;
    private string? _pressedLink;
    private int _pressedMarkup = -1;   // the mark under the press, which a click opens
    private bool _selectedByClicks;    // the press was a double or triple click on text
    private bool _replaceMark;         // the word that the double click has marked

    // Text selection, on one page at a time.
    private int _selectionPage = -1;
    private PagePoint _selectionStart;
    private PagePoint _selectionEnd;
    private Quad[] _selectionQuads = [];
    private string? _selectionText;   // only when it's the whole page
    private bool _selecting;

#if DEBUG
    internal string TestSelectedText => HasTextSelection ? _selectionText ?? _document.CopySelection(_selectionPage, _selectionStart, _selectionEnd) : "";
#endif

    public bool HasTextSelection => _selectionQuads.Length > 0;

    /// <summary>A drag or a text box is unfinished, so the pages can't be replaced now.</summary>
    public bool IsBusy => _pressed || _box != null;

    public ToolMode Tool
    {
        get => _tool;
        set {
            CommitTextBox();
            ClearAnnotationSelection();
            _tool = !IsPdf && value.NeedsPdf() ? ToolMode.Select : value;
            UpdateCursor(null);
        }
    }

    /// <summary>Asks the window to change the tool, so the toolbar stays in step.</summary>
    public event Action<ToolMode>? ToolRequested;

    /// <summary>A link to another file was followed: its path, and the place in it such as "#page=3", or "".</summary>
    public event Action<string, string>? FileRequested;

    public void CopySelection()
    {
        if (!HasTextSelection) return;
        var text = _selectionText ?? _document.CopySelection(_selectionPage, _selectionStart, _selectionEnd);
        if (text.Length == 0) return;
        var package = new DataPackage();
        package.SetText(text.Replace("\n", "\r\n"));
        Clipboard.SetContent(package);
        try {
            Clipboard.Flush();   // or the text goes when Waddle quits
        } catch (COMException) {
            // Another program has the clipboard open. The text stays while Waddle runs.
        }
    }

    public void SelectAllOnPage()
    {
        try {
            (_selectionText, _selectionQuads) = _document.GetPageText(CurrentPage);
        } catch (EngineException) {
            (_selectionText, _selectionQuads) = (null, []);   // as in SetSelection
        }
        _selectionPage = CurrentPage;
        PageCanvas.Invalidate();
    }

    private void SetSelection(int page, PagePoint start, PagePoint end)
    {
        _selectionPage = page;
        _selectionStart = start;
        _selectionEnd = end;
        _selectionText = null;
        try {
            _selectionQuads = _document.HighlightSelection(page, start, end);
        } catch (EngineException) {
            _selectionQuads = [];   // a page with broken text just can't be selected
        }
        PageCanvas.Invalidate();
    }

    private void ClearSelection()
    {
        if (_selectionPage < 0) return;
        _selecting = false;   // Escape can come in the middle of a drag
        _selectionPage = -1;
        _selectionQuads = [];
        PageCanvas.Invalidate();
    }

    private (int Page, PagePoint Point)? PageAt(Point position)
    {
        if (_layout == null) return null;
        var (first, last) = _layout.VisibleRange(_scrollY - OffsetY, _scrollY - OffsetY + ViewportHeight);
        for (var page = first; page <= last; ++page) {
            var transform = Transform(page);
            if (transform.Contains(position.X, position.Y)) return (page, transform.ToPage(position.X, position.Y));
        }
        return null;
    }

    private PagePoint PointOnPage(int page, Point position)
    {
        var point = Transform(page).ToPage(position.X, position.Y);
        var bounds = _pages[page];
        return new PagePoint(Math.Clamp(point.X, bounds.X0, bounds.X1), Math.Clamp(point.Y, bounds.Y0, bounds.Y1));
    }

    private float Tolerance(double dips) => (float)(dips / (_zoom * PageLayout.DipsPerPoint));

    private static bool IsZoomModifierDown(VirtualKeyModifiers modifiers) =>
        modifiers.HasFlag(VirtualKeyModifiers.Control)
        || modifiers.HasFlag(VirtualKeyModifiers.Windows)
        || IsDown(VirtualKey.LeftWindows)
        || IsDown(VirtualKey.RightWindows);

    private void OnPointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        var point = e.GetCurrentPoint(PageCanvas);
        var notches = point.Properties.MouseWheelDelta / WheelNotch;
        if (IsZoomModifierDown(e.KeyModifiers)) {
            if (!point.Properties.IsHorizontalMouseWheel)
                SetZoom(_zoom * Math.Pow(WheelZoomFactor, notches), point.Position);
        } else {
            // The pages follow the fingers on a touchpad, whatever the speed of the wheel.
            ScrollByWheel(notches, e.Pointer.PointerDeviceType == PointerDeviceType.Touchpad ? 1 : App.Settings.WheelSpeedPercent / 100.0,
                          point.Properties.IsHorizontalMouseWheel, e.KeyModifiers.HasFlag(VirtualKeyModifiers.Shift));
        }
        e.Handled = true;
    }

    private void ScrollByWheel(double notches, double speed, bool horizontal, bool shift)
    {
        var distance = notches * WheelStep * speed;
        if (horizontal) GlideBy(distance, 0);
        else if (shift) GlideBy(-distance, 0);
        else GlideBy(0, -distance);
    }

#if DEBUG
    internal double TestScrollY => _scrollY;
#endif

    private void OnPointerPressed(object sender, PointerRoutedEventArgs e)
    {
        e.Handled = true;   // or a ScrollViewer around the view takes the focus when the button is released
        var point = e.GetCurrentPoint(PageCanvas);
        TakeFocus(point.Position);
        var properties = point.Properties;
        if (properties.IsXButton1Pressed) {
            GoBack();
            return;
        }
        if (properties.IsXButton2Pressed) {
            GoForward();
            return;
        }
        if (properties.IsRightButtonPressed) return;

        PageCanvas.CapturePointer(e.Pointer);
        // Fingers pan unless a drawing tool is on. Middle-drag pans in any tool.
        var touch = e.Pointer.PointerDeviceType == PointerDeviceType.Touch && _tool != ToolMode.Pen;
        Press(point.Position, touch || properties.IsMiddleButtonPressed, properties.Pressure);
    }

    private void TakeFocus(Point pressed)
    {
        if (BelongsToTextBox(pressed)) FocusTextBox();
        else Focus(FocusState.Pointer);
    }

#if DEBUG
    internal void TestFocus(Point pressed) => TakeFocus(pressed);
#endif

    /// <summary>The pointer logic, free of pointer events so the Debug test driver can call it too.</summary>
    internal void Press(Point position, bool pan, double pressure)
    {
        _pressed = true;
        _dragged = false;
        _pressPosition = position;

        if (!pan && BeginBoxDrag(position)) return;
        if (_tool == ToolMode.Hand || pan) {
            _panStart = position;
            _panScrollStart = (_scrollX, _scrollY);
            return;
        }

        CountClick(position);
        if (_box is { } box && InsideBox(position)) {
            PressInBox(box, position);
            return;
        }
        _finishedTextBox = _box?.Editor.ToRichText().IsBlank == false;
        CommitTextBox();
        var hit = PageAt(position);
        if (_tool == ToolMode.Pen) {
            if (hit is { } at) BeginStroke(at.Page, at.Point, pressure);
            return;
        }
        if (hit is not { } target) {
            ClearSelection();
            ClearAnnotationSelection();
            return;
        }

        switch (_tool) {
        case ToolMode.Eraser:
            EraseAt(target.Page, target.Point);
            break;
        case ToolMode.FreeText:
            _pressedTextBox = -1;
            if (AnnotationAt(target.Page, target.Point, HitToleranceDips) is >= 0 and var index && IsTextBox(target.Page, index))
                (_boxPage, _pressedTextBox) = (target.Page, index);
            else
                BeginTextBox(target.Page, target.Point);
            break;
        case ToolMode.Note:
            break;   // created on release, so a dialog doesn't interrupt the click
        default:
            PressOnPage(target.Page, target.Point);
            break;
        }
    }

    private void CountClick(Point position)
    {
        var now = Environment.TickCount64;
        var near = Math.Abs(position.X - _lastClickPosition.X) < MultiClickDistance &&
                   Math.Abs(position.Y - _lastClickPosition.Y) < MultiClickDistance;
        _clickCount = near && now - _lastClickTicks < MultiClickMs ? _clickCount + 1 : 1;
        _lastClickTicks = now;
        _lastClickPosition = position;
    }

    private void PressOnPage(int page, PagePoint point)
    {
        _pressedLink = null;
        _pressedMarkup = -1;
        if (_clickCount >= 2 && TrySelectByClicks(page, point)) return;
        if (_clickCount == 2 && _tool == ToolMode.Select && _selectedPage == page && SelectedTextBox is { } textBox
            && AnnotationAt(page, point, HitToleranceDips) == textBox.Index) {   // the first click selected it
            EditTextBox(page, textBox.Index, _pressPosition);
            return;
        }
        if (_tool == ToolMode.Select) {
            if (LinkAt(page, point) is { } link) {
                _pressedLink = link.Uri;
                return;
            }
            if (TryGrabAnnotation(page, point)) return;
        } else if (AnnotationAt(page, point, HitToleranceDips) is >= 0 and var index && IsMarkup(page, index)) {
            _pressedMarkup = index;
        }

        ClearAnnotationSelection();
        ClearSelection();
        _selecting = true;
        _selectionPage = page;
        _selectionStart = _selectionEnd = point;
    }

    /// <summary>A double click selects the word, and a triple click the line. With a marking tool they are marked on release.</summary>
    /// <returns>False if this isn't a click on text, such as on a note.</returns>
    private bool TrySelectByClicks(int page, PagePoint point)
    {
        // The first click has opened the mark there. Marking it again would only make it darker.
        if (_tool.IsMarkup() && _selectedPage == page) return true;
        if (_tool == ToolMode.Select && _selectedPage == page && _selectedAnnotation is { } selected && !AnnotationType.IsMarkup(selected.Type)) return false;
        if (_tool == ToolMode.Select && LinkAt(page, point) != null) return false;
        ClearAnnotationSelection();
        try {
            var (a, b) = _document.SnapSelection(page, point, point, _clickCount == 2 ? SnapMode.Words : SnapMode.Lines);
            SetSelection(page, a, b);
        } catch (EngineException) {
            ClearSelection();
        }
        _selectedByClicks = true;
        // The double click has marked the word: the line takes its place.
        _replaceMark = _clickCount > 2 && page == _markedPage && _versions[page] == _markedVersion;
        return true;
    }

    private void OnPointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (_strokePage >= 0) {   // a fast pen moves several times between two events, and the newest comes first
            foreach (var step in e.GetIntermediatePoints(PageCanvas).Reverse()) Move(step.Position, step.Properties.Pressure);
            return;
        }
        var point = e.GetCurrentPoint(PageCanvas);
        Move(point.Position, point.Properties.Pressure);
    }

    internal void Move(Point position, double pressure)
    {
        if (!_pressed) {
            UpdateCursor(position);
            return;
        }
        if (!_dragged && Math.Abs(position.X - _pressPosition.X) + Math.Abs(position.Y - _pressPosition.Y) > DragThreshold) _dragged = true;

        if (_panStart is { } start) {
            ScrollTo(_panScrollStart.X + start.X - position.X, _panScrollStart.Y + start.Y - position.Y);
        } else if (_strokePage >= 0) {
            ExtendStroke(PointOnPage(_strokePage, position), pressure);
        } else if (_boxDrag.Active) {
            UpdateBoxDrag(position);
        } else if (_selectingInBox) {
            if (_dragged) SelectInBoxTo(position);
        } else if (_pressedTextBox >= 0) {
            if (!_dragged) return;   // a click opens it instead
            var index = _pressedTextBox;
            _pressedTextBox = -1;
            EditTextBox(_boxPage, index);
            if (_box is not { } box) return;
            GrabBox(box, _pressPosition, default);
            UpdateBoxDrag(position);
        } else if (_boxDragging) {
            _boxEnd = PointOnPage(_boxPage, position);
            PageCanvas.Invalidate();
        } else if (_moving) {
            if (!_dragged) return;   // a click can wobble
            var at = PointOnPage(_selectedPage, position);
            _moveDelta = new PagePoint(at.X - _moveStart.X, at.Y - _moveStart.Y);
            PageCanvas.Invalidate();
        } else if (_selecting) {
            if (!_dragged) return;
            SetSelection(_selectionPage, _selectionStart, PointOnPage(_selectionPage, position));
        } else if (_tool == ToolMode.Eraser && PageAt(position) is { } hit) {
            EraseAt(hit.Page, hit.Point);
        }
    }

    private void OnPointerReleased(object sender, PointerRoutedEventArgs e)
    {
        PageCanvas.ReleasePointerCapture(e.Pointer);
        Release(e.GetCurrentPoint(PageCanvas).Position);
    }

    // A finger's press only starts panning, so the tool acts once it turns out to be a tap.
    private void OnTapped(object sender, TappedRoutedEventArgs e)
    {
        if (e.PointerDeviceType != PointerDeviceType.Touch || _tool == ToolMode.Pen) return;
        var position = e.GetPosition(PageCanvas);
        Press(position, pan: false, pressure: 0);
        Release(position);
    }

    internal void Release(Point position)
    {
        if (!_pressed || _disposed) return;   // closing the tab during a drag also ends it
        _pressed = false;

        if (_panStart != null) {
            _panStart = null;
        } else if (_strokePage >= 0) {
            EndStroke();
        } else if (_boxDrag.Active) {
            _boxDrag = default;
            FocusTextBox();
        } else if (_selectingInBox) {
            _selectingInBox = false;
        } else if (_pressedTextBox >= 0) {
            EditTextBox(_boxPage, _pressedTextBox, position);
            _pressedTextBox = -1;
        } else if (_boxDragging) {
            EndTextBox();
        } else if (_moving) {
            EndMove();
        } else if (_tool == ToolMode.Note) {
            if (!_dragged && PageAt(position) is { } hit) _ = CreateNoteAsync(hit.Page, hit.Point);
        } else if (_selecting) {
            _selecting = false;
            var page = _selectionPage;
            if (_tool.IsMarkup()) MarkSelection(_tool);
            else if (!HasTextSelection) ClearSelection();
            if (!_dragged && _pressedMarkup >= 0) OpenMarkup(page, _pressedMarkup, PointOnPage(page, position));
        } else if (_selectedByClicks) {
            _selectedByClicks = false;
            if (_tool.IsMarkup()) {
                var page = _selectionPage;
                (_markedPage, _markedVersion) = MarkSelection(_tool, _replaceMark) ? (page, _versions[page]) : (-1, 0);
            }
        } else if (_pressedLink is { } link && !_dragged) {
            _ = FollowLinkAsync(link);
        }
        _pressedLink = null;
    }

    /// <summary>Where a spot of a page is in the view, for the Debug test driver.</summary>
    internal Point ViewPosition(int page, double fractionX, double fractionY)
    {
        var transform = Transform(page);
        return new Point(transform.Left + fractionX * transform.Width, transform.Top + fractionY * transform.Height);
    }

    private void OnPointerExited(object sender, PointerRoutedEventArgs e)
    {
        if (!_pressed) UpdateCursor(null);
    }

    private void UpdateCursor(Point? position)
    {
        var shape = _tool switch {
            ToolMode.Hand => InputSystemCursorShape.Hand,
            ToolMode.Pen or ToolMode.Note or ToolMode.FreeText or ToolMode.Eraser => InputSystemCursorShape.Cross,
            _ => InputSystemCursorShape.Arrow,
        };
        if (position is { } over && BoxCursor(over) is { } boxShape) {
            shape = boxShape;
        } else if (position is { } at && (_tool == ToolMode.Select || _tool.IsMarkup())) {
            if (PageAt(at) is { } hit) {
                shape = InputSystemCursorShape.IBeam;
                if (_tool == ToolMode.Select && LinkAt(hit.Page, hit.Point) != null) shape = InputSystemCursorShape.Hand;
            }
        }
        ProtectedCursor = InputSystemCursor.Create(shape);
    }

    // The UI thread mustn't wait for the document lock on every mouse move, so hover
    // only reads this cache, and pages load their links in the background as they appear.
    private LinkInfo? LinkAt(int page, PagePoint point)
    {
        if (!_links.TryGetValue(page, out var links)) return null;
        return Array.Find(links, link => link.Rect.Contains(point));
    }

    private void LoadVisibleLinks(int first, int last)
    {
        for (var page = first; page <= last; ++page) {
            if (_links.ContainsKey(page) || !_linksLoading.Add(page)) continue;
            var number = page;
            _ = Task.Run(() => {
                LinkInfo[] links = [];
                try {
                    links = _document.GetLinks(number);
                } catch (Exception e) when (e is EngineException or ObjectDisposedException) {
                    // No links, then.
                }
                _dispatcher.TryEnqueue(() => {
                    _linksLoading.Remove(number);
                    _links[number] = links;
                });
            });
        }
    }

    /// <summary>Follows a link inside this document, such as "#page=3". False if it isn't one.</summary>
    public bool JumpToLink(string uri)
    {
        if (_document.ResolveLink(uri) is not { } target) return false;
        JumpToLocation(target.Page, target.X, target.Y);
        return true;
    }

    private async Task FollowLinkAsync(string uri)
    {
        if (JumpToLink(uri)) return;
        if (!PdfDocument.IsSafeExternalLink(uri)) {
            var open = await Dialogs.Confirm(XamlRoot, "Open link?",
                $"This document wants to open:\n\n{uri}\n\nOnly open it if you trust this document.", "Open");
            if (!open) return;
        }
        if (_document.LinkedFile(uri) is { } file && MainWindow.CanOpen(file)) {
            var place = uri.IndexOf('#');
            FileRequested?.Invoke(file, place >= 0 ? uri[place..] : "");
            return;
        }
        if (!Uri.TryCreate(uri, UriKind.Absolute, out var parsed) || !await Launcher.LaunchUriAsync(parsed))
            await Dialogs.Message(XamlRoot, "Open link", $"This link could not be opened:\n\n{uri}");
    }

    private void OnRightTapped(object sender, Microsoft.UI.Xaml.Input.RightTappedRoutedEventArgs e)
    {
        e.Handled = ShowContextMenu(e.GetPosition(PageCanvas));
    }

    /// <returns>False if there is nothing to offer there.</returns>
    internal bool ShowContextMenu(Point position)
    {
        if (InsideBox(position)) return ShowTextMenu(position);
        if (PageAt(position) is not { } hit) return false;
        CommitTextBox();
        var menu = new MenuFlyout();

        if (HasTextSelection) {
            Add(menu, "Copy", CopySelection);
            if (IsPdf) {
                menu.Items.Add(new MenuFlyoutSeparator());
                Add(menu, "Highlight", () => MarkFromMenu(ToolMode.Highlight));
                Add(menu, "Underline", () => MarkFromMenu(ToolMode.Underline));
                Add(menu, "Strike Out", () => MarkFromMenu(ToolMode.StrikeOut));
            }
        }
        if (IsPdf && AnnotationAt(hit.Page, hit.Point, HitToleranceDips) is >= 0 and var index) {
            SelectAnnotation(hit.Page, index);
            if (menu.Items.Count > 0) menu.Items.Add(new MenuFlyoutSeparator());
            AddAnnotationMenu(menu);
        }
        if (menu.Items.Count == 0) return false;
        menu.ShowAt(PageCanvas, position);
        return true;
    }

    private void MarkFromMenu(ToolMode tool)
    {
        ClearAnnotationSelection();
        MarkSelection(tool);
    }

    private static void Add(MenuFlyout menu, string text, Action action, bool enabled = true)
    {
        var item = new MenuFlyoutItem { Text = text, IsEnabled = enabled };
        item.Click += (_, _) => action();
        menu.Items.Add(item);
    }

    private void OnKeyDown(object sender, KeyRoutedEventArgs e)
    {
        // Keys typed into a text box bubble up to here. Tool letters would close it mid-word.
        if (_box != null) return;
        // Menu shortcuts such as Alt+Left only run if nothing handled the key first.
        if (e.KeyStatus.IsMenuKeyDown || IsDown(VirtualKey.Control)
            || IsDown(VirtualKey.LeftWindows) || IsDown(VirtualKey.RightWindows)) return;

        if (KeyTool(e.Key) is { } tool) {
            ToolRequested?.Invoke(tool);
            e.Handled = true;
            return;
        }

        var page = ViewportHeight - LineStep;
        switch (e.Key) {
        case VirtualKey.Up: GlideBy(0, -LineStep); break;
        case VirtualKey.Down: GlideBy(0, LineStep); break;
        case VirtualKey.Left: GlideBy(-LineStep, 0); break;
        case VirtualKey.Right: GlideBy(LineStep, 0); break;
        case VirtualKey.PageUp: GlideBy(0, -page); break;
        case VirtualKey.PageDown: GlideBy(0, page); break;
        case VirtualKey.Space: GlideBy(0, IsDown(VirtualKey.Shift) ? -page : page); break;
        case VirtualKey.Home: GoToPage(0); break;
        case VirtualKey.End: GoToPage(_pages.Length - 1); break;
        case VirtualKey.Delete or VirtualKey.Back: DeleteSelectedAnnotation(); break;
        case VirtualKey.Escape:
            CancelStroke();
            ClearSelection();
            ClearAnnotationSelection();
            break;
        default: return;
        }
        e.Handled = true;
    }

    private static bool IsDown(VirtualKey key) =>
        InputKeyboardSource.GetKeyStateForCurrentThread(key).HasFlag(CoreVirtualKeyStates.Down);

    private static ToolMode? KeyTool(VirtualKey key)
    {
        var letter = ((char)key).ToString();   // a letter's key code is its character code
        foreach (var tool in ToolModes.All)
            if (tool.Key == letter) return tool.Tool;
        return null;
    }
}
