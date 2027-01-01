using Waddle.Engine;

namespace Waddle.Tests;

public class PageLayoutTests
{
    private static readonly PageBounds s_letter = new(0, 0, 612, 792);
    private static readonly PageBounds s_landscape = new(0, 0, 792, 612);

    private static PageBounds[] Letters(int count) => Enumerable.Repeat(s_letter, count).ToArray();

    [Fact]
    public void ZoomOfOneShowsAPointAsFourThirdsOfADip()
    {
        var layout = PageLayout.Compute(Letters(1), 1, 0, twoPage: false);
        Assert.Equal(816, layout[0].Width);
        Assert.Equal(1056, layout[0].Height);
    }

    [Fact]
    public void PagesStackWithMarginsAndGaps()
    {
        var layout = PageLayout.Compute(Letters(3), 1, 0, twoPage: false);

        Assert.Equal(PageLayout.Margin, layout[0].Y);
        Assert.Equal(PageLayout.Margin, layout[0].X);
        Assert.Equal(layout[0].Bottom + PageLayout.Gap, layout[1].Y);
        Assert.Equal(layout[1].Bottom + PageLayout.Gap, layout[2].Y);
        Assert.Equal(layout[2].Bottom + PageLayout.Margin, layout.ContentHeight);
        Assert.Equal(816 + 2 * PageLayout.Margin, layout.ContentWidth);
    }

    [Fact]
    public void NarrowerPagesAreCentred()
    {
        var layout = PageLayout.Compute([s_landscape, s_letter], 1, 0, twoPage: false);
        Assert.Equal(layout[0].X + (layout[0].Width - layout[1].Width) / 2, layout[1].X);
    }

    [Fact]
    public void RotationSwapsWidthAndHeight()
    {
        var layout = PageLayout.Compute(Letters(1), 1, 90, twoPage: false);
        Assert.Equal((1056, 816), (layout[0].Width, layout[0].Height));
    }

    [Fact]
    public void TwoPagesSitSideBySide()
    {
        var layout = PageLayout.Compute(Letters(3), 1, 0, twoPage: true);

        Assert.Equal(layout[0].Y, layout[1].Y);
        Assert.Equal(layout[0].Right + PageLayout.Gap, layout[1].X);
        Assert.True(layout[2].Y > layout[0].Bottom);
        Assert.Equal(2 * 816 + PageLayout.Gap + 2 * PageLayout.Margin, layout.ContentWidth);
    }

    [Fact]
    public void DragsCrossTheMiddleOfEachGap()
    {
        var layout = PageLayout.Compute([s_letter, s_landscape, s_letter], 1, 0, twoPage: true);
        var gutter = layout[0].Right + PageLayout.Gap / 2;
        var gap = layout[0].Bottom + PageLayout.Gap / 2;
        Assert.Equal(0, layout.NearestPage(gutter - 1, gap - 1));
        Assert.Equal(1, layout.NearestPage(gutter + 1, gap - 1));
        Assert.Equal(2, layout.NearestPage(gutter + 1, gap + 1));
        Assert.Equal(2, layout.NearestPage(layout.ContentWidth, layout.ContentHeight));
    }

    [Fact]
    public void FitWidthFillsTheViewport()
    {
        var zoom = PageLayout.FitZoom(Letters(2), ZoomMode.FitWidth, 0, false, 840, 600, 0);
        Assert.Equal((840 - 2 * PageLayout.Margin) / 816, zoom, 6);
    }

    [Fact]
    public void FitPageUsesTheTighterSide()
    {
        var zoom = PageLayout.FitZoom(Letters(1), ZoomMode.FitPage, 0, false, 2000, 1080, 0);
        Assert.Equal((1080 - 2 * PageLayout.Margin) / 1056, zoom, 6);
    }

    [Fact]
    public void FitPageUsesTheCurrentPage()
    {
        PageBounds[] pages = [s_letter, new(0, 0, 306, 396)];
        var first = PageLayout.FitZoom(pages, ZoomMode.FitPage, 0, false, 800, 800, 0);
        var second = PageLayout.FitZoom(pages, ZoomMode.FitPage, 0, false, 800, 800, 1);
        Assert.Equal(2 * first, second, 6);   // half the size in both directions
    }

    [Fact]
    public void FitZoomStaysWithinTheLimits()
    {
        PageBounds[] tiny = [new(0, 0, 1, 1)];
        Assert.Equal(PageLayout.MaxZoom, PageLayout.FitZoom(tiny, ZoomMode.FitWidth, 0, false, 4000, 3000, 0));
        PageBounds[] huge = [new(0, 0, 100000, 100000)];
        Assert.Equal(PageLayout.MinZoom, PageLayout.FitZoom(huge, ZoomMode.FitWidth, 0, false, 800, 600, 0));
    }

    [Fact]
    public void FirstPageAtFindsTheRow()
    {
        var layout = PageLayout.Compute(Letters(4), 1, 0, twoPage: false);

        Assert.Equal(0, layout.FirstPageAt(0));
        Assert.Equal(0, layout.FirstPageAt(layout[0].Bottom));
        Assert.Equal(1, layout.FirstPageAt(layout[0].Bottom + 1));
        Assert.Equal(3, layout.FirstPageAt(layout.ContentHeight + 100));
    }

