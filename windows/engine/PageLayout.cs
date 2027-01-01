namespace Waddle.Engine;

public enum ZoomMode
{
    FitWidth,
    FitPage,
    Custom,
}

/// <summary>A viewport size in DIPs.</summary>
public readonly record struct Size(double Width, double Height);

/// <summary>A rectangle in DIPs, in content coordinates (the top left of the scrollable area is 0,0).</summary>
public readonly record struct ViewRect(double X, double Y, double Width, double Height)
{
    public double Right => X + Width;
    public double Bottom => Y + Height;
}

/// <summary>
/// Where every page sits in the scrollable area. This follows DocumentView::relayout in the Linux
/// app, with the same margins and zoom limits. Pure maths, so the tests can check it.
/// </summary>
public sealed class PageLayout
{
    public const double Margin = 12;
    public const double Gap = 12;
    public const double MinZoom = 0.1;
    public const double MaxZoom = 8;
    public const double DipsPerPoint = 96.0 / 72.0;

    private static readonly double[] s_zoomSteps =
        [0.1, 0.25, 0.33, 0.5, 0.67, 0.75, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0];

    private readonly ViewRect[] _rects;
    private readonly double[] _rowBottoms;   // binary searches use these: in two-page view, page bottoms aren't sorted

    private PageLayout(ViewRect[] rects, double[] rowBottoms, double contentWidth, double contentHeight)
    {
        _rects = rects;
        _rowBottoms = rowBottoms;
        ContentWidth = contentWidth;
        ContentHeight = contentHeight;
    }

    public double ContentWidth { get; }
    public double ContentHeight { get; }
    public int PageCount => _rects.Length;

    public ViewRect this[int page] => _rects[page];

    public static (double Width, double Height) RotatedSize(PageBounds bounds, int rotation) =>
        rotation is 90 or 270 ? (bounds.Height, bounds.Width) : (bounds.Width, bounds.Height);

    public static double FitZoom(IReadOnlyList<PageBounds> pages, ZoomMode mode, int rotation, bool twoPage,
                                 double viewportWidth, double viewportHeight, int currentPage)
    {
        var perRow = twoPage ? 2 : 1;
        var availableWidth = Math.Max(50, viewportWidth - 2 * Margin - (perRow - 1) * Gap);

        var widest = 0.0;
        for (var row = 0; row < pages.Count; row += perRow)
            widest = Math.Max(widest, RowSize(pages, row, perRow, rotation).Width);
        var zoom = availableWidth / (widest * DipsPerPoint);

        if (mode == ZoomMode.FitPage) {
            var size = RowSize(pages, currentPage - currentPage % perRow, perRow, rotation);
            var availableHeight = Math.Max(50, viewportHeight - 2 * Margin);
            zoom = Math.Min(availableWidth / (size.Width * DipsPerPoint), availableHeight / (size.Height * DipsPerPoint));
        }
        return Math.Clamp(zoom, MinZoom, MaxZoom);
    }

    private static (double Width, double Height) RowSize(IReadOnlyList<PageBounds> pages, int row, int perRow, int rotation)
    {
        double width = 0, height = 0;
        for (var i = row; i < Math.Min(row + perRow, pages.Count); ++i) {
            var size = RotatedSize(pages[i], rotation);
            width += size.Width;
            height = Math.Max(height, size.Height);
        }
        return (width, height);
    }

    public static PageLayout Compute(IReadOnlyList<PageBounds> pages, double zoom, int rotation, bool twoPage)
    {
        var count = pages.Count;
        var perRow = twoPage ? 2 : 1;
        var scale = zoom * DipsPerPoint;
        var rects = new ViewRect[count];
        var rowBottoms = new double[count];

        var y = Margin;
        var widest = 0.0;
        for (var row = 0; row < count; row += perRow) {
            var end = Math.Min(row + perRow, count);
            double x = 0, rowHeight = 0;
            for (var i = row; i < end; ++i) {
                var (width, height) = RotatedSize(pages[i], rotation);
                width = Math.Round(width * scale);
                height = Math.Round(height * scale);
                rects[i] = new ViewRect(x, y, width, height);
                x += width + Gap;
                rowHeight = Math.Max(rowHeight, height);
            }
            for (var i = row; i < end; ++i) rowBottoms[i] = y + rowHeight;
            y += rowHeight + Gap;
            widest = Math.Max(widest, x - Gap);
        }

        // Centre each row in the widest one.
        for (var row = 0; row < count; row += perRow) {
            var last = Math.Min(row + perRow, count) - 1;
            var shift = Margin + Math.Round((widest - rects[last].Right) / 2);
            for (var i = row; i <= last; ++i) rects[i] = rects[i] with { X = rects[i].X + shift };
        }

        return new PageLayout(rects, rowBottoms, widest + 2 * Margin, y - Gap + Margin);
    }

