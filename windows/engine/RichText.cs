using System.Globalization;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Xml;

namespace Waddle.Engine;

public enum ListKind
{
    None,
    Bulleted,
    Numbered,
}

/// <summary>What parts of a text box can have.</summary>
public enum TextFormat
{
    Bold,
    Italic,
    Underline,
    BulletedList,
    NumberedList,
}

/// <summary>A text box's font, which is one of the standard PDF fonts by its name in the annotation, its size in points and its #RRGGBB colour.</summary>
public sealed record TextStyle(string Font, double Size, string Color)
{
    public const string Helvetica = "Helv";
    public const string Times = "TiRo";
    public const string Courier = "Cour";
    public const double DefaultSize = 12;
    public const double MinSize = 4;
    public const double MaxSize = 96;

    /// <summary>Lines are this many font sizes apart, as MuPDF draws them.</summary>
    public const double LineHeight = 1.2;
}

public readonly record struct TextRun(string Text, bool Bold = false, bool Italic = false, bool Underline = false)
{
    public bool LooksLike(TextRun other) => (Bold, Italic, Underline) == (other.Bold, other.Italic, other.Underline);
}

public sealed class TextParagraph : IEquatable<TextParagraph>
{
    private readonly List<TextRun> _runs = [];

    public TextParagraph(ListKind list = ListKind.None, int number = 0, params TextRun[] runs)
    {
        List = list;
        Number = number;
        foreach (var run in runs) Add(run);
    }

    public IReadOnlyList<TextRun> Runs => _runs;
    public ListKind List { get; set; }
    /// <summary>For numbered lists only.</summary>
    public int Number { get; set; }
    public string Text => string.Concat(_runs.Select(run => run.Text));

    /// <summary>"• " or "1. ", as bold and italic as the text after it.</summary>
    public TextRun Marker => (_runs.Count > 0 ? _runs[0] : default) with {
        Underline = false,
        Text = List switch {
            ListKind.Bulleted => "\u2022 ",
            ListKind.Numbered => $"{Number}. ",
            _ => "",
        },
    };

    /// <summary>Joins it with the last run if they look the same.</summary>
    public void Add(TextRun run)
    {
        if (run.Text.Length == 0) return;
        if (_runs.Count > 0 && _runs[^1].LooksLike(run)) _runs[^1] = run with { Text = _runs[^1].Text + run.Text };
        else _runs.Add(run);
    }

    /// <summary>Turns "• " or "1. " at the start into a list item.</summary>
    internal void FindMarker()
    {
        var match = RichText.MarkerPattern().Match(Text);
        if (!match.Success) return;
        List = match.Groups[1].Success ? ListKind.Numbered : ListKind.Bulleted;
        Number = match.Groups[1].Success ? int.Parse(match.Groups[1].Value, CultureInfo.InvariantCulture) : 0;
        RemoveStart(match.Length);
    }

    private void RemoveStart(int length)
    {
        while (length > 0) {
            var count = Math.Min(length, _runs[0].Text.Length);
            _runs[0] = _runs[0] with { Text = _runs[0].Text[count..] };
            if (_runs[0].Text.Length == 0) _runs.RemoveAt(0);
            length -= count;
        }
    }

    /// <summary>An empty line is stored as a no-break space, to keep its height.</summary>
    internal void Clear() => _runs.Clear();

    public bool Equals(TextParagraph? other) =>
        other != null && List == other.List && (List != ListKind.Numbered || Number == other.Number) && _runs.SequenceEqual(other._runs);

    public override bool Equals(object? obj) => Equals(obj as TextParagraph);
    public override int GetHashCode() => HashCode.Combine(List, Text);
}

/// <summary>
/// The text of a text box. A PDF keeps it as plain text in /Contents, and if it is formatted also as XHTML in
/// /RC with the default style in /DS. See docs/shared-spec.md, and RichText in the Linux app.
/// </summary>
public sealed partial class RichText : IEquatable<RichText>
{
    private const char NoBreakSpace = '\u00A0';
    private const double ListIndentSizes = 1.5;   // font sizes; more if a marker is wider
    private const string XhtmlNamespace = "http://www.w3.org/1999/xhtml";

