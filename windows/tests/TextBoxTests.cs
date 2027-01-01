using Waddle.Engine;

namespace Waddle.Tests;

public class RichTextTests
{
    private static readonly TextStyle s_style = new(TextStyle.Helvetica, 14, "#102030");

    [Fact]
    public void FormattedTextSurvivesTheRoundTrip()
    {
        var text = new RichText([
            new TextParagraph(runs: [new("a <b> & \"c\""), new(" bold", Bold: true), new(" all", true, true, true)]),
            new TextParagraph(),
            new TextParagraph(ListKind.Bulleted, 0, new TextRun("one")),
            new TextParagraph(ListKind.Numbered, 12, new TextRun("two", Underline: true)),
            new TextParagraph(runs: new TextRun("tail  end")),
        ]);
        Assert.Equal("a <b> & \"c\" bold all\n\n\u2022 one\n12. two\ntail  end", text.Plain);
        Assert.Equal(text, RichText.Read(text.Plain, text.ToXhtml(s_style), RichText.DefaultStyle(s_style)));
        Assert.Equal("font-family:Helvetica;font-size:14.00pt;color:#102030", RichText.DefaultStyle(s_style));
        Assert.False(text.Has(TextFormat.Bold));
    }

    [Fact]
    public void TheXhtmlIsWhatTheLinuxAppWrites()
    {
        var text = new RichText([
            new TextParagraph(runs: [new("a "), new("b", Bold: true, Underline: true)]),
            new TextParagraph(),
            new TextParagraph(ListKind.Bulleted, 0, new TextRun("item")),
        ]);
        Assert.Equal("<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\" style=\"font-family:Times;font-size:12.00pt;color:#ff0000\">" +
                     "<p>a <span style=\"font-weight:bold;text-decoration:underline\">b</span></p><p>\u00A0</p>" +
                     "<p style=\"margin-left:18.00pt;text-indent:-7.20pt\">\u2022 item</p></body>",
                     text.ToXhtml(new TextStyle(TextStyle.Times, 12, "#FF0000")));
    }

    [Fact]
    public void AMarkerTypedByHandIsText()
    {
        Assert.False(new RichText("\u2022 typed\n1. by hand").IsFormatted);
        Assert.Equal("a\nb\nc", new RichText("a\r\nb\rc").Plain);
    }

    [Fact]
    public void EmptyLinesDontCountForAList()
    {
        var bullets = new RichText([new TextParagraph(ListKind.Bulleted, 0, new TextRun("x")), new TextParagraph(), new TextParagraph(ListKind.Bulleted, 0, new TextRun("y"))]);
        Assert.True(bullets.Has(TextFormat.BulletedList));
        Assert.False(bullets.Has(TextFormat.NumberedList));
    }

    // As Acrobat writes it.
    private const string AcrobatStyle = "font: bold Helvetica,sans-serif 12.0pt; text-align:left; color:#E52237 ";
    private const string AcrobatXhtml =
        "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:xfa=\"http://www.xfa.org/schema/xfa-data/1.0/\" " +
        "xfa:APIVersion=\"Acrobat:11.0.0\" xfa:spec=\"2.0.2\">\n<p dir=\"ltr\"><span style=\"font-weight:normal\">one </span>" +
        "<span style=\"font-style:italic;text-decoration:underline\">two</span></p>\n<p>three<br/>four</p></body>";
    private const string AcrobatContents = "one two\rthree\rfour";

    [Fact]
    public void ReadsWhatOtherProgramsWrite()
    {
        var text = RichText.Read(AcrobatContents, AcrobatXhtml, AcrobatStyle);
        Assert.Equal("one two\nthree\nfour", text.Plain);
        Assert.Equal([new("one "), new("two", true, true, true)], text.Paragraphs[0].Runs);
        Assert.Equal([new("four", Bold: true)], text.Paragraphs[2].Runs);
    }

