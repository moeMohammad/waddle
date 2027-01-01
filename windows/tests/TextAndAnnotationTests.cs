using System.Diagnostics;
using Waddle.Engine;

namespace Waddle.Tests;

public class TextTests : IDisposable
{
    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private PdfDocument Open(params string[][] pages)
    {
        var document = PdfDocument.Open(_folder.Write($"{Guid.NewGuid()}.pdf", TestPdf.CreateWithText(pages)));
        document.FinishOpen();
        return document;
    }

    [Fact]
    public void SelectionCoversTheTextBetweenTwoPoints()
    {
        using var document = Open(["Hello world"]);
        var line = TestPdf.LineY(0);
        var quads = document.HighlightSelection(0, new PagePoint(TestPdf.TextX, line), new PagePoint(TestPdf.TextX + 400, line));

        Assert.NotEmpty(quads);
        Assert.Equal("Hello world", document.CopySelection(0, new PagePoint(TestPdf.TextX, line), new PagePoint(TestPdf.TextX + 400, line)));
    }

    [Fact]
    public void SnappingFindsTheWord()
    {
        using var document = Open(["Hello world"]);
        var line = TestPdf.LineY(0);
        var inside = new PagePoint(TestPdf.TextX + 5, line);

        var (a, b) = document.SnapSelection(0, inside, inside, SnapMode.Words);

        Assert.Equal("Hello", document.CopySelection(0, a, b).Trim());
    }

    [Fact]
    public void SnappingFindsTheLine()
    {
        using var document = Open(["Hello world", "Second line"]);
        var inside = new PagePoint(TestPdf.TextX + 5, TestPdf.LineY(1));

        var (a, b) = document.SnapSelection(0, inside, inside, SnapMode.Lines);

        Assert.Equal("Second line", document.CopySelection(0, a, b).Trim());
    }

    [Fact]
    public void DefaultSearchIgnoresCase()
    {
        using var document = Open(["Apple apple APPLE", "pineapple"]);
        Assert.Equal(4, document.Search(0, "apple").Count);
    }

    [Fact]
    public void SearchFindsEveryMatchOnADensePage()
    {
        using var document = Open([.. Enumerable.Repeat(new string('e', 50), 23)]);
        Assert.Equal(23 * 50, document.Search(0, "e").Count);
    }

    [Fact]
    public void MatchCaseKeepsCase()
    {
        using var document = Open(["Apple apple APPLE"]);
        Assert.Single(document.Search(0, "apple", new SearchOptions(MatchCase: true)));
    }

    [Fact]
    public void WholeWordSkipsPartsOfWords()
    {
        using var document = Open(["apple pineapple apples apple"]);
        Assert.Equal(2, document.Search(0, "apple", new SearchOptions(WholeWord: true)).Count);
    }

    [Theory]
    [InlineData("apple ", 1)]
    [InlineData(" pie", 1)]
    [InlineData(" pi", 0)]
    [InlineData("ple ", 0)]
    public void WholeWordAllowsSpacesAroundTheWord(string needle, int matches)
    {
        using var document = Open(["apple pie"]);
        Assert.Equal(matches, document.Search(0, needle, new SearchOptions(WholeWord: true)).Count);
    }

    [Fact]
    public void ExactSearchMatchesAcrossALineBreak()
    {
        using var document = Open(["first half", "second half"]);
        var match = Assert.Single(document.Search(0, "half second", new SearchOptions(MatchCase: true)));
        Assert.Equal(2, match.Length);
    }

    [Fact]
    public void EmptyNeedleFindsNothing()
    {
        Assert.Empty(TextSearch.FindExact([], "x", default));
        using var document = Open(["text"]);
        Assert.Empty(TextSearch.FindExact(document.GetPageChars(0), "", default));
    }

    [Fact]
    public void PageCharsNumberTheLines()
    {
        using var document = Open(["ab", "cd"]);
        var chars = document.GetPageChars(0);

        Assert.Equal("abcd", string.Concat(chars.Select(c => char.ConvertFromUtf32(c.CodePoint))));
        Assert.Equal(chars[0].Line, chars[1].Line);
        Assert.NotEqual(chars[1].Line, chars[2].Line);
    }

    [Fact]
    public void LabelsFallBackToThePosition()
    {
        using var document = Open(["a"], ["b"]);
        Assert.Equal("2", document.GetPageLabel(1));
    }

    [Theory]
    [InlineData("<< /Nums [0 << /S /r >>] >>", "ii")]
    [InlineData("<< /Kids [<< /Nums [0 << /S /r >>] >>] >>", "ii")]
    [InlineData("<< /Kids [5 0 R] >>", "2")]
    [InlineData("<< /Kids [5 0 R 5 0 R] /Nums [0 << /S /r >>] >>", "2")]
    public void ALabelTreeThatRefersToItselfIsIgnored(string labels, string expected)
    {
        using var document = PdfDocument.Open(_folder.Write("labels.pdf", TestPdf.CreateWithPageLabels(labels)));
        Assert.Equal(expected, document.GetPageLabel(1));
    }

    [Fact]
    public void LinksAndOutlineAreEmptyWhenThereAreNone()
    {
        using var document = Open(["a"]);
        Assert.Empty(document.GetLinks(0));
        Assert.Empty(document.GetOutline());
    }

    [Fact]
    public void ReadsLinks()
    {
        var path = _folder.Write("links.pdf", TestPdf.CreateWithLinks());
        using var document = PdfDocument.Open(path);

        var links = document.GetLinks(0);
        var web = Assert.Single(links, link => link.Uri.StartsWith("https:", StringComparison.Ordinal));
        Assert.Equal(new PageBounds(50, 742, 250, 762), web.Rect);

        var inside = Assert.Single(links, link => !link.Uri.StartsWith("https:", StringComparison.Ordinal));
        Assert.Equal(1, document.ResolveLink(inside.Uri)?.Page);
        Assert.Null(document.ResolveLink(web.Uri));
    }

    [Theory]
    [InlineData("file:other.pdf#page=2&view=Fit")]
    [InlineData("https://example.com/other.pdf#page=2")]
    public void ALinkToAPageOfAnotherFileIsNotAPageOfThisOne(string uri)
    {
        using var document = Open(["a"], ["b"]);
        Assert.Equal(1, document.ResolveLink("#page=2")?.Page);
        Assert.Null(document.ResolveLink(uri));
    }

    [Fact]
    public void FileLinksStartAtTheDocumentsFolder()
    {
        using var document = Open(["a"]);
        var folder = Path.GetDirectoryName(document.Path)!;

        Assert.Equal(Path.Combine(folder, "my notes.pdf"), document.LinkedFile("file:my%20notes.pdf#nameddest=intro"));
        Assert.Equal(Path.Combine(Path.GetDirectoryName(folder)!, "other.pdf"), document.LinkedFile("file:../other.pdf"));
        Assert.Equal(@"C:\Books\other.pdf", document.LinkedFile("file:///C:/Books/other.pdf#page=3"));
        Assert.Equal(@"C:\Books\other.pdf", document.LinkedFile("file:C%3A%5CBooks%5Cother.pdf"));
        Assert.Null(document.LinkedFile("https://example.com/other.pdf"));
    }

    [Fact]
    public void ReadsTheOutline()
    {
        var path = _folder.Write("outline.pdf", TestPdf.CreateWithLinks());
        using var document = PdfDocument.Open(path);

        var top = Assert.Single(document.GetOutline());
        Assert.Equal("Chapter \"One\"", top.Title);
        Assert.Equal(0, top.Page);
        var child = Assert.Single(top.Children);
        Assert.Equal("Section", child.Title);
        Assert.Equal(1, child.Page);
    }

    [Theory]
    [InlineData(40, 40)]
    [InlineData(5000, 100)]   // deeper levels are left out
    public void ReadsADeepOutline(int depth, int expected)
    {
        using var document = PdfDocument.Open(_folder.Write("deep.pdf", TestPdf.CreateWithDeepOutline(depth)));

        var levels = 0;
        for (var items = document.GetOutline(); items.Length > 0; items = items[0].Children) ++levels;
        Assert.Equal(expected, levels);
    }

