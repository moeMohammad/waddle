namespace Waddle.Engine;

/// <summary>
/// The text of an open text box while it is edited: the characters with their formatting, lists, what is
/// selected, and undo. A control of the app takes the typing and hands over its plain text, which has the
/// same characters, without the markers of lists. Positions count UTF-16 units of <see cref="Text"/>.
/// </summary>
public sealed class TextBoxEditor
{
    private const int MaxUndo = 200;

    /// <summary>A list goes on after other paragraphs, so its items are tied together by <paramref name="List"/>.</summary>
    private readonly record struct Paragraph(ListKind Kind, int List);

    private sealed record State(string Text, TextRun[] Looks, Paragraph[] Paragraphs, int Anchor, int Caret);

    private static readonly TextRun s_plain = new("");

    private string _text = "";
    private List<TextRun> _looks = [];            // one for each character; only the formatting counts
    private List<Paragraph> _paragraphs = [];     // one for each line of the text
    private readonly Dictionary<int, int> _firstNumbers = [];   // by list
    private TextRun? _next;                       // for what is typed next, if it was chosen
    private readonly Stack<State> _undo = new();
    private readonly Stack<State> _redo = new();
    private int _typedAt = -1;                    // where typing would go on, as part of the same undo step

    public TextBoxEditor(RichText text)
    {
        var lastNumber = 0;
        var (bullets, numbers) = (0, 0);   // the list that goes on, or 0
        var characters = new System.Text.StringBuilder();
        foreach (var paragraph in text.Paragraphs) {
            if (_paragraphs.Count > 0) Append("\n", _looks.Count > 0 ? _looks[^1] : s_plain);
            if (paragraph.List != ListKind.Bulleted) bullets = 0;
            var list = 0;
            if (paragraph.List == ListKind.Bulleted) {
                list = bullets = bullets != 0 ? bullets : NewList(0);
            } else if (paragraph.List == ListKind.Numbered) {
                // The same list goes on after other paragraphs, if the numbers do.
                if (numbers == 0 || paragraph.Number != lastNumber + 1) numbers = NewList(paragraph.Number);
                list = numbers;
                lastNumber = paragraph.Number;
            }
            _paragraphs.Add(new Paragraph(paragraph.List, list));
            foreach (var run in paragraph.Runs) Append(run.Text, run);
        }
        if (_paragraphs.Count == 0) _paragraphs.Add(default);
        _text = characters.ToString();
        Anchor = Caret = _text.Length;

        void Append(string added, TextRun look)
        {
            characters.Append(added);
            for (var i = 0; i < added.Length; ++i) _looks.Add(look with { Text = "" });
        }
    }

    /// <summary>Lines are separated by \n.</summary>
    public string Text => _text;
    public int Anchor { get; private set; }
    public int Caret { get; private set; }
    public int SelectionStart => Math.Min(Anchor, Caret);
    public int SelectionEnd => Math.Max(Anchor, Caret);

    public RichText ToRichText() => Part(0, _text.Length);

    private RichText Part(int from, int to)
    {
        var result = new List<TextParagraph>();
        var start = 0;
        var numbers = new Dictionary<int, int>();
        foreach (var paragraph in _paragraphs) {
            var end = LineEnd(start);
            var number = 0;
            if (paragraph.Kind == ListKind.Numbered) {
                number = numbers.TryGetValue(paragraph.List, out var last) ? last + 1 : _firstNumbers[paragraph.List];
                numbers[paragraph.List] = number;
            }
            if (end >= from && start <= to) {
                var item = new TextParagraph(paragraph.Kind, number);
                for (var i = Math.Max(start, from); i < Math.Min(end, to); ++i) item.Add(_looks[i] with { Text = _text[i].ToString() });
                result.Add(item);
            }
            start = end + 1;
        }
        return new RichText(result);
    }

    private int LineEnd(int from) => _text.IndexOf('\n', from) is >= 0 and var end ? end : _text.Length;
    private int LineStart(int at) => at > 0 ? _text.LastIndexOf('\n', at - 1) + 1 : 0;
    private int ParagraphAt(int position) => _text.AsSpan(0, position).Count('\n');

