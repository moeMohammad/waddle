using System.Text;

namespace Waddle.Engine;

/// <summary>
/// Search with options MuPDF doesn't have. MuPDF's own search ignores case and word boundaries,
/// so this walks the page's characters instead, as Document::searchExact does in the Linux app.
/// </summary>
public static class TextSearch
{
    public static List<Quad[]> FindExact(PageChar[] chars, string needle, SearchOptions options)
    {
        var matches = new List<Quad[]>();
        if (needle.Length == 0) return matches;

        // One entry per UTF-16 unit of the text. A line break reads as a space, with no character behind it.
        var text = new StringBuilder();
        var units = new List<PageChar?>();
        var lines = new List<int>();
        for (var i = 0; i < chars.Length; ++i) {
            var unit = char.ConvertFromUtf32(ValidCodePoint(chars[i].CodePoint));
            text.Append(unit);
            foreach (var _ in unit) {
                units.Add(chars[i]);
                lines.Add(chars[i].Line);
            }
            if (i + 1 == chars.Length || chars[i + 1].Line != chars[i].Line) {
                text.Append(' ');
                units.Add(null);
                lines.Add(chars[i].Line);
            }
        }

        var haystack = text.ToString();
        var comparison = options.MatchCase ? StringComparison.Ordinal : StringComparison.OrdinalIgnoreCase;
        bool InWord(int i) => i >= 0 && i < haystack.Length && char.IsLetterOrDigit(haystack[i]);

        for (var position = haystack.IndexOf(needle, comparison); position >= 0;
             position = position + 1 < haystack.Length ? haystack.IndexOf(needle, position + 1, comparison) : -1) {
            var end = position + needle.Length;
            if (options.WholeWord && (InWord(position - 1) || InWord(end))) continue;
            var quads = QuadsFor(units, lines, position, end);
            if (quads.Length > 0) matches.Add(quads);
        }
        return matches;
    }

    // MuPDF reports characters it couldn't map as negative or surrogate values.
    private static int ValidCodePoint(int codePoint) =>
        codePoint is < 0 or > 0x10FFFF or (>= 0xD800 and <= 0xDFFF) ? 0xFFFD : codePoint;

    private static Quad[] QuadsFor(List<PageChar?> units, List<int> lines, int start, int end)
    {
        var quads = new List<Quad>();
        PageChar? first = null, last = null;

        void Flush()
        {
            if (first is { } f && last is { } l)
                quads.Add(new Quad(f.Quad.UpperLeft, l.Quad.UpperRight, f.Quad.LowerLeft, l.Quad.LowerRight));
            first = last = null;
        }

        for (var i = start; i < end; ++i) {
            if (first != null && lines[i] != lines[i - 1]) Flush();
            if (units[i] is not { } unit) continue;
            first ??= unit;
            last = unit;
        }
        Flush();
        return [.. quads];
    }
}