    [Fact]
    public void ThePlainTextWinsIfTheXhtmlIsBrokenOrOutOfDate()
    {
        Assert.Equal(new RichText(AcrobatContents), RichText.Read(AcrobatContents, AcrobatXhtml[..^10], AcrobatStyle));
        Assert.Equal(new RichText("new"), RichText.Read("new", AcrobatXhtml, AcrobatStyle));
    }

    [Fact]
    public void MovingABoxLeavesItsFormattingAlone()
    {
        using var folder = new TempFolder();
        var body = AcrobatXhtml.Replace("(", "\\(").Replace(")", "\\)");
        using var document = PdfDocument.Open(folder.Write("a.pdf", TestPdf.CreateWithAnnotation(
            "<< /Type /Annot /Subtype /FreeText /Rect [72 600 272 680] /Contents (one two\\rthree\\rfour) " +
            $"/DA (/Helv 12 Tf 0 g) /DS ({AcrobatStyle}) /RC ({body}) >>")));
        document.FinishOpen();
        var box = document.GetAnnotations(0).Single();
        Assert.Equal((AcrobatXhtml, AcrobatStyle), (box.Xhtml, box.XhtmlStyle));

        document.EditFreeText(0, box, box.Box.Offset(20, 0), box.BoxText, box.BoxStyle);
        var moved = document.GetAnnotations(0).Single();
        Assert.Equal(box.Box.X0 + 20, moved.Box.X0, 2);
        Assert.Equal((AcrobatXhtml, AcrobatStyle), (moved.Xhtml, moved.XhtmlStyle));
    }
}

public class TextBoxTests : IDisposable
{
    private const string Words = "The quick brown fox jumps over the lazy dog and runs on ";

    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private PdfDocument Open(byte[]? pdf = null)
    {
        var document = PdfDocument.Open(_folder.Write($"{Guid.NewGuid()}.pdf", pdf ?? TestPdf.CreateWithContent("")));
        document.FinishOpen();
        return document;
    }

    private static RichText Formatted() => new([
        new TextParagraph(runs: new TextRun("a")),
        new TextParagraph(),
        new TextParagraph(runs: [new(Words, Bold: true), new("slanted and lined", Italic: true, Underline: true)]),
        new TextParagraph(ListKind.Bulleted, 0, new TextRun(Words)),
        new TextParagraph(ListKind.Numbered, 10, new TextRun("self-explanatory g")),
        new TextParagraph(ListKind.Numbered, 11),
    ]);

    public static TheoryData<string, string> Boxes()
    {
        var data = new TheoryData<string, string>();
        foreach (var font in new[] { TextStyle.Helvetica, TextStyle.Times, TextStyle.Courier })
            foreach (var text in new[] { "gjpq", Words + Words + Words, $"a\n\n{Words}\nend g", "self-explanatory well-known up-to-date g", "  two  spaces  ", "formatted" })
                data.Add(font, text);
        return data;
    }

    private static RichText Text(string name) => name == "formatted" ? Formatted() : new RichText(name);

    private static RenderRequest Page(PdfDocument document, double scale = 1.7, int rotation = 0) =>
        new(document.Uid, 0, document.GetPageBounds(0), scale, rotation, false);

    /// <summary>The lowest row that has any of the text.</summary>
    private static int LastRow(RenderedImage image)
    {
        var at = Array.FindLastIndex(image.Pixels, value => value < 160);
        return at < 0 ? -1 : at / 4 / image.Width;
    }

    [Theory]
    [MemberData(nameof(Boxes))]
    public void ABoxOfTheMeasuredSizeShowsAllOfTheText(string font, string name)
    {
        var text = Text(name);
        var style = new TextStyle(font, 14, "#000000");
        var height = (float)text.Height(style, 123);
        int Drawn(float boxHeight)
        {
            using var document = Open();
            document.AddFreeText(0, new PageBounds(50, 50, 173, 50 + boxHeight), text, style);
            return LastRow(document.Render(Page(document)));
        }
        var all = Drawn(600);   // in a box that is far bigger
        Assert.True(all > 100);
        Assert.InRange(Drawn(height), all - 1, all + 1);
        if (name != "formatted" && !name.EndsWith(' ')) Assert.True(Drawn(height - 16.8f) < all - 5);
    }

