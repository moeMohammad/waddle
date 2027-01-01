using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Waddle.Engine;
using Windows.System;

namespace Waddle;

public sealed partial class DocumentView
{
    private const double MinStrokeStep = 0.5;   // DIPs
    private const double StoredLineError = 0.02;   // points, or less when zoomed in
    private const float NoteOffset = 10;       // half the note icon, to centre it on the click
    private const double MinBoxWidth = 10;
    private const double MinBoxHeight = 6;
    private const double ClickBoxLines = 2.2;
    private const double ClickBoxCharacters = 16;

    private const double MarkupBarDistance = 16;   // leaves the line that was clicked in view
    private const double MarkupBarMargin = 4;

    private MarkupBar? _markupBar;          // made when first needed
    private PagePoint _markupBarAt;         // where the mark was clicked
    private int _markedPage = -1;           // where a double click marked a word, and the page's version since then
    private long _markedVersion;

    private AnnotationInfo? _selectedAnnotation;
    private int _selectedPage = -1;
    private bool _moving;
    private PagePoint _moveStart;
    private PagePoint _moveDelta;

    private readonly List<PagePoint> _stroke = [];
    private int _strokePage = -1;
    private double _pressureSum;

    private bool _boxDragging;
    private int _boxPage = -1;
    private PagePoint _boxStart;
    private PagePoint _boxEnd;
    private PageBounds _boxRect;
    private TextBox? _editor;

    private double StrokePressure => _pressureSum / _stroke.Count;

    public bool IsEditingTextBox => _editor != null;

#if DEBUG
    internal string? TestEditorText => _editor?.Text;
#endif

    /// <summary>Tries an edit, and tells the user if it failed. Returns whether it worked.</summary>
    private bool Edit(int page, Action change)
    {
        try {
            change();
        } catch (EngineException error) {
            _ = Dialogs.Message(XamlRoot, "Annotation failed", $"The annotation could not be saved in the document.\n\n{error.Message}");
            return false;
        }
        PageChanged(page);
        AnnotationsChanged?.Invoke(page);
        return true;
    }

    public void AfterHistoryChange()
    {
        ClearAnnotationSelection();
        AllPagesChanged();
        AnnotationsChanged?.Invoke(-1);
    }

    // ---- Markup and notes ----------------------------------------------------------------

    /// <param name="replaceLast">Takes the place of the annotation that was added to the page last.</param>
    /// <returns>False if there is no text to mark, or it failed.</returns>
    private bool MarkSelection(ToolMode tool, bool replaceLast = false)
    {
        var page = _selectionPage;
        var quads = _selectionQuads;
        ClearSelection();
        if (quads.Length == 0) return false;
        if (!Edit(page, () => _document.AddMarkup(page, tool.MarkupKind(), quads, RgbColor.Parse(tool.Color()), replaceLast))) return false;
        if (replaceLast && _recentMarks.Count > 0) _recentMarks.RemoveAll(mark => mark.Page == page && mark.Version == _markedVersion);
        _recentMarks.AddRange(MarkupLook(page, tool, quads));
        return true;
    }

    /// <summary>Selects a highlight, underline or strike-out, and shows a bar there to change or remove it.</summary>
    private void OpenMarkup(int page, int index, PagePoint at)
    {
        SelectAnnotation(page, index);
        if (_selectedAnnotation is not { } markup) return;
        if (_markupBar == null) {
            _markupBar = new MarkupBar();
            _markupBar.RemoveClicked += DeleteSelectedAnnotation;
            _markupBar.ColorChosen += color => {
                if (_selectedAnnotation is not { } selected) return;
                var (markedPage, place) = (_selectedPage, _markupBarAt);
                if (Edit(markedPage, () => _document.SetAnnotationColor(markedPage, selected.Index, RgbColor.Parse(color))))
                    OpenMarkup(markedPage, selected.Index, place);
            };
            _markupBar.SizeChanged += (_, _) => PositionMarkupBar();
            Overlay.Children.Add(_markupBar);
        }
        _markupBarAt = at;
        _markupBar.Show(RemoveText(markup.Type), markup.Color);
        _markupBar.Visibility = Visibility.Visible;
        PositionMarkupBar();
    }

