using Waddle.Engine;

namespace Waddle.Tests;

public class PrintLayoutTests
{
    private const double Tolerance = 1e-4;

    [Fact]
    public void LetterPageFillsBorderlessLetterPaperAt300DpiCap()
    {
        var bounds = new PageBounds(0, 0, 612, 792);
        var paper = new Size(816, 1056);
        var imageable = new ViewRect(0, 0, 816, 1056);

        var placement = PrintLayout.FitPage(bounds, imageable, paper, printerDpi: 600, maxDpi: PrintLayout.MaxPrintDpi);

        Assert.False(placement.IsEmpty);
        Assert.Equal(0, placement.Destination.X, Tolerance);
        Assert.Equal(0, placement.Destination.Y, Tolerance);
        Assert.Equal(816, placement.Destination.Width, Tolerance);
        Assert.Equal(1056, placement.Destination.Height, Tolerance);
        Assert.Equal(300f, placement.RenderDpi);
        Assert.Equal(300.0 / 72.0, placement.RenderScale, Tolerance);
    }

    [Fact]
    public void CentresInsideHardwareMarginsAndKeepsAspectRatio()
    {
        var bounds = new PageBounds(10, 20, 410, 220);   // 400 x 200 pt (2:1 landscape)
        var imageable = new ViewRect(24, 36, 768, 984);

        var placement = PrintLayout.FitPage(bounds, imageable, new Size(816, 1056), printerDpi: 300, maxDpi: PrintLayout.MaxPreviewDpi);

        Assert.Equal(24, placement.Destination.X, Tolerance);
        Assert.Equal(768, placement.Destination.Width, Tolerance);
        Assert.Equal(384, placement.Destination.Height, Tolerance);
        Assert.Equal(36 + (984 - 384) / 2.0, placement.Destination.Y, Tolerance);
        Assert.Equal(150f, placement.RenderDpi);
    }

    [Fact]
    public void FallsBackToPageSizeWhenImageableRectIsEmpty()
    {
        var bounds = new PageBounds(0, 0, 612, 792);
        var placement = PrintLayout.FitPage(bounds, default, new Size(816, 1056), printerDpi: 0, maxDpi: PrintLayout.MaxPrintDpi);

        Assert.Equal(816, placement.Destination.Width, Tolerance);
        Assert.Equal(1056, placement.Destination.Height, Tolerance);
        Assert.Equal(300f, placement.RenderDpi);
    }

    [Fact]
    public void CapsHugePaperSizesToMaxRenderSide()
    {
        var bounds = new PageBounds(0, 0, 2592, 3456);   // 36 x 48 in poster
        var paper = new Size(3456, 4608);                // 36 x 48 in at 96 DIPs
        var placement = PrintLayout.FitPage(bounds, new ViewRect(0, 0, paper.Width, paper.Height), paper,
                                            printerDpi: 600, maxDpi: PrintLayout.MaxPrintDpi);

        var renderedLongSide = Math.Max(bounds.Width, bounds.Height) * placement.RenderScale;
        Assert.Equal(PrintLayout.MaxRenderSide, renderedLongSide, Tolerance);
    }

    [Fact]
    public void ResolvePagesReturnsAllWhenRangesEmpty()
    {
        Assert.Equal([0, 1, 2], PrintLayout.ResolvePages(3, null));
        Assert.Equal([0, 1, 2], PrintLayout.ResolvePages(3, []));
        Assert.Empty(PrintLayout.ResolvePages(0, null));
    }

    [Fact]
    public void ResolvePagesExpandsForwardReverseAndMultipleRanges()
    {
        Assert.Equal([0, 1, 2, 4], PrintLayout.ResolvePages(6, [(1, 3), (5, 5)]));
        Assert.Equal([3, 2, 1], PrintLayout.ResolvePages(5, [(4, 2)]));
        Assert.Equal([0, 1, 2], PrintLayout.ResolvePages(3, [(0, 10)]));
        Assert.Equal([2, 1], PrintLayout.ResolvePages(3, [(5, 2)]));
    }
}
