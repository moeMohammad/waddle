namespace Waddle.Engine;

/// <summary>
/// Which version of each page image is the newest one rendered. After an edit that image stays on screen
/// until the next one is ready, so the page doesn't blur. Only the newest is kept, or a few strokes of
/// the pen would push every other page out of the cache. Use it from one thread only.
/// </summary>
public sealed class ImageVersions
{
    private const int MaxImages = 2000;   // far more than any cache holds; the rest is from zooms that are long gone

    private readonly Dictionary<RenderRequest, long> _newest = [];

    private static RenderRequest Key(RenderRequest request) => request with { Version = 0 };

    /// <summary>The same image in the newest version there is, or null if none was ever added.</summary>
    public RenderRequest? Newest(RenderRequest request) =>
        _newest.TryGetValue(Key(request), out var version) ? request with { Version = version } : null;

    /// <summary>Call for each finished render. They can finish in any order.</summary>
    /// <param name="outdated">The image that this one replaces, if there is one.</param>
    /// <returns>False if a newer one is already there, so this one is no use.</returns>
    public bool Add(RenderRequest request, out RenderRequest? outdated)
    {
        outdated = Newest(request);
        if (outdated?.Version > request.Version) return false;
        if (outdated == request) outdated = null;
        if (_newest.Count >= MaxImages) _newest.Clear();
        _newest[Key(request)] = request.Version;
        return true;
    }
}
