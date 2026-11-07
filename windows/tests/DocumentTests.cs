using Waddle.Engine;

namespace Waddle.Tests;

public class DocumentTests : IDisposable
{
    private const double OnePixelPerPoint = 1;

    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private PdfDocument OpenSample((int, int)[]? pages = null, string? title = null, string name = "sample.pdf") =>
        PdfDocument.Open(_folder.Write(name, TestPdf.Create(pages ?? [(400, 300)], title)));

    private static RenderRequest Request(PdfDocument document, int page = 0, double scale = OnePixelPerPoint,
                                         int rotation = 0, bool dark = false, PixelRect tile = default) =>
        new(document.Uid, page, document.GetPageBounds(page), scale, rotation, dark, tile);

    private static (byte Blue, byte Green, byte Red, byte Alpha) Pixel(RenderedImage image, int x, int y)
    {
        var i = (y * image.Width + x) * 4;
        return (image.Pixels[i], image.Pixels[i + 1], image.Pixels[i + 2], image.Pixels[i + 3]);
    }

    [Fact]
    public void OpensAndMeasures()
    {
        using var document = OpenSample([(400, 300), (612, 792)], "A title");

        Assert.Equal(2, document.PageCount);
        Assert.Equal(new PageBounds(0, 0, 400, 300), document.GetPageBounds(0));
        Assert.Equal(new PageBounds(0, 0, 612, 792), document.GetPageBounds(1));
        Assert.Equal("A title", document.Title);
        Assert.True(document.IsPdf);
        Assert.False(document.NeedsPassword);
    }

    [Fact]
    public void TitleIsEmptyWhenTheDocumentHasNone()
    {
        using var document = OpenSample();
        Assert.Equal("", document.Title);
    }

    [Fact]
    public void OpensPathsOutsideTheSystemCodePage()
    {
        using var document = OpenSample(name: "Wäddle 日本語 🐧.pdf");
        Assert.Equal(1, document.PageCount);
    }

    [Fact]
    public void MissingFileGivesAMessage()
    {
        var error = Assert.Throws<EngineException>(() => PdfDocument.Open(Path.Combine(_folder.Path, "missing.pdf")));
        Assert.NotEmpty(error.Message);
    }

    [Fact]
    public void BrokenFileGivesAMessage()
    {
        var path = _folder.Write("broken.pdf", "this is not a pdf"u8.ToArray());
        var error = Assert.Throws<EngineException>(() => {
            using var document = PdfDocument.Open(path);
            _ = document.PageCount;
        });
        Assert.NotEmpty(error.Message);
    }

    [Fact]
    public void EncryptedDocumentNeedsItsPassword()
    {
        var path = _folder.Write("locked.pdf", TestPdf.Create([(400, 300)], userPassword: "secret"));
        using var document = PdfDocument.Open(path);

        Assert.True(document.NeedsPassword);
        Assert.False(document.Authenticate("wrong"));
        Assert.True(document.Authenticate("secret"));

        var image = document.Render(Request(document));
        Assert.Equal((0, 0, 255, 255), Pixel(image, TestPdf.SquareX + 10, 300 - TestPdf.SquareY - 10));
    }

    [Fact]
    public void RendersOpaqueBgraWithTheOriginAtTheTop()
    {
        using var document = OpenSample();
        var image = document.Render(Request(document));

        Assert.Equal(400, image.Width);
        Assert.Equal(300, image.Height);
        Assert.Equal(400 * 300 * 4, image.Pixels.Length);
        Assert.Equal((255, 255, 255, 255), Pixel(image, 5, 5));
        Assert.Equal((0, 0, 255, 255), Pixel(image, TestPdf.SquareX + 10, 300 - TestPdf.SquareY - 10));
    }

    [Fact]
    public void ScaleChangesThePixelSize()
    {
        using var document = OpenSample();
        var image = document.Render(Request(document, scale: 2.5));
        Assert.Equal((1000, 750), (image.Width, image.Height));
    }