    [Theory]
    [InlineData("https://example.com", true)]
    [InlineData("http://example.com", true)]
    [InlineData("mailto:a@example.com", true)]
    [InlineData("file:///C:/Windows/notepad.exe", false)]
    [InlineData("\\\\server\\share", false)]
    [InlineData("custom-handler://run", false)]
    [InlineData("not a uri", false)]
    public void OnlyWebAndMailLinksOpenDirectly(string uri, bool safe)
    {
        Assert.Equal(safe, PdfDocument.IsSafeExternalLink(uri));
    }
}

public class AnnotationTests : IDisposable
{
    private const string Red = "#FF0000";
    private const string Blue = "#0000FF";

    private static readonly RgbColor s_red = new(1, 0, 0);
    private static readonly RgbColor s_blue = new(0, 0, 1);

    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private string Sample(string name = "sample.pdf") => _folder.Write(name, TestPdf.CreateWithText([["Hello world", "Second line"]]));

    private static PdfDocument Open(string path)
    {
        var document = PdfDocument.Open(path);
        document.FinishOpen();
        return document;
    }

    private static Quad[] Line(PdfDocument document, int line = 0)
    {
        var y = TestPdf.LineY(line);
        return document.HighlightSelection(0, new PagePoint(TestPdf.TextX, y), new PagePoint(TestPdf.TextX + 400, y));
    }

    private static void AddOneOfEach(PdfDocument document)
    {
        document.AddMarkup(0, MarkupKind.Highlight, Line(document), s_red);
        document.AddMarkup(0, MarkupKind.Underline, Line(document, 1), s_blue);
        document.AddNote(0, new PagePoint(100, 100), "A note", s_red);
        document.AddFreeText(0, new PageBounds(100, 200, 300, 240), new RichText("Boxed text"), new TextStyle(TextStyle.Helvetica, 14, Blue));
        document.AddInk(0, [new PagePoint(50, 300), new PagePoint(100, 320), new PagePoint(150, 300)], 3, s_red);
        document.AddMarkup(0, MarkupKind.StrikeOut, Line(document), s_blue);
    }

    [Theory]
    [InlineData("one\rtwo")]
    [InlineData("one\r\ntwo")]
    [InlineData("one\ntwo")]
    public void LineBreaksAreStoredTheWayTheOtherAppsWriteThem(string typed)
    {
        const string stored = "one\ntwo";
        using var document = Open(Sample());
        document.AddFreeText(0, new PageBounds(100, 200, 300, 260), new RichText(typed), new TextStyle(TextStyle.Helvetica, 14, Blue));
        document.AddNote(0, new PagePoint(100, 100), typed, s_red);
        document.AddNote(0, new PagePoint(100, 400), "before", s_red);
        document.SetAnnotationContents(0, 2, typed);

        Assert.All(document.GetAnnotations(0, withText: true), item => Assert.Equal(stored, item.Contents));
    }

    [Fact]
    public void EveryTypeIsListedWithItsDetails()
    {
        using var document = Open(Sample());
        AddOneOfEach(document);
        AssertOneOfEach(document);
    }

    private static void AssertOneOfEach(PdfDocument document)
    {
        var items = document.GetAnnotations(0, withText: true);

        Assert.Equal([AnnotationType.Highlight, AnnotationType.Underline, AnnotationType.Text, AnnotationType.FreeText, AnnotationType.Ink,
                      AnnotationType.StrikeOut],
                     items.Select(item => item.Type));
        Assert.Equal("#FF0000", items[0].Color);
        Assert.Equal("Hello world", items[0].Quoted.Trim());
        Assert.Equal("A note", items[2].Contents);
        Assert.Equal("#0000FF", items[3].Color);   // the text colour, not the box's
        Assert.Equal(14, items[3].FontSize);
        Assert.Equal(3, items[4].LineWidth);
        Assert.Equal("Hello world", items[5].Quoted.Trim());
        Assert.All(items, item => Assert.True(item.Movable));
    }

    [Fact]
    public void PagesWithoutMarkupAreStillListed()
    {
        // Their text isn't extracted, because nothing on them quotes any.
        var path = _folder.Write("pages.pdf", TestPdf.CreateWithText([["First page"], ["Second page"], ["Third page"]]));
        using var document = Open(path);
        document.AddMarkup(0, MarkupKind.Highlight, Line(document), s_red);
        document.AddNote(1, new PagePoint(100, 100), "A note", s_red);

        Assert.Equal("First page", Assert.Single(document.GetAnnotations(0, withText: true)).Quoted.Trim());
        var note = Assert.Single(document.GetAnnotations(1, withText: true));
        Assert.Equal("A note", note.Contents);
        Assert.Equal("", note.Quoted);
        Assert.Empty(document.GetAnnotations(2, withText: true));
    }

    [Fact]
    public void QuotedTextIsOnlyFilledOnRequest()
    {
        using var document = Open(Sample());
        document.AddMarkup(0, MarkupKind.Highlight, Line(document), s_red);
        Assert.Equal("", Assert.Single(document.GetAnnotations(0)).Quoted);
    }

    [Fact]
    public void AnnotationsSurviveSavingAndReopening()
    {
        var path = Sample();
        using (var document = Open(path)) {
            AddOneOfEach(document);
            document.Save();
            AssertOneOfEach(document);   // the reopened document
        }
        using var reopened = Open(path);
        AssertOneOfEach(reopened);
    }

    [Fact]
    public void RepeatedSavesKeepEverything()
    {
        // MuPDF 1.26 corrupts the xref on a second incremental save into the same open file.
        var path = Sample();
        using var document = Open(path);
        for (var i = 1; i <= 4; ++i) {
            document.AddNote(0, new PagePoint(50 * i, 50), $"Note {i}", s_red);
            document.Save();
            Assert.Equal(i, document.GetAnnotations(0).Length);
        }
        using var reopened = Open(path);
        Assert.Equal(4, reopened.GetAnnotations(0).Length);
    }

    [Fact]
    public void SavingAfterRedoKeepsTheRedoneChange()
    {
        // MuPDF 1.26 drops redone objects from incremental saves, so this must rewrite the file.
        var path = Sample();
        using (var document = Open(path)) {
            document.AddNote(0, new PagePoint(50, 50), "First", s_red);
            document.AddNote(0, new PagePoint(90, 50), "Second", s_red);
            document.Undo();
            document.Redo();
            document.Save();
        }
        using var reopened = Open(path);
        Assert.Equal(["First", "Second"], reopened.GetAnnotations(0).Select(item => item.Contents));
    }

    [Fact]
    public void SavingAfterUndoDropsTheUndoneChange()
    {
        var path = Sample();
        using (var document = Open(path)) {
            document.AddNote(0, new PagePoint(50, 50), "Kept", s_red);
            document.AddNote(0, new PagePoint(90, 50), "Undone", s_red);
            document.Undo();
            document.Save();
        }
        using var reopened = Open(path);
        Assert.Equal("Kept", Assert.Single(reopened.GetAnnotations(0)).Contents);
    }

    [Fact]
    public void UndoAndRedoWalkTheHistory()
    {
        using var document = Open(Sample());
        Assert.False(document.CanUndo);

        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        Assert.True(document.CanUndo);
        Assert.False(document.CanRedo);

        document.Undo();
        Assert.Empty(document.GetAnnotations(0));
        Assert.True(document.CanRedo);

        document.Redo();
        Assert.Single(document.GetAnnotations(0));
    }

    [Fact]
    public void SavingResetsUndo()
    {
        using var document = Open(Sample());
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        document.Save();
        Assert.False(document.CanUndo);
    }

    [Fact]
    public void TheNewAnnotationRendersOnThePage()
    {
        using var document = Open(Sample());
        var bounds = document.GetPageBounds(0);
        var request = new RenderRequest(document.Uid, 0, bounds, 1, 0, false);
        var before = document.Render(request);

        document.AddFreeText(0, new PageBounds(100, 300, 400, 360), new RichText("New text"), new TextStyle(TextStyle.Helvetica, 24, Red));

        Assert.NotEqual(before.Pixels, document.Render(request).Pixels);
    }

