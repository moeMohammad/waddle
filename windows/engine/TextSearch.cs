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

        // One entry per UTF-16 unit of the text. A line break reads as a space, and has a null entry.
        var text = new StringBuilder();
        var units = new List<PageChar?>();
        for (var i = 0; i < chars.Length; ++i) {
            // MuPDF reports characters it couldn't map as negative or surrogate values.
            var unit = (Rune.TryCreate(chars[i].CodePoint, out var rune) ? rune : Rune.ReplacementChar).ToString();
            text.Append(unit);
            foreach (var _ in unit) units.Add(chars[i]);
            if (i + 1 == chars.Length || chars[i + 1].Line != chars[i].Line) {
                text.Append(' ');
                units.Add(null);
            }
        }

        var haystack = text.ToString();
        var comparison = options.MatchCase ? StringComparison.Ordinal : StringComparison.OrdinalIgnoreCase;
        bool InWord(int i) => i >= 0 && i < haystack.Length && char.IsLetterOrDigit(haystack[i]);
        bool SplitsWord(int i) => InWord(i - 1) && InWord(i);

        for (var position = haystack.IndexOf(needle, comparison); position >= 0;
             position = haystack.IndexOf(needle, position + 1, comparison)) {
            var end = position + needle.Length;
            if (options.WholeWord && (SplitsWord(position) || SplitsWord(end))) continue;
            var quads = QuadsFor(units, position, end);
            if (quads.Length > 0) matches.Add(quads);
        }
        return matches;
    }

    // One quad for each line the match touches.
    private static Quad[] QuadsFor(List<PageChar?> units, int start, int end)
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
            if (units[i] is { } unit) {
                first ??= unit;
                last = unit;
            } else {
                Flush();
            }
        }
        Flush();
        return [.. quads];
    }
}
