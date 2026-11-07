namespace Waddle.Engine;

/// <summary>A place in the document: a page, and how far down it the view starts.</summary>
public readonly record struct DocumentPosition(int Page, double Fraction);

/// <summary>Back and forward after jumps, like the Linux app's Alt+Left and Alt+Right.</summary>
public sealed class NavigationHistory
{
    private const int MaxEntries = 100;

    private readonly List<DocumentPosition> _back = [];
    private readonly List<DocumentPosition> _forward = [];

    public bool CanGoBack => _back.Count > 0;
    public bool CanGoForward => _forward.Count > 0;

    /// <summary>Call before a jump the user may want to come back from.</summary>
    public void Record(DocumentPosition current)
    {
        _back.Add(current);
        if (_back.Count > MaxEntries) _back.RemoveAt(0);
        _forward.Clear();
    }

    public DocumentPosition? GoBack(DocumentPosition current) => Move(_back, _forward, current);

    public DocumentPosition? GoForward(DocumentPosition current) => Move(_forward, _back, current);

    private static DocumentPosition? Move(List<DocumentPosition> from, List<DocumentPosition> to, DocumentPosition current)
    {
        if (from.Count == 0) return null;
        var target = from[^1];
        from.RemoveAt(from.Count - 1);
        to.Add(current);
        return target;
    }
}
