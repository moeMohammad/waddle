using System.Globalization;
using System.Runtime.InteropServices;
using Microsoft.Graphics.Canvas;
using Microsoft.Graphics.Canvas.Text;
using Microsoft.UI;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Waddle.Engine;
using Windows.Foundation;
using Windows.Graphics.DirectX;
using VirtualKey = Windows.System.VirtualKey;

namespace Waddle;

/// <summary>
/// Text boxes, which are edited on the page. MuPDF draws the open box (<see cref="TextBoxPreview"/>), and this
/// draws the selection, the caret and the frame. A TextBox that nobody sees takes the keys, input methods and
/// the clipboard; <see cref="TextBoxEditor"/> holds the text with its formatting.
/// </summary>
public sealed partial class DocumentView
{
    private const double MinBoxWidth = 10;        // points; a smaller drag counts as a click
    private const double MinBoxHeight = 6;
    private const double ClickBoxSizes = 16;      // width of a box made with a click, in font sizes
    private const double FrameGap = 4;            // DIPs between the text and the frame
    private const double HandleSize = 8;
    private const double GrabDistance = 7;        // from the middle of a handle or the frame
    private const double GripWidth = 30;
    private const double GripHeight = 14;
    private const double CaretWidth = 1.5;
    private const byte PlaceholderAlpha = 110;
    private const string Placeholder = "Type here";

    /// <summary>A text box that is being edited.</summary>
    private sealed class OpenBox(int page, PageBounds rect, TextStyle style, RichText text, TextBoxPreview preview) : IDisposable
    {
        public int Page { get; } = page;
        public PageBounds Rect { get; set; } = rect;
        public TextStyle Style { get; set; } = style;
        public TextBoxEditor Editor { get; } = new(text);
        public TextBoxPreview Preview { get; } = preview;
        public TextBoxLayout? Layout { get; set; }
        /// <summary>As the user made it. The text can need more.</summary>
        public double MinHeight { get; set; }

        /// <summary>The annotation it is stored in, or null for a new box.</summary>
        public AnnotationInfo? Original { get; init; }
        public RichText OriginalText { get; } = new TextBoxEditor(text).ToRichText();   // as the editor gives it back

        public CanvasBitmap? Image { get; set; }
        public RenderRequest ImageRequest { get; set; }

        public void ForgetImage()
        {
            Image?.Dispose();
            Image = null;
        }

        public void Dispose()
        {
            ForgetImage();
            Preview.Dispose();
        }
    }

    /// <summary>A side or corner of the frame in the directions of the view, each -1, 0 or 1. 0, 0 moves the box.</summary>
    private readonly record struct BoxPart(int X, int Y);

    private OpenBox? _box;
    private TextBox? _input;
    private Line? _caret;
    private DispatcherQueueTimer? _caretTimer;
    private double _caretColumn = double.NaN;    // for the up and down keys
    private bool _selectingInBox;
    private bool _boxMenuOpen;

    private bool _boxDragging;                   // a new box is being drawn
    private int _boxPage = -1;
    private PagePoint _boxStart;
    private PagePoint _boxEnd;
    private bool _finishedTextBox;               // the press has closed a box, so its click does nothing more
    private int _pressedTextBox = -1;            // the box under the text box tool

    private (bool Active, BoxPart Part, PagePoint Start, PageBounds Rect) _boxDrag;   // Part is in page directions

    public bool IsEditingTextBox => _box != null;

    /// <summary>Another text box is open or selected, or it looks different now.</summary>
    public event Action? TextBoxChanged;

    /// <summary>Set by the window: whether this element can have the focus without closing the box, such as the font list.</summary>
    internal Func<DependencyObject, bool>? KeepsTextBoxOpen { get; set; }

#if DEBUG
    internal string? TestEditorText => _box?.Editor.Text;
    internal string TestBox => _box is not { } box ? "" : FormattableString.Invariant(
        $"{box.Rect.X0:F1},{box.Rect.Y0:F1},{box.Rect.X1:F1},{box.Rect.Y1:F1} caret={box.Editor.Anchor}-{box.Editor.Caret} style={box.Style.Font},{box.Style.Size},{box.Style.Color}");
    internal string TestBoxFrame => BoxFrame() is { } frame ? FormattableString.Invariant($"{frame.Left:F1} {frame.Top:F1} {frame.Right:F1} {frame.Bottom:F1}") : "";
#endif

    private AnnotationInfo? SelectedTextBox => _selectedAnnotation is { Type: AnnotationType.FreeText } box ? box : null;

    private bool IsTextBox(int page, int index)
    {
        try {
            return Array.Exists(_document.GetAnnotations(page), item => item.Index == index && item.Type == AnnotationType.FreeText);
        } catch (EngineException) {
            return false;
        }
    }