    [Fact]
    public void HitTestingFindsTheTopmost()
    {
        using var document = Open(Sample());
        document.AddNote(0, new PagePoint(100, 100), "Under", s_red);
        document.AddNote(0, new PagePoint(105, 105), "Over", s_red);

        Assert.Equal(1, document.AnnotationAt(0, new PagePoint(110, 110), 1));
        Assert.Equal(0, document.AnnotationAt(0, new PagePoint(101, 101), 1));
        Assert.Equal(-1, document.AnnotationAt(0, new PagePoint(400, 400), 1));
    }

    [Fact]
    public void InkIsHitOnTheStrokeNotInItsBox()
    {
        using var document = Open(Sample());
        document.AddInk(0, [new PagePoint(100, 100), new PagePoint(200, 200)], 2, s_red);

        Assert.Equal(0, document.AnnotationAt(0, new PagePoint(150, 150), 3));
        Assert.Equal(-1, document.AnnotationAt(0, new PagePoint(190, 110), 3));
    }

    [Fact]
    public void DeletingRemovesOnlyThatOne()
    {
        using var document = Open(Sample());
        document.AddNote(0, new PagePoint(50, 50), "One", s_red);
        document.AddNote(0, new PagePoint(90, 50), "Two", s_red);

        document.DeleteAnnotation(0, document.GetAnnotations(0)[0].Index);

        Assert.Equal("Two", Assert.Single(document.GetAnnotations(0)).Contents);
    }

    [Fact]
    public void EditingContents()
    {
        using var document = Open(Sample());
        document.AddNote(0, new PagePoint(50, 50), "Old", s_red);
        document.SetAnnotationContents(0, 0, "New ünïcode");
        Assert.Equal("New ünïcode", Assert.Single(document.GetAnnotations(0)).Contents);
    }

    [Theory]
    [InlineData(MarkupKind.Highlight)]
    [InlineData(MarkupKind.StrikeOut)]
    public void MovingShiftsMarkup(MarkupKind kind)
    {
        using var document = Open(Sample());
        document.AddMarkup(0, kind, Line(document), s_red);
        var before = Assert.Single(document.GetAnnotations(0)).Rect;

        document.MoveAnnotation(0, 0, 20, 30);

        var after = Assert.Single(document.GetAnnotations(0)).Rect;
        Assert.Equal(before.X0 + 20, after.X0, 1);
        Assert.Equal(before.Y0 + 30, after.Y0, 1);
    }

    [Fact]
    public void MovingShiftsInkAndBoxes()
    {
        using var document = Open(Sample());
        document.AddInk(0, [new PagePoint(100, 100), new PagePoint(200, 200)], 2, s_red);
        document.AddFreeText(0, new PageBounds(100, 300, 300, 340), new RichText("Text"), new TextStyle(TextStyle.Helvetica, 12, Red));
        var ink = document.GetAnnotations(0)[0].Rect;
        var box = document.GetAnnotations(0)[1].Rect;

        document.MoveAnnotation(0, 0, 10, 10);
        document.MoveAnnotation(0, 1, -10, 5);

        var items = document.GetAnnotations(0);
        Assert.Equal(ink.X0 + 10, items[0].Rect.X0, 1);
        Assert.Equal(ink.Y0 + 10, items[0].Rect.Y0, 1);
        Assert.Equal(box.X0 - 10, items[1].Rect.X0, 1);
        Assert.Equal(box.Y0 + 5, items[1].Rect.Y0, 1);
    }

    [Fact]
    public void ChangingColourWidthAndFontSize()
    {
        using var document = Open(Sample());
        document.AddInk(0, [new PagePoint(100, 100), new PagePoint(200, 200)], 2, s_red);
        document.AddFreeText(0, new PageBounds(100, 300, 300, 340), new RichText("Text"), new TextStyle(TextStyle.Helvetica, 12, Red));

        document.SetAnnotationColor(0, 0, Blue);
        document.SetAnnotationLineWidth(0, 0, 5);
        document.SetAnnotationColor(0, 1, Blue);
        document.SetAnnotationFontSize(0, 1, 20);

        var items = document.GetAnnotations(0);
        Assert.Equal("#0000FF", items[0].Color);
        Assert.Equal(5, items[0].LineWidth);
        Assert.Equal("#0000FF", items[1].Color);
        Assert.Equal(20, items[1].FontSize);
    }

    [Fact]
    public void ChangingATextBoxKeepsItsFont()
    {
        var path = _folder.Write("times.pdf", TestPdf.CreateWithTextBox("/TiRo 12 Tf 0 g"));
        using var document = Open(path);
        document.SetAnnotationColor(0, 0, Blue);
        document.SetAnnotationFontSize(0, 0, 20);
        document.Save();
        Assert.Contains("/DA(/TiRo 20 Tf 0 0 1 rg)", File.ReadAllText(path));
    }

    [Theory]
    [InlineData("1e50", 0)]
    [InlineData("nan", 0)]
    [InlineData("5e37", 5e37f)]
    public void AnAbsurdFontSizeIsStillReadable(string size, float expected)
    {
        using var document = Open(_folder.Write("absurd.pdf", TestPdf.CreateWithTextBox($"/Helv {size} Tf 0 g")));
        Assert.Equal(expected, Assert.Single(document.GetAnnotations(0)).FontSize);
    }

    [Fact]
    public void SaveAsMovesToTheNewFileAndLeavesTheOldOneAlone()
    {
        var path = Sample();
        var original = File.ReadAllBytes(path);
        var copy = Path.Combine(_folder.Path, "copy ü.pdf");
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);

        document.SaveAs(copy);