    [Theory]
    [MemberData(nameof(Boxes))]
    public void AnOpenBoxLooksExactlyLikeThePage(string font, string name)
    {
        using var document = Open();
        var box = new PageBounds(50.3f, 60.2f, 190.3f, 400.2f);
        var style = new TextStyle(font, 13.5, "#C02040");
        CompareWithThePage(document, () => document.OpenTextBox(0, -1), box, Text(name), style, index: -1);
    }

    [Theory]
    [InlineData(0, 0)]
    [InlineData(90, 90)]
    [InlineData(90, 0)]
    [InlineData(0, 270)]
    [InlineData(0, 180)]
    public void ABoxFromElsewhereKeepsItsBorderAndItsDirection(int pageRotate, int boxRotate)
    {
        using var document = Open(TestPdf.CreateWithAnnotation(
            "<< /Type /Annot /Subtype /FreeText /Rect [100 400 300 540] /Contents (Boxed) /DA (/Helv 12 Tf 0 g) " +
            $"/C [1 1 0.6] /BS << /W 3 >> /Q 1 /Rotate {boxRotate} >>", pageRotate));
        var info = document.GetAnnotations(0).Single();
        CompareWithThePage(document, () => document.OpenTextBox(0, 0), info.Box.Offset(5, 7), Formatted(), info.BoxStyle with { Size = 11 }, index: 0);
    }

    private static void CompareWithThePage(PdfDocument document, Func<TextBoxPreview> open, PageBounds box, RichText text, TextStyle style, int index)
    {
        using var preview = open();
        preview.Update(box, text, style);
        if (index < 0) document.AddFreeText(0, box, text, style);
        else document.EditFreeText(0, document.GetAnnotations(0)[index], box, text, style);
        foreach (var rotation in new[] { 0, 90 }) {
            var request = Page(document, rotation: rotation);
            var expected = document.Render(request);
            var typed = preview.Render(request with { Tile = new PixelRect(0, 0, expected.Width, expected.Height) });
            var worst = 0;
            var ink = false;
            for (var i = 0; i < expected.Pixels.Length; i += 4) {
                var clear = 255 - typed.Pixels[i + 3];
                ink |= expected.Pixels[i] < 100;
                for (var c = 0; c < 3; ++c) worst = Math.Max(worst, Math.Abs(typed.Pixels[i + c] + clear - expected.Pixels[i + c]));
            }
            Assert.True(ink);
            Assert.InRange(worst, 0, 2);   // rounding
        }
    }

    [Theory]
    [MemberData(nameof(Boxes))]
    public void TheCaretFollowsTheText(string font, string name)
    {
        using var document = Open();
        using var preview = document.OpenTextBox(0, -1);
        var text = Text(name);
        var style = new TextStyle(font, 14, "#000000");
        var box = new PageBounds(50, 50, 173, 450);
        var layout = new TextBoxLayout(text, style, box, 0, preview.Update(box, text, style));
        var typed = new TextBoxEditor(text).Text;

        Assert.Equal(Math.Round(text.Height(style, 123) / (14 * TextStyle.LineHeight)), layout.LineCount);
        var before = layout.CaretAt(0);
        Assert.InRange(before.Bottom.Y, 50 + 14, 50 + 14 * 1.2);
        for (var i = 1; i <= typed.Length; ++i) {
            var caret = layout.CaretAt(i);
            Assert.InRange(caret.Top.X, 49.9, 173 + 14);
            // Further right on the same line, or on a later one.
            Assert.True(caret.Top.Y > before.Top.Y + 10 || (Math.Abs(caret.Top.Y - before.Top.Y) < 0.1 && caret.Top.X > before.Top.X), $"at {i}");
            before = caret;
            // A click there gives the position back.
            var middle = new PagePoint(caret.Top.X + 0.1f, (caret.Top.Y + caret.Bottom.Y) / 2);
            Assert.Equal(i, layout.PositionAt(middle));
        }
        var selected = layout.Selection(0, typed.Length).ToArray();
        Assert.Equal(layout.LineCount, selected.Length);
        Assert.All(selected, quad => Assert.True(quad.Bounds.Width >= 0 && quad.Bounds.Height > 14));
    }