    private int NewList(int firstNumber)
    {
        var list = _firstNumbers.Count + 1;
        _firstNumbers[list] = firstNumber;
        return list;
    }

    // ---- Typing --------------------------------------------------------------------------

    /// <summary>The selection moved without a change of the text.</summary>
    public void Select(int anchor, int caret)
    {
        (anchor, caret) = (Math.Clamp(anchor, 0, _text.Length), Math.Clamp(caret, 0, _text.Length));
        if (anchor == Anchor && caret == Caret) return;
        (Anchor, Caret) = (anchor, caret);
        _next = null;
        _typedAt = -1;
    }

    /// <summary>
    /// Takes the text from the control after typing, pasting, an input method and so on, and finds out what
    /// changed. What is new looks like the text before it.
    /// </summary>
    /// <param name="caret">Where the caret is now, which is after what was typed.</param>
    public void Type(string text, int caret)
    {
        text = text.Replace("\r\n", "\n").Replace('\r', '\n').Replace('\v', '\n').Replace('\u2028', '\n').Replace('\u2029', '\n');
        caret = Math.Clamp(caret, 0, text.Length);
        if (text == _text) {
            Select(caret, caret);
            return;
        }
        var shared = Math.Min(text.Length, _text.Length);
        var after = 0;   // the same at the end: not before the caret, where the change was
        while (after < Math.Min(shared, text.Length - caret) && text[^(after + 1)] == _text[^(after + 1)]) ++after;
        var before = 0;
        while (before < shared - after && text[before] == _text[before]) ++before;
        var (start, removed, added) = (before, _text.Length - after - before, text[before..^after]);

        var look = _next ?? LookAt(SelectionStart < SelectionEnd ? SelectionStart + 1 : start);
        var goesOn = removed == 0 && added.Length == 1 && start == _typedAt && !(char.IsWhiteSpace(_text[start - 1]) && !char.IsWhiteSpace(added[0]));
        if (!goesOn) Remember();
        Replace(start, removed, added, look);
        (Anchor, Caret) = (caret, caret);
        _next = null;
        _typedAt = removed == 0 && added.Length == 1 && added != "\n" ? caret : -1;
    }

    private void Replace(int start, int removed, string added, TextRun look)
    {
        var first = ParagraphAt(start);
        _paragraphs.RemoveRange(first + 1, _text.AsSpan(start, removed).Count('\n'));
        _paragraphs.InsertRange(first + 1, Enumerable.Repeat(_paragraphs[first], added.Count(c => c == '\n')));   // goes on with the list
        _looks.RemoveRange(start, removed);
        _looks.InsertRange(start, Enumerable.Repeat(look with { Text = "" }, added.Length));
        _text = string.Concat(_text.AsSpan(0, start), added, _text.AsSpan(start + removed));
    }

    /// <summary>What is typed at this position looks like the text before it, or at the start of a line like the text after it.</summary>
    private TextRun LookAt(int position)
    {
        if (position > LineStart(position)) return _looks[position - 1];
        if (position < LineEnd(position)) return _looks[position];
        return position > 0 ? _looks[position - 1] : s_plain;   // an empty line goes on from the one before
    }

    /// <summary>Enter on an empty item, or Backspace at the start of one, takes it out of the list.</summary>
    /// <returns>False if the key does what it always does.</returns>
    public bool LeaveList(bool backspace)
    {
        var paragraph = ParagraphAt(Caret);
        if (Anchor != Caret || _paragraphs[paragraph].Kind == ListKind.None || Caret != LineStart(Caret)) return false;
        if (!backspace && LineEnd(Caret) != Caret) return false;
        Remember();
        _paragraphs[paragraph] = default;
        return true;
    }

    // ---- Formatting ----------------------------------------------------------------------

    /// <summary>Of the selection, or of what would be typed next.</summary>
    public bool Has(TextFormat format)
    {
        if (Anchor != Caret) {
            var selected = Part(SelectionStart, SelectionEnd);
            if (!selected.IsBlank) return selected.Has(format);
        }
        var next = _next ?? LookAt(Caret);
        return format switch {
            TextFormat.Bold => next.Bold,
            TextFormat.Italic => next.Italic,
            TextFormat.Underline => next.Underline,
            _ => _paragraphs[ParagraphAt(Caret)].Kind == KindOf(format),
        };
    }