        Assert.Equal(copy, document.Path);
        Assert.Equal(original, File.ReadAllBytes(path));
        using var reopened = Open(copy);
        Assert.Single(reopened.GetAnnotations(0));
    }

    [Fact]
    public void SaveAsCanReplaceAnExistingFile()
    {
        var other = Sample("other.pdf");
        using var document = Open(Sample());
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);

        document.SaveAs(other);

        using var reopened = Open(other);
        Assert.Single(reopened.GetAnnotations(0));
    }

    [Fact]
    public void ReadOnlyFilesAreRefused()
    {
        var path = Sample();
        var original = File.ReadAllBytes(path);
        File.SetAttributes(path, FileAttributes.ReadOnly);
        try {
            using var document = Open(path);
            document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
            Assert.Throws<EngineException>(document.Save);
            Assert.Single(document.GetAnnotations(0));   // the edit survives the failure
            Assert.Equal(original, File.ReadAllBytes(path));
        } finally {
            File.SetAttributes(path, FileAttributes.Normal);
        }
    }

    [Theory]
    [InlineData(FileShare.None)]   // the original can't even be read, so nothing is written
    [InlineData(FileShare.Read)]   // the new file is written, but can't be swapped in
    public void AFailedSaveLeavesTheFileAndTheEditsAlone(FileShare share)
    {
        var path = Sample();
        var original = File.ReadAllBytes(path);
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);

        using (new FileStream(path, FileMode.Open, FileAccess.Read, share)) {   // another program has it open
            Assert.Throws<EngineException>(document.Save);
        }

        Assert.Equal(original, File.ReadAllBytes(path));
        Assert.Single(document.GetAnnotations(0));
        Assert.Equal([path], Directory.GetFiles(_folder.Path));   // no temp file or backup

        document.Save();   // works once the file is free, and keeps the note
        Assert.Equal([path], Directory.GetFiles(_folder.Path));
        using var reopened = Open(path);
        Assert.Single(reopened.GetAnnotations(0));
    }

    [Fact]
    public void ALockedFileIsBlamedOnTheOtherProgram()
    {
        var path = Sample();
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None))
            Assert.Contains("Another program", Assert.Throws<EngineException>(document.Save).Message);
    }

    [Fact]
    public void SavingBringsBackADeletedFile()
    {
        var path = Sample();
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        File.Delete(path);

        document.Save();

        Assert.Equal([path], Directory.GetFiles(_folder.Path));
        using var reopened = Open(path);
        Assert.Equal("Hello world", reopened.CopySelection(0, new PagePoint(0, TestPdf.LineY(0)), new PagePoint(612, TestPdf.LineY(0))));
        Assert.Single(reopened.GetAnnotations(0));
    }

    [Fact]
    public async Task ASaveThatFailsAfterTheSwapCanBeRepeated()
    {
        // The document is open through a link that disappears while it saves, so the new file is
        // written and swapped in, but reading it back fails.
        var folder = Directory.CreateDirectory(Path.Combine(_folder.Path, "real")).FullName;
        var path = Path.Combine(folder, "sample.pdf");
        File.Move(Sample(), path);
        var link = Path.Combine(_folder.Path, "link");
        CreateJunction(link, folder);
        using var document = Open(Path.Combine(link, "sample.pdf"));
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);

        Task save;
        using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read)) {   // holds up the swap
            save = Task.Run(document.Save);
            Assert.True(SpinWait.SpinUntil(() => File.Exists(path + ".waddle-tmp"), TimeSpan.FromSeconds(30)));
            Directory.Delete(link);
        }
        await Assert.ThrowsAsync<EngineException>(() => save);
        Assert.Single(document.GetAnnotations(0));

        CreateJunction(link, folder);
        Assert.False(document.ChangedOnDisk);   // the new file is this document's own
        document.Save();
        Directory.Delete(link);   // the recursive delete of the test folder fails on a junction
        Assert.Equal(1, document.PageCount);
        using var reopened = Open(path);
        Assert.Equal(1, reopened.PageCount);
        Assert.Single(reopened.GetAnnotations(0));
    }

    // Unlike a symbolic link, a junction needs no administrator rights.
    private static void CreateJunction(string link, string target)
    {
        using var process = Process.Start(new ProcessStartInfo("cmd.exe", ["/c", "mklink", "/J", link, target]) { RedirectStandardOutput = true })!;
        process.WaitForExit();
        Assert.Equal(0, process.ExitCode);
    }

    [Fact]
    public void ChangedOnDiskMeansByAnotherProgram()
    {
        var path = Sample();
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        Assert.False(document.ChangedOnDisk);

        File.WriteAllBytes(path, TestPdf.CreateWithText(["Newer"]));
        Assert.True(document.ChangedOnDisk);
        document.Reload();
        Assert.False(document.ChangedOnDisk);

        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        document.Save();
        Assert.False(document.ChangedOnDisk);

        document.SaveAs(Path.Combine(_folder.Path, "copy.pdf"));
        File.WriteAllBytes(path, TestPdf.CreateWithText(["Newest"]));
        Assert.False(document.ChangedOnDisk);   // that's the old file

        File.Delete(document.Path);
        Assert.False(document.ChangedOnDisk);
    }

    [Fact]
    public void AFailedReloadStillCountsAsChanged()
    {
        var path = Sample();
        using var document = Open(path);
        File.WriteAllText(path, "not a pdf");

        Assert.Throws<EngineException>(document.Reload);

        Assert.True(document.ChangedOnDisk);
    }

    [Fact]
    public void SavingOverANewerFileWritesThisDocumentWhole()
    {
        var path = Sample();
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        File.WriteAllBytes(path, TestPdf.CreateWithText(["Newer"], ["with"], ["three pages"]));

        document.Save();

        using var reopened = Open(path);
        Assert.Equal(1, reopened.PageCount);
        Assert.Single(reopened.GetAnnotations(0));
    }

    [Fact]
    public void SavingKeepsEncryptedFilesEncrypted()
    {
        var path = _folder.Write("locked.pdf", TestPdf.Create([(400, 300)], userPassword: "secret"));
        using (var document = PdfDocument.Open(path)) {
            Assert.True(document.Authenticate("secret"));
            document.FinishOpen();
            document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
            document.Save();
            Assert.Single(document.GetAnnotations(0));   // reopened with the remembered password
        }
        using var reopened = PdfDocument.Open(path);
        Assert.True(reopened.NeedsPassword);
        Assert.True(reopened.Authenticate("secret"));
        reopened.FinishOpen();
        Assert.Single(reopened.GetAnnotations(0));
    }

    [Fact]
    public void ReloadDiscardsEditsAndReadsTheFile()
    {
        var path = Sample();
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);

        document.Reload();

        Assert.Empty(document.GetAnnotations(0));
        Assert.False(document.CanUndo);
    }

    [Fact]
    public void ReloadSeesAFileReplacedOnDisk()
    {
        var path = Sample();
        using var document = Open(path);
        File.WriteAllBytes(path, TestPdf.Create([(100, 100), (100, 100), (100, 100)]));

        document.Reload();

        Assert.Equal(3, document.PageCount);
    }

    [Fact]
    public void AFailedReloadKeepsTheOpenDocument()
    {
        var path = Sample();
        using var document = Open(path);
        File.WriteAllText(path, "not a pdf");

        Assert.Throws<EngineException>(document.Reload);

        Assert.Equal(1, document.PageCount);
    }

    [Fact]
    public void ReloadingAHalfWrittenFileKeepsTheOpenDocument()
    {
        var path = Sample();
        using var document = Open(path);
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        File.WriteAllBytes(path, TestPdf.CreateUnfinished());

        Assert.Throws<EngineException>(document.Reload);

        Assert.Equal(1, document.PageCount);
        Assert.Single(document.GetAnnotations(0));
    }

    [Fact]
    public void BadIndexIsIgnoredNotACrash()
    {
        using var document = Open(Sample());
        document.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        document.DeleteAnnotation(0, 99);
        document.SetAnnotationContents(0, 99, "x");
        Assert.Equal("Note", Assert.Single(document.GetAnnotations(0)).Contents);
    }

    [Fact]
    public void SignaturesAreOnlyReportedWhenPresent()
    {
        using var document = Open(Sample());
        Assert.False(document.HasSignatures);
        Assert.False(document.SaveBreaksSignatures);

        using var signed = Open(_folder.Write("signed.pdf", TestPdf.CreateSigned()));
        Assert.True(signed.HasSignatures);
        Assert.False(signed.SaveBreaksSignatures);   // an incremental save keeps them valid
        signed.AddNote(0, new PagePoint(50, 50), "Note", s_red);
        Assert.False(signed.SaveBreaksSignatures);
        signed.Undo();
        signed.Redo();
        Assert.True(signed.SaveBreaksSignatures);
    }
}

public class AnnotationExportTests
{
    private static AnnotationInfo Info(int type, string contents = "", string quoted = "") =>
        new(0, type, default, contents, true, "#000000", 0, 0, quoted);

    [Fact]
    public void MatchesTheSharedFormat()
    {
        var markdown = AnnotationExport.ToMarkdown("Report.pdf", [
            new ListedAnnotation(0, "iv", Info(AnnotationType.Highlight, "My   note", "quoted\n text")),
            new ListedAnnotation(0, "iv", Info(AnnotationType.Text, "A note")),
            new ListedAnnotation(2, "3", Info(AnnotationType.Ink)),
            new ListedAnnotation(2, "3", Info(AnnotationType.StrikeOut, quoted: "gone")),
            new ListedAnnotation(2, "3", Info(AnnotationType.FreeText, "Boxed")),
        ]);

        Assert.Equal(
            "# Annotations: Report.pdf\n" +
            "\n## Page iv\n\n" +
            "- **Highlight:** \"quoted text\"\n" +
            "  - Note: My note\n" +
            "- **Note:** A note\n" +
            "\n## Page 3\n\n" +
            "- **Drawing**\n" +
            "- **Strike-out:** \"gone\"\n" +
            "- **Text box:** Boxed\n", markdown);
    }

    [Fact]
    public void NoAnnotationsGiveJustTheTitle()
    {
        Assert.Equal("# Annotations: a.pdf\n", AnnotationExport.ToMarkdown("a.pdf", []));
    }
}

public class SettingsTests : IDisposable
{
    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private string SettingsPath => Path.Combine(_folder.Path, "nested", "settings.json");