    public List<TextParagraph> Paragraphs { get; } = [];

    /// <summary>Text without formatting. A marker typed by hand stays text.</summary>
    public RichText(string plain = "")
    {
        foreach (var line in plain.ReplaceLineEndings("\n").Split('\n')) Paragraphs.Add(new TextParagraph(runs: new TextRun(line)));
    }

    public RichText(IEnumerable<TextParagraph> paragraphs) => Paragraphs.AddRange(paragraphs);

    public bool Equals(RichText? other) => other != null && Paragraphs.SequenceEqual(other.Paragraphs);
    public override bool Equals(object? obj) => Equals(obj as RichText);
    public override int GetHashCode() => Plain.GetHashCode();

    public bool IsFormatted => Paragraphs.Any(
        paragraph => paragraph.List != ListKind.None || paragraph.Runs.Any(run => run.Bold || run.Italic || run.Underline));

    /// <summary>List markers don't count.</summary>
    public bool IsBlank => Paragraphs.All(paragraph => string.IsNullOrWhiteSpace(paragraph.Text));

    public string Plain => string.Join('\n', Paragraphs.Select(paragraph => paragraph.Marker.Text + paragraph.Text));

    /// <summary>Whether all of it has the format, except for blank paragraphs next to others.</summary>
    public bool Has(TextFormat format)
    {
        var list = format is TextFormat.BulletedList or TextFormat.NumberedList;
        var blank = IsBlank;
        if (blank && !list) return false;
        if (list) {
            var kind = format == TextFormat.BulletedList ? ListKind.Bulleted : ListKind.Numbered;
            return Paragraphs.All(paragraph => paragraph.List == kind || (!blank && string.IsNullOrWhiteSpace(paragraph.Text)));
        }
        return Paragraphs.SelectMany(paragraph => paragraph.Runs).Where(run => !string.IsNullOrWhiteSpace(run.Text)).All(run => format switch {
            TextFormat.Bold => run.Bold,
            TextFormat.Italic => run.Italic,
            _ => run.Underline,
        });
    }

    // ---- Reading -------------------------------------------------------------------------

    [GeneratedRegex(@"^(?:\u2022|(\d{1,9})\.) ")]
    internal static partial Regex MarkerPattern();

    [GeneratedRegex(@"\b(bold|bolder|[6-9]00)\b")]
    private static partial Regex BoldPattern();

    [GeneratedRegex(@"\b(italic|oblique)\b")]
    private static partial Regex ItalicPattern();

    /// <summary>The formatting that an XHTML element passes on to what is in it.</summary>
    /// <param name="Hanging">A negative text-indent, as our list items have.</param>
    private readonly record struct Inherited(TextRun Look, bool Hanging)
    {
        public Inherited With(string css)
        {
            var (look, hanging) = (Look, Hanging);
            foreach (var part in css.Split(';')) {
                var colon = part.IndexOf(':');
                if (colon < 0) continue;
                var name = part[..colon].Trim().ToLowerInvariant();
                var value = part[(colon + 1)..].Trim().ToLowerInvariant();
                if (name is "font-weight" or "font") look = look with { Bold = BoldPattern().IsMatch(value) };
                if (name is "font-style" or "font") look = look with { Italic = ItalicPattern().IsMatch(value) };
                if (name == "text-decoration") look = look with { Underline = value.Contains("underline") || value == "word" };
                if (name == "text-indent") hanging = value.StartsWith('-');
            }
            return new Inherited(look, hanging);
        }
    }

    /// <summary>From an annotation. Falls back to the plain text if the XHTML is broken or says something else.</summary>
    public static RichText Read(string contents, string xhtml, string defaultStyle)
    {
        var plain = new RichText(contents);
        if (xhtml.Length == 0) return plain;
        try {
            var formatted = ReadXhtml(xhtml, default(Inherited).With(defaultStyle));
            if (formatted.Paragraphs.Count == 0) return plain;
            // A program that doesn't know /RC may have changed the plain text only.
            return contents.Length > 0 && WithoutSpaces(formatted.Plain) != WithoutSpaces(contents) ? plain : formatted;
        } catch (XmlException) {
            return plain;
        }
    }