    /// <summary>The first page whose row reaches below <paramref name="y"/>.</summary>
    public int FirstPageAt(double y)
    {
        var low = 0;
        var high = _rowBottoms.Length - 1;
        while (low < high) {
            var middle = (low + high) / 2;
            if (_rowBottoms[middle] < y) low = middle + 1;
            else high = middle;
        }
        // Step back to the start of the row.
        while (low > 0 && _rowBottoms[low - 1] == _rowBottoms[low]) --low;
        return low;
    }

    /// <summary>For a drag in the margins, split each gap halfway between the pages.</summary>
    public int NearestPage(double x, double y)
    {
        var page = FirstPageAt(y - Gap / 2);
        if (page + 1 < PageCount && _rects[page + 1].Y == _rects[page].Y && x > _rects[page].Right + Gap / 2)
            ++page;
        return page;
    }

    /// <summary>The pages that overlap the vertical range, as first and last index.</summary>
    public (int First, int Last) VisibleRange(double top, double bottom)
    {
        var first = FirstPageAt(top);
        var last = first;
        while (last + 1 < PageCount && _rects[last + 1].Y < bottom) ++last;
        return (first, last);
    }

    /// <summary>The page shown most in the middle of the view, for the page indicator.</summary>
    public int PageAtCentre(double top, double height) => FirstPageAt(top + height / 2 - Gap / 2);

    /// <summary>Content smaller than the viewport is centred in it.</summary>
    public (double X, double Y) ContentOffset(Size viewport) =>
        (Math.Max(0, (viewport.Width - ContentWidth) / 2), Math.Max(0, (viewport.Height - ContentHeight) / 2));

    /// <summary>
    /// The scroll position that keeps the same spot of the same page under <paramref name="anchor"/>
    /// after the zoom, the viewport or the pages change. Without an anchor that is the middle of the viewport,
    /// which is measured in each viewport separately because they can differ a lot.
    /// </summary>
    public (double X, double Y) KeepPosition(PageLayout before, Size viewportBefore, (double X, double Y) scroll,
                                             Size viewport, (double X, double Y)? anchor = null)
    {
        var offsetBefore = before.ContentOffset(viewportBefore);
        var spot = anchor ?? (viewportBefore.Width / 2, viewportBefore.Height / 2);
        var contentX = spot.X + scroll.X - offsetBefore.X;
        var contentY = spot.Y + scroll.Y - offsetBefore.Y;
        var page = before.FirstPageAt(contentY);
        var rectBefore = before[page];
        var fractionX = (contentX - rectBefore.X) / rectBefore.Width;
        var fractionY = (contentY - rectBefore.Y) / rectBefore.Height;

        var rect = this[Math.Min(page, PageCount - 1)];   // a reloaded file can have fewer pages
        var offset = ContentOffset(viewport);
        var target = anchor ?? (viewport.Width / 2, viewport.Height / 2);
        return ClampScroll((rect.X + fractionX * rect.Width - target.X + offset.X,
                            rect.Y + fractionY * rect.Height - target.Y + offset.Y), viewport);
    }

    public (double X, double Y) ClampScroll((double X, double Y) scroll, Size viewport) =>
        (Math.Clamp(scroll.X, 0, Math.Max(0, ContentWidth - viewport.Width)),
         Math.Clamp(scroll.Y, 0, Math.Max(0, ContentHeight - viewport.Height)));

    public static double NextZoomStep(double zoom) =>
        s_zoomSteps.Where(step => step > zoom + 0.01).DefaultIfEmpty(MaxZoom).First();

    public static double PreviousZoomStep(double zoom) =>
        s_zoomSteps.Where(step => step < zoom - 0.01).DefaultIfEmpty(MinZoom).Last();
}