    [Fact]
    public void RoundTrips()
    {
        var settings = new AppSettings {
            DarkPages = true, SearchWholeWord = true,
            CheckForUpdates = false, LastUpdateCheck = 12345, SkippedVersion = "0.3.0",
        };
        settings.Tools.PenWidth = 4;
        settings.WheelSpeedPercent = 175;
        settings.Window = new WindowPlacement(-10, 20, 1000, 700, Maximized: true);
        settings.SidebarWidth = 320;
        settings.Tools.TextStyle = new TextStyle(TextStyle.Courier, 30, "#112233");
        settings.AddRecentFile(@"C:\a.pdf");
        var state = settings.FileStateFor(@"C:\a.pdf");
        state.Page = 7;
        state.ZoomMode = ZoomMode.Custom;
        state.Zoom = 1.5;
        state.Bookmarks = [1, 4];
        settings.Session.Add(new SessionEntry { Path = @"C:\a.pdf" });

        settings.Save(SettingsPath);
        var loaded = AppSettings.Load(SettingsPath);

        Assert.True(loaded.DarkPages);
        Assert.True(loaded.SearchWholeWord);
        Assert.False(loaded.CheckForUpdates);
        Assert.Equal(12345, loaded.LastUpdateCheck);
        Assert.Equal("0.3.0", loaded.SkippedVersion);
        Assert.Equal(4, loaded.Tools.PenWidth);
        Assert.Equal(175, loaded.WheelSpeedPercent);
        Assert.Equal(new WindowPlacement(-10, 20, 1000, 700, Maximized: true), loaded.Window);
        Assert.Equal(320, loaded.SidebarWidth);
        Assert.Equal(new TextStyle(TextStyle.Courier, 30, "#112233"), loaded.Tools.TextStyle);
        Assert.Equal([@"C:\a.pdf"], loaded.RecentFiles);
        Assert.Equal(@"C:\a.pdf", Assert.Single(loaded.Session).Path);
        var loadedState = Assert.IsType<FileState>(loaded.GetFileState(@"C:\a.pdf"));
        Assert.Equal(7, loadedState.Page);
        Assert.Equal(ZoomMode.Custom, loadedState.ZoomMode);
        Assert.Equal(1.5, loadedState.Zoom);
        Assert.Equal([1, 4], loadedState.Bookmarks);
    }

    [Theory]
    [InlineData("{}", 100)]
    [InlineData("{\"WheelSpeedPercent\":1}", 25)]
    [InlineData("{\"WheelSpeedPercent\":9000}", 300)]
    public void TheWheelSpeedStaysWithinItsLimits(string json, int expected)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath)!);
        File.WriteAllText(SettingsPath, json);
        Assert.Equal(expected, AppSettings.Load(SettingsPath).WheelSpeedPercent);
    }

    [Fact]
    public void MissingFileGivesDefaults()
    {
        var settings = AppSettings.Load(SettingsPath);
        Assert.True(settings.RestoreSession);
        Assert.True(settings.CheckForUpdates);
        Assert.Equal("#FFEB3B", settings.Tools.HighlightColor);
    }

    [Fact]
    public void SettingsFromBeforeTheUpdateCheckTurnItOn()
    {
        var path = _folder.Write("old.json", "{ \"DarkPages\": true }"u8.ToArray());
        var settings = AppSettings.Load(path);
        Assert.True(settings.DarkPages);
        Assert.True(settings.CheckForUpdates);
    }

    [Fact]
    public void DamagedFileGivesDefaultsAndIsKept()
    {
        var path = _folder.Write("settings.json", "{ this is not json"u8.ToArray());
        var settings = AppSettings.Load(path);
        Assert.True(settings.RestoreSession);

        settings.Save(path);
        Assert.Equal("{ this is not json", File.ReadAllText(path + ".damaged"));
    }

    [Theory]
    [InlineData("""{ "RecentFiles": null }""")]
    [InlineData("""{ "Files": { "key": { "Bookmarks": null } } }""")]
    public void AMissingListCountsAsDamaged(string json)
    {
        var path = _folder.Write("settings.json", System.Text.Encoding.UTF8.GetBytes(json));
        Assert.Empty(AppSettings.Load(path).RecentFiles);
        Assert.True(File.Exists(path + ".damaged"));
    }

    [Fact]
    public void AFileInUseForAMomentIsRead()
    {
        var path = _folder.Write("settings.json", "{ \"DarkPages\": true }"u8.ToArray());
        var other = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None);
        Assert.True(AppSettings.Load(path, wait: other.Dispose).DarkPages);
    }

    [Fact]
    public void AFileThatCouldntBeReadIsNotOverwritten()
    {
        var path = _folder.Write("settings.json", "{ \"DarkPages\": true }"u8.ToArray());
        AppSettings settings;
        using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None)) settings = AppSettings.Load(path);
        Assert.False(settings.DarkPages);

        Assert.Throws<IOException>(() => settings.Save(path));
        Assert.True(AppSettings.Load(path).DarkPages);
    }

    [Fact]
    public void FilePathsIgnoreCase()
    {
        var settings = new AppSettings();
        settings.FileStateFor(@"C:\Docs\A.pdf").Page = 3;
        Assert.Equal(3, settings.GetFileState(@"c:\docs\a.PDF")?.Page);
    }

    [Fact]
    public void RecentFilesMoveToTheFrontAndAreCapped()
    {
        var settings = new AppSettings();
        for (var i = 0; i < 30; ++i) settings.AddRecentFile($@"C:\{i}.pdf");
        settings.AddRecentFile(@"C:\15.PDF");

        Assert.Equal(20, settings.RecentFiles.Count);
        Assert.Equal(@"C:\15.PDF", settings.RecentFiles[0]);
        Assert.Single(settings.RecentFiles, file => file.Equals(@"C:\15.pdf", StringComparison.OrdinalIgnoreCase));
    }

    [Fact]
    public void BookmarksToggleAndStaySorted()
    {
        Assert.Equal([2, 5], AppSettings.ToggledBookmark([5], 2));
        Assert.Equal([5], AppSettings.ToggledBookmark([2, 5], 2));
    }

    [Fact]
    public void RememberedFilesAreCapped()
    {
        var settings = new AppSettings();
        for (var i = 0; i < 510; ++i) settings.FileStateFor($@"C:\{i}.pdf");
        Assert.Equal(500, settings.Files.Count);
        Assert.NotNull(settings.GetFileState(@"C:\509.pdf"));
        Assert.Null(settings.GetFileState(@"C:\0.pdf"));   // the oldest go first
    }
}

public class WindowPlacementTests
{
    [Theory]
    [InlineData(100, 50, 1200, 800, 100, 50, 1200, 800)]      // as it was
    [InlineData(3000, 50, 1200, 800, 720, 50, 1200, 800)]     // that display is gone
    [InlineData(-500, -70, 1200, 800, 0, 0, 1200, 800)]
    [InlineData(100, 50, 3800, 2000, 0, 0, 1920, 1040)]       // or a smaller one took its place
    [InlineData(100, 50, 10, 10, 100, 50, 400, 300)]
    public void AWindowComesBackOnScreen(int x, int y, int width, int height, int atX, int atY, int atWidth, int atHeight)
    {
        var fitted = new WindowPlacement(x, y, width, height, Maximized: true).FitInto(0, 0, 1920, 1040);
        Assert.Equal(new WindowPlacement(atX, atY, atWidth, atHeight, Maximized: true), fitted);
    }
}

public class NavigationHistoryTests
{
    private static readonly DocumentPosition s_one = new(1, 0);
    private static readonly DocumentPosition s_two = new(2, 0.5);
    private static readonly DocumentPosition s_three = new(3, 0);

    [Fact]
    public void GoesBackAndForward()
    {
        var history = new NavigationHistory();
        Assert.False(history.CanGoBack);

        history.Record(s_one);
        Assert.Equal(s_one, history.GoBack(s_two));
        Assert.Equal(s_two, history.GoForward(s_one));
        Assert.False(history.CanGoForward);
    }

    [Fact]
    public void ANewJumpClearsForward()
    {
        var history = new NavigationHistory();
        history.Record(s_one);
        history.GoBack(s_two);
        history.Record(s_three);
        Assert.False(history.CanGoForward);
    }

    [Fact]
    public void EmptyHistoryGoesNowhere()
    {
        var history = new NavigationHistory();
        Assert.Null(history.GoBack(s_one));
        Assert.Null(history.GoForward(s_one));
    }

    [Fact]
    public void KeepsTheLatestHundred()
    {
        var history = new NavigationHistory();
        for (var i = 0; i < 150; ++i) history.Record(new DocumentPosition(i, 0));

        var count = 0;
        var position = new DocumentPosition(999, 0);
        while (history.CanGoBack) {
            position = history.GoBack(position)!.Value;
            ++count;
        }
        Assert.Equal(100, count);
        Assert.Equal(50, position.Page);
    }
}

