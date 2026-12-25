namespace Waddle.Engine;

public sealed record SearchMatch(int Page, Quad[] Quads);

/// <summary>
/// Searches a document on a worker and streams the results, so big documents stay responsive.
/// Everything public is for the thread that <paramref name="post"/> runs on. The worker takes the
/// document lock one page at a time, so rendering carries on in between.
/// </summary>
public sealed class DocumentSearch(PdfDocument document, Func<int> pageCount, Action<Action> post) : IDisposable
{
    private readonly List<SearchMatch> _matches = [];
    private readonly Dictionary<int, List<int>> _byPage = [];
    private CancellationTokenSource? _cancel;
    private int _fromPage;
    private bool _showFirst;

    /// <summary>The matches or the running state changed.</summary>
    public event Action? ResultsChanged;

    /// <summary>A different match became current, so the view should show it.</summary>
    public event Action? CurrentChanged;

    /// <summary>What the matches are for. Empty when there has been no search since <see cref="Clear"/>.</summary>
    public string Needle { get; private set; } = "";
    public IReadOnlyList<SearchMatch> Matches => _matches;
    public bool Running { get; private set; }
    public int CurrentIndex { get; private set; } = -1;
    public SearchMatch? Current => CurrentIndex >= 0 ? _matches[CurrentIndex] : null;

    public IEnumerable<int> MatchesOnPage(int page) => _byPage.TryGetValue(page, out var list) ? list : [];

    /// <param name="showFirst">False picks the first match without raising <see cref="CurrentChanged"/>, so the view stays put.</param>
    public void Start(string needle, int fromPage, SearchOptions options, bool showFirst = true)
    {
        Clear();
        if (string.IsNullOrWhiteSpace(needle)) return;

        Needle = needle;
        _fromPage = fromPage;
        _showFirst = showFirst;
        Running = true;
        var cancel = new CancellationTokenSource();
        _cancel = cancel;
        var pages = pageCount();
        ResultsChanged?.Invoke();
        _ = Task.Run(() => Work(needle, options, pages, cancel.Token));
    }

    private void Work(string needle, SearchOptions options, int pages, CancellationToken token)
    {
        try {
            for (var page = 0; page < pages && !token.IsCancellationRequested; ++page) {
                List<Quad[]> hits;
                try {
                    hits = document.Search(page, needle, options);
                } catch (EngineException) {
                    continue;   // one bad page shouldn't end the search
                }
                if (hits.Count == 0) continue;
                var found = page;
                post(() => AddPage(found, hits, token));
            }
        } catch (ObjectDisposedException) {
            return;   // the tab closed
        }
        post(() => Finished(token));
    }

    private void AddPage(int page, List<Quad[]> hits, CancellationToken token)
    {
        if (token.IsCancellationRequested) return;   // posted before the search was cleared or replaced
        var indexes = new List<int>();
        foreach (var quads in hits) {
            indexes.Add(_matches.Count);
            _matches.Add(new SearchMatch(page, quads));
        }
        _byPage[page] = indexes;
        ResultsChanged?.Invoke();
        // Jump to the first match at or after the page the user was on.
        if (CurrentIndex < 0 && page >= _fromPage) SetCurrent(indexes[0], _showFirst);
    }

    private void Finished(CancellationToken token)
    {
        if (token.IsCancellationRequested) return;
        Running = false;
        _cancel = null;
        if (CurrentIndex < 0 && _matches.Count > 0) SetCurrent(0, _showFirst);   // wrap around
        ResultsChanged?.Invoke();
    }

    private void SetCurrent(int index, bool show = true)
    {
        CurrentIndex = index;
        ResultsChanged?.Invoke();
        if (show) CurrentChanged?.Invoke();
    }

    public void Next()
    {
        if (_matches.Count > 0) SetCurrent((CurrentIndex + 1) % _matches.Count);
    }

    public void Previous()
    {
        if (_matches.Count > 0) SetCurrent(CurrentIndex > 0 ? CurrentIndex - 1 : _matches.Count - 1);
    }

    public void Clear()
    {
        _cancel?.Cancel();
        _cancel = null;
        Running = false;
        Needle = "";
        _matches.Clear();
        _byPage.Clear();
        CurrentIndex = -1;
        ResultsChanged?.Invoke();
    }

    public void Dispose() => _cancel?.Cancel();
}