    private void PositionMarkupBar()
    {
        if (_markupBar is not { Visibility: Visibility.Visible } bar || _selectedPage < 0) return;
        var (x, y) = Transform(_selectedPage).ToView(_markupBarAt);
        var left = Math.Clamp(x - bar.ActualWidth / 2, MarkupBarMargin, Math.Max(MarkupBarMargin, ViewportWidth - bar.ActualWidth - MarkupBarMargin));
        var above = y - MarkupBarDistance - bar.ActualHeight;
        Canvas.SetLeft(bar, left);
        Canvas.SetTop(bar, above >= MarkupBarMargin ? above : y + MarkupBarDistance);
    }

    /// <summary>What to call deleting an annotation of this type.</summary>
    private static string RemoveText(int type) => type switch {
        AnnotationType.Highlight => "Remove Highlight",
        AnnotationType.Underline or AnnotationType.Squiggly => "Remove Underline",
        AnnotationType.StrikeOut => "Remove Strike-out",
        _ => "Delete Annotation",
    };

    private async Task CreateNoteAsync(int page, PagePoint point)
    {
        var (result, text) = await Dialogs.EditNote(XamlRoot, "New note", "", canDelete: false);
        if (result != NoteEditResult.Save || string.IsNullOrWhiteSpace(text)) return;
        var position = new PagePoint(point.X - NoteOffset, point.Y - NoteOffset);
        Edit(page, () => _document.AddNote(page, position, text, RgbColor.Parse(ToolMode.Note.Color())));
    }

    // ---- Selecting and moving ------------------------------------------------------------

    /// <summary>Selects what was pressed, and starts moving it. The text under a mark stays selectable: the
    /// first click only opens its bar, and then it can be moved.</summary>
    private bool TryGrabAnnotation(int page, PagePoint point)
    {
        if (!IsPdf) return false;
        var index = AnnotationAt(page, point, HitToleranceDips);
        if (index < 0) return false;
        if (_selectedPage != page || _selectedAnnotation?.Index != index) {
            if (IsMarkup(page, index)) {
                _pressedMarkup = index;
                return false;
            }
            SelectAnnotation(page, index);
        }
        if (_selectedAnnotation == null) return false;
        ClearSelection();
        if (_selectedAnnotation.Movable) {
            _moving = true;
            _moveStart = point;
            _moveDelta = default;
        }
        return true;
    }

    private bool IsMarkup(int page, int index)
    {
        try {
            return Array.Exists(_document.GetAnnotations(page), item => item.Index == index && AnnotationType.IsMarkup(item.Type));
        } catch (EngineException) {
            return false;
        }
    }

    /// <returns>The topmost annotation's index, or -1.</returns>
    private int AnnotationAt(int page, PagePoint point, double toleranceDips)
    {
        try {
            return _document.AnnotationAt(page, point, Tolerance(toleranceDips));
        } catch (EngineException) {
            return -1;
        }
    }

    public void SelectAnnotation(int page, int index)
    {
        _selectedPage = -1;
        _selectedAnnotation = null;
        _moving = false;
        _moveDelta = default;
        if (_markupBar != null) _markupBar.Visibility = Visibility.Collapsed;
        if (page >= 0 && index >= 0) {
            _selectedAnnotation = Array.Find(_document.GetAnnotations(page), item => item.Index == index);
            if (_selectedAnnotation != null) _selectedPage = page;
        }
        PageCanvas.Invalidate();
    }

    public void ClearAnnotationSelection()
    {
        if (_selectedAnnotation == null) return;
        SelectAnnotation(-1, -1);
    }

    /// <summary>Scrolls to an annotation and selects it, for the sidebar.</summary>
    public void RevealAnnotation(int page, int index, PageBounds rect)
    {
        RecordPosition();
        GoToLocation(page, rect.X0, rect.Y0);
        SelectAnnotation(page, index);
    }

    public void DeleteAnnotation(int page, int index)
    {
        ClearAnnotationSelection();
        Edit(page, () => _document.DeleteAnnotation(page, index));
    }

    public void DeleteSelectedAnnotation()
    {
        if (_selectedAnnotation is { } selected) DeleteAnnotation(_selectedPage, selected.Index);
    }

    private void EndMove()
    {
        _moving = false;
        var delta = _moveDelta;
        _moveDelta = default;
        if (!_dragged) {   // just a click on it
            if (_selectedAnnotation is { } clicked && AnnotationType.IsMarkup(clicked.Type)) OpenMarkup(_selectedPage, clicked.Index, _moveStart);
            if (_selectedAnnotation?.Type == AnnotationType.Text) _ = EditSelectedAsync();
            PageCanvas.Invalidate();
            return;
        }
        var (page, index) = (_selectedPage, _selectedAnnotation!.Index);
        if (Edit(page, () => _document.MoveAnnotation(page, index, delta.X, delta.Y))) SelectAnnotation(page, index);
    }