    private static string WithoutSpaces(string text) => string.Concat(text.Where(c => !char.IsWhiteSpace(c)));

    private static RichText ReadXhtml(string xhtml, Inherited outermost)
    {
        var result = new RichText([]);
        var stack = new Stack<Inherited>([outermost]);
        var (open, hanging) = (false, false);

        void Begin(Inherited inherited)
        {
            result.Paragraphs.Add(new TextParagraph());
            (open, hanging) = (true, inherited.Hanging);
        }

        void End()
        {
            if (!open) return;
            open = false;
            var paragraph = result.Paragraphs[^1];
            if (paragraph.Text == NoBreakSpace.ToString()) paragraph.Clear();
            if (hanging) paragraph.FindMarker();
        }

        var settings = new XmlReaderSettings { DtdProcessing = DtdProcessing.Ignore, XmlResolver = null };
        // XML has no such name.
        using var reader = XmlReader.Create(new StringReader(xhtml.Replace("&nbsp;", "&#160;")), settings);
        while (reader.Read()) {
            switch (reader.NodeType) {
            case XmlNodeType.Element:
                var name = reader.LocalName;
                var isEmpty = reader.IsEmptyElement;
                var inherited = stack.Peek();
                var look = inherited.Look;
                if (name is "b" or "strong") look = look with { Bold = true };
                if (name is "i" or "em") look = look with { Italic = true };
                if (name == "u") look = look with { Underline = true };
                inherited = (inherited with { Look = look }).With(reader.GetAttribute("style") ?? "");
                if (IsBlock(name) || name == "br") {
                    End();
                    Begin(inherited);
                    if (isEmpty && IsBlock(name)) End();
                }
                if (!isEmpty) stack.Push(inherited);
                break;
            case XmlNodeType.EndElement:
                if (IsBlock(reader.LocalName)) End();
                stack.Pop();
                break;
            case XmlNodeType.Text or XmlNodeType.CDATA or XmlNodeType.Whitespace or XmlNodeType.SignificantWhitespace:
                if (!open && reader.Value.All(c => c is ' ' or '\t' or '\r' or '\n')) break;   // between the paragraphs
                if (!open) Begin(stack.Peek());
                result.Paragraphs[^1].Add(stack.Peek().Look with { Text = reader.Value.Replace('\n', ' ').Replace('\r', ' ').Replace('\t', ' ') });
                break;
            }
        }
        End();
        return result;
    }

    private static bool IsBlock(string name) => name is "p" or "div" or "li";

    // ---- Writing -------------------------------------------------------------------------

    private static string Points(double value) => value.ToString("F2", CultureInfo.InvariantCulture) + "pt";

    /// <summary>For /DS.</summary>
    public static string DefaultStyle(TextStyle style)
    {
        var family = style.Font switch {
            TextStyle.Times => "Times",
            TextStyle.Courier => "Courier",
            _ => "Helvetica",
        };
        return $"font-family:{family};font-size:{Points(style.Size)};color:{style.Color.ToLowerInvariant()}";
    }

    /// <summary>For /RC.</summary>
    public string ToXhtml(TextStyle style)
    {
        var indent = Points(ListIndent(style));
        var xhtml = new StringBuilder($"<?xml version=\"1.0\"?><body xmlns=\"{XhtmlNamespace}\" style=\"{DefaultStyle(style)}\">");
        foreach (var paragraph in Paragraphs) {
            var all = new TextParagraph();
            if (paragraph.List != ListKind.None) {
                all.Add(paragraph.Marker);
                xhtml.Append($"<p style=\"margin-left:{indent};text-indent:-{Points(Width(paragraph.Marker, style))}\">");
            } else {
                xhtml.Append("<p>");
            }
            foreach (var run in paragraph.Runs) all.Add(run);
            if (all.Runs.Count == 0) all.Add(new TextRun(NoBreakSpace.ToString()));
            foreach (var run in all.Runs) {
                List<string> css = [];
                if (run.Bold) css.Add("font-weight:bold");
                if (run.Italic) css.Add("font-style:italic");
                if (run.Underline) css.Add("text-decoration:underline");
                // XML allows no other control characters.
                var text = Escape(string.Concat(run.Text.Select(c => c == '\t' ? ' ' : c).Where(c => c >= ' ')));
                xhtml.Append(css.Count == 0 ? text : $"<span style=\"{string.Join(';', css)}\">{text}</span>");
            }
            xhtml.Append("</p>");
        }
        return xhtml.Append("</body>").ToString();
    }