    [Fact]
    public void FirstPageAtStartsTwoPageRowsOnTheLeft()
    {
        var layout = PageLayout.Compute(Letters(4), 1, 0, twoPage: true);
        Assert.Equal(2, layout.FirstPageAt(layout[3].Y + 10));
    }

    [Fact]
    public void VisibleRangeCoversEveryOverlappingPage()
    {
        var layout = PageLayout.Compute(Letters(10), 1, 0, twoPage: false);

        Assert.Equal((0, 0), layout.VisibleRange(0, 500));
        Assert.Equal((0, 1), layout.VisibleRange(1000, 1200));
        Assert.Equal((1, 3), layout.VisibleRange(layout[1].Y, layout[3].Y + 1));
    }

    [Fact]
    public void VisibleRangeWithUnevenTwoPageRows()
    {
        var layout = PageLayout.Compute([s_letter, s_landscape, s_letter, s_landscape], 1, 0, twoPage: true);
        Assert.Equal((2, 3), layout.VisibleRange(layout[2].Y + 1, layout[2].Y + 2));
        // Below the short landscape page, but still beside the letter page.
        Assert.Equal((0, 1), layout.VisibleRange(900, 1000));
    }

    [Fact]
    public void GrowingFromATinyViewportStaysOnTheFirstPage()
    {
        // A new tab is laid out at a few DIPs tall before it gets its real size.
        var pages = Letters(6);
        var tiny = new Size(1500, 24);
        var full = new Size(1500, 900);
        var before = PageLayout.Compute(pages, 1, 0, twoPage: false);

        var scroll = before.KeepPosition(before, tiny, (0, 0), full);

        Assert.Equal(0, scroll.Y);
    }

    [Theory]
    [InlineData(20, 5)]   // pages were added
    [InlineData(3, 2)]    // the page is gone
    public void ChangingTheNumberOfPagesKeepsTheSpot(int count, int page)
    {
        var viewport = new Size(1000, 800);
        var before = PageLayout.Compute(Letters(10), 1, 0, twoPage: false);
        var after = PageLayout.Compute(Letters(count), 1, 0, twoPage: false);

        var scroll = after.KeepPosition(before, viewport, (0, before[5].Y + 100), viewport);

        Assert.Equal(after[page].Y + 100, scroll.Y, 6);
    }

    [Fact]
    public void ZoomingAtTheCursorKeepsTheSpotUnderIt()
    {
        var pages = Letters(6);
        var viewport = new Size(1000, 800);
        var before = PageLayout.Compute(pages, 1, 0, twoPage: false);
        var after = PageLayout.Compute(pages, 1.5, 0, twoPage: false);
        (double X, double Y) scroll = (0, 1500);
        (double X, double Y) cursor = (400, 300);

        var kept = after.KeepPosition(before, viewport, scroll, viewport, cursor);

        var page = before.FirstPageAt(cursor.Y + scroll.Y);
        var fraction = (cursor.Y + scroll.Y - before[page].Y) / before[page].Height;
        Assert.Equal(fraction, (cursor.Y + kept.Y - after[page].Y) / after[page].Height, 6);
        // The centred 816 DIP page starts at 92, so the cursor is 308 into it. Zoomed that is 462, plus the margin of 12.
        Assert.Equal(462 + 12 - 400, kept.X, 6);
    }

    [Fact]
    public void ResizingKeepsTheMiddleOfTheView()
    {
        var pages = Letters(6);
        var before = PageLayout.Compute(pages, 1, 0, twoPage: false);
        (double X, double Y) scroll = (0, 2000);

        var kept = before.KeepPosition(before, new Size(1000, 800), scroll, new Size(1000, 600));

        Assert.Equal(scroll.Y + 100, kept.Y, 6);
    }

    [Fact]
    public void ScrollStopsAtTheEndOfTheContent()
    {
        var layout = PageLayout.Compute(Letters(2), 1, 0, twoPage: false);
        var viewport = new Size(500, 600);

        Assert.Equal(0, layout.ClampScroll((-50, -50), viewport).Y);
        Assert.Equal(layout.ContentHeight - 600, layout.ClampScroll((0, 1e9), viewport).Y);
        Assert.Equal(0, layout.ClampScroll((5000, 0), new Size(5000, 600)).X);
    }

    [Fact]
    public void SmallContentIsCentredInTheViewport()
    {
        var layout = PageLayout.Compute(Letters(1), 0.5, 0, twoPage: false);
        var offset = layout.ContentOffset(new Size(layout.ContentWidth + 100, layout.ContentHeight + 40));

        Assert.Equal((50, 20), offset);
        Assert.Equal((0, 0), layout.ContentOffset(new Size(10, 10)));
    }

    [Fact]
    public void ZoomStepsMoveToTheNextPreset()
    {
        Assert.Equal(1.1, PageLayout.NextZoomStep(1));
        Assert.Equal(0.9, PageLayout.PreviousZoomStep(1));
        Assert.Equal(1.25, PageLayout.NextZoomStep(1.13));
        Assert.Equal(PageLayout.MaxZoom, PageLayout.NextZoomStep(PageLayout.MaxZoom));
        Assert.Equal(PageLayout.MinZoom, PageLayout.PreviousZoomStep(PageLayout.MinZoom));
    }
}
