namespace Waddle.Engine;

/// <summary>One drag in document order, including any complete pages between its ends.</summary>
public sealed class TextSelection(PdfDocument document, int anchorPage, PagePoint anchor)
{
    private readonly Dictionary<int, Quad[]> _parts = [];
    // Only the moving end needs measuring again on every pointer move.
    private readonly Dictionary<int, (PagePoint? From, PagePoint? To, Quad[] Quads)> _cache = [];
    private string? _pageText;

    public int AnchorPage => anchorPage;
    public IReadOnlyDictionary<int, Quad[]> Parts => _parts;
    public Quad[] QuadsOn(int page) => _parts.GetValueOrDefault(page) ?? [];

    /// <summary>Ctrl+A selects actual text on the current page.</summary>
    public static TextSelection WholePage(PdfDocument document, int page)
    {
        var selection = new TextSelection(document, page, default);
        var (text, quads) = document.GetPageText(page);
        selection._pageText = text;
        if (quads.Length > 0) selection._parts.Add(page, quads);
        return selection;
    }

    public void Extend(int page, PagePoint point)
    {
        _pageText = null;
        _parts.Clear();
        var (first, last) = (anchorPage, page);
        var (start, end) = (anchor, point);
        if (first > last) {
            (first, last) = (last, first);
            (start, end) = (end, start);
        }
        for (var i = first; i <= last; ++i) {
            PagePoint? from = i == first ? start : null;
            PagePoint? to = i == last ? end : null;
            if (!_cache.TryGetValue(i, out var part) || part.From != from || part.To != to) {
                try {
                    part = (from, to, document.HighlightSelection(i, from, to));
                } catch (EngineException) {
                    part = (from, to, []);   // broken text on one page leaves the rest selectable
                }
                _cache[i] = part;
            }
            if (part.Quads.Length > 0) _parts.Add(i, part.Quads);
        }
    }

    public string Text()
    {
        if (_pageText != null) return _pageText;
        var pages = new List<string>();
        foreach (var page in _parts.Keys.Order()) {
            var part = _cache[page];
            var text = document.CopySelection(page, part.From, part.To);
            if (text.Length > 0) pages.Add(text);
        }
        return string.Join('\n', pages);
    }
}
