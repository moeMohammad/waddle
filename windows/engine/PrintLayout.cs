namespace Waddle.Engine;

/// <summary>Where a page goes on the paper (in DIPs) and the scale to render it at.</summary>
public readonly record struct PrintPagePlacement(ViewRect Destination, double RenderScale, float RenderDpi)
{
    public bool IsEmpty => Destination.Width <= 0 || Destination.Height <= 0 || RenderScale <= 0;
}

/// <summary>
/// Pure page-fitting and page-range maths for printing and print preview, so the tests can cover it
/// without opening the Windows print dialog.
/// </summary>
public static class PrintLayout
{
    public const double PointsPerInch = 72;
    public const double DipsPerInch = 96;
    public const double MaxPrintDpi = 300;     // finer printers need huge images for no visible gain
    public const double MaxPreviewDpi = 150;   // crisp in the preview pane without slowing down page flips
    public const int MaxRenderSide = 8192;     // caps huge poster sizes so a render never runs out of memory

    /// <summary>
    /// Fits and centres <paramref name="bounds"/> upright inside <paramref name="imageableRect"/>
    /// (falling back to <paramref name="pageSize"/> if the driver reported an empty printable area).
    /// </summary>
    public static PrintPagePlacement FitPage(PageBounds bounds, ViewRect imageableRect, Size pageSize,
                                             double printerDpi, double maxDpi)
    {
        var area = imageableRect.Width > 0 && imageableRect.Height > 0
            ? imageableRect
            : new ViewRect(0, 0, pageSize.Width, pageSize.Height);
        if (bounds.Width <= 0 || bounds.Height <= 0 || area.Width <= 0 || area.Height <= 0)
            return default;

        var pageWideDips = bounds.Width * (DipsPerInch / PointsPerInch);
        var pageHighDips = bounds.Height * (DipsPerInch / PointsPerInch);
        var fit = Math.Min(area.Width / pageWideDips, area.Height / pageHighDips);
        var destWidth = pageWideDips * fit;
        var destHeight = pageHighDips * fit;
        var destination = new ViewRect(
            area.X + (area.Width - destWidth) / 2,
            area.Y + (area.Height - destHeight) / 2,
            destWidth,
            destHeight);

        var dpi = printerDpi > 0 ? Math.Min(maxDpi, printerDpi) : maxDpi;
        var longSideDips = Math.Max(destWidth, destHeight);
        if (longSideDips * (dpi / DipsPerInch) > MaxRenderSide)
            dpi = MaxRenderSide * DipsPerInch / longSideDips;
        var scale = fit * (dpi / PointsPerInch);
        return new PrintPagePlacement(destination, scale, (float)dpi);
    }

    /// <summary>
    /// Expands 1-based inclusive <paramref name="ranges"/> into 0-based page indices.
    /// Empty or null <paramref name="ranges"/> means every page in order.
    /// </summary>
    public static int[] ResolvePages(int pageCount, IReadOnlyList<(int First, int Last)>? ranges)
    {
        if (pageCount <= 0) return [];
        if (ranges == null || ranges.Count == 0) {
            var all = new int[pageCount];
            for (var i = 0; i < pageCount; ++i) all[i] = i;
            return all;
        }

        var pages = new List<int>();
        foreach (var (first, last) in ranges) {
            if (first <= last) {
                var start = Math.Max(1, first);
                var end = Math.Min(pageCount, last);
                for (var p = start; p <= end; ++p) pages.Add(p - 1);
            } else {
                var start = Math.Min(pageCount, first);
                var end = Math.Max(1, last);
                for (var p = start; p >= end; --p) pages.Add(p - 1);
            }
        }
        return [.. pages];
    }
}
