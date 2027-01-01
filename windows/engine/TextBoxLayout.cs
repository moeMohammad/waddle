using System.Text;

namespace Waddle.Engine;

/// <summary>
/// Where the caret can be in an open text box. MuPDF lays the text out and says where it drew each character
/// (<see cref="TextBoxPreview"/>), so this can't disagree with the page. What it doesn't draw, such as spaces
/// at the end of a line and empty lines, is filled in here. Positions are those of <see cref="TextBoxEditor"/>.
/// </summary>
public sealed class TextBoxLayout
{
    private const double PlainBaseline = 0.8;       // font sizes from the top of the box, as in MuPDF's pdf-appearance.c
    private const double FormattedBaseline = 0.9;
    private const double Ascent = 0.95;             // of the caret and the selection, in font sizes
    private const double Descent = 0.25;
    private const double SameLine = 0.3;

    /// <summary>A line as it is shown, from one position to another. Across is its baseline.</summary>
    private readonly record struct Line(int Start, int End, double Across);

    /// <summary>A place for the caret: its line, and how far along the line.</summary>
    private readonly record struct Place(int Line, double Along);

    private readonly PageBounds _box;
    private readonly double _size;
    private readonly (double X, double Y) _direction;   // of the text, in page space
    private readonly List<Line> _lines = [];
    private readonly Place[] _places;

    /// <param name="text">What <paramref name="glyphs"/> shows. Its paragraphs are the lines of the editor's text.</param>
    /// <param name="padding">Between the box and its text, in points.</param>
    /// <param name="rotation">Of the text on the page, in degrees counterclockwise.</param>
    public TextBoxLayout(RichText text, TextStyle style, PageBounds box, double padding, PageGlyph[] glyphs, int rotation = 0)
    {
        _box = new PageBounds(box.X0 + (float)padding, box.Y0 + (float)padding, box.X1 - (float)padding, box.Y1 - (float)padding);
        _size = style.Size;
        _direction = rotation switch {
            90 => (0, -1),
            180 => (-1, 0),
            270 => (0, 1),
            _ => (1, 0),
        };
        var corner = TopLeft();
        var (left, top) = (Along(corner), Across(corner));
        var indent = text.ListIndent(style);
        var places = new List<Place>();
        var g = 0;
        var baseline = double.NaN;   // of the line before

        foreach (var paragraph in text.Paragraphs) {
            var next = double.IsNaN(baseline)
                ? top + _size * (text.IsFormatted ? FormattedBaseline : PlainBaseline)
                : baseline + _size * TextStyle.LineHeight;   // if nothing is drawn on it
            foreach (var rune in paragraph.Marker.Text.EnumerateRunes()) {
                if (g < glyphs.Length && Same(glyphs[g].CodePoint, rune.Value)) next = Across(glyphs[g++].Start);
            }
            if (paragraph.Runs.Count == 0 && g < glyphs.Length && glyphs[g].CodePoint == 0xA0) next = Across(glyphs[g++].Start);

            var start = places.Count;
            var x = left + (paragraph.List != ListKind.None ? indent : 0);
            baseline = double.NaN;
            foreach (var run in paragraph.Runs) {
                foreach (var rune in run.Text.EnumerateRunes()) {
                    var isSpace = Rune.IsWhiteSpace(rune);
                    if (g < glyphs.Length && (Same(glyphs[g].CodePoint, rune.Value) || !isSpace)) {
                        var (from, to) = (glyphs[g].Start, glyphs[g].End);
                        ++g;
                        if (double.IsNaN(baseline)) baseline = Across(from);
                        else if (Math.Abs(Across(from) - baseline) > SameLine * _size) {   // the text wraps here
                            _lines.Add(new Line(start, places.Count, baseline));
                            start = places.Count;
                            baseline = Across(from);
                        }
                        Add(rune, Along(from));
                        x = Along(to);
                    } else {
                        if (double.IsNaN(baseline)) baseline = next;
                        Add(rune, x);
                        x += RichText.Width(run with { Text = rune.ToString() }, style);
                    }
                }
            }
            if (double.IsNaN(baseline)) baseline = next;
            places.Add(new Place(_lines.Count, x));   // the end of the paragraph, before the line break
            _lines.Add(new Line(start, places.Count - 1, baseline));
        }
        _places = [.. places];

        void Add(Rune rune, double at)
        {
            for (var i = 0; i < rune.Utf16SequenceLength; ++i) places.Add(new Place(_lines.Count, at));
        }
    }

