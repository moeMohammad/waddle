import AppKit
import PDFKit
import XCTest
@testable import Waddle

final class TextBoxTests: XCTestCase {
    @MainActor private func firstAnnotation(_ pdf: PDFDocument?) throws -> (page: PDFPage, annotation: PDFAnnotation) {
        let page = try XCTUnwrap(pdf?.page(at: 0))
        return (page, try XCTUnwrap(page.annotations.first))
    }

    @MainActor private func mouse(_ type: NSEvent.EventType, at p: NSPoint, in view: WaddlePDFView,
                                  clicks: Int = 1) throws -> NSEvent {
        try XCTUnwrap(NSEvent.mouseEvent(
            with: type, location: view.convert(p, to: nil), modifierFlags: [], timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0, clickCount: clicks, pressure: 1))
    }

    @MainActor private func drag(from a: NSPoint, to b: NSPoint, in view: WaddlePDFView) throws {
        view.mouseDown(with: try mouse(.leftMouseDown, at: a, in: view))
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: b, in: view))
        view.mouseUp(with: try mouse(.leftMouseUp, at: b, in: view))
    }

    @MainActor private func click(at p: NSPoint, in view: WaddlePDFView, clicks: Int = 1) throws {
        view.mouseDown(with: try mouse(.leftMouseDown, at: p, in: view, clicks: clicks))
        view.mouseUp(with: try mouse(.leftMouseUp, at: p, in: view, clicks: clicks))
    }

    @MainActor private func commandKey(_ ch: String, code: UInt16, in window: NSWindow) throws {
        let ev = try XCTUnwrap(NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: window.windowNumber,
            context: nil, characters: ch, charactersIgnoringModifiers: ch, isARepeat: false, keyCode: code))
        NSApp.postEvent(ev, atStart: true)
        window.sendEvent(try XCTUnwrap(NSApp.nextEvent(matching: .keyDown, until: nil, inMode: .default, dequeue: true)))
    }

    @MainActor private func toolbarItem(_ id: NSToolbarItem.Identifier, of view: WaddlePDFView) -> NSToolbarItem? {
        view.window?.toolbar?.items.first { $0.itemIdentifier == id }
    }

    @MainActor private func saveTextPrefs() -> TextBoxStyle { Preferences.textStyle }
    @MainActor private func restoreTextPrefs(_ style: TextBoxStyle) { Preferences.setTextStyle(style) }

    // MARK: RichText /RC /DS /DA format tests

    func testRichTextRoundTripAndEscaping() {
        var text = RichText(plain: "a <b> & \"c\"\n\none\ntwo\ntail  end")
        text.paragraphs[0].add(TextRun(text: " bold", bold: true))
        text.paragraphs[0].add(TextRun(text: " all", bold: true, italic: true, underline: true))
        text.paragraphs[2].list = .bulleted
        text.paragraphs[3].list = .numbered
        text.paragraphs[3].number = 12
        text.paragraphs[3].runs[0].underline = true

        XCTAssertEqual(text.plain, "a <b> & \"c\" bold all\n\n\u{2022} one\n12. two\ntail  end")
        let style = TextBoxStyle(font: .helvetica, size: 14, color: .black)
        let xhtml = text.xhtml(style: style)
        XCTAssertTrue(xhtml.contains("<p>&#160;</p>"), "empty line must be <p>&#160;</p>: \(xhtml)")
        XCTAssertTrue(xhtml.contains("margin-left:"), xhtml)
        XCTAssertTrue(xhtml.contains("text-indent:-"), xhtml)
        XCTAssertEqual(style.defaultStyleString, "font-family:Helvetica;font-size:14.00pt;color:#000000")

        let back = RichText.read(contents: text.plain, xhtml: xhtml, defaultStyle: style.defaultStyleString)
        XCTAssertEqual(back, text)

        XCTAssertFalse(RichText(plain: "\u{2022} typed\n1. by hand").isFormatted)
        XCTAssertEqual(RichText(plain: "a\r\nb\rc").plain, "a\nb\nc")
        XCTAssertFalse(text.has(.bold))

        var bullets = RichText(plain: "x\n\ny")
        bullets.paragraphs[0].list = .bulleted
        bullets.paragraphs[2].list = .bulleted
        XCTAssertTrue(bullets.has(.bulletedList))
        XCTAssertFalse(bullets.has(.numberedList))
    }

    func testRichTextFromOtherProgramsAndContentsWins() {
        let ds = "font: bold Helvetica,sans-serif 12.0pt; text-align:left; color:#E52237 "
        let rc = """
        <?xml version="1.0"?><body xmlns="http://www.w3.org/1999/xhtml" xmlns:xfa="http://www.xfa.org/schema/xfa-data/1.0/" \
        xfa:APIVersion="Acrobat:11.0.0" xfa:spec="2.0.2">\n<p dir="ltr"><span style="font-weight:normal">one </span>\
        <span style="font-style:italic;text-decoration:underline">two</span></p>\n<p>three<br/>four</p></body>
        """
        let contents = "one two\rthree\rfour"
        let parsed = RichText.read(contents: contents, xhtml: rc, defaultStyle: ds)
        XCTAssertEqual(parsed.plain, "one two\nthree\nfour")
        XCTAssertEqual(parsed.paragraphs[0].runs, [
            TextRun(text: "one ", bold: false, italic: false, underline: false),
            TextRun(text: "two", bold: true, italic: true, underline: true),
        ])
        XCTAssertEqual(parsed.paragraphs[2].runs, [TextRun(text: "four", bold: true)])

        // Broken XML or changed /Contents falls back to /Contents.
        XCTAssertEqual(RichText.read(contents: contents, xhtml: String(rc.dropLast(10)), defaultStyle: ds),
                       RichText(plain: contents))
        XCTAssertEqual(RichText.read(contents: "edited elsewhere", xhtml: rc, defaultStyle: ds),
                       RichText(plain: "edited elsewhere"))
    }

    // MARK: PDF round-trip, fonts (/Helv, /TiRo, /Cour) & MuPDF check

    @MainActor func testFontsAndRichTextRoundTripAndMuPDFCheck() throws {
        let loaded = try XCTUnwrap(PDFDocument(data: try XCTUnwrap(TestPDF.blank(pages: 1).dataRepresentation())))
        FreeTextAnnotation.installDelegate(on: loaded)
        let page = try XCTUnwrap(loaded.page(at: 0))

        // 1. Plain multi-line Helvetica box (must omit /RC and /DS).
        let helvStyle = TextBoxStyle(font: .helvetica, size: 12, color: .black)
        let helvBox = AnnotationFactory.freeText(RichText(plain: "Line 1\nLine 2\nLine 3"),
                                                 in: NSRect(x: 72, y: 650, width: 200, height: 60), style: helvStyle)
        page.addAnnotation(helvBox)

        // 2. Plain Courier box (must omit /RC and /DS and keep /Cour).
        let courStyle = TextBoxStyle(font: .courier, size: 14, color: NSColor(srgbRed: 0, green: 0.5, blue: 0, alpha: 1))
        let courBox = AnnotationFactory.freeText(RichText(plain: "Code"),
                                                 in: NSRect(x: 72, y: 560, width: 200, height: 40), style: courStyle)
        page.addAnnotation(courBox)

        // 3. Formatted Times box with bold, italic, underline, empty line, bulleted and numbered list.
        var rich = RichText(plain: "Plain\n\nBullet item\nNumber item")
        rich.paragraphs[0].add(TextRun(text: " Bold", bold: true))
        rich.paragraphs[0].add(TextRun(text: " Italic", italic: true, underline: true))
        rich.paragraphs[2].list = .bulleted
        rich.paragraphs[3].list = .numbered
        rich.paragraphs[3].number = 1
        let richStyle = TextBoxStyle(font: .times, size: 16, color: .red)
        let richBox = AnnotationFactory.freeText(rich, in: NSRect(x: 72, y: 400, width: 260, height: 100), style: richStyle)
        page.addAnnotation(richBox)

        let url = TestPDF.tempURL("textbox-roundtrip")
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(PDFFreeTextPatcher.write(loaded, to: url))

        let back = try XCTUnwrap(PDFDocument(data: try Data(contentsOf: url)))
        FreeTextAnnotation.installDelegate(on: back)
        let backPage = try XCTUnwrap(back.page(at: 0))
        let backAnnots = backPage.annotations.filter { AnnotationFactory.subtype($0) == "FreeText" }
        XCTAssertEqual(backAnnots.count, 3)

        // Verify plain Helvetica box.
        let b0 = backAnnots[0]
        XCTAssertEqual(b0.contents, "Line 1\nLine 2\nLine 3")
        XCTAssertFalse((b0.contents ?? "").contains("\r"))
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: b0).font, .helvetica)
        XCTAssertNil(AnnotationFactory.rawRC(of: b0), "plain box must omit /RC")
        XCTAssertNil(AnnotationFactory.rawDS(of: b0), "plain box must omit /DS")

        // Verify plain Courier box.
        let b1 = backAnnots[1]
        XCTAssertEqual(b1.contents, "Code")
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: b1).font, .courier)
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: b1).size, 14, accuracy: 0.01)
        XCTAssertNil(AnnotationFactory.rawRC(of: b1), "plain box must omit /RC")
        XCTAssertNil(AnnotationFactory.rawDS(of: b1), "plain box must omit /DS")

        // Verify formatted Times box.
        let b2 = backAnnots[2]
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: b2).font, .times)
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: b2).size, 16, accuracy: 0.01)
        XCTAssertEqual(AnnotationFactory.color(of: b2).hexString, "#FF0000")
        XCTAssertEqual(AnnotationFactory.rawDS(of: b2), "font-family:Times;font-size:16.00pt;color:#ff0000")
        XCTAssertEqual(AnnotationFactory.richText(of: b2), rich)

        // If mutool is installed, verify MuPDF renders multi-line text with NO stray '!' and parses /DA, /DS, /RC.
        let mutoolPaths = ["/opt/homebrew/bin/mutool", "/usr/local/bin/mutool"]
        if let mutool = mutoolPaths.first(where: { FileManager.default.isExecutableFile(atPath: $0) }) {
            let txt = try runTool(mutool, ["draw", "-F", "txt", url.path])
            XCTAssertTrue(txt.contains("Line 1"), txt)
            XCTAssertTrue(txt.contains("Line 2"), txt)
            XCTAssertTrue(txt.contains("Plain Bold Italic"), txt)
            XCTAssertFalse(txt.contains("Line 1!"), "MuPDF must not show stray ! at line ends: \(txt)")
            XCTAssertFalse(txt.contains("Line 2!"), "MuPDF must not show stray ! at line ends: \(txt)")
            XCTAssertFalse(txt.contains("Plain Bold Italic!"), "MuPDF must not show stray ! at line ends: \(txt)")

            let js = TestPDF.tempURL("check-mutool").deletingPathExtension().appendingPathExtension("js")
            defer { try? FileManager.default.removeItem(at: js) }
            try """
            var doc = new PDFDocument(\(String(reflecting: url.path)));
            var annots = doc.loadPage(0).getAnnotations();
            for (var i = 0; i < annots.length; i++) {
                var a = annots[i];
                var da = a.getDefaultAppearance();
                var o = a.getObject();
                var rc = o.get("RC");
                var ds = o.get("DS");
                print(JSON.stringify({
                    contents: a.getContents(),
                    font: da.font,
                    size: da.size,
                    hasRC: rc != null && !rc.isNull(),
                    ds: (ds == null || ds.isNull()) ? null : ds.asString()
                }));
            }
            """.write(to: js, atomically: true, encoding: .utf8)
            let muOut = try runTool(mutool, ["run", js.path])
            XCTAssertTrue(muOut.contains("\"font\":\"Helv\""), muOut)
            XCTAssertTrue(muOut.contains("\"font\":\"Cour\""), muOut)
            XCTAssertTrue(muOut.contains("\"hasRC\":false"), muOut)
            XCTAssertTrue(muOut.contains("\"font\":\"TiRo\""), muOut)
            XCTAssertTrue(muOut.contains("\"hasRC\":true"), muOut)
            XCTAssertTrue(muOut.contains("font-family:Times;font-size:16.00pt;color:#ff0000"), muOut)
        }
    }

    private func runTool(_ path: String, _ args: [String]) throws -> String {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: path)
        p.arguments = args
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = Pipe()
        try p.run()
        p.waitUntilExit()
        return String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
    }

    @MainActor func testMoveAndResizePreserveForeignRCAndEditToPlainRemovesIt() throws {
        let ds = "font-family:Times;font-size:12.00pt;color:#000000"
        let rc = "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\" xfa:APIVersion=\"Acrobat:11.0.0\"><p><span style=\"font-weight:bold\">Keep</span></p></body>"
        let pdf = rawPDFWithFreeText(contents: "Keep", da: "/TiRo 12 Tf 0 0 0 rg", ds: ds, rc: rc)
        let (doc, view, url) = try open(pdf)
        let (page, box) = try firstAnnotation(doc.pdf)

        // 1. Move while open via drag tab: must preserve exact /RC and /DS.
        view.editTextBox(box, on: page)
        let frame = TextBoxFrame.frame(for: view.convert(box.bounds, from: page))
        let grip = TextBoxFrame.gripRect(for: frame, in: view.bounds, isFlipped: view.isFlipped)
        let gripCenter = NSPoint(x: grip.midX, y: grip.midY)
        try drag(from: gripCenter, to: NSPoint(x: gripCenter.x + 30 * view.scaleFactor, y: gripCenter.y), in: view)
        XCTAssertNotNil(view.textBoxEditor, "moving via drag tab keeps the box open")
        view.endEditing()
        XCTAssertGreaterThan(box.bounds.minX, 95)

        try doc.write(to: url, ofType: "com.adobe.pdf")
        let afterMove = try XCTUnwrap(PDFDocument(data: try Data(contentsOf: url)))
        FreeTextAnnotation.installDelegate(on: afterMove)
        let movedAnnot = try firstAnnotation(afterMove).annotation
        XCTAssertEqual(AnnotationFactory.rawRC(of: movedAnnot), rc)
        XCTAssertEqual(AnnotationFactory.rawDS(of: movedAnnot), ds)

        // 2. Edit text to remove bold (now plain): must NOT leave stale /RC or /DS behind.
        view.selected = (box, page)
        view.toggleTextBoxFormat(.bold)
        view.endEditing()
        try doc.write(to: url, ofType: "com.adobe.pdf")
        let afterPlain = try XCTUnwrap(PDFDocument(data: try Data(contentsOf: url)))
        FreeTextAnnotation.installDelegate(on: afterPlain)
        let plainAnnot = try firstAnnotation(afterPlain).annotation
        XCTAssertNil(AnnotationFactory.rawRC(of: plainAnnot), "editing to plain must remove /RC")
        XCTAssertNil(AnnotationFactory.rawDS(of: plainAnnot), "editing to plain must remove /DS")
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: plainAnnot).font, .times)

        // 3. Direct patcher check: restores /TiRo, /DS and Unicode /RC even when PDFKit wrote /Helvetica and omitted them.
        let mangled = TestPDF.withTextBox(defaultAppearance: "/Helvetica 16 Tf 1 0 0 rg")
        let mangledData = try XCTUnwrap(mangled.dataRepresentation())
        let unicodeRC = "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\"><p>\u{2022} Caf\u{00E9}</p></body>"
        let repaired = PDFFreeTextPatcher.apply([
            PDFFreeTextPatcher.Patch(pageIndex: 0, rect: NSRect(x: 72, y: 500, width: 200, height: 40),
                                     contents: "Text", da: "1.000 0.000 0.000 rg /TiRo 16 Tf",
                                     ds: "font-family:Times;font-size:16.00pt;color:#ff0000", rc: unicodeRC),
        ], to: mangledData)
        let repairedDoc = try XCTUnwrap(PDFDocument(data: repaired))
        FreeTextAnnotation.installDelegate(on: repairedDoc)
        let repairedBox = try firstAnnotation(repairedDoc).annotation
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: repairedBox).font, .times)
        XCTAssertEqual(AnnotationFactory.rawDS(of: repairedBox), "font-family:Times;font-size:16.00pt;color:#ff0000")
        XCTAssertEqual(AnnotationFactory.rawRC(of: repairedBox), unicodeRC)
    }

    private func rawPDFWithFreeText(contents: String, da: String, ds: String, rc: String) -> PDFDocument {
        let escapedRC = rc.replacingOccurrences(of: "(", with: "\\(").replacingOccurrences(of: ")", with: "\\)")
        let objects = [
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>",
            "<< /Type /Annot /Subtype /FreeText /Rect [72 500 272 540] /Contents (\(contents)) /DA (\(da)) /DS (\(ds)) /RC (\(escapedRC)) /P 3 0 R >>",
        ]
        var out = "%PDF-1.7\n"
        var offsets: [Int] = []
        for (i, body) in objects.enumerated() {
            offsets.append(out.utf8.count)
            out += "\(i + 1) 0 obj\n\(body)\nendobj\n"
        }
        let xref = out.utf8.count
        out += "xref\n0 \(objects.count + 1)\n0000000000 65535 f \n"
        for o in offsets { out += String(format: "%010d 00000 n \n", o) }
        out += "trailer\n<< /Size \(objects.count + 1) /Root 1 0 R >>\nstartxref\n\(xref)\n%%EOF\n"
        return PDFDocument(data: Data(out.utf8))!
    }

    // MARK: Handles, resizing, moving, closed-box drag, double-click

    @MainActor func testHandlesResizeNeverSmallerThanTextAndNeverLeavesPage() throws {
        let (doc, view, _) = try open(TestPDF.withTextBox(defaultAppearance: "0 g /Helv 14 Tf"))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        let (page, box) = try firstAnnotation(doc.pdf)
        let pageBounds = page.bounds(for: view.displayBox)

        // Selected (closed) box shows 8 handles.
        view.selected = (box, page)
        let frame = TextBoxFrame.frame(for: try XCTUnwrap(view.overlay.textBoxFrameRect))
        XCTAssertEqual(TextBoxFrame.handles(for: frame).count, 8)

        // Drag bottom-right handle on selected box aggressively inward -> never smaller than its text.
        let br = TextBoxFrame.handleCenter(TextBoxFrame.Part(x: 1, y: -1), in: frame)
        try drag(from: br, to: NSPoint(x: br.x - 300, y: br.y + 300), in: view)
        view.endEditing()
        let needed = RichText(plain: "Text").size(style: AnnotationFactory.textBoxStyle(of: box), width: box.bounds.width)
        XCTAssertGreaterThanOrEqual(box.bounds.width, needed.width - 0.5)
        XCTAssertGreaterThanOrEqual(box.bounds.height, needed.height - 0.5)

        // Drag grip far off the top-left of the page -> clamped inside pageBounds.
        view.editTextBox(box, on: page)
        let openFrame = TextBoxFrame.frame(for: try XCTUnwrap(view.overlay.textBoxFrameRect))
        let grip = TextBoxFrame.gripRect(for: openFrame, in: view.bounds, isFlipped: view.isFlipped)
        try drag(from: NSPoint(x: grip.midX, y: grip.midY), to: NSPoint(x: -5000, y: 5000), in: view)
        view.endEditing()
        XCTAssertGreaterThanOrEqual(box.bounds.minX, pageBounds.minX - 0.01)
        XCTAssertLessThanOrEqual(box.bounds.maxY, pageBounds.maxY + 0.01)
        XCTAssertGreaterThanOrEqual(box.bounds.minY, pageBounds.minY - 0.01)
        XCTAssertLessThanOrEqual(box.bounds.maxX, pageBounds.maxX + 0.01)
    }

    @MainActor func testResizeOnRotatedPage() throws {
        let (doc, view, _) = try open(TestPDF.withTextBox(defaultAppearance: "0 g /Helv 14 Tf"))
        doc.setViewRotation(90)
        view.layoutDocumentView()
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        let (page, box) = try firstAnnotation(doc.pdf)
        let before = box.bounds

        view.editTextBox(box, on: page)
        let frame = TextBoxFrame.frame(for: try XCTUnwrap(view.overlay.textBoxFrameRect))
        let rightHandle = TextBoxFrame.handleCenter(TextBoxFrame.Part(x: 1, y: 0), in: frame)
        try drag(from: rightHandle, to: NSPoint(x: rightHandle.x + 40 * view.scaleFactor, y: rightHandle.y), in: view)
        view.endEditing()
        // On a 90°-rotated page, dragging right in view space changes page-space Y (height), not X.
        XCTAssertGreaterThan(box.bounds.height, before.height + 20)
    }

    @MainActor func testTextBoxToolClickOpensWithCaretDragMovesAndDoubleClickInSelectOpens() throws {
        let (doc, view, _) = try open(TestPDF.withTextBox(defaultAppearance: "0 g /Helv 14 Tf"))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        let (page, box) = try firstAnnotation(doc.pdf)
        box.contents = "Hello World"
        let start = box.bounds

        // Text box tool: drag closed box moves it directly without opening.
        view.tool = .textBox
        let mid = view.convert(NSPoint(x: start.midX, y: start.midY), from: page)
        try drag(from: mid, to: NSPoint(x: mid.x + 40, y: mid.y), in: view)
        XCTAssertNil(view.textBoxEditor)
        XCTAssertEqual(box.bounds.minX, start.minX + 40, accuracy: 1)

        // Text box tool: click closed box opens it with caret near click.
        let nearStart = view.convert(NSPoint(x: box.bounds.minX + 2, y: box.bounds.midY), from: page)
        try click(at: nearStart, in: view)
        let editor = try XCTUnwrap(view.textBoxEditor)
        XCTAssertLessThan(editor.textView.selectedRange().location, 4, "caret should be placed near the click")
        view.endEditing()

        // Select tool: double-click opens box.
        view.tool = .select
        let center = view.convert(NSPoint(x: box.bounds.midX, y: box.bounds.midY), from: page)
        try click(at: center, in: view, clicks: 2)
        XCTAssertNotNil(view.textBoxEditor)
        view.endEditing()
    }

    // MARK: Formatting, shortcuts, lists & toolbar

    @MainActor func testInlineFormattingShortcutsAndToolbarVisibility() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let window = try XCTUnwrap(view.window)
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))

        // Format buttons must NOT be in toolbar when no box is open or selected.
        XCTAssertNil(toolbarItem(ToolbarController.ID.textFormat, of: view))

        view.tool = .textBox
        XCTAssertNil(toolbarItem(ToolbarController.ID.textFormat, of: view), "still hidden until a box is open or selected")
        XCTAssertNotNil(toolbarItem(ToolbarController.ID.textFont, of: view))
        XCTAssertNotNil(toolbarItem(ToolbarController.ID.textSize, of: view))

        let p = view.convert(NSPoint(x: 100, y: 600), from: page)
        try click(at: p, in: view)
        let ed = try XCTUnwrap(view.textBoxEditor)
        let formatItem = try XCTUnwrap(toolbarItem(ToolbarController.ID.textFormat, of: view))
        let seg = try XCTUnwrap(formatItem.view as? NSSegmentedControl)

        // Typing attributes via ⌘B.
        ed.textView.insertText("plain ", replacementRange: ed.textView.selectedRange())
        try commandKey("b", code: 11, in: window)
        XCTAssertTrue(view.hasTextBoxFormat(.bold))
        XCTAssertTrue(seg.isSelected(forSegment: 0))
        ed.textView.insertText("bold", replacementRange: ed.textView.selectedRange())
        try commandKey("b", code: 11, in: window)
        XCTAssertFalse(view.hasTextBoxFormat(.bold))
        ed.textView.insertText(" word", replacementRange: ed.textView.selectedRange())

        // Word around caret via ⌘I.
        let endLoc = ed.textView.string.utf16.count
        ed.textView.setSelectedRange(NSRange(location: endLoc - 2, length: 0))
        try commandKey("i", code: 34, in: window)
        XCTAssertTrue(view.hasTextBoxFormat(.italic))
        XCTAssertTrue(seg.isSelected(forSegment: 1))

        // Selection via ⌘U.
        ed.textView.setSelectedRange(NSRange(location: 0, length: 5))
        try commandKey("u", code: 32, in: window)
        XCTAssertTrue(view.hasTextBoxFormat(.underline))
        XCTAssertTrue(seg.isSelected(forSegment: 2))

        view.endEditing()
        XCTAssertNil(toolbarItem(ToolbarController.ID.textFormat, of: view), "hidden again once box closes")

        let box = try firstAnnotation(doc.pdf).annotation
        XCTAssertEqual(box.contents, "plain bold word")
        XCTAssertEqual(AnnotationFactory.richText(of: box).paragraphs[0].runs, [
            TextRun(text: "plain", bold: false, italic: false, underline: true),
            TextRun(text: " ", bold: false, italic: false, underline: false),
            TextRun(text: "bold", bold: true, italic: false, underline: false),
            TextRun(text: " ", bold: false, italic: false, underline: false),
            TextRun(text: "word", bold: false, italic: true, underline: false),
        ])

        // Selected (closed) box shows format buttons and applies formatting to all its text.
        view.tool = .select
        view.selected = (box, page)
        XCTAssertNotNil(toolbarItem(ToolbarController.ID.textFormat, of: view))
        view.toggleTextBoxFormat(.bold)
        view.endEditing()
        XCTAssertTrue(AnnotationFactory.richText(of: box).has(.bold))
    }

    @MainActor func testListsEnterBackspaceContinuationAndBlankDeletion() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.openTextBoxEditor(rect: NSRect(x: 72, y: 500, width: 220, height: 40), page: page, existing: nil, caretAt: nil)
        let ed = try XCTUnwrap(view.textBoxEditor)

        view.toggleTextBoxFormat(.numberedList)
        XCTAssertTrue(ed.isBlank)
        ed.textView.insertText("one", replacementRange: ed.textView.selectedRange())
        ed.textView.doCommand(by: #selector(NSResponder.insertNewline(_:)))
        XCTAssertTrue(view.hasTextBoxFormat(.numberedList))
        ed.textView.insertText("two", replacementRange: ed.textView.selectedRange())
        ed.textView.doCommand(by: #selector(NSResponder.insertNewline(_:)))
        ed.textView.insertText("three", replacementRange: ed.textView.selectedRange())
        ed.textView.doCommand(by: #selector(NSResponder.insertNewline(_:)))
        // Enter on empty item ends the list.
        ed.textView.doCommand(by: #selector(NSResponder.insertNewline(_:)))
        XCTAssertFalse(view.hasTextBoxFormat(.numberedList))
        ed.textView.insertText("after", replacementRange: ed.textView.selectedRange())
        view.endEditing()

        let box = try firstAnnotation(doc.pdf).annotation
        XCTAssertEqual(box.contents, "1. one\n2. two\n3. three\nafter")

        // Backspace at start of "two" removes it from the list; numbering continues on "three" (becomes 2.).
        view.editTextBox(box, on: page)
        let ed2 = try XCTUnwrap(view.textBoxEditor)
        XCTAssertEqual(ed2.textView.string, "one\ntwo\nthree\nafter")
        ed2.textView.setSelectedRange(NSRange(location: 4, length: 0)) // start of "two"
        ed2.textView.doCommand(by: #selector(NSResponder.deleteBackward(_:)))
        view.endEditing()
        XCTAssertEqual(box.contents, "1. one\ntwo\n2. three\nafter")

        // Switch all selected lines to bulleted list, then off (back to plain).
        view.editTextBox(box, on: page)
        view.textBoxEditor?.textView.selectAll(nil)
        view.toggleTextBoxFormat(.bulletedList)
        view.endEditing()
        XCTAssertEqual(box.contents, "\u{2022} one\n\u{2022} two\n\u{2022} three\n\u{2022} after")

        view.selected = (box, page)
        view.toggleTextBoxFormat(.bulletedList)
        view.endEditing()
        XCTAssertEqual(box.contents, "one\ntwo\nthree\nafter")
        XCTAssertNil(AnnotationFactory.rawRC(of: box))

        // Removing all text (even leaving list marker on) deletes the box.
        view.editTextBox(box, on: page)
        let ed3 = try XCTUnwrap(view.textBoxEditor)
        ed3.textView.selectAll(nil)
        ed3.textView.insertText("", replacementRange: ed3.textView.selectedRange())
        view.toggleTextBoxFormat(.bulletedList)
        view.endEditing()
        XCTAssertTrue(page.annotations.isEmpty)
    }

    @MainActor func testToolbarLiveStyleChangesAndDefaults() throws {
        let saved = saveTextPrefs()
        defer { restoreTextPrefs(saved) }
        Preferences.setTextStyle(TextBoxStyle(font: .helvetica, size: 12, color: .black))

        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let controller = try XCTUnwrap(doc.windowControllers.first as? DocumentWindowController)
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))

        view.tool = .textBox
        view.openTextBoxEditor(rect: NSRect(x: 72, y: 500, width: 200, height: 30), page: page, existing: nil, caretAt: nil)
        view.textBoxEditor?.textView.insertText("Styled", replacementRange: NSRange(location: 0, length: 0))

        controller.changeTextFont(.times)
        controller.changeTextSize(24)
        XCTAssertTrue(controller.changeSelectedColor(.red))
        XCTAssertNotNil(view.textBoxEditor, "toolbar style changes must not close the open box")

        let fontPopup = try XCTUnwrap(toolbarItem(ToolbarController.ID.textFont, of: view)?.view as? NSPopUpButton)
        let sizeCombo = try XCTUnwrap(toolbarItem(ToolbarController.ID.textSize, of: view)?.view as? NSComboBox)
        let colorWell = try XCTUnwrap(toolbarItem(ToolbarController.ID.color, of: view)?.view as? NSColorWell)
        XCTAssertEqual(fontPopup.titleOfSelectedItem, "Times")
        XCTAssertEqual(sizeCombo.stringValue, "24")
        XCTAssertEqual(colorWell.color.hexString, "#FF0000")

        view.endEditing()
        let first = try firstAnnotation(doc.pdf).annotation
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: first).font, .times)
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: first).size, 24, accuracy: 0.01)
        XCTAssertEqual(AnnotationFactory.color(of: first).hexString, "#FF0000")

        // Defaults updated for new boxes.
        XCTAssertEqual(Preferences.textFont, .times)
        XCTAssertEqual(Preferences.textFontSize, 24, accuracy: 0.01)
        XCTAssertEqual(Preferences.color(for: .textBox).hexString, "#FF0000")
    }

    // MARK: Undo, Esc, click-beside, zoom & window deactivation

    @MainActor func testOneUndoStepEscDiscardAndNoOpClean() throws {
        let saved = saveTextPrefs()
        defer { restoreTextPrefs(saved) }

        let (doc, view, _) = try open(TestPDF.withTextBox(defaultAppearance: "0 g /Helv 12 Tf"))
        let controller = try XCTUnwrap(doc.windowControllers.first as? DocumentWindowController)
        let (page, box) = try firstAnnotation(doc.pdf)
        let origBounds = box.bounds

        // No-op open + commit leaves undo stack clean.
        view.editTextBox(box, on: page)
        view.endEditing()
        XCTAssertEqual(doc.undoManager?.canUndo, false)

        // Esc discards all changes and restores visibility.
        view.editTextBox(box, on: page)
        controller.changeTextFont(.courier)
        controller.changeTextSize(20)
        view.textBoxEditor?.textView.insertText(" extra", replacementRange: view.textBoxEditor!.textView.selectedRange())
        view.textBoxEditor?.cancel()
        XCTAssertTrue(box.shouldDisplay)
        XCTAssertEqual(box.contents, "Text")
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: box).font, .helvetica)
        XCTAssertEqual(doc.undoManager?.canUndo, false)

        // Multiple edits while open become ONE undo step.
        view.editTextBox(box, on: page)
        controller.changeTextFont(.times)
        controller.changeTextSize(18)
        _ = controller.changeSelectedColor(.blue)
        view.toggleTextBoxFormat(.bold)
        view.textBoxEditor?.setRect(origBounds.offsetBy(dx: 25, dy: -10))
        view.textBoxEditor?.textView.insertText("!", replacementRange: view.textBoxEditor!.textView.selectedRange())
        view.endEditing()

        XCTAssertEqual(box.contents, "Text!")
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: box).font, .times)
        XCTAssertEqual(AnnotationFactory.fontSize(of: box), 18, accuracy: 0.01)
        XCTAssertEqual(box.bounds.minX, origBounds.minX + 25, accuracy: 0.5)

        doc.undoManager?.undo()
        XCTAssertEqual(box.contents, "Text")
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: box).font, .helvetica)
        XCTAssertEqual(AnnotationFactory.fontSize(of: box), 12, accuracy: 0.01)
        XCTAssertEqual(box.bounds, origBounds)
        XCTAssertEqual(doc.undoManager?.canUndo, false, "all edits while open must be ONE undo step")
    }

    @MainActor func testClickBesideFinishesWithoutNewBoxAndDeactivationKeepsBoxOpen() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))

        view.tool = .textBox
        let spotA = view.convert(NSPoint(x: 100, y: 600), from: page)
        try click(at: spotA, in: view)
        let ed = try XCTUnwrap(view.textBoxEditor)
        ed.textView.insertText("First", replacementRange: ed.textView.selectedRange())

        // Window not key (another window came to front) -> textDidEndEditing must keep box open.
        XCTAssertFalse(view.window?.isKeyWindow ?? true)
        ed.textDidEndEditing(Notification(name: NSText.didEndEditingNotification, object: ed.textView))
        XCTAssertNotNil(view.textBoxEditor, "box must stay open when another window is in front")

        // Clicking beside with Text Box tool finishes the box WITHOUT starting a new box.
        let spotB = view.convert(NSPoint(x: 100, y: 300), from: page)
        try click(at: spotB, in: view)
        XCTAssertNil(view.textBoxEditor, "click beside must commit and not start a new box")
        XCTAssertEqual(page.annotations.count, 1)
        XCTAssertEqual(page.annotations.first?.contents, "First")
    }

    // MARK: Review regression tests

    @MainActor func testHydrationOnLoadAndAfterDeletingSiblingBox() throws {
        let rcA = "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\"><p><span style=\"font-weight:bold\">Alpha</span></p></body>"
        let dsA = "font-family:Helvetica;font-size:12.00pt;color:#000000"
        let rcB = "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\"><p><span style=\"font-style:italic\">Beta</span></p></body>"
        let dsB = "font-family:Times;font-size:18.00pt;color:#0000ff"
        let objects = [
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R 5 0 R] >>",
            "<< /Type /Annot /Subtype /FreeText /Rect [72 600 220 640] /Contents (Alpha) /DA (/Helv 12 Tf 0 0 0 rg) /DS (\(dsA)) /RC (\(rcA)) /P 3 0 R >>",
            "<< /Type /Annot /Subtype /FreeText /Rect [72 450 220 490] /Contents (Beta) /DA (/TiRo 18 Tf 0 0 1 rg) /DS (\(dsB)) /RC (\(rcB)) /P 3 0 R >>",
        ]
        var out = "%PDF-1.7\n"
        var offsets: [Int] = []
        for (i, body) in objects.enumerated() {
            offsets.append(out.utf8.count)
            out += "\(i + 1) 0 obj\n\(body)\nendobj\n"
        }
        let xref = out.utf8.count
        out += "xref\n0 \(objects.count + 1)\n0000000000 65535 f \n"
        for o in offsets { out += String(format: "%010d 00000 n \n", o) }
        out += "trailer\n<< /Size \(objects.count + 1) /Root 1 0 R >>\nstartxref\n\(xref)\n%%EOF\n"
        let data = Data(out.utf8)

        // 1. Opening via WaddleDocument hydrates immediately on load (no click needed) and enables custom draw when /AP is absent.
        let (doc, _, _) = try open(data)
        let loadedPage = try XCTUnwrap(doc.pdf?.page(at: 0))
        let ftList = loadedPage.annotations.compactMap { $0 as? FreeTextAnnotation }
        XCTAssertEqual(ftList.count, 2)
        XCTAssertTrue(ftList[0].hydratedFromPDF)
        XCTAssertTrue(ftList[0].usesCustomRendering)
        XCTAssertTrue(ftList[1].hydratedFromPDF)
        XCTAssertTrue(ftList[1].usesCustomRendering)

        // 2. Deleting unhydrated box A before inspecting box B must still map box B to its own /RC, /DS, /DA.
        let rawDoc = try XCTUnwrap(PDFDocument(data: data))
        FreeTextAnnotation.installDelegate(on: rawDoc)
        let rawPage = try XCTUnwrap(rawDoc.page(at: 0))
        let boxA = try XCTUnwrap(rawPage.annotations.first)
        let boxB = try XCTUnwrap(rawPage.annotations.last)
        rawPage.removeAnnotation(boxA)
        XCTAssertEqual(AnnotationFactory.textBoxStyle(of: boxB).font, .times)
        XCTAssertEqual(AnnotationFactory.fontSize(of: boxB), 18, accuracy: 0.01)
        XCTAssertTrue(AnnotationFactory.richText(of: boxB).has(.italic))
        XCTAssertFalse(AnnotationFactory.richText(of: boxB).has(.bold))
    }

    @MainActor func testRaisingFontSizeOnSelectedBoxGrowsBoxInToolbarAndContextMenu() throws {
        let saved = saveTextPrefs()
        defer { restoreTextPrefs(saved) }

        let (doc, view, _) = try open(TestPDF.withTextBox(defaultAppearance: "0 g /Helv 12 Tf"))
        let controller = try XCTUnwrap(doc.windowControllers.first as? DocumentWindowController)
        let (page, box) = try firstAnnotation(doc.pdf)
        box.bounds = NSRect(x: 72, y: 520, width: 200, height: 20)
        let origBounds = box.bounds

        // Toolbar size change on a selected (closed) box grows the box immediately and tracks hasChanges.
        view.selected = (box, page)
        controller.changeTextSize(36)
        let ed = try XCTUnwrap(view.textBoxEditor)
        XCTAssertTrue(ed.hasChanges)
        XCTAssertGreaterThanOrEqual(ed.rect.height, 36 * RichText.lineHeightFactor - 0.5)
        view.endEditing()
        XCTAssertGreaterThanOrEqual(box.bounds.height, 36 * RichText.lineHeightFactor - 0.5)
        XCTAssertEqual(AnnotationFactory.fontSize(of: box), 36, accuracy: 0.01)

        doc.undoManager?.undo()
        XCTAssertEqual(box.bounds, origBounds)
        XCTAssertEqual(AnnotationFactory.fontSize(of: box), 12, accuracy: 0.01)

        // Context-menu setFontSize also grows the box to fit the larger text.
        view.editor.setFontSize(box, 36, on: page)
        XCTAssertGreaterThanOrEqual(box.bounds.height, 36 * RichText.lineHeightFactor - 0.5)
        doc.undoManager?.undo()
        XCTAssertEqual(box.bounds, origBounds)
    }

    @MainActor func testCommentingLockedPDFHidesTextBoxHandles() throws {
        let pdf = TestPDF.withTextBox(defaultAppearance: "0 g /Helv 12 Tf")
        let data = TestPDF.encrypted(user: "user", owner: "owner", permissions: .allowsContentCopying, pdf)
        let (doc, view, _) = try open(data, password: "user")
        let (page, box) = try firstAnnotation(doc.pdf)
        XCTAssertFalse(view.commentingAllowed)
        view.selected = (box, page)
        XCTAssertNil(view.overlay.textBoxFrameRect, "locked PDF must not show resize handles or move tab")
    }
}