    // ---- Opening -------------------------------------------------------------------------

    private void BeginTextBox(int page, PagePoint point)
    {
        _boxPage = page;
        _boxStart = _boxEnd = point;
        _boxDragging = true;
        PageCanvas.Invalidate();
    }

    private void EndTextBox()
    {
        _boxDragging = false;
        PageCanvas.Invalidate();
        if (_finishedTextBox && !_dragged) return;   // the click only finished the last one

        var style = App.Settings.Tools.TextStyle;
        var line = style.Size * TextStyle.LineHeight;
        var page = _pages[_boxPage];
        var rect = PageBounds.Normalized(_boxStart, _boxEnd);
        if (rect.Width < MinBoxWidth || rect.Height < MinBoxHeight) {   // a click: one line, which grows with the text
            var top = (float)(_boxStart.Y - line / 2);
            rect = new PageBounds(_boxStart.X, top, (float)(_boxStart.X + Math.Min(style.Size * ClickBoxSizes, page.Width)), (float)(top + line));
        }
        OpenTextBox(_boxPage, rect, style, new RichText(), original: null);
    }

    /// <summary>Opens a box that is on the page, with the caret where the user clicked or after the text.</summary>
    private void EditTextBox(int page, int index, Point? caret = null)
    {
        CommitTextBox();
        OpenExisting(page, index);
        if (_box is not { } box || caret is not { } at) return;
        var position = box.Layout!.PositionAt(Transform(page).ToPage(at.X, at.Y));
        box.Editor.Select(position, position);
        SyncInput();
        ShowCaret();
    }

    private void OpenExisting(int page, int index, TextStyle? style = null)
    {
        AnnotationInfo? original;
        try {
            original = Array.Find(_document.GetAnnotations(page), item => item.Index == index && item.Type == AnnotationType.FreeText);
        } catch (EngineException) {
            return;
        }
        if (original == null) return;
        ClearSelection();
        SelectAnnotation(-1, -1);   // the frame takes its place
        OpenTextBox(page, original.Box, style ?? original.BoxStyle, original.BoxText, original);
        if (_box == null) return;
        // The image that is on screen still has the text, at the same place, until the next one comes.
        _document.HideAnnotation(page, index);
        PageChanged(page);
    }

    private void OpenTextBox(int page, PageBounds rect, TextStyle style, RichText text, AnnotationInfo? original)
    {
        TextBoxPreview preview;
        try {
            preview = _document.OpenTextBox(page, original?.Index ?? -1);
        } catch (EngineException error) {
            _ = Dialogs.Message(XamlRoot, "Text box", $"The text box could not be opened.\n\n{error.Message}");
            return;
        }
        _box = new OpenBox(page, OnPage(rect, _pages[page]), style, text, preview) { Original = original };
        _box.MinHeight = preview.IsSideways ? _box.Rect.Width : _box.Rect.Height;

        var input = new TextBox {
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            IsSpellCheckEnabled = false,   // its marks would be unseen too
            Opacity = 0,
            IsHitTestVisible = false,      // the canvas below finds the place in the text
            FontFamily = new FontFamily("Arial"),
            MinWidth = 0,
            MinHeight = 0,
        };
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(input, "Text box");
        // TextChanged can come so late that the last letter typed stays unseen for a while. The text mustn't be
        // changed during this event, hence the detour.
        input.TextChanging += (_, _) => _dispatcher.TryEnqueue(() => TakeInput(input));
        input.SelectionChanged += (_, _) => OnInputSelectionChanged(input);
        input.LostFocus += (_, _) => OnInputLostFocus(input);
        input.GotFocus += (_, _) => ShowCaret();
        // Preview, because the box keeps Enter for itself before KeyDown.
        input.PreviewKeyDown += OnInputKeyDown;
        // Not yet: the click that opened this is still being handled.
        input.Loaded += (_, _) => {
            if (_input == input) input.Focus(FocusState.Programmatic);
        };
        _input = input;
        _caret ??= new Line { StrokeThickness = CaretWidth, IsHitTestVisible = false };
        Overlay.Children.Add(input);
        Overlay.Children.Add(_caret);
        SyncInput();
        RefreshTextBox();
    }

    // ---- Typing --------------------------------------------------------------------------

    private static string Lines(string text) => text.Replace('\r', '\n');

    /// <summary>After typing, pasting and so on. Also call it before using the text, which may be newer.</summary>
    private void TakeInput(TextBox input)
    {
        if (_input != input || _box is not { } box || Lines(input.Text) == box.Editor.Text) return;
        box.Editor.Type(input.Text, input.SelectionStart + input.SelectionLength);
        if (Lines(input.Text) != box.Editor.Text) SyncInput();
        _caretColumn = double.NaN;
        RefreshTextBox();
    }