    private static ListKind KindOf(TextFormat format) => format == TextFormat.BulletedList ? ListKind.Bulleted : ListKind.Numbered;

    /// <param name="everywhere">All of the text, instead of what is selected.</param>
    public void Toggle(TextFormat format, bool everywhere = false)
    {
        var (start, end) = everywhere ? (0, _text.Length) : (SelectionStart, SelectionEnd);
        if (format is TextFormat.BulletedList or TextFormat.NumberedList) {
            ToggleList(KindOf(format), start, end);
            return;
        }
        var on = !(everywhere ? ToRichText().Has(format) : Has(format));
        TextRun Changed(TextRun look) => format switch {
            TextFormat.Bold => look with { Bold = on },
            TextFormat.Italic => look with { Italic = on },
            _ => look with { Underline = on },
        };
        if (start == end) (start, end) = WordAround(start);
        if (start == end) {
            _next = Changed(_next ?? LookAt(Caret));
            return;
        }
        Remember();
        for (var i = start; i < end; ++i) _looks[i] = Changed(_looks[i]);
        _next = null;
    }

    /// <summary>The word that the position is inside of. Empty at its ends, where a format is for what is typed next.</summary>
    private (int Start, int End) WordAround(int position)
    {
        static bool InWord(char c) => char.IsLetterOrDigit(c) || c is '_' or '\'' or '\u2019' || char.IsSurrogate(c);
        var (start, end) = (position, position);
        while (start > 0 && InWord(_text[start - 1])) --start;
        while (end < _text.Length && InWord(_text[end])) ++end;
        return start < position && position < end ? (start, end) : (position, position);
    }

    private void ToggleList(ListKind kind, int start, int end)
    {
        var lines = new List<int>();
        var (first, last) = (ParagraphAt(start), ParagraphAt(end));
        if (last > first && end == LineStart(end)) --last;   // nothing of it is selected
        var text = _text.Split('\n');
        for (var i = first; i <= last; ++i) lines.Add(i);
        // Empty lines between paragraphs get no marker.
        if (lines.Exists(line => !string.IsNullOrWhiteSpace(text[line]))) lines.RemoveAll(line => string.IsNullOrWhiteSpace(text[line]));

        Remember();
        if (lines.TrueForAll(line => _paragraphs[line].Kind == kind)) {
            foreach (var line in lines) _paragraphs[line] = default;
            return;
        }
        // Goes on with the list next to it.
        var list = 0;
        foreach (var line in new[] { lines[0] - 1, lines[^1] + 1 })
            if (list == 0 && line >= 0 && line < _paragraphs.Count && _paragraphs[line].Kind == kind) list = _paragraphs[line].List;
        if (list == 0) list = NewList(1);
        foreach (var line in lines) _paragraphs[line] = new Paragraph(kind, list);
    }

    // ---- Undo ----------------------------------------------------------------------------

    private State Now => new(_text, [.. _looks], [.. _paragraphs], Anchor, Caret);

    private void Remember()
    {
        if (_undo.Count >= MaxUndo) {
            var kept = _undo.Take(MaxUndo / 2).Reverse().ToArray();
            _undo.Clear();
            foreach (var state in kept) _undo.Push(state);
        }
        _undo.Push(Now);
        _redo.Clear();
        _typedAt = -1;
    }

    /// <returns>False if there is nothing to undo.</returns>
    public bool Undo() => Step(_undo, _redo);
    public bool Redo() => Step(_redo, _undo);

    private bool Step(Stack<State> from, Stack<State> to)
    {
        if (!from.TryPop(out var state)) return false;
        to.Push(Now);
        (_text, _looks, _paragraphs) = (state.Text, [.. state.Looks], [.. state.Paragraphs]);
        (Anchor, Caret, _next, _typedAt) = (state.Anchor, state.Caret, null, -1);
        return true;
    }
}