    private async Task EditSelectedAsync()
    {
        if (_selectedAnnotation is not { } selected) return;
        var (page, index) = (_selectedPage, selected.Index);
        var title = selected.Type == AnnotationType.FreeText ? "Edit text box" : "Edit note";
        var (result, text) = await Dialogs.EditNote(XamlRoot, title, selected.Contents, canDelete: selected.Contents.Length > 0);
        if (result == NoteEditResult.Delete) {
            DeleteAnnotation(page, index);
        } else if (result == NoteEditResult.Save && text != selected.Contents) {
            if (Edit(page, () => _document.SetAnnotationContents(page, index, text))) SelectAnnotation(page, index);
        }
    }

    private void AddAnnotationMenu(MenuFlyout menu)
    {
        if (_selectedAnnotation is not { } selected) return;
        var (page, index) = (_selectedPage, selected.Index);
        if (selected.Type is AnnotationType.Text or AnnotationType.FreeText)
            Add(menu, "Edit Text…", () => _ = EditSelectedAsync());
        Add(menu, "Colour…", () => _ = ChangeColorAsync(page, index, selected.Color));
        if (selected.Type == AnnotationType.Ink)
            Add(menu, "Line Width…", () => _ = ChangeLineWidthAsync(page, index, selected.LineWidth));
        if (selected.Type == AnnotationType.FreeText)
            Add(menu, "Font Size…", () => _ = ChangeFontSizeAsync(page, index, selected.FontSize));
        menu.Items.Add(new MenuFlyoutSeparator());
        Add(menu, RemoveText(selected.Type), () => DeleteAnnotation(page, index));
    }

    private async Task ChangeColorAsync(int page, int index, string current)
    {
        if (await Dialogs.Color(XamlRoot, "Annotation colour", current) is not { } color) return;
        if (Edit(page, () => _document.SetAnnotationColor(page, index, RgbColor.Parse(color)))) SelectAnnotation(page, index);
    }

    private async Task ChangeLineWidthAsync(int page, int index, float current)
    {
        if (await Dialogs.Number(XamlRoot, "Line width", "Width in points", current, 0.25, 48) is not { } width) return;
        if (Edit(page, () => _document.SetAnnotationLineWidth(page, index, (float)width))) SelectAnnotation(page, index);
    }

    private async Task ChangeFontSizeAsync(int page, int index, float current)
    {
        if (await Dialogs.Number(XamlRoot, "Font size", "Size in points", current, 4, 96) is not { } size) return;
        if (Edit(page, () => _document.SetAnnotationFontSize(page, index, (float)size))) SelectAnnotation(page, index);
    }

    // ---- Pen and eraser ------------------------------------------------------------------

    private void BeginStroke(int page, PagePoint point, double pressure)
    {
        _strokePage = page;
        _stroke.Clear();
        _stroke.Add(point);
        _pressureSum = pressure;
        UpdateInk();
    }

    private void ExtendStroke(PagePoint point, double pressure)
    {
        var last = _stroke[^1];
        var distance = Math.Sqrt(Math.Pow(point.X - last.X, 2) + Math.Pow(point.Y - last.Y, 2));
        if (distance * DipsPerPagePoint < MinStrokeStep) return;   // near-duplicate
        _stroke.Add(point);
        _pressureSum += pressure;
        UpdateInk();
    }

    /// <summary>The line is the smooth one from the start, so it doesn't change when the pen is lifted.</summary>
    private void UpdateInk() => ShowInk(_strokePage, InkSmoothing.Smooth(_stroke, 1 / DipsPerPagePoint),
                                        InkSmoothing.Width(App.Settings.Tools.PenWidth, StrokePressure));

    private void EndStroke()
    {
        var page = _strokePage;
        var points = InkSmoothing.Simplify(_inkLine, Math.Min(0.05 / DipsPerPagePoint, StoredLineError));
        var width = InkSmoothing.Width(App.Settings.Tools.PenWidth, StrokePressure);
        var color = ToolMode.Pen.Color();
        _strokePage = -1;
        _stroke.Clear();
        // The ink canvas is cleared once the page has been drawn with the line on it, or it would blink.
        if (Edit(page, () => _document.AddInk(page, points, (float)width, RgbColor.Parse(color))))
            _recentMarks.Add(new Mark(page, _versions[page], ToColor(color), points, width) { IsPen = true });
        else HideInk();
    }

    private void CancelStroke()
    {
        if (_strokePage < 0) return;
        _strokePage = -1;
        _stroke.Clear();
        HideInk();
    }