    [Fact]
    public void RotationTurnsThePage()
    {
        using var document = OpenSample();
        var image = document.Render(Request(document, rotation: 90));

        Assert.Equal((300, 400), (image.Width, image.Height));
        // Clockwise: the bottom left corner of the page moves to the top left.
        Assert.Equal((0, 0, 255, 255), Pixel(image, TestPdf.SquareY + 10, TestPdf.SquareX + 10));
    }

    [Fact]
    public void DarkPagesInvertLightness()
    {
        using var document = OpenSample();
        var image = document.Render(Request(document, dark: true));

        var (blue, green, red, alpha) = Pixel(image, 5, 5);
        Assert.True(blue < 16 && green < 16 && red < 16, $"The background is {red},{green},{blue}");
        Assert.Equal(255, alpha);
    }

    [Fact]
    public void TileMatchesThatPartOfTheWholePage()
    {
        using var document = OpenSample();
        var whole = document.Render(Request(document, scale: 2));
        var tile = new PixelRect(100, 150, 300, 200);
        var part = document.Render(Request(document, scale: 2, tile: tile));

        Assert.Equal((300, 200), (part.Width, part.Height));
        for (var y = 0; y < part.Height; y += 7)
            for (var x = 0; x < part.Width; x += 7)
                Assert.Equal(Pixel(whole, tile.X + x, tile.Y + y), Pixel(part, x, y));
    }

    [Fact]
    public void TileIsClippedAtThePageEdge()
    {
        using var document = OpenSample();
        var part = document.Render(Request(document, tile: new PixelRect(350, 250, 1024, 1024)));
        Assert.Equal((50, 50), (part.Width, part.Height));
    }

    [Fact]
    public void ParallelRendersGiveTheSamePixels()
    {
        using var document = OpenSample([(400, 300), (500, 400), (300, 300)]);
        var expected = Enumerable.Range(0, 3).Select(page => document.Render(Request(document, page)).Pixels).ToArray();

        Parallel.For(0, 64, new ParallelOptions { MaxDegreeOfParallelism = 8 }, i => {
            var page = i % 3;
            Assert.Equal(expected[page], document.Render(Request(document, page)).Pixels);
        });
    }

    [Fact]
    public void ManyPagesAreMoreThanTheDisplayListCache()
    {
        var pages = Enumerable.Repeat((200, 200), 100).ToArray();
        using var document = OpenSample(pages);
        for (var page = 0; page < pages.Length; ++page) Assert.NotNull(document.Render(Request(document, page)));
    }

    [Fact]
    public void BadPageGivesAnErrorInsteadOfCrashing()
    {
        using var document = OpenSample();
        var request = Request(document) with { Page = 99 };
        Assert.Throws<EngineException>(() => document.Render(request));
    }

    [Fact]
    public void DisposedDocumentRefusesCalls()
    {
        var document = OpenSample();
        var request = Request(document);
        document.Dispose();
        Assert.Throws<ObjectDisposedException>(() => document.Render(request));
    }

    [Fact]
    public async Task ClosingWhileRenderingIsSafe()
    {
        var document = OpenSample();
        var request = Request(document, scale: 3);
        var workers = Enumerable.Range(0, 4).Select(_ => Task.Run(() => {
            while (true) {
                try {
                    document.Render(request);
                } catch (ObjectDisposedException) {
                    return;
                }
            }
        })).ToArray();

        await Task.Delay(50);
        document.Dispose();
        await Task.WhenAll(workers).WaitAsync(TimeSpan.FromSeconds(30));
    }

    [Fact]
    public void UidsAreNeverReused()
    {
        long first;
        using (var document = OpenSample()) first = document.Uid;
        using var second = OpenSample(name: "second.pdf");
        Assert.NotEqual(first, second.Uid);
    }
}
