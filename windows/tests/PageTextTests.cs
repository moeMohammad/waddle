using System.Text;
using Waddle.Engine;

namespace Waddle.Tests;

/// <summary>Selecting and marking by what the page shows, whatever order the file draws it in.</summary>
public class PageTextTests : IDisposable
{
    private const double CharWidth = 6;   // Courier at 10 points

    private static readonly string[] s_words = ["alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel"];

    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private PdfDocument Open(byte[] pdf)
    {
        var document = PdfDocument.Open(_folder.Write($"{Guid.NewGuid()}.pdf", pdf));
        document.FinishOpen();
        return document;
    }

    private static string Word(int row, int k) => $"{s_words[(row * 3 + k * (row % 2 != 0 ? 5 : 1)) % 8]}{row}";
    private static string Line(int row) => string.Join(' ', Enumerable.Range(0, 4).Select(k => Word(row, k)));

    /// <param name="y">From the top of the page.</param>
    private static string Draw(FormattableString x, double y, string text) =>
        FormattableString.Invariant($"BT /F 10 Tf {FormattableString.Invariant(x)} {800 - y} Td ({text}) Tj ET\n");

    private static string Shuffled()
    {
        var content = new StringBuilder();
        for (var i = 0; i < 20; ++i) content.Append(Draw($"50", 100 + 14 * (i * 7 % 20), Line(i * 7 % 20)));
        return content.ToString();
    }

    private static string WordsInAnyOrder()
    {
        var pieces = new List<string>();
        for (var row = 0; row < 20; ++row) {
            var x = 50.0;
            for (var k = 0; k < 4; ++k) {
                pieces.Add(Draw($"{x}", 100 + 14 * row, Word(row, k)));
                x += (Word(row, k).Length + 1) * CharWidth;
            }
        }
        return string.Concat(Enumerable.Range(0, 80).Select(i => pieces[i * 37 % 80]));
    }

    private static string RowByRow() => string.Concat(Enumerable.Range(0, 20).Select(
        row => Draw($"50", 100 + 14 * row, Line(row)) + Draw($"300", 100 + 14 * row, "right " + Line(row))));

    private static string ColumnByColumn() =>
        string.Concat(Enumerable.Range(0, 20).Select(row => Draw($"50", 100 + 14 * row, Line(row)))) +
        string.Concat(Enumerable.Range(0, 20).Select(row => Draw($"300", 97 + 14 * row, "right " + Line(row))));

    public static TheoryData<string, string, string, float[], string> Drags()
    {
        const string page = "0 0 600 800";
        var threeLines = $"{Line(3)}\n{Line(4)}\n{Line(5)}";
        return new() {
            { "lines in any order", Shuffled(), page, [45, 139, 400, 167], threeLines },
            { "upwards", Shuffled(), page, [400, 167, 45, 139], threeLines },
            { "words in any order", WordsInAnyOrder(), page, [45, 139, 400, 167], threeLines },
            { "columns drawn row by row", RowByRow(), page, [45, 139, 260, 167], threeLines },
            { "end beside the column", ColumnByColumn(), page, [45, 139, 283, 167], threeLines },
            { "along one row", RowByRow(), page, [45, 139, 560, 139], $"{Line(3)} right {Line(3)}" },
            // MuPDF leaves out letters that are narrower than a point.
            { "tiny page", "0.1 0 0 0.1 0 0 cm\n" + Shuffled(), "0 0 60 80", [4.5f, 13.9f, 40, 16.7f], threeLines },
        };
    }

    [Theory]
    [MemberData(nameof(Drags))]
    public void ADragGetsTheTextItCovers(string name, string content, string mediaBox, float[] drag, string expected)
    {
        using var document = Open(TestPdf.CreateWithContent(content, mediaBox, "Courier"));
        var (from, to) = (new PagePoint(drag[0], drag[1]), new PagePoint(drag[2], drag[3]));

        Assert.True(expected == document.CopySelection(0, from, to), name);
        var quads = document.HighlightSelection(0, from, to);
        // One per line, or per column. With every letter as wide, gaps between words can look like one between columns.
        if (name != "words in any order") Assert.Equal(name == "along one row" ? 2 : expected.Split('\n').Length, quads.Length);
        var size = Math.Abs(from.Y - to.Y) < 1 ? 10 : Math.Abs(from.Y - to.Y) / 2.8;
        Assert.All(quads, quad => {
            Assert.True(quad.Bounds.Y0 > Math.Min(from.Y, to.Y) - size && quad.Bounds.Y1 < Math.Max(from.Y, to.Y) + size);
            Assert.InRange(quad.Bounds.Height, size * 0.8, size * 1.6);
        });

        // The export and the sidebar find the same text again.
        document.AddMarkup(0, MarkupKind.Highlight, quads, new RgbColor(1, 1, 0));
        Assert.Equal(expected, document.GetAnnotations(0, withText: true).Single().Quoted);
    }