    [Fact]
    public void ArrowKeysFollowTheLinesAsTheyAreShown()
    {
        using var document = Open();
        using var preview = document.OpenTextBox(0, -1);
        var text = new RichText("The quick brown fox jumps\nend");
        var style = new TextStyle(TextStyle.Courier, 10, "#000000");   // 6 points per character
        var box = new PageBounds(50, 50, 50 + 6 * 12, 200);
        var layout = new TextBoxLayout(text, style, box, 0, preview.Update(box, text, style));
        Assert.Equal(4, layout.LineCount);   // "The quick ", "brown fox ", "jumps", "end"

        var along = double.NaN;
        var at = layout.LineAbove(8, 1, ref along);
        Assert.Equal(18, at);
        at = layout.LineAbove(at, 1, ref along);
        Assert.Equal(25, at);   // the shorter line's end
        at = layout.LineAbove(at, -1, ref along);
        Assert.Equal(18, at);   // and back to the column it came from
        Assert.Equal((10, 19), (layout.LineEdge(13, end: false), layout.LineEdge(13, end: true)));
        Assert.Equal((20, 25), (layout.LineEdge(22, end: false), layout.LineEdge(22, end: true)));
        Assert.Equal(0, layout.LineAbove(3, -1, ref along));
    }

    [Fact]
    public void FormattedTextIsDrawnRightAfterAnUndo()
    {
        var text = new RichText([new TextParagraph(runs: new TextRun("The quick brown fox", Bold: true))]);
        var courier = new TextStyle(TextStyle.Courier, 20, "#000000");
        var box = new PageBounds(50, 50, 450, 80);
        using var fresh = Open();
        fresh.AddFreeText(0, box, text, courier);
        var expected = fresh.Render(Page(fresh)).Pixels;

        using var document = Open();
        document.AddFreeText(0, box, text, courier);
        document.Undo();
        // Takes the object numbers that the fonts had.
        document.AddFreeText(0, new PageBounds(50, 400, 450, 430), text, new TextStyle(TextStyle.Times, 20, "#FFFFFF"));
        document.AddFreeText(0, box, text, courier);
        Assert.Equal(expected, document.Render(Page(document)).Pixels);
        document.Undo();
        document.Redo();
        Assert.Equal(expected, document.Render(Page(document)).Pixels);
    }

    [Fact]
    public void FormattingSurvivesSavingAndANewColourAndSize()
    {
        var path = _folder.Write("saved.pdf", TestPdf.CreateWithContent(""));
        using (var document = PdfDocument.Open(path)) {
            document.FinishOpen();
            document.AddFreeText(0, new PageBounds(50, 50, 300, 400), Formatted(), new TextStyle(TextStyle.Times, 20, "#123456"));
            document.Save();
        }
        using var reopened = PdfDocument.Open(path);
        reopened.FinishOpen();
        var box = reopened.GetAnnotations(0).Single();
        Assert.Equal(Formatted(), box.BoxText);
        Assert.Equal(new TextStyle(TextStyle.Times, 20, "#123456"), box.BoxStyle);

        reopened.SetAnnotationColor(0, 0, "#FF0000");
        reopened.SetAnnotationFontSize(0, 0, 10);
        box = reopened.GetAnnotations(0).Single();
        Assert.Equal(Formatted(), box.BoxText);
        Assert.Equal(new TextStyle(TextStyle.Times, 10, "#FF0000"), box.BoxStyle);
        Assert.Equal("font-family:Times;font-size:10.00pt;color:#ff0000", box.XhtmlStyle);

        // Without formatting it is a plain box again.
        reopened.EditFreeText(0, box, box.Box, new RichText("plain"), box.BoxStyle);
        box = reopened.GetAnnotations(0).Single();
        Assert.Equal(("plain", "", ""), (box.Contents, box.Xhtml, box.XhtmlStyle));
    }