    private void OnInputSelectionChanged(TextBox input)
    {
        if (_input != input || _box is not { } box || Lines(input.Text) != box.Editor.Text) return;   // TakeInput follows
        var (start, end) = (input.SelectionStart, input.SelectionStart + input.SelectionLength);
        if (start == box.Editor.SelectionStart && end == box.Editor.SelectionEnd) return;
        var backwards = box.Editor.Anchor == end;
        SelectInBox(backwards ? end : start, backwards ? start : end);
    }

    /// <summary>Hands changes made here to the control, so that the next key starts from them.</summary>
    private void SyncInput()
    {
        if (_input is not { } input || _box is not { } box) return;
        if (Lines(input.Text) != box.Editor.Text) input.Text = box.Editor.Text.Replace('\n', '\r');
        input.Select(box.Editor.SelectionStart, box.Editor.SelectionEnd - box.Editor.SelectionStart);
    }

    private void SelectInBox(int anchor, int caret)
    {
        if (_box is not { } box) return;
        box.Editor.Select(anchor, caret);
        SyncInput();
        ShowCaret();
        PageCanvas.Invalidate();
        TextBoxChanged?.Invoke();
    }

    private void OnInputKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (_box is not { } box || _input is not { } input) return;
        TakeInput(input);
        var control = IsDown(VirtualKey.Control);
        var shift = IsDown(VirtualKey.Shift);
        if (e.KeyStatus.IsMenuKeyDown) return;
        e.Handled = true;
        switch (e.Key) {
        case VirtualKey.Escape: CancelTextBox(); break;
        case VirtualKey.Enter when control: CommitTextBox(); break;
        case VirtualKey.B when control && !shift: ToggleTextFormat(TextFormat.Bold); break;
        case VirtualKey.I when control && !shift: ToggleTextFormat(TextFormat.Italic); break;
        case VirtualKey.U when control && !shift: ToggleTextFormat(TextFormat.Underline); break;
        case VirtualKey.A when control && !shift: SelectInBox(0, box.Editor.Text.Length); break;
        case VirtualKey.Z when control && !shift: StepHistory(box.Editor.Undo()); break;
        case VirtualKey.Z or VirtualKey.Y when control: StepHistory(box.Editor.Redo()); break;
        case VirtualKey.Enter when !control && box.Editor.LeaveList(backspace: false): RefreshTextBox(); break;
        case VirtualKey.Back when !control && box.Editor.LeaveList(backspace: true): RefreshTextBox(); break;
        case VirtualKey.Left or VirtualKey.Right or VirtualKey.Up or VirtualKey.Down or VirtualKey.Home or VirtualKey.End:
            MoveCaret(box, e.Key, control, shift);
            break;
        case VirtualKey.Tab: break;   // it would leave the box
        default:
            e.Handled = false;
            break;
        }
    }

    private void StepHistory(bool changed)
    {
        if (!changed) return;
        SyncInput();
        RefreshTextBox();
    }

    // All of them, because the control knows neither the lines of the page nor which end of a selection moves.
    private void MoveCaret(OpenBox box, VirtualKey key, bool control, bool shift)
    {
        if (box.Layout is not { } layout) return;
        var editor = box.Editor;
        var at = editor.Caret;
        var selected = editor.Anchor != editor.Caret && !shift;
        if (key is not (VirtualKey.Up or VirtualKey.Down)) _caretColumn = double.NaN;
        at = key switch {
            VirtualKey.Left when selected && !control => editor.SelectionStart,
            VirtualKey.Right when selected && !control => editor.SelectionEnd,
            VirtualKey.Left => control ? WordStart(editor.Text, at) : at - StepBack(editor.Text, at),
            VirtualKey.Right => control ? NextWord(editor.Text, at) : at + StringInfo.GetNextTextElementLength(editor.Text, at),
            VirtualKey.Up => layout.LineAbove(at, -1, ref _caretColumn),
            VirtualKey.Down => layout.LineAbove(at, 1, ref _caretColumn),
            VirtualKey.Home => control ? 0 : layout.LineEdge(at, end: false),
            _ => control ? editor.Text.Length : layout.LineEdge(at, end: true),
        };
        SelectInBox(shift ? editor.Anchor : at, at);
    }

    /// <summary>The length of the character before the position, which can be several code units.</summary>
    private static int StepBack(string text, int position)
    {
        var last = 0;
        for (var i = 0; i < position; i += last) last = StringInfo.GetNextTextElementLength(text, i);
        return last;
    }

    private static int WordStart(string text, int position)
    {
        while (position > 0 && char.IsWhiteSpace(text[position - 1])) --position;
        while (position > 0 && !char.IsWhiteSpace(text[position - 1])) --position;
        return position;
    }

    private static int NextWord(string text, int position)
    {
        while (position < text.Length && !char.IsWhiteSpace(text[position])) ++position;
        while (position < text.Length && char.IsWhiteSpace(text[position])) ++position;
        return position;
    }

    // ---- Focus ---------------------------------------------------------------------------

    /// <summary>Back to typing, after something in the toolbar had the focus.</summary>
    public void FocusTextBox() => _input?.Focus(FocusState.Programmatic);

    private void OnInputLostFocus(TextBox input)
    {
        if (_caret != null) _caret.Visibility = Visibility.Collapsed;
        // Only later is it known what has the focus now.
        _dispatcher.TryEnqueue(DispatcherQueuePriority.Low, () => {
            if (_input != input || _disposed) return;
            if (XamlRoot != null) {   // null: another tab is in front
                // Another window or a dialog in front leaves the box open.
                var focused = FocusManager.GetFocusedElement(XamlRoot) as DependencyObject;
                if (focused == null || focused == input || _boxMenuOpen || Dialogs.IsOpen || KeepsTextBoxOpen?.Invoke(focused) == true) return;
            }
            CommitTextBox();
        });
    }

    // ---- Look ----------------------------------------------------------------------------

    /// <summary>The font, size and colour of the open or selected text box, or null.</summary>
    internal TextStyle? BoxStyle => _box?.Style ?? SelectedTextBox?.BoxStyle;

    /// <summary>Changes the open text box. One that is only selected opens.</summary>
    internal void SetBoxStyle(TextStyle style)
    {
        if (_box == null && SelectedTextBox is { } selected) OpenExisting(_selectedPage, selected.Index, style);
        if (_box is not { } box) return;
        box.Style = style;
        RefreshTextBox();
    }

    /// <summary>Of what is selected in the open box, or of all of a selected box.</summary>
    public bool HasTextFormat(TextFormat format) => _box?.Editor.Has(format) ?? SelectedTextBox?.BoxText.Has(format) ?? false;

    public void ToggleTextFormat(TextFormat format)
    {
        var closed = _box == null;
        if (closed && SelectedTextBox is { } selected) OpenExisting(_selectedPage, selected.Index);
        if (_box is not { } box) return;
        if (_input is { } input) TakeInput(input);
        box.Editor.Toggle(format, everywhere: closed);
        RefreshTextBox();
    }

    /// <summary>Call after every change of the text, its style or the box.</summary>
    private void RefreshTextBox()
    {
        if (_box is not { } box) return;
        try {
            var text = box.Editor.ToRichText();
            FitTextBox(box, text);
            LayOut(box, box.Rect, text, box.Style);
        } catch (EngineException error) {
            _ = Dialogs.Message(XamlRoot, "Text box", $"The text could not be drawn.\n\n{error.Message}");
        }
        PositionTextBox();
        ShowCaret();
        PageCanvas.Invalidate();
        TextBoxChanged?.Invoke();
    }

    private void LayOut(OpenBox box, PageBounds rect, RichText text, TextStyle style)
    {
        var shown = ShownColor(ToColor(style.Color));
        var glyphs = box.Preview.Update(rect, text, style with { Color = $"#{shown.R:X2}{shown.G:X2}{shown.B:X2}" });
        box.Layout = new TextBoxLayout(text, style, rect, box.Preview.Padding, glyphs, box.Preview.Rotation);
        box.ForgetImage();
    }

    /// <summary>Makes the box big enough for its text, which would be cut off otherwise.</summary>
    private void FitTextBox(OpenBox box, RichText text)
    {
        var page = _pages[box.Page];
        var sideways = box.Preview.IsSideways;
        var padding = 2 * box.Preview.Padding;
        var (width, height) = sideways ? (box.Rect.Height, box.Rect.Width) : (box.Rect.Width, box.Rect.Height);
        width = Math.Max(width, Math.Min(text.LongestWord(box.Style) + padding, sideways ? page.Height : page.Width));
        height = Math.Max(box.MinHeight, text.Height(box.Style, width - padding) + padding);
        var (x, y) = sideways ? (height, width) : (width, height);
        box.Rect = OnPage(new PageBounds(box.Rect.X0, box.Rect.Y0, (float)(box.Rect.X0 + x), (float)(box.Rect.Y0 + y)), page);
    }

    /// <summary>Moves a rectangle onto the page. One that is too big keeps its top left corner there.</summary>
    private static PageBounds OnPage(PageBounds rect, PageBounds page)
    {
        var x = Math.Clamp(rect.X0, page.X0, Math.Max(page.X0, page.X1 - (float)rect.Width));
        var y = Math.Clamp(rect.Y0, page.Y0, Math.Max(page.Y0, page.Y1 - (float)rect.Height));
        return rect.Offset(x - rect.X0, y - rect.Y0);
    }

    /// <summary>After the page moved in the view.</summary>
    private void PositionTextBox()
    {
        if (_box is not { } box || _input is not { } input || _layout == null) return;
        var rect = ViewRect(box.Page, box.Rect);
        // Nearly where the text is, for the window of an input method.
        Canvas.SetLeft(input, rect.Left);
        Canvas.SetTop(input, rect.Top);
        input.Width = rect.Width;
        input.Height = rect.Height;
        input.FontSize = Math.Max(4, box.Style.Size * DipsPerPagePoint);
        PositionCaret(box);
    }

    private void PositionCaret(OpenBox box)
    {
        if (_caret is not { } caret || box.Layout is not { } layout) return;
        var (top, bottom) = layout.CaretAt(box.Editor.Caret);
        var transform = Transform(box.Page);
        (caret.X1, caret.Y1) = transform.ToView(top);
        (caret.X2, caret.Y2) = transform.ToView(bottom);
        caret.Stroke = new SolidColorBrush(ShownColor(Colors.Black));
    }

    /// <summary>Shows the caret at its place, and starts its blinking again.</summary>
    private void ShowCaret()
    {
        if (_box is not { } box || _caret is not { } caret) return;
        PositionCaret(box);
        caret.Visibility = Visibility.Visible;
        if (_caretTimer == null) {
            _caretTimer = _dispatcher.CreateTimer();
            _caretTimer.Tick += (_, _) => {
                if (_box == null || _input?.FocusState == FocusState.Unfocused) return;
                caret.Visibility = caret.Visibility == Visibility.Visible ? Visibility.Collapsed : Visibility.Visible;
            };
        }
        _caretTimer.Stop();
        var blink = GetCaretBlinkTime();
        if (blink is 0 or uint.MaxValue) return;   // turned off in Windows
        _caretTimer.Interval = TimeSpan.FromMilliseconds(blink);
        _caretTimer.Start();
    }

    [LibraryImport("user32.dll")]
    private static partial uint GetCaretBlinkTime();

    // ---- Closing -------------------------------------------------------------------------

    /// <summary>A text box still being typed counts as work, so saving and closing must call this first.</summary>
    public void CommitTextBox()
    {
        if (_box is not { } box) return;
        if (_input is { } input) TakeInput(input);
        var text = box.Editor.ToRichText();
        var page = box.Page;
        var picture = text.IsBlank ? null : TakePicture(box);
        CloseTextBox();
        var original = box.Original;
        var sameText = text.Equals(box.OriginalText);
        var saved = false;
        if (original == null) {
            if (!text.IsBlank) saved = Edit(page, () => _document.AddFreeText(page, box.Rect, text, box.Style));
        } else if (text.IsBlank && !box.OriginalText.IsBlank) {
            saved = Edit(page, () => _document.DeleteAnnotation(page, original.Index));
        } else if (!sameText || box.Rect != original.Box || box.Style != original.BoxStyle) {
            saved = Edit(page, () => _document.EditFreeText(page, original, box.Rect, sameText ? original.BoxText : text, box.Style));
        }
        if (!saved && original != null) ShowHiddenAnnotation(page);
        if (saved || original != null) KeepOnPage(page, picture);
        else picture?.Image.Dispose();
    }

    private void CancelTextBox()
    {
        if (_box is not { } box) return;
        (CanvasBitmap, RenderRequest)? picture = null;
        if (box.Original is { } original) {
            LayOut(box, original.Box, original.BoxText, original.BoxStyle);
            box.Rect = original.Box;
            picture = TakePicture(box);
        }
        CloseTextBox();
        if (box.Original == null) return;
        ShowHiddenAnnotation(box.Page);
        KeepOnPage(box.Page, picture);
    }

    private void CloseTextBox()
    {
        if (_box is not { } box || _input is not { } input) return;
        (_box, _input) = (null, null);   // first, because losing the focus would close it again
        (_boxDrag, _selectingInBox) = (default, false);
        _caretTimer?.Stop();
        var hadFocus = input.FocusState != FocusState.Unfocused;
        Overlay.Children.Remove(input);
        Overlay.Children.Remove(_caret);
        box.Dispose();
        if (hadFocus) Focus(FocusState.Programmatic);
        PageCanvas.Invalidate();
        TextBoxChanged?.Invoke();
    }

    private void ShowHiddenAnnotation(int page)
    {
        _document.ShowAnnotations();
        PageChanged(page);
    }

    /// <summary>The box as it is on screen, which stays there until the page's image has it.</summary>
    private (CanvasBitmap Image, RenderRequest Request)? TakePicture(OpenBox box)
    {
        if (_layout == null || !PageCanvas.ReadyToDraw) return null;
        RenderTextBox(box, PageCanvas, PageCanvas.Dpi / 96);
        if (box.Image is not { } image) return null;
        box.Image = null;
        return (image, box.ImageRequest);
    }

    private void KeepOnPage(int page, (CanvasBitmap Image, RenderRequest Request)? picture)
    {
        if (picture is { } shown)
            _recentMarks.Add(new Mark(page, _versions[page], Colors.Black, [], 0) { Picture = shown.Image, PictureRequest = shown.Request });
    }

    // ---- The frame -----------------------------------------------------------------------

    private Rect ViewRect(int page, PageBounds rect)
    {
        var transform = Transform(page);
        var (a, b) = (transform.ToView(new PagePoint(rect.X0, rect.Y0)), transform.ToView(new PagePoint(rect.X1, rect.Y1)));
        return new Rect(new Point(a.X, a.Y), new Point(b.X, b.Y));
    }

    /// <summary>Around the open or selected text box, or null.</summary>
    private Rect? BoxFrame()
    {
        if (_layout == null || _moving) return null;
        Rect rect;
        if (_box != null) rect = ViewRect(_box.Page, _box.Rect);
        else if (SelectedTextBox is { } selected) rect = ViewRect(_selectedPage, selected.Box);
        else return null;
        return new Rect(rect.Left - FrameGap, rect.Top - FrameGap, rect.Width + 2 * FrameGap, rect.Height + 2 * FrameGap);
    }

    /// <summary>The handles of a frame and where they are. Short sides have none of their own.</summary>
    private static IEnumerable<(BoxPart Part, Point At)> BoxHandles(Rect frame)
    {
        for (var y = -1; y <= 1; ++y) {
            for (var x = -1; x <= 1; ++x) {
                if ((x != 0 && y != 0) || (x != 0 && frame.Height >= 3 * HandleSize) || (y != 0 && frame.Width >= 3 * HandleSize))
                    yield return (new BoxPart(x, y), new Point(frame.Left + (x + 1) * frame.Width / 2, frame.Top + (y + 1) * frame.Height / 2));
            }
        }
    }

    /// <summary>The tab to move the box by: above it, or below where there is no room.</summary>
    private static Rect BoxGrip(Rect frame)
    {
        const double gap = HandleSize / 2 + 2;
        var above = frame.Top - gap - GripHeight;
        return new Rect(frame.Left, above >= 0 ? above : frame.Bottom + gap, GripWidth, GripHeight);
    }

    private BoxPart? BoxPartAt(Point position)
    {
        if (!IsPdf || BoxFrame() is not { } frame) return null;
        foreach (var (part, at) in BoxHandles(frame))
            if (Math.Max(Math.Abs(position.X - at.X), Math.Abs(position.Y - at.Y)) <= GrabDistance) return part;
        if (Around(BoxGrip(frame), 3).Contains(position)) return default(BoxPart);
        // Inside an open box is its text.
        if (_box != null && Around(frame, GrabDistance).Contains(position) && !InsideBox(position)) return default(BoxPart);
        return null;
    }

    private static Rect Around(Rect rect, double margin) =>
        new(rect.X - margin, rect.Y - margin, rect.Width + 2 * margin, rect.Height + 2 * margin);

    private bool InsideBox(Point position) => _box is { } box && _layout != null && ViewRect(box.Page, box.Rect).Contains(position);

    /// <summary>Whether a press here belongs to the open text box, which then stays open.</summary>
    private bool BelongsToTextBox(Point position) => _box != null && (InsideBox(position) || BoxPartAt(position) != null);

    private InputSystemCursorShape? BoxCursor(Point position)
    {
        if (BoxPartAt(position) is { } part) {
            return (part.X, part.Y) switch {
                (0, 0) => InputSystemCursorShape.SizeAll,
                (0, _) => InputSystemCursorShape.SizeNorthSouth,
                (_, 0) => InputSystemCursorShape.SizeWestEast,
                _ => part.X == part.Y ? InputSystemCursorShape.SizeNorthwestSoutheast : InputSystemCursorShape.SizeNortheastSouthwest,
            };
        }
        return InsideBox(position) ? InputSystemCursorShape.IBeam : null;
    }

    /// <returns>False if there is nothing to grab.</returns>
    private bool BeginBoxDrag(Point position)
    {
        if (BoxPartAt(position) is not { } part) return false;
        if (_box == null) OpenExisting(_selectedPage, _selectedAnnotation!.Index);
        if (_box is not { } box) return false;
        // On a rotated page the handle pulls another side of the box.
        var transform = Transform(box.Page);
        var (from, to) = (transform.ToPage(0, 0), transform.ToPage(part.X * 100, part.Y * 100));
        GrabBox(box, position, new BoxPart(Math.Sign(MathF.Round(to.X - from.X)), Math.Sign(MathF.Round(to.Y - from.Y))));
        return true;
    }

    private void GrabBox(OpenBox box, Point position, BoxPart part) =>
        _boxDrag = (true, part, Transform(box.Page).ToPage(position.X, position.Y), box.Rect);

    private void UpdateBoxDrag(Point position)
    {
        if (!_boxDrag.Active || _box is not { } box) return;
        var at = Transform(box.Page).ToPage(position.X, position.Y);
        var (dx, dy) = (at.X - _boxDrag.Start.X, at.Y - _boxDrag.Start.Y);
        var (page, part, rect) = (_pages[box.Page], _boxDrag.Part, _boxDrag.Rect);
        if (part == default) {
            box.Rect = OnPage(rect.Offset(dx, dy), page);
            RefreshTextBox();
            return;
        }

        // No smaller than its text.
        var text = box.Editor.ToRichText();
        var padding = 2 * box.Preview.Padding;
        var line = box.Style.Size * TextStyle.LineHeight + padding;
        var word = Math.Max(line, text.LongestWord(box.Style) + padding);
        var (minWidth, minHeight) = box.Preview.IsSideways ? ((float)line, (float)word) : ((float)word, (float)line);
        var (x0, y0, x1, y1) = rect;
        if (part.X < 0) x0 = Math.Min(Math.Max(x0 + dx, page.X0), x1 - minWidth);
        if (part.X > 0) x1 = Math.Max(Math.Min(x1 + dx, page.X1), x0 + minWidth);
        if (part.Y < 0) y0 = Math.Min(Math.Max(y0 + dy, page.Y0), y1 - minHeight);
        if (part.Y > 0) y1 = Math.Max(Math.Min(y1 + dy, page.Y1), y0 + minHeight);

        // The text needs some height at this width, or the other way round if it runs up or down the page.
        // The side that isn't pulled stays where it is.
        if (box.Preview.IsSideways) {
            if (part.X != 0) box.MinHeight = x1 - x0;
            var needed = (float)Math.Max(box.MinHeight, text.Height(box.Style, y1 - y0 - padding) + padding);
            if (part.X < 0) x0 = x1 - needed;
            else x1 = x0 + needed;
        } else {
            if (part.Y != 0) box.MinHeight = y1 - y0;
            var needed = (float)Math.Max(box.MinHeight, text.Height(box.Style, x1 - x0 - padding) + padding);
            if (part.Y < 0) y0 = y1 - needed;
            else y1 = y0 + needed;
        }
        box.Rect = OnPage(new PageBounds(x0, y0, x1, y1), page);
        RefreshTextBox();
    }

    // ---- Selecting text in the box -------------------------------------------------------

    private void PressInBox(OpenBox box, Point position)
    {
        if (_input is { } input) TakeInput(input);
        var at = box.Layout!.PositionAt(Transform(box.Page).ToPage(position.X, position.Y));
        var text = box.Editor.Text;
        if (_clickCount == 2) {
            var start = at < text.Length && !char.IsWhiteSpace(text[at]) ? at + 1 : at;
            SelectInBox(WordStart(text, start), WordEnd(text, at));
        } else if (_clickCount > 2) {
            var start = at > 0 ? text.LastIndexOf('\n', at - 1) + 1 : 0;
            var end = text.IndexOf('\n', at);
            SelectInBox(start, end < 0 ? text.Length : end);
        } else {
            SelectInBox(IsDown(VirtualKey.Shift) ? box.Editor.Anchor : at, at);
            _selectingInBox = true;
        }
        _caretColumn = double.NaN;
    }

    private static int WordEnd(string text, int position)
    {
        while (position < text.Length && !char.IsWhiteSpace(text[position])) ++position;
        return position;
    }

    private void SelectInBoxTo(Point position)
    {
        if (_box is not { Layout: { } layout } box) return;
        SelectInBox(box.Editor.Anchor, layout.PositionAt(Transform(box.Page).ToPage(position.X, position.Y)));
    }

    private bool ShowTextMenu(Point position)
    {
        if (_input is not { } input || _box is not { } box) return false;
        TakeInput(input);
        var menu = new MenuFlyout();
        var selected = box.Editor.Anchor != box.Editor.Caret;
        Add(menu, "Cut", input.CutSelectionToClipboard, selected);
        Add(menu, "Copy", input.CopySelectionToClipboard, selected);
        Add(menu, "Paste", input.PasteFromClipboard, input.CanPasteClipboardContent);
        menu.Items.Add(new MenuFlyoutSeparator());
        Add(menu, "Select All", () => SelectInBox(0, box.Editor.Text.Length), box.Editor.Text.Length > 0);
        _boxMenuOpen = true;
        menu.Closed += (_, _) => {
            _boxMenuOpen = false;
            FocusTextBox();
        };
        menu.ShowAt(PageCanvas, position);
        return true;
    }

    // ---- Drawing -------------------------------------------------------------------------

    private void DrawTextBox(CanvasDrawingSession session, double dpiScale)
    {
        if (_box is { } box) {
            var transform = Transform(box.Page);
            if (box.Layout is { } layout)
                foreach (var quad in layout.Selection(box.Editor.SelectionStart, box.Editor.SelectionEnd)) FillQuad(session, transform, quad, s_selection);
            RenderTextBox(box, session, dpiScale);
            if (box.Image is { } image) DrawPicture(session, image, box.ImageRequest, dpiScale);
            if (box.Editor.Text.Length == 0) DrawPlaceholder(session, box);
        }
        if (BoxFrame() is { } frame) DrawBoxFrame(session, frame);
    }

    /// <summary>Makes sure that the box has an image of the part that is on screen.</summary>
    private void RenderTextBox(OpenBox box, ICanvasResourceCreator canvas, double dpiScale)
    {
        var whole = PageRequest(box.Page, dpiScale);
        var (pageWidth, pageHeight) = PdfDocument.PagePixelSize(whole.Bounds, whole.Scale, whole.Rotation);
        var (x, y) = ImageOrigin(box.Page, dpiScale);
        var rect = ViewRect(box.Page, box.Rect);
        // In pixels of the page's image. What is out of view isn't drawn, or a big zoom would take too long.
        int Pixel(double view, double origin, int size) => (int)Math.Clamp(Math.Round((view - origin) * dpiScale), 0, size);
        var left = Pixel(Math.Max(rect.Left - 1, 0), x, pageWidth);
        var top = Pixel(Math.Max(rect.Top - 1, 0), y, pageHeight);
        var right = Pixel(Math.Min(rect.Right + 1, ViewportWidth), x, pageWidth);
        var bottom = Pixel(Math.Min(rect.Bottom + 1, ViewportHeight), y, pageHeight);
        var request = whole with { Tile = new PixelRect(left, top, right - left, bottom - top), Version = 0 };
        if (box.Image != null && box.ImageRequest == request) return;
        box.ForgetImage();
        if (request.Tile.IsEmpty) return;
        try {
            var image = box.Preview.Render(request);
            box.Image = CanvasBitmap.CreateFromBytes(canvas, image.Pixels, image.Width, image.Height,
                                                     DirectXPixelFormat.B8G8R8A8UIntNormalized, (float)(dpiScale * 96), CanvasAlphaMode.Premultiplied);
            box.ImageRequest = request;
        } catch (EngineException) {
            // RefreshTextBox has said so.
        }
    }

    /// <summary>Where the image of a page starts on screen.</summary>
    private (double X, double Y) ImageOrigin(int page, double dpiScale)
    {
        var rect = _layout![page];
        return (Snap(rect.X - _scrollX + OffsetX, dpiScale), Snap(rect.Y - _scrollY + OffsetY, dpiScale));
    }

    private void DrawPicture(CanvasDrawingSession session, CanvasBitmap image, RenderRequest request, double dpiScale)
    {
        var (x, y) = ImageOrigin(request.Page, dpiScale);
        DrawSharp(session, image, x + request.Tile.X / dpiScale, y + request.Tile.Y / dpiScale, dpiScale);
    }

    private void DrawPlaceholder(CanvasDrawingSession session, OpenBox box)
    {
        if (box.Editor.ToRichText().IsFormatted || box.Preview.Rotation != 0 || _rotation != 0) return;   // it would cover the marker of a list
        var rect = ViewRect(box.Page, box.Rect);
        var color = ShownColor(ToColor(box.Style.Color));
        color.A = PlaceholderAlpha;
        using var format = new CanvasTextFormat { FontFamily = "Arial", FontSize = (float)(box.Style.Size * DipsPerPagePoint), WordWrapping = CanvasWordWrapping.NoWrap };
        session.DrawText(Placeholder, (float)rect.Left, (float)rect.Top, color, format);
    }

    private static void DrawBoxFrame(CanvasDrawingSession session, Rect frame)
    {
        session.DrawRectangle(frame, s_outline, 1.5f);
        foreach (var (_, at) in BoxHandles(frame)) {
            var handle = new Rect(at.X - HandleSize / 2, at.Y - HandleSize / 2, HandleSize, HandleSize);
            session.FillRectangle(handle, Colors.White);
            session.DrawRectangle(handle, s_outline, 1.5f);
        }
        var grip = BoxGrip(frame);
        session.FillRoundedRectangle(grip, 3, 3, s_outline);
        for (var x = -1; x <= 1; ++x)
            foreach (var y in new[] { -1, 1 })
                session.FillCircle((float)(grip.X + grip.Width / 2 + x * 6), (float)(grip.Y + grip.Height / 2 + y * 2.5), 1.3f, Colors.White);
    }
}