    [Fact]
    public void AllTextComesInReadingOrder()
    {
        using var document = Open(TestPdf.CreateWithContent(Shuffled(), font: "Courier"));
        var (text, quads) = document.GetPageText(0);
        Assert.Equal(string.Join('\n', Enumerable.Range(0, 20).Select(Line)), text);
        Assert.Equal(20, quads.Length);
    }

    [Fact]
    public void ADragCanCrossPagesInEitherDirectionAndComeBack()
    {
        using var document = Open(TestPdf.CreateWithText(["Skip", "First"], ["Middle", "More"], [], ["Last", "Skip"]));
        var start = new PagePoint(71, TestPdf.LineY(1));
        var end = new PagePoint(130, TestPdf.LineY(0));
        const string expected = "First\nMiddle\nMore\nLast";
        var forward = new TextSelection(document, 0, start);
        forward.Extend(3, end);
        Assert.Equal(expected, forward.Text());
        Assert.Equal(3, forward.Parts.Count);
        Assert.Empty(forward.QuadsOn(2));
        var middle = forward.QuadsOn(1);
        forward.Extend(3, new PagePoint(120, 20));   // above the first line
        Assert.Same(middle, forward.QuadsOn(1));
        Assert.Equal("First\nMiddle\nMore", forward.Text());
        forward.Extend(0, new PagePoint(130, start.Y));
        Assert.Single(forward.Parts);
        Assert.Equal("First", forward.Text());

        var backward = new TextSelection(document, 3, end);
        backward.Extend(0, start);
        Assert.Equal(expected, backward.Text());
        backward.Extend(0, new PagePoint(71, 780));   // below the last line
        Assert.Equal("Middle\nMore\nLast", backward.Text());
        Assert.Equal("Skip\nFirst", TextSelection.WholePage(document, 0).Text());
    }

    [Fact]
    public void CrossingBothOuterMarginsIncludesAllTextRegardlessOfX()
    {
        using var document = Open(TestPdf.CreateWithText(["First", "Second"], ["Third", "Fourth"]));
        var selection = new TextSelection(document, 0, new PagePoint(400, 10));
        selection.Extend(1, new PagePoint(10, 770));
        Assert.Equal("First\nSecond\nThird\nFourth", selection.Text());

        var beside = new TextSelection(document, 0, new PagePoint(400, TestPdf.LineY(0)));
        beside.Extend(1, new PagePoint(10, TestPdf.LineY(1)));
        Assert.Equal("Second\nThird", beside.Text());
    }

    [Fact]
    public void AWholePageCanExceedTheInitialQuadBuffer()
    {
        var content = string.Concat(Enumerable.Range(0, 150).Select(i => Draw($"50", 20 + 15 * i, "Line")));
        using var document = Open(TestPdf.CreateWithContent(content, "0 -1600 600 800"));
        Assert.Equal(150, document.HighlightSelection(0, null, null).Length);
    }