public class InkSmoothingTests
{
    private static double Distance(PagePoint a, PagePoint b) => Math.Sqrt(Math.Pow(a.X - b.X, 2) + Math.Pow(a.Y - b.Y, 2));

    private static PagePoint OnCircle(double angle) => new((float)(100 + 60 * Math.Cos(angle)), (float)(100 + 60 * Math.Sin(angle)));

    /// <summary>A circle on whole pixels, as a slow mouse gives it.</summary>
    private static List<PagePoint> RawCircle()
    {
        var raw = new List<PagePoint>();
        for (var i = 0; i <= 300; ++i) {
            var exact = OnCircle(i * 0.02);
            var point = new PagePoint(MathF.Round(exact.X), MathF.Round(exact.Y));
            if (raw.Count == 0 || raw[^1] != point) raw.Add(point);
        }
        return raw;
    }

    /// <summary>How far the line is from the circle at most. The ends stay on whole pixels.</summary>
    private static double Roughness(IReadOnlyList<PagePoint> line) =>
        line.Skip(10).SkipLast(10).Max(point => Math.Abs(Distance(point, new PagePoint(100, 100)) - 60));

    /// <summary>The angles between each two pieces of the line, in degrees.</summary>
    private static double[] Bends(PagePoint[] line)
    {
        var bends = new double[line.Length - 2];
        for (var i = 1; i + 1 < line.Length; ++i) {
            var turn = Math.Atan2(line[i + 1].Y - line[i].Y, line[i + 1].X - line[i].X) - Math.Atan2(line[i].Y - line[i - 1].Y, line[i].X - line[i - 1].X);
            bends[i - 1] = Math.IEEERemainder(turn, 2 * Math.PI) * 180 / Math.PI;
        }
        return bends;
    }

    [Fact]
    public void JitterGoesAndTheEndsStay()
    {
        var raw = RawCircle();
        var line = InkSmoothing.Smooth(raw, 1);
        Assert.True(Roughness(line) < 0.6 * Roughness(raw));
        // A circle bends the same everywhere, so what changes from point to point is wobble.
        var bends = Bends(line)[10..^10];
        Assert.True(bends.Zip(bends.Skip(1), (a, b) => Math.Abs(a - b)).Average() < 0.6);
        Assert.Equal((raw[0], raw[^1]), (line[0], line[^1]));
    }

    [Fact]
    public void AFastPenGivesACurveNotAPolygon()
    {
        var line = InkSmoothing.Smooth([.. Enumerable.Range(0, 13).Select(i => OnCircle(i * 0.5))], 1);
        Assert.All(Bends(line), bend => Assert.InRange(bend, -6, 6));
    }

    [Fact]
    public void ANewPointOnlyChangesTheEndOfTheLine()
    {
        var raw = RawCircle();
        var line = InkSmoothing.Smooth(raw, 1);
        var shorter = InkSmoothing.Smooth(raw[..^1], 1);
        Assert.Equal(shorter[..^30], line[..(shorter.Length - 30)]);
    }

    [Fact]
    public void FarFewerPointsGiveTheSameLine()
    {
        var line = InkSmoothing.Smooth(RawCircle(), 1);
        var stored = InkSmoothing.Simplify(line, 0.05);
        Assert.True(stored.Length < line.Length / 2);
        Assert.Equal((line[0], line[^1]), (stored[0], stored[^1]));
        Assert.All(line, point => Assert.True(stored.Zip(stored.Skip(1), (a, b) => {
            var (x, y) = (b.X - a.X, b.Y - a.Y);
            var fraction = Math.Clamp(((point.X - a.X) * x + (point.Y - a.Y) * y) / (x * x + y * y), 0, 1);
            return Distance(point, new PagePoint(a.X + x * fraction, a.Y + y * fraction));
        }).Min() < 0.051));
    }

    [Fact]
    public void SmallLettersKeepTheirSize()
    {
        var loops = Enumerable.Range(0, 200).Select(i => new PagePoint((float)(i * 0.3 + 4 * Math.Cos(i * 0.25)), (float)(4 * Math.Sin(i * 0.25))));
        var line = InkSmoothing.Smooth([.. loops], 1);
        Assert.True(line.Max(point => point.Y) - line.Min(point => point.Y) > 0.88 * 8);
    }

    [Fact]
    public void ShortStrokesAreLeftAlone()
    {
        Assert.Equal([new(1, 2)], InkSmoothing.Smooth([new(1, 2)], 1));
        Assert.Equal([new(1, 2)], InkSmoothing.Smooth([new(1, 2), new(1, 2), new(1, 2)], 1));
        Assert.Equal([new(1, 2), new(5, 2)], InkSmoothing.Smooth([new(1, 2), new(5, 2)], 1));
    }

    [Fact]
    public void ASinglePointBecomesADot()
    {
        var dot = InkSmoothing.Simplify([new(10, 20)], 0.05);
        Assert.Equal(2, dot.Length);
        Assert.Equal(new PagePoint(10, 20), dot[0]);
        Assert.True(Distance(dot[0], dot[1]) < 0.2);
    }

    [Fact]
    public void PressureSetsTheWidthWithinLimits()
    {
        Assert.Equal(2, InkSmoothing.Width(2, 0.5), 3);   // a mouse
        Assert.Equal(0.6, InkSmoothing.Width(2, 0), 3);
        Assert.Equal(4, InkSmoothing.Width(2, 1), 3);
    }
}

public class ImageVersionsTests
{
    private static RenderRequest Request(long version, int page = 0) => new(1, page, new PageBounds(0, 0, 612, 792), 1, 0, false, Version: version);

    [Fact]
    public void TheNewestImageStandsInForTheNextOne()
    {
        var versions = new ImageVersions();
        Assert.Null(versions.Newest(Request(5)));
        Assert.True(versions.Add(Request(5), out var outdated));
        Assert.Null(outdated);
        Assert.Equal(Request(5), versions.Newest(Request(9)));
        Assert.Null(versions.Newest(Request(9, page: 1)));
        Assert.Null(versions.Newest(Request(9) with { Scale = 2 }));

        Assert.True(versions.Add(Request(9), out outdated));
        Assert.Equal(Request(5), outdated);
    }

    [Fact]
    public void ALateRenderDoesntReplaceANewerOne()
    {
        var versions = new ImageVersions();
        Assert.True(versions.Add(Request(9), out _));
        Assert.False(versions.Add(Request(5), out _));
        Assert.Equal(Request(9), versions.Newest(Request(9)));
        Assert.True(versions.Add(Request(9), out var outdated));   // the same again, after the cache had dropped it
        Assert.Null(outdated);
    }
}

public class SmoothScrollerTests
{
    private const double Frame = 1.0 / 60;

    [Fact]
    public void ArrivesAndStops()
    {
        var scroller = new SmoothScroller();
        scroller.Start((0, 500));
        (double X, double Y) position = (0, 0);

        var frames = 0;
        while (scroller.Active && frames < 300) {
            position = scroller.Step(position, Frame);
            ++frames;
        }

        Assert.False(scroller.Active);
        Assert.Equal((0, 500), position);
        Assert.InRange(frames, 10, 60);   // a glide, but under a second
    }

    [Fact]
    public void NeverOvershootsAndSlowsDown()
    {
        var scroller = new SmoothScroller();
        scroller.Start((0, 1000));
        (double X, double Y) position = (0, 0);
        var lastStep = double.MaxValue;

        while (scroller.Active) {
            var next = scroller.Step(position, Frame);
            var step = next.Y - position.Y;
            Assert.InRange(next.Y, position.Y, 1000);
            Assert.True(step <= lastStep + 0.5);
            lastStep = step;
            position = next;
        }
    }

    [Fact]
    public void TheSpeedDoesntDependOnTheRefreshRate()
    {
        double After(int framesPerSecond)
        {
            var scroller = new SmoothScroller();
            scroller.Start((0, 1000));
            (double X, double Y) position = (0, 0);
            for (var i = 0; i < framesPerSecond / 10; ++i) position = scroller.Step(position, 1.0 / framesPerSecond);
            return position.Y;
        }

        Assert.Equal(After(60), After(120), 0);
    }