    private static bool Same(int drawn, int typed) => drawn == typed || (drawn is ' ' or 0xA0 && typed is ' ' or 0xA0 or '\t');

    // The corner where the text starts.
    private PagePoint TopLeft() => _direction switch {
        (0, -1) => new PagePoint(_box.X0, _box.Y1),
        (-1, 0) => new PagePoint(_box.X1, _box.Y1),
        (0, 1) => new PagePoint(_box.X1, _box.Y0),
        _ => new PagePoint(_box.X0, _box.Y0),
    };

    private double Along(PagePoint point) => point.X * _direction.X + point.Y * _direction.Y;
    private double Across(PagePoint point) => point.Y * _direction.X - point.X * _direction.Y;
    private PagePoint ToPage(double along, double across) =>
        new((float)(along * _direction.X - across * _direction.Y), (float)(along * _direction.Y + across * _direction.X));

    public int LineCount => _lines.Count;

    private Place PlaceOf(int position) => _places[Math.Clamp(position, 0, _places.Length - 1)];

    /// <summary>The caret's two ends, in page space.</summary>
    public (PagePoint Top, PagePoint Bottom) CaretAt(int position)
    {
        var place = PlaceOf(position);
        var across = _lines[place.Line].Across;
        return (ToPage(place.Along, across - Ascent * _size), ToPage(place.Along, across + Descent * _size));
    }

    /// <summary>One quad for each line of a selection.</summary>
    public IEnumerable<Quad> Selection(int start, int end)
    {
        if (start >= end) yield break;
        for (var i = PlaceOf(start).Line; i <= PlaceOf(end).Line; ++i) {
            var line = _lines[i];
            var from = PlaceOf(Math.Max(start, line.Start)).Along;
            var to = EndOf(i, end);
            if (end > line.End) to = Math.Max(to, from + _size / 4);   // shows that the line break is selected
            var (top, bottom) = (line.Across - Ascent * _size, line.Across + Descent * _size);
            yield return new Quad(ToPage(from, top), ToPage(to, top), ToPage(from, bottom), ToPage(to, bottom));
        }
    }

    /// <summary>How far the line goes before the position, which can be the start of the next one.</summary>
    private double EndOf(int line, int position)
    {
        if (position < _lines[line].End || PlaceOf(_lines[line].End).Line == line) return PlaceOf(Math.Min(position, _lines[line].End)).Along;
        // Where the text wraps, the last position is already on the next line.
        var last = PlaceOf(_lines[line].End - 1).Along;
        return Math.Max(last, Math.Min(last + _size / 2, Along(TopLeft()) + Math.Max(_box.Width, _box.Height)));
    }

    /// <summary>The position next to a point of the page.</summary>
    public int PositionAt(PagePoint point) => PositionAt(LineAt(point), Along(point));

    private int LineAt(PagePoint point)
    {
        var across = Across(point) + (Ascent - Descent) / 2 * _size;
        return Enumerable.Range(0, _lines.Count).MinBy(i => Math.Abs(_lines[i].Across - across));
    }

    private int PositionAt(int line, double along)
    {
        var (best, least) = (_lines[line].Start, double.MaxValue);
        for (var i = _lines[line].Start; i <= _lines[line].End; ++i) {
            if (_places[i].Line != line) break;   // the next line starts here
            if (i > 0 && i < _places.Length && _places[i] == _places[i - 1] && i > _lines[line].Start) continue;   // inside a character
            var away = Math.Abs(_places[i].Along - along);
            if (away >= least) continue;
            (best, least) = (i, away);
        }
        return best;
    }

    /// <summary>For the arrow keys: one line up (-1) or down (1).</summary>
    /// <param name="along">Where the caret was when it left its first line, so that it comes back there. NaN to start from here.</param>
    public int LineAbove(int position, int step, ref double along)
    {
        var place = PlaceOf(position);
        if (double.IsNaN(along)) along = place.Along;
        var line = place.Line + step;
        if (line < 0) return 0;
        return line >= _lines.Count ? _places.Length - 1 : PositionAt(line, along);
    }

    /// <summary>For Home and End. Where the text wraps, a line ends before its last space.</summary>
    public int LineEdge(int position, bool end)
    {
        var line = PlaceOf(position).Line;
        if (!end) return _lines[line].Start;
        return PlaceOf(_lines[line].End).Line == line ? _lines[line].End : Math.Max(_lines[line].Start, _lines[line].End - 1);
    }
}