    [Theory]
    [InlineData(MarkupKind.Highlight, AnnotationType.Highlight)]
    [InlineData(MarkupKind.Underline, AnnotationType.Underline)]
    [InlineData(MarkupKind.StrikeOut, AnnotationType.StrikeOut)]
    public void MarkingSeveralPagesIsOneEdit(MarkupKind kind, int type)
    {
        using var document = Open(TestPdf.CreateWithText(["Before", "ABC"], ["Middle", "More"], ["XYZ", "After"]));
        var selection = new TextSelection(document, 2, new PagePoint(96, TestPdf.LineY(0)));
        selection.Extend(0, new PagePoint(84, TestPdf.LineY(1)));
        string[] expected = ["BC", "Middle\nMore", "XY"];
        Assert.Equal(string.Join('\n', expected), selection.Text());

        void Check(PdfDocument doc)
        {
            for (var page = 0; page < expected.Length; ++page) {
                var mark = Assert.Single(doc.GetAnnotations(page, withText: true));
                Assert.Equal(type, mark.Type);
                Assert.Equal(expected[page], mark.Quoted);
            }
        }

        document.AddMarkup(selection.Parts, kind, new RgbColor(1, 1, 0));
        Check(document);
        document.Undo();
        Assert.False(document.CanUndo);
        for (var i = 0; i < expected.Length; ++i) Assert.Empty(document.GetAnnotations(i));
        document.Redo();
        Check(document);
        document.Save();
        using var reopened = PdfDocument.Open(document.Path);
        reopened.FinishOpen();
        Check(reopened);
    }

    [Fact]
    public void AFailedMarkupLeavesNoPartialEdit()
    {
        using var document = Open(TestPdf.CreateWithText(["One"]));
        var quads = document.GetPageText(0).Quads;
        var parts = new Dictionary<int, Quad[]> { [0] = quads, [99] = quads };
        Assert.Throws<EngineException>(() => document.AddMarkup(parts, MarkupKind.Highlight, new RgbColor(1, 1, 0)));
        Assert.Empty(document.GetAnnotations(0));
        Assert.False(document.CanUndo);
    }

    private const double ScanScale = 200 / 72.0;

    /// <summary>Two columns at 200 dpi, turned by 0.6 degrees as a scanner might.</summary>
    private byte[] Scan(int turn)
    {
        var content = new StringBuilder("0.99994515 -0.01047178 0.01047178 0.99994515 0 0 cm\n");
        for (var row = 0; row < 20; ++row) {
            content.Append(FormattableString.Invariant($"BT /F 11 Tf 60 {720 - 16 * row} Td (The scanned words of the left) Tj ET\n"));
            content.Append(FormattableString.Invariant($"BT /F 11 Tf 330 {720 - 16 * row} Td (and those of the right column) Tj ET\n"));
        }
        using var drawn = Open(TestPdf.CreateWithContent(content.ToString(), "0 0 595 842", "Times-Roman"));
        var image = drawn.Render(new RenderRequest(0, 0, drawn.GetPageBounds(0), ScanScale, turn, false));
        // Gray writing on paper that isn't white.
        var gray = new byte[image.Width * image.Height];
        for (var i = 0; i < gray.Length; ++i) gray[i] = (byte)(50 + image.Pixels[i * 4] * 185 / 255);
        return TestPdf.CreateScan(gray, image.Width, image.Height, turn == 0 ? 595 : 842, turn == 0 ? 842 : 595);
    }

    [Theory]
    [InlineData(0)]
    [InlineData(90)]
    [InlineData(270)]
    public void AScansLinesCanBeMarked(int turn)
    {
        using var document = Open(Scan(turn));
        PagePoint At(float x, float y) => turn switch {
            90 => new(842 - y, x), 270 => new(y, 595 - x), _ => new(x, y)
        };
        PagePoint Upright(PagePoint p) => turn switch {
            90 => new(p.Y, 842 - p.X), 270 => new(595 - p.Y, p.X), _ => p
        };

        // The turn is around the bottom left corner, so it moves a line's start down by this much.
        double Baseline(int row) => 842 - (720 - 16 * row) * 0.99994515 + 60 * 0.01047178;
        var (from, to) = (At(60, (float)Baseline(2) - 3), At(300, (float)Baseline(4) + 1));

        var quads = document.HighlightSelection(0, from, to);
        Assert.Equal(3, quads.Length);
        for (var i = 0; i < 3; ++i) {
            // Corner order determines which side of a line gets the underline.
            var start = Upright(quads[i].UpperLeft);
            var end = Upright(quads[i].LowerRight);
            var bounds = new PageBounds(start.X, start.Y, end.X, end.Y);
            Assert.InRange((bounds.Y0 + bounds.Y1) / 2, Baseline(2 + i) - 6, Baseline(2 + i) + 3);
            Assert.InRange(bounds.X0, 58, 75);
            Assert.InRange(bounds.X1, 180, 300);   // not the other column
            Assert.InRange(bounds.Height, 7, 18);
        }
        Assert.Equal("", document.CopySelection(0, from, to));   // nothing is recognised as text
        Assert.Equal(40, document.HighlightSelection(0, null, null).Length);   // a scan between two other pages
        Assert.Empty(document.CopySelection(0, null, null));

        var inside = At(Upright(quads[0].UpperLeft).X + 30, (float)Baseline(2) - 3);
        var (a, b) = document.SnapSelection(0, inside, inside, SnapMode.Words);   // "scanned"
        var word = document.HighlightSelection(0, a, b).Single();
        Assert.InRange(Upright(word.UpperRight).X - Upright(word.UpperLeft).X, 28, 50);

        document.AddMarkup(0, MarkupKind.Highlight, quads, new RgbColor(1, 1, 0));
        Assert.Equal("", document.GetAnnotations(0, withText: true).Single().Quoted);
    }