    [Fact]
    public void AStallDoesntJump()
    {
        var scroller = new SmoothScroller();
        scroller.Start((0, 1000));
        Assert.InRange(scroller.Step((0, 0), 5).Y, 1, 600);
    }

    [Fact]
    public void AnewTargetKeepsItMoving()
    {
        var scroller = new SmoothScroller();
        scroller.Start((0, 100));
        var position = scroller.Step((0, 0), Frame);
        scroller.Start((0, 900));
        Assert.True(scroller.Active);
        Assert.InRange(scroller.Step(position, Frame).Y, 100, 900);   // already past the first target
    }
}

public class PrintingTests : IDisposable
{
    private const string PdfPrinter = "Microsoft Print to PDF";

    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    /// <summary>Skips the test on machines without the optional PDF printer.</summary>
    private sealed class PdfPrinterFactAttribute : FactAttribute
    {
        public PdfPrinterFactAttribute()
        {
            using var printer = Microsoft.Win32.Registry.LocalMachine.OpenSubKey($@"SYSTEM\CurrentControlSet\Control\Print\Printers\{PdfPrinter}");
            if (printer == null) Skip = $"There is no {PdfPrinter} printer";
        }
    }

    private string Print(PdfDocument document, int pages, int first = -1, int last = -1)
    {
        var output = Path.Combine(_folder.Path, $"{Guid.NewGuid()}.pdf");
        using var job = PrintJob.ToPrinter(PdfPrinter, output, first, last);
        job.Print(document, "Test", pages);
        return output;
    }

    [PdfPrinterFact]
    public void PrintsEveryPage()
    {
        using var document = PdfDocument.Open(_folder.Write("a.pdf", TestPdf.Create([(400, 300), (612, 792), (612, 792)])));

        using var printed = PdfDocument.Open(Print(document, 3));

        Assert.Equal(3, printed.PageCount);
    }

    [PdfPrinterFact]
    public void PrintsARange()
    {
        using var document = PdfDocument.Open(_folder.Write("a.pdf", TestPdf.Create([(612, 792), (612, 792), (612, 792), (612, 792)])));

        using var printed = PdfDocument.Open(Print(document, 4, 1, 2));

        Assert.Equal(2, printed.PageCount);
    }

    [PdfPrinterFact]
    public void ACancelledPrintLeavesNothing()
    {
        using var document = PdfDocument.Open(_folder.Write("a.pdf", TestPdf.Create([(612, 792), (612, 792)])));
        var output = Path.Combine(_folder.Path, "cancelled.pdf");
        using (var job = PrintJob.ToPrinter(PdfPrinter, output)) {
            job.Cancel();
            Assert.False(job.Print(document, "Test", 2));
        }
        Assert.True(!File.Exists(output) || new FileInfo(output).Length == 0);
    }

    [Fact]
    public void OnlyTheNamedJobIsDeleted() => Assert.Equal(0, Spooler.Delete($"no such job {Guid.NewGuid()}", DateTime.UtcNow));

    [PdfPrinterFact]
    public void ThePrintedPageHasTheContent()
    {
        using var document = PdfDocument.Open(_folder.Write("a.pdf", TestPdf.Create([(612, 792)])));

        using var printed = PdfDocument.Open(Print(document, 1));

        var image = printed.Render(new RenderRequest(printed.Uid, 0, printed.GetPageBounds(0), 1, 0, false));
        var hasRed = false;
        for (var i = 0; i + 3 < image.Pixels.Length && !hasRed; i += 4)
            hasRed = image.Pixels[i + 2] > 200 && image.Pixels[i] < 60 && image.Pixels[i + 1] < 60;
        Assert.True(hasRed);
    }

    [PdfPrinterFact]
    public void AnnotationsPrint()
    {
        using var plain = PdfDocument.Open(_folder.Write("plain.pdf", TestPdf.CreateWithText(["Hello world"])));
        using var marked = PdfDocument.Open(_folder.Write("marked.pdf", TestPdf.CreateWithText(["Hello world"])));
        marked.FinishOpen();
        marked.AddFreeText(0, new PageBounds(100, 300, 500, 400), new RichText("Printed note"), new TextStyle(TextStyle.Helvetica, 40, "#0000FF"));

        static byte[] Pixels(PdfDocument d) => d.Render(new RenderRequest(d.Uid, 0, d.GetPageBounds(0), 1, 0, false)).Pixels;
        using var first = PdfDocument.Open(Print(plain, 1));
        using var second = PdfDocument.Open(Print(marked, 1));

        Assert.NotEqual(Pixels(first), Pixels(second));
    }

    [Fact]
    public void AnUnknownPrinterGivesAnError()
    {
        Assert.Throws<EngineException>(() => PrintJob.ToPrinter("No such printer", ""));
    }
}

public class ModelTests
{
    [Fact]
    public void ColoursParse()
    {
        Assert.Equal(new RgbColor(1, 235 / 255f, 59 / 255f), RgbColor.Parse("#FFEB3B"));
        Assert.Equal(new RgbColor(0, 0, 0), RgbColor.Parse("nonsense"));
    }

    [Fact]
    public void NormalizedRectIgnoresTheDragDirection()
    {
        Assert.Equal(new PageBounds(1, 2, 5, 6), PageBounds.Normalized(new PagePoint(5, 2), new PagePoint(1, 6)));
    }

    [Fact]
    public void QuadBoundsCoverEveryCorner()
    {
        var quad = new Quad(new PagePoint(1, 2), new PagePoint(9, 3), new PagePoint(0, 8), new PagePoint(7, 9));
        Assert.Equal(new PageBounds(0, 2, 9, 9), quad.Bounds);
    }
}

public class PageTransformTests
{
    private static readonly PageBounds s_bounds = new(10, 20, 210, 320);

    [Theory]
    [InlineData(0)]
    [InlineData(90)]
    [InlineData(180)]
    [InlineData(270)]
    public void RoundTripsAtEveryRotation(int rotation)
    {
        var transform = new PageTransform(s_bounds, rotation, 100, 50, 400, 600);
        var point = new PagePoint(60, 245);

        var (x, y) = transform.ToView(point);
        var back = transform.ToPage(x, y);

        Assert.Equal(point.X, back.X, 3);
        Assert.Equal(point.Y, back.Y, 3);
    }

    [Fact]
    public void TheCropBoxOriginMapsToTheTopLeft()
    {
        var transform = new PageTransform(s_bounds, 0, 100, 50, 400, 600);
        Assert.Equal((100, 50), transform.ToView(new PagePoint(10, 20)));
    }

    [Fact]
    public void RotatingClockwiseMovesTheTopLeftToTheTopRight()
    {
        var transform = new PageTransform(s_bounds, 90, 0, 0, 300, 200);
        Assert.Equal((300, 0), transform.ToView(new PagePoint(10, 20)));
    }

    [Fact]
    public void ContainsMeansInsideThePage()
    {
        var transform = new PageTransform(s_bounds, 0, 100, 50, 400, 600);
        Assert.True(transform.Contains(100, 50));
        Assert.False(transform.Contains(99, 50));
        Assert.False(transform.Contains(500, 650));
    }

    /// <summary>Where the edges of the red square are in the image, to a part of a pixel.</summary>
    private static double Edge(RenderedImage image, bool across, bool start)
    {
        var (length, lines) = across ? (image.Width, image.Height) : (image.Height, image.Width);
        for (var k = 0; k < lines; k += 10) {
            var line = new double[length];   // how red each pixel is
            for (var i = 0; i < length; ++i) {
                var (x, y) = across ? (i, k) : (k, i);
                line[i] = (255 - image.Pixels[(y * image.Width + x) * 4]) / 255.0;
            }
            if (line.Max() < 1) continue;
            var inside = Array.IndexOf(line, 1);
            return start ? inside - line[..inside].Sum() : inside + line[inside..].Sum();
        }
        throw new InvalidOperationException("no square");
    }