    [Theory]
    [InlineData("Привет, мир")]
    [InlineData("مرحبا بالعالم")]
    [InlineData("你好，世界")]
    [InlineData("emoji \U0001F600 end")]
    [InlineData("tab\there")]
    public void OtherScriptsDontConfuseTheCaret(string typed)
    {
        using var document = Open();
        using var preview = document.OpenTextBox(0, -1);
        var text = new RichText(typed);
        var style = new TextStyle(TextStyle.Helvetica, 14, "#000000");
        var box = new PageBounds(50, 50, 400, 100);
        var layout = new TextBoxLayout(text, style, box, 0, preview.Update(box, text, style));
        for (var i = 0; i <= typed.Length; ++i) Assert.InRange(layout.CaretAt(i).Top.X, 45, 405);
        Assert.InRange(layout.LineCount, 1, 2);
    }
}

public class TextBoxEditorTests
{
    /// <summary>Types as the control does: the whole text, and the caret after what is new.</summary>
    private static void Type(TextBoxEditor editor, string added)
    {
        foreach (var c in added) {
            var (start, end) = (editor.SelectionStart, editor.SelectionEnd);
            editor.Type(editor.Text[..start].Replace('\n', '\r') + (c == '\n' ? '\r' : c) + editor.Text[end..].Replace('\n', '\r'), start + 1);
        }
    }

    private static void Backspace(TextBoxEditor editor)
    {
        var (start, end) = (editor.SelectionStart, editor.SelectionEnd);
        if (start == end) --start;
        editor.Type(editor.Text[..start] + editor.Text[end..], start);
    }

    [Fact]
    public void FormatsAreForTheNextTextTheWordOrTheSelection()
    {
        var editor = new TextBoxEditor(new RichText());
        Type(editor, "plain ");
        editor.Toggle(TextFormat.Bold);
        Assert.True(editor.Has(TextFormat.Bold));
        Type(editor, "bold");
        editor.Toggle(TextFormat.Bold);
        Type(editor, " word");
        Assert.False(editor.Has(TextFormat.Bold));
        editor.Select(13, 13);   // inside "word"
        editor.Toggle(TextFormat.Italic);
        Assert.True(editor.Has(TextFormat.Italic));
        editor.Select(0, 6);
        editor.Toggle(TextFormat.Underline);
        Assert.True(editor.Has(TextFormat.Underline));
        Assert.False(editor.Has(TextFormat.Italic));

        Assert.Equal([new("plain ", Underline: true), new("bold", Bold: true), new(" "), new("word", Italic: true)],
                     editor.ToRichText().Paragraphs.Single().Runs);
    }

    [Fact]
    public void TypingOverASelectionKeepsItsLook()
    {
        var editor = new TextBoxEditor(new RichText([new TextParagraph(runs: [new("aa "), new("bold", Bold: true), new(" cc")])]));
        editor.Select(7, 3);
        Type(editor, "new");
        Assert.Equal([new("aa "), new("new", Bold: true), new(" cc")], editor.ToRichText().Paragraphs.Single().Runs);
    }

    [Fact]
    public void RepeatedLettersAreAddedWhereTheCaretIs()
    {
        var editor = new TextBoxEditor(new RichText([new TextParagraph(runs: [new("a", Bold: true), new("aaa")])]));
        editor.Select(3, 3);
        Type(editor, "a");
        Assert.Equal([new("a", Bold: true), new("aaaa")], editor.ToRichText().Paragraphs.Single().Runs);
        Assert.Equal(4, editor.Caret);
    }