    private static string Escape(string text) =>
        text.Replace("&", "&amp;").Replace("<", "&lt;").Replace(">", "&gt;").Replace("\"", "&quot;");

    // ---- Measuring, in points ------------------------------------------------------------

    public static double Width(TextRun run, TextStyle style) =>
        style.Size * run.Text.EnumerateRunes().Sum(rune => FontWidths.Of(style.Font, run.Bold, run.Italic, rune.Value));

    /// <summary>All list items of a box have the same indent, and their markers end there.</summary>
    public double ListIndent(TextStyle style) =>
        Paragraphs.Where(paragraph => paragraph.List != ListKind.None)
                  .Select(paragraph => Width(paragraph.Marker, style))
                  .Append(ListIndentSizes * style.Size).Max();

    /// <summary>The width of the longest word. A box must not be narrower, or the word is cut off.</summary>
    public double LongestWord(TextStyle style)
    {
        var indent = ListIndent(style);
        var longest = 0.0;
        foreach (var paragraph in Paragraphs) {
            var word = 0.0;
            foreach (var run in paragraph.Runs) {
                foreach (var rune in run.Text.EnumerateRunes()) {
                    word = rune.Value == ' ' ? 0 : word + style.Size * FontWidths.Of(style.Font, run.Bold, run.Italic, rune.Value);
                    longest = Math.Max(longest, word + (paragraph.List != ListKind.None ? indent : 0));
                }
            }
        }
        return longest;
    }

    /// <summary>The height that a box of this width needs to show all of the text.</summary>
    public double Height(TextStyle style, double width) =>
        IsFormatted ? PdfDocument.FormattedHeight(ToXhtml(style), DefaultStyle(style), style.Size, width) : PlainHeight(style, width);

    // Follows break_string() and write_variable_text() in MuPDF's pdf-appearance.c: lines break only at spaces.
    private double PlainHeight(TextStyle style, double width)
    {
        var lines = Paragraphs.Count;
        foreach (var paragraph in Paragraphs) {
            var runes = paragraph.Text.EnumerateRunes().ToArray();
            var (x, word, canBreak) = (0.0, 0.0, false);   // word: since the last space
            for (var i = 0; i < runes.Length; ++i) {
                var isSpace = runes[i].Value == ' ';
                var advance = style.Size * FontWidths.Of(style.Font, false, false, runes[i].Value);
                x += advance;
                word = isSpace ? 0 : word + advance;
                canBreak |= isSpace;
                if (!canBreak || x <= width) continue;
                // A space at the very end of the text starts no line.
                if (!isSpace || i + 1 < runes.Length || paragraph != Paragraphs[^1]) ++lines;
                (x, canBreak) = (word, false);
            }
        }
        return lines * style.Size * TextStyle.LineHeight;
    }
}

/// <summary>How wide the characters of the text box fonts are, in font sizes. Asks the core once for each. Any thread.</summary>
internal static class FontWidths
{
    private static readonly Dictionary<(string Font, bool Bold, bool Italic, int CodePoint), float> s_widths = [];
    private static readonly Lock s_lock = new();

    public static double Of(string font, bool bold, bool italic, int codePoint)
    {
        lock (s_lock) {
            var key = (font, bold, italic, codePoint);
            if (!s_widths.TryGetValue(key, out var width)) s_widths[key] = width = PdfDocument.CharWidth(font, bold, italic, codePoint);
            return width;
        }
    }
}