    private void EraseAt(int page, PagePoint point)
    {
        var index = AnnotationAt(page, point, EraserToleranceDips);
        if (index < 0) return;
        if (_selectedPage == page) ClearAnnotationSelection();
        Edit(page, () => _document.DeleteAnnotation(page, index));
    }

    // ---- Text boxes ----------------------------------------------------------------------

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
        var rect = PageBounds.Normalized(_boxStart, _boxEnd);
        var fontSize = App.Settings.Tools.FontSize;
        if (rect.Width < MinBoxWidth || rect.Height < MinBoxHeight) {   // a click
            rect = new PageBounds(_boxStart.X, _boxStart.Y, (float)(_boxStart.X + fontSize * ClickBoxCharacters),
                                  (float)(_boxStart.Y + fontSize * ClickBoxLines));
        }
        // Keep it on the page.
        var bounds = _pages[_boxPage];
        var dx = Math.Min(0, bounds.X1 - rect.X1);
        var dy = Math.Min(0, bounds.Y1 - rect.Y1);
        rect = rect.Offset(dx, dy);
        rect = rect.Offset(Math.Max(0, bounds.X0 - rect.X0), Math.Max(0, bounds.Y0 - rect.Y0));
        _boxRect = rect;

        var ink = new SolidColorBrush(ToColor(ToolMode.FreeText.Color()));
        var paper = new SolidColorBrush(ColorHelper.FromArgb(230, 255, 255, 255));
        var editor = new TextBox {
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            PlaceholderText = "Type, then click outside or press Ctrl+Enter",
            RequestedTheme = ElementTheme.Light,   // it sits on the page, whatever the app's theme
            Foreground = ink,
            Background = paper,
            FontFamily = new FontFamily("Arial"),
            Padding = new Thickness(1),
            MinWidth = 0,
            MinHeight = 0,
            BorderThickness = new Thickness(1),
        };
        // The focused look comes from these, not from Foreground and Background.
        editor.Resources["TextControlForegroundFocused"] = ink;
        editor.Resources["TextControlBackgroundFocused"] = paper;
        // This can arrive after the box is gone and a new one has opened, which must stay open.
        editor.LostFocus += (_, _) => {
            if (_editor == editor) CommitTextBox();
        };
        // Preview, because the box keeps Enter for itself before KeyDown.
        editor.PreviewKeyDown += OnEditorKeyDown;
        // Not yet: the click that made this box is still being handled.
        editor.Loaded += (_, _) => {
            if (_editor == editor) editor.Focus(FocusState.Programmatic);
        };
        _editor = editor;
        Overlay.Children.Add(editor);
        PositionTextEditor();
        PageCanvas.Invalidate();
    }

    private void OnEditorKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Escape) {
            RemoveEditor();
            e.Handled = true;
        } else if (e.Key == VirtualKey.Enter && IsDown(VirtualKey.Control)) {
            CommitTextBox();
            e.Handled = true;
        }
    }

    private void PositionTextEditor()
    {
        if (_editor == null || _layout == null) return;
        var transform = Transform(_boxPage);
        var a = transform.ToView(new PagePoint(_boxRect.X0, _boxRect.Y0));
        var b = transform.ToView(new PagePoint(_boxRect.X1, _boxRect.Y1));
        Canvas.SetLeft(_editor, Math.Min(a.X, b.X));
        Canvas.SetTop(_editor, Math.Min(a.Y, b.Y));
        _editor.Width = Math.Abs(a.X - b.X);
        _editor.Height = Math.Abs(a.Y - b.Y);
        _editor.FontSize = Math.Max(4, App.Settings.Tools.FontSize * _zoom * PageLayout.DipsPerPoint);
    }

    /// <summary>A text box still being typed counts as work, so saving and closing must call this first.</summary>
    public void CommitTextBox()
    {
        if (_editor is not { } editor) return;
        var text = editor.Text;
        RemoveEditor();
        if (string.IsNullOrWhiteSpace(text)) return;
        var (page, rect) = (_boxPage, _boxRect);
        Edit(page, () => _document.AddFreeText(page, rect, text, (float)App.Settings.Tools.FontSize,
                                               RgbColor.Parse(ToolMode.FreeText.Color())));
    }

    private void RemoveEditor()
    {
        if (_editor is not { } editor) return;
        _editor = null;
        Overlay.Children.Remove(editor);
        Focus(FocusState.Programmatic);
        PageCanvas.Invalidate();
    }
}