    [Fact]
    public void ListsGoOnAndEnd()
    {
        var editor = new TextBoxEditor(new RichText());
        editor.Toggle(TextFormat.NumberedList);
        Type(editor, "one\n");
        Assert.True(editor.Has(TextFormat.NumberedList));
        Type(editor, "three");
        editor.Select(4, 4);
        Type(editor, "two\n");
        editor.Select(editor.Text.Length, editor.Text.Length);
        Assert.False(editor.LeaveList(backspace: false));   // the item has text
        Type(editor, "\n");
        Assert.True(editor.LeaveList(backspace: false));
        Assert.False(editor.Has(TextFormat.NumberedList));
        Type(editor, "after");
        Assert.Equal("1. one\n2. two\n3. three\nafter", editor.ToRichText().Plain);

        // Backspace at the start of an item takes it out of the list, which goes on after it.
        editor = new TextBoxEditor(editor.ToRichText());
        Assert.Equal("one\ntwo\nthree\nafter", editor.Text);   // the numbers aren't text
        editor.Select(4, 4);
        Assert.True(editor.LeaveList(backspace: true));
        Assert.Equal("1. one\ntwo\n2. three\nafter", editor.ToRichText().Plain);
        Assert.Equal("1. one\ntwo\n2. three\nafter", new TextBoxEditor(editor.ToRichText()).ToRichText().Plain);
        Assert.False(editor.LeaveList(backspace: true));

        // From one kind to the other, and back to none.
        editor.Select(0, editor.Text.Length);
        editor.Toggle(TextFormat.BulletedList);
        Assert.Equal("\u2022 one\n\u2022 two\n\u2022 three\n\u2022 after", editor.ToRichText().Plain);
        Assert.True(editor.Undo());
        Assert.False(editor.Has(TextFormat.BulletedList));
        Assert.True(editor.Redo());
        editor.Toggle(TextFormat.BulletedList, everywhere: true);
        Assert.False(editor.ToRichText().IsFormatted);
    }

    [Fact]
    public void ListsSkipEmptyLinesAndJoinTheirNeighbours()
    {
        var editor = new TextBoxEditor(new RichText("a\n\nb\nc"));
        editor.Select(0, 4);
        editor.Toggle(TextFormat.NumberedList);
        Assert.Equal("1. a\n\n2. b\nc", editor.ToRichText().Plain);
        editor.Select(5, 5);
        editor.Toggle(TextFormat.NumberedList);
        Assert.Equal("1. a\n\n2. b\n3. c", editor.ToRichText().Plain);
    }

    [Fact]
    public void DeletingALineBreakJoinsTheLines()
    {
        var editor = new TextBoxEditor(new RichText([new TextParagraph(ListKind.Bulleted, 0, new TextRun("one")), new TextParagraph(runs: new TextRun("two", Bold: true))]));
        editor.Select(4, 4);
        Backspace(editor);
        Assert.Equal([new TextParagraph(ListKind.Bulleted, 0, new TextRun("one"), new TextRun("two", Bold: true))], editor.ToRichText().Paragraphs);
        editor.Select(0, editor.Text.Length);
        Backspace(editor);
        Assert.True(editor.ToRichText().IsBlank);
    }

    [Fact]
    public void BoldGoesOnAfterEnter()
    {
        var editor = new TextBoxEditor(new RichText());
        editor.Toggle(TextFormat.Bold);
        Type(editor, "a\nb");
        Assert.True(editor.ToRichText().Has(TextFormat.Bold));
        Type(editor, "\n");
        Assert.True(editor.Has(TextFormat.Bold));
    }

    [Fact]
    public void UndoTakesBackWholeWords()
    {
        var editor = new TextBoxEditor(new RichText());
        Type(editor, "one two");
        Assert.True(editor.Undo());
        Assert.Equal("one ", editor.Text);
        Assert.True(editor.Undo());
        Assert.Equal("", editor.Text);
        Assert.False(editor.Undo());
        Assert.True(editor.Redo());
        Assert.True(editor.Redo());
        Assert.Equal(("one two", 7), (editor.Text, editor.Caret));
        Assert.False(editor.Redo());
    }

    [Fact]
    public void PastedLinesGoOnWithTheList()
    {
        var editor = new TextBoxEditor(new RichText([new TextParagraph(ListKind.Numbered, 5, new TextRun("x"))]));
        editor.Type("xa\rb\rc", 6);
        Assert.Equal("5. xa\n6. b\n7. c", editor.ToRichText().Plain);
    }
}