    [Theory]
    [InlineData("/Span <</ActualText (xyz)>> BDC (abc) Tj EMC", "abc")]
    // These two crashed MuPDF.
    [InlineData("/Span <</ActualText (xab)>> BDC (ab) Tj EMC", "ab")]
    [InlineData("/Span <</ActualText (xy)>> BDC /Span <</ActualText (z)>> BDC (ab) Tj EMC EMC", "ab")]
    [InlineData("(one) Tj /Span <</ActualText (xab)>> BDC (ab) Tj EMC", "onexab")]
    [InlineData("3 Tr (one) Tj /Span <</ActualText (xyz)>> BDC (abc) Tj EMC", "onexyz")]
    [InlineData("/Span <</ActualText (x)>> BDC EMC (one) Tj /Span <</ActualText (xyz)>> BDC (abc) Tj EMC (!) Tj", "onexyz!")]
    public void ReplacementTextAtTheStartOfAPageDoesntCrash(string content, string expected)
    {
        using var document = Open(TestPdf.CreateWithContent($"BT /F 20 Tf 72 700 Td {content} ET"));
        Assert.Equal(expected, document.GetPageText(0).Text);
        Assert.Single(document.Search(0, expected));
    }

    [Fact]
    public void AnEmptyPageHasNothingToSelect()
    {
        using var document = Open(TestPdf.CreateWithContent(""));
        Assert.Empty(document.HighlightSelection(0, new PagePoint(10, 10), new PagePoint(500, 700)));
        Assert.Equal(("", 0), (document.GetPageText(0).Text, document.GetPageText(0).Quads.Length));
        var at = new PagePoint(100, 100);
        Assert.Equal((at, at), document.SnapSelection(0, at, at, SnapMode.Words));
    }

    [Fact]
    public void MarkingALineCanReplaceTheMarkedWord()
    {
        using var document = Open(TestPdf.CreateWithContent(Shuffled(), font: "Courier"));
        var at = new PagePoint(60, 139);
        foreach (var mode in new[] { SnapMode.Words, SnapMode.Lines }) {
            var (a, b) = document.SnapSelection(0, at, at, mode);
            document.AddMarkup(0, MarkupKind.Highlight, document.HighlightSelection(0, a, b), new RgbColor(1, 1, 0), replaceLast: mode == SnapMode.Lines);
        }
        Assert.Equal(Line(3), document.GetAnnotations(0, withText: true).Single().Quoted);
        document.Undo();
        Assert.Equal(Word(3, 0), document.GetAnnotations(0, withText: true).Single().Quoted);
    }

    [Fact]
    public void AHiddenAnnotationIsNotDrawnUntilTheNextEdit()
    {
        using var document = Open(TestPdf.CreateWithContent(""));
        var request = new RenderRequest(document.Uid, 0, document.GetPageBounds(0), 0.5, 0, false);
        bool Drawn() => document.Render(request).Pixels.Any(value => value != 255);
        document.AddInk(0, [new PagePoint(100, 100), new PagePoint(200, 200)], 5, new RgbColor(1, 0, 0));
        Assert.True(Drawn());
        document.HideAnnotation(0, 0);
        Assert.False(Drawn());
        document.ShowAnnotations();
        Assert.True(Drawn());
        document.HideAnnotation(0, 0);
        document.MoveAnnotation(0, 0, 5, 5);
        Assert.True(Drawn());
        document.HideAnnotation(0, 0);
        document.Undo();
        Assert.True(Drawn());
    }
}