    [Theory]
    [InlineData(0, 1.337)]
    [InlineData(90, 1.337)]
    [InlineData(180, 1.337)]
    [InlineData(270, 1.337)]
    [InlineData(0, 0.913)]
    [InlineData(90, 0.913)]
    [InlineData(180, 0.913)]
    [InlineData(270, 0.913)]
    public void WhatIsDrawnOverTheImageFitsToAPartOfAPixel(int rotation, double scale)
    {
        const double dpiScale = 1.5;
        using var folder = new TempFolder();
        using var document = PdfDocument.Open(folder.Write("a.pdf", TestPdf.Create([(401, 303)])));
        var bounds = document.GetPageBounds(0);
        var image = document.Render(new RenderRequest(document.Uid, 0, bounds, scale * dpiScale, rotation, false));
        var transform = PageTransform.OfImage(bounds, rotation, scale, dpiScale, 10.4, 20.9);

        var a = transform.ToView(new PagePoint(TestPdf.SquareX, 303 - TestPdf.SquareY));
        var b = transform.ToView(new PagePoint(TestPdf.SquareX + TestPdf.SquareSize, 303 - TestPdf.SquareY - TestPdf.SquareSize));
        var (left, top) = (Math.Round(10.4 * dpiScale), Math.Round(20.9 * dpiScale));   // where the image is drawn
        Assert.Equal(left + Edge(image, across: true, start: true), Math.Min(a.X, b.X) * dpiScale, 0.1);   // the image has 17 shades across an edge
        Assert.Equal(left + Edge(image, across: true, start: false), Math.Max(a.X, b.X) * dpiScale, 0.1);   // the image has 17 shades across an edge
        Assert.Equal(top + Edge(image, across: false, start: true), Math.Min(a.Y, b.Y) * dpiScale, 0.1);   // the image has 17 shades across an edge
        Assert.Equal(top + Edge(image, across: false, start: false), Math.Max(a.Y, b.Y) * dpiScale, 0.1);   // the image has 17 shades across an edge
    }

    [Fact]
    public void MatchesWhereMuPdfDrawsARotatedPage()
    {
        // The red square's top left corner, in page space, on a 400x300 page.
        var corner = new PagePoint(TestPdf.SquareX, 300 - TestPdf.SquareY - TestPdf.SquareSize);
        var transform = new PageTransform(new PageBounds(0, 0, 400, 300), 90, 0, 0, 300, 400);
        using var folder = new TempFolder();
        using var document = PdfDocument.Open(folder.Write("a.pdf", TestPdf.Create([(400, 300)])));
        var image = document.Render(new RenderRequest(document.Uid, 0, document.GetPageBounds(0), 1, 90, false));

        var (x, y) = transform.ToView(new PagePoint(corner.X + 5, corner.Y + 5));
        var i = ((int)y * image.Width + (int)x) * 4;

        Assert.Equal(255, image.Pixels[i + 2]);   // red
        Assert.Equal(0, image.Pixels[i]);         // no blue
    }
}

public class PageLabelTests
{
    [Fact]
    public void PlainNumbersAreNotUseful()
    {
        Assert.Null(PageLabels.Useful(["1", "2", "3"]));
        Assert.NotNull(PageLabels.Useful(["i", "ii", "1"]));
    }

    [Fact]
    public void ALabelWinsOverAPosition()
    {
        string[] labels = ["i", "ii", "1", "2"];
        Assert.Equal(2, PageLabels.Find(labels, 4, "1"));
        Assert.Equal(1, PageLabels.Find(labels, 4, " II "));
    }

    [Fact]
    public void FallsBackToThePosition()
    {
        Assert.Equal(2, PageLabels.Find(null, 4, "3"));
        Assert.Equal(-1, PageLabels.Find(null, 4, "9"));
        Assert.Equal(-1, PageLabels.Find(null, 4, "x"));
        Assert.Equal(-1, PageLabels.Find(null, 4, ""));
    }
}

public class DocumentSearchTests : IDisposable
{
    private static readonly TimeSpan s_timeout = TimeSpan.FromSeconds(30);

    private readonly TempFolder _folder = new();
    private readonly Lock _ui = new();

    public void Dispose() => _folder.Dispose();

    private PdfDocument Open(params string[][] pages) => PdfDocument.Open(_folder.Write($"{Guid.NewGuid()}.pdf", TestPdf.CreateWithText(pages)));

    // Stands in for the UI thread: one callback at a time.
    private void Post(Action action)
    {
        lock (_ui) action();
    }

    private async Task Finish(DocumentSearch search)
    {
        var waited = Stopwatch.StartNew();
        while (true) {
            lock (_ui) if (!search.Running) return;
            Assert.True(waited.Elapsed < s_timeout, "The search didn't finish");
            await Task.Delay(5);
        }
    }

    [Fact]
    public async Task FindsMatchesAcrossPages()
    {
        using var document = Open(["apple"], ["none"], ["apple apple"]);
        using var search = new DocumentSearch(document, () => 3, Post);

        lock (_ui) search.Start("apple", 0, default);
        await Finish(search);

        Assert.Equal(3, search.Matches.Count);
        Assert.Equal([0, 2, 2], search.Matches.Select(match => match.Page));
        Assert.Equal(2, search.MatchesOnPage(2).Count());
        Assert.Empty(search.MatchesOnPage(1));
    }

    [Fact]
    public async Task StartsAtTheCurrentPage()
    {
        using var document = Open(["apple"], ["none"], ["apple"]);
        using var search = new DocumentSearch(document, () => 3, Post);

        lock (_ui) search.Start("apple", 1, default);
        await Finish(search);

        Assert.Equal(2, search.Current?.Page);
    }

    [Fact]
    public async Task WrapsAroundWhenNothingFollows()
    {
        using var document = Open(["apple"], ["none"]);
        using var search = new DocumentSearch(document, () => 2, Post);

        lock (_ui) search.Start("apple", 1, default);
        await Finish(search);

        Assert.Equal(0, search.Current?.Page);
    }

    [Theory]
    [InlineData(0)]   // a match follows
    [InlineData(2)]   // it wraps around
    public async Task ARepeatedSearchLeavesTheViewWhereItIs(int fromPage)
    {
        using var document = Open(["none"], ["apple"], ["none"]);
        using var search = new DocumentSearch(document, () => 3, Post);
        var shown = 0;
        search.CurrentChanged += () => ++shown;

        lock (_ui) search.Start("apple", fromPage, default, showFirst: false);
        await Finish(search);

        lock (_ui) {
            Assert.Equal(1, search.Current?.Page);
            Assert.Equal(0, shown);
            search.Next();
            Assert.Equal(1, shown);
        }
    }

    [Fact]
    public async Task NextAndPreviousWrap()
    {
        using var document = Open(["apple apple"]);
        using var search = new DocumentSearch(document, () => 1, Post);
        lock (_ui) search.Start("apple", 0, default);
        await Finish(search);

        lock (_ui) {
            Assert.Equal(0, search.CurrentIndex);
            search.Previous();
            Assert.Equal(1, search.CurrentIndex);
            search.Next();
            Assert.Equal(0, search.CurrentIndex);
        }
    }

    [Fact]
    public void PreviousStartsAtTheLastMatchWhenNoneIsCurrentYet()
    {
        using var document = Open(["apple apple apple"], ["apple"]);
        var posted = new System.Collections.Concurrent.BlockingCollection<Action>();
        using var search = new DocumentSearch(document, () => 2, posted.Add);
        search.Start("apple", 1, default);
        Assert.True(posted.TryTake(out var firstPage, s_timeout));
        firstPage();
        Assert.Equal(-1, search.CurrentIndex);

        search.Previous();

        Assert.Equal(2, search.CurrentIndex);
    }

    [Fact]
    public async Task ANewSearchReplacesTheOld()
    {
        using var document = Open(["apple apple pear"]);
        using var search = new DocumentSearch(document, () => 1, Post);

        lock (_ui) {
            search.Start("apple", 0, default);
            search.Start("pear", 0, default);
        }
        await Finish(search);

        Assert.Single(search.Matches);
    }

    [Fact]
    public async Task ABlankNeedleClears()
    {
        using var document = Open(["apple"]);
        using var search = new DocumentSearch(document, () => 1, Post);
        lock (_ui) search.Start("apple", 0, default);
        await Finish(search);
        Assert.Single(search.Matches);
        Assert.Equal("apple", search.Needle);

        lock (_ui) search.Start("   ", 0, default);
        Assert.Empty(search.Matches);
        Assert.Equal("", search.Needle);
        Assert.False(search.Running);
    }
}
