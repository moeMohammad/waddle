import AppKit
import PDFKit
import XCTest
@testable import Waddle

final class FeatureTests: XCTestCase {
    // MARK: View rotation

    @MainActor func testViewRotationIsNotSaved() throws {
        let data = try XCTUnwrap(TestPDF.blank(pages: 2).dataRepresentation())
        let doc = WaddleDocument()
        try doc.read(from: data, ofType: "com.adobe.pdf")
        doc.setViewRotation(90)
        XCTAssertEqual(doc.pdf?.page(at: 1)?.rotation, 90)

        let url = TestPDF.tempURL()
        defer { try? FileManager.default.removeItem(at: url) }
        try doc.write(to: url, ofType: "com.adobe.pdf")
        XCTAssertEqual(doc.pdf?.page(at: 1)?.rotation, 90, "the open document stays rotated")
        let saved = try XCTUnwrap(PDFDocument(data: Data(contentsOf: url)))
        XCTAssertEqual(saved.page(at: 1)?.rotation, 0)
    }

    @MainActor func testReloadKeepsViewRotationAndPassword() throws {
        let data = TestPDF.encrypted(user: "duck", owner: "duck")
        let doc = WaddleDocument()
        doc.password = "duck"
        try doc.read(from: data, ofType: "com.adobe.pdf")
        doc.setViewRotation(270)
        try doc.read(from: data, ofType: "com.adobe.pdf")       // what a reload from disk does
        XCTAssertEqual(doc.pdf?.isLocked, false)
        XCTAssertEqual(doc.pdf?.page(at: 0)?.rotation, 270)
    }

    // MARK: Remembered state

    @MainActor func testFileStateRoundTrip() {
        var state = Preferences.FileState()
        state.page = 12
        state.zoomMode = WaddlePDFView.ZoomMode.custom.rawValue
        state.scale = 1.75
        state.rotation = 180
        state.twoUp = true
        XCTAssertEqual(Preferences.FileState(dictionary: state.dictionary), state)
    }

    @MainActor func testBookmarksToggleAndStaySorted() {
        XCTAssertEqual(Preferences.toggled(3, in: [1, 5]), [1, 3, 5])
        XCTAssertEqual(Preferences.toggled(5, in: [1, 3, 5]), [1, 3])
    }

    // MARK: Page labels

    @MainActor func testPageLabels() throws {
        let doc = TestPDF.withPageLabels()
        let first = try XCTUnwrap(doc.page(at: 0))
        XCTAssertEqual(PageLabels.label(of: first, index: 0), "i")
        XCTAssertEqual(PageLabels.label(of: try XCTUnwrap(doc.page(at: 2)), index: 2), "1")
        XCTAssertTrue(PageLabels.page(matching: "II", in: doc) === doc.page(at: 1))
        XCTAssertTrue(PageLabels.page(matching: "1", in: doc) === doc.page(at: 2), "a printed label wins")
        XCTAssertTrue(PageLabels.page(matching: "3", in: doc) === doc.page(at: 2), "a position still works")
        XCTAssertNil(PageLabels.page(matching: "nine", in: doc))
        XCTAssertEqual(PageLabels.name(of: first, index: 0), "i")
        XCTAssertEqual(PageLabels.name(of: try XCTUnwrap(doc.page(at: 3)), index: 3), "4", "its printed label is empty")

        let plain = try TestPDF.roundTrip(TestPDF.blank(pages: 2))
        XCTAssertNil(PageLabels.label(of: try XCTUnwrap(plain.page(at: 1)), index: 1))
    }

    // MARK: Search

    @MainActor func testWholeWordFilter() {
        let doc = TestPDF.withText(["The cat sat on a concatenated caterpillar.", "A line ending in cat", "and more"])
        let matches = doc.findString("cat", withOptions: [.caseInsensitive])
        XCTAssertEqual(matches.count, 4)
        XCTAssertEqual(matches.filter(SearchController.isWholeWord).count, 2, "also at the end of a line")
        let spaced = doc.findString(" cat ", withOptions: [.caseInsensitive])
        XCTAssertEqual(spaced.map(SearchController.isWholeWord), [true], "typed with spaces")
    }

    @MainActor private func finish(_ search: SearchController) {
        let deadline = Date(timeIntervalSinceNow: 30)
        while !search.isFinished, Date() < deadline { RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.02)) }
        XCTAssertTrue(search.isFinished)
    }

    /// PDFKit freezes on thousands of highlights, so each page gets one that covers all its matches.
    @MainActor func testSearchHighlightsAreMergedPerPage() throws {
        // Separate letters, so it works whatever the Whole Word setting is.
        let lines = Array(repeating: "e and e or e", count: 20)
        let pdf = PDFDocument()
        for i in 0..<5 { pdf.insert(try XCTUnwrap(TestPDF.withText(lines).page(at: 0)), at: i) }
        let view = PDFView(frame: NSRect(x: 0, y: 0, width: 800, height: 700))
        view.document = pdf
        let search = SearchController(pdfView: view, field: NSSearchField())
        search.pdf = pdf
        search.search("e")
        finish(search)

        XCTAssertEqual(search.status, "Match 1 of \(5 * 20 * 3)")
        let highlights = try XCTUnwrap(view.highlightedSelections)
        XCTAssertEqual(highlights.count, 5)
        for highlight in highlights {
            XCTAssertEqual(highlight.string?.filter { $0 == "e" }.count, 20 * 3, "every match on the page is covered")
            XCTAssertEqual(highlight.string?.contains("and"), false, "and nothing between them")
            XCTAssertNotNil(highlight.color)
        }
    }

    /// A match keeps its document alive, so a reload must not leave any behind.
    @MainActor func testNewDocumentDropsOldMatches() throws {
        let view = PDFView(frame: NSRect(x: 0, y: 0, width: 800, height: 700))
        let search = SearchController(pdfView: view, field: NSSearchField())
        let old = TestPDF.withText(["The cat sat", "on another cat"])
        view.document = old
        search.pdf = old
        search.search("cat")
        finish(search)
        XCTAssertEqual(search.status, "Match 1 of 2")
        XCTAssertEqual(view.highlightedSelections?.count, 1)

        let new = TestPDF.withText(["A cat"])
        view.document = new
        search.pdf = new
        XCTAssertFalse(search.hasMatches)
        XCTAssertEqual(search.status, "")
        XCTAssertTrue(view.highlightedSelections?.isEmpty ?? true)
        search.search("cat")
        finish(search)
        XCTAssertEqual(search.status, "Match 1 of 1")
    }

    /// The options belong to the app, so the menu in one window shows a change made in another.
    @MainActor func testSearchOptionsShowInEveryWindow() throws {
        let view = PDFView(), fields = [NSSearchField(), NSSearchField()]
        let searches = fields.map { SearchController(pdfView: view, field: $0) }
        let menu = try XCTUnwrap((fields[1].cell as? NSSearchFieldCell)?.searchMenuTemplate)
        defer { UserDefaults.standard.removeObject(forKey: Preferences.Key.searchMatchCase) }
        for on in [true, false] {
            searches[0].matchCase = on
            menu.update()
            XCTAssertEqual(menu.items.map(\.state), [on ? .on : .off, .off])
        }
    }

    @MainActor func testVeryDeepOutlineDoesNotCrash() {
        let view = PDFView()
        let pdf = TestPDF.withNestedOutline(levels: 20_000)
        view.document = pdf
        let outline = OutlineViewController(pdfView: view)
        _ = outline.view
        outline.reload()
        XCTAssertTrue(outline.hasOutline)
    }

    // MARK: Annotation list and export

    @MainActor func testAnnotationListAndMarkdown() throws {
        let doc = TestPDF.withText(["Highlighted words here"])
        let page = try XCTUnwrap(doc.page(at: 0))
        let sel = try XCTUnwrap(doc.findString("Highlighted", withOptions: []).first)
        for (p, a) in AnnotationFactory.markup(for: sel, type: .highlight, color: .yellow) { p.addAnnotation(a) }
        page.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 400, y: 700), color: .yellow, contents: "Check  this"))
        page.addAnnotation(try XCTUnwrap(AnnotationFactory.ink(points: [NSPoint(x: 100, y: 100), NSPoint(x: 200, y: 200)],
                                                               width: 2, color: .red)))

        let items = AnnotationIndex.items(in: doc)
        XCTAssertEqual(items.map(\.kind), ["Highlight", "Note", "Drawing"])
        XCTAssertTrue(items[0].quoted.contains("Highlighted"))
        XCTAssertEqual(items[1].note, "Check this")

        let markdown = AnnotationIndex.markdown(title: "paper.pdf", items: items)
        XCTAssertEqual(markdown, """
            # Annotations: paper.pdf

            ## Page 1

            - **Highlight:** "\(items[0].quoted)"
            - **Note:** Check this
            - **Drawing**

            """)
    }

    /// The Linux and Windows apps mark several lines with one annotation.
    @MainActor func testMarkupOverSeveralLinesQuotesOnlyTheMarkedWords() throws {
        try assertQuotesOnly(["three", "four five six", "seven"], in: ["one two three", "four five six", "seven eight nine"])
        try assertQuotesOnly(["جدا", "هذا سطر ثان", "نص عربي"], in: ["كتاب جميل جدا", "هذا سطر ثان", "نص عربي آخر"])
    }

    @MainActor private func assertQuotesOnly(_ marked: [String], in text: [String], line: UInt = #line) throws {
        let doc = TestPDF.withText(text)
        let page = try XCTUnwrap(doc.page(at: 0))
        let lines = try marked.map {
            try XCTUnwrap(doc.findString($0, withOptions: []).first).bounds(for: page)
        }
        let bounds = lines.reduce(lines[0]) { $0.union($1) }
        let a = AnnotationFactory.markup(bounds: bounds, type: .highlight, color: .yellow)
        a.quadrilateralPoints = lines.map { $0.offsetBy(dx: -bounds.minX, dy: -bounds.minY) }.flatMap { r in
            [NSPoint(x: r.minX, y: r.maxY), NSPoint(x: r.maxX, y: r.maxY),
             NSPoint(x: r.minX, y: r.minY), NSPoint(x: r.maxX, y: r.minY)].map(NSValue.init(point:))
        }
        page.addAnnotation(a)
        let quote = [marked.joined(separator: " ")]
        XCTAssertEqual(AnnotationIndex.items(in: doc).map(\.quoted), quote, line: line)
        XCTAssertEqual(AnnotationIndex.items(in: try TestPDF.roundTrip(doc)).map(\.quoted), quote, line: line)
    }

    /// The export must match the other apps byte for byte.
    @MainActor func testMarkdownFormat() throws {
        let page = try XCTUnwrap(TestPDF.blank(pages: 1).page(at: 0))
        func item(_ index: Int, _ label: String, _ kind: String, quoted: String = "", note: String = "") -> AnnotationItem {
            AnnotationItem(annotation: PDFAnnotation(), page: page, pageIndex: index, pageName: label, kind: kind,
                           quoted: quoted, note: note)
        }
        XCTAssertEqual(AnnotationIndex.markdown(title: "paper.pdf", items: [
            item(1, "ii", "Highlight", quoted: "marked words", note: "why they matter"),
            item(1, "ii", "Strike-out", quoted: "wrong words"),
            item(4, "3", "Text box", note: "typed"),
            item(4, "3", "Drawing"),
        ]), """
            # Annotations: paper.pdf

            ## Page ii

            - **Highlight:** "marked words"
              - Note: why they matter
            - **Strike-out:** "wrong words"

            ## Page 3

            - **Text box:** typed
            - **Drawing**

            """)
    }

    // MARK: Editing existing annotations

    @MainActor func testChangeColourWidthAndFontSizeSurviveSaving() throws {
        let doc = try XCTUnwrap(PDFDocument(data: try XCTUnwrap(TestPDF.blank(pages: 1).dataRepresentation())))
        let page = try XCTUnwrap(doc.page(at: 0))
        let ink = try XCTUnwrap(AnnotationFactory.ink(points: [NSPoint(x: 100, y: 100), NSPoint(x: 200, y: 200)],
                                                      width: 2, color: .red))
        let text = AnnotationFactory.freeText("Hello", in: NSRect(x: 72, y: 500, width: 200, height: 40), color: .black)
        page.addAnnotation(ink)
        page.addAnnotation(text)

        let (undo, editor, step) = TestPDF.undoableEditor()
        step { editor.setColor(ink, NSColor(hex: "#4D9DE0")!, on: page) }
        step { editor.setLineWidth(ink, 6, on: page) }
        step { editor.setFontSize(text, 18, on: page) }
        step { editor.setColor(text, NSColor(hex: "#E5484D")!, on: page) }

        let url = TestPDF.tempURL()
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(doc.write(to: url))
        // The string other readers use. (PDFKit converts colours and fonts when it reads them back.)
        let raw = String(decoding: try Data(contentsOf: url), as: UTF8.self)
        XCTAssertTrue(TestPDF.hasDefaultAppearance(in: raw, size: 18, color: "0.898 0.282 0.302 rg"),
                      "Found: \(TestPDF.defaultAppearances(in: raw))")

        let again = try XCTUnwrap(PDFDocument(url: url))
        let saved = try XCTUnwrap(again.page(at: 0)).annotations
        let savedInk = try XCTUnwrap(saved.first { AnnotationFactory.subtype($0) == "Ink" })
        let savedText = try XCTUnwrap(saved.first { AnnotationFactory.subtype($0) == "FreeText" })
        XCTAssertEqual(AnnotationFactory.lineWidth(of: savedInk), 6, accuracy: 0.01)
        XCTAssertEqual(savedInk.color.hexString, "#4D9DE0")
        XCTAssertEqual(AnnotationFactory.fontSize(of: savedText), 18, accuracy: 0.01)

        undo.undo()   // colour
        undo.undo()   // font size
        XCTAssertEqual(AnnotationFactory.fontSize(of: text), AnnotationFactory.textFontSize, accuracy: 0.01)
        XCTAssertEqual(text.fontColor?.hexString, "#000000")
    }

    // MARK: Files changing on disk

    @MainActor func testFileWatcherSeesChangesAndSlowRebuilds() async throws {
        let url = TestPDF.tempURL()
        try Data("one".utf8).write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }

        var changes = 0
        var waiting: XCTestExpectation?
        let watcher = FileWatcher(url: url) {
            changes += 1
            waiting?.fulfill()
            waiting = nil
        }
        watcher.start()
        defer { watcher.stop() }

        let modified = expectation(description: "modified")
        waiting = modified
        let handle = try FileHandle(forWritingTo: url)
        try handle.seekToEnd()
        try handle.write(contentsOf: Data("two".utf8))
        try handle.close()
        await fulfillment(of: [modified], timeout: 5)

        // Gone for longer than one poll, like a clean build.
        let rebuilt = expectation(description: "rebuilt")
        waiting = rebuilt
        try FileManager.default.removeItem(at: url)
        try await Task.sleep(for: .seconds(2.5))
        XCTAssertEqual(changes, 1, "a missing file is not a change")
        try Data("three".utf8).write(to: url)
        await fulfillment(of: [rebuilt], timeout: 5)
    }

    // MARK: Tool letters

    @MainActor func testToolLetters() throws {
        let win = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 800, height: 600),
                           styleMask: [.titled], backing: .buffered, defer: false)
        let view = WaddlePDFView(frame: NSRect(x: 0, y: 0, width: 800, height: 600))
        view.document = TestPDF.withText(["Some text"])
        win.contentView = view
        XCTAssertTrue(win.makeFirstResponder(view))
        let menu = try XCTUnwrap(NSApp.mainMenu?.items.compactMap(\.submenu).first { $0.title == "Tools" })

        func press(_ key: String, _ flags: NSEvent.ModifierFlags = []) throws {
            win.sendEvent(try XCTUnwrap(NSEvent.keyEvent(
                with: .keyDown, location: .zero, modifierFlags: flags, timestamp: 0, windowNumber: win.windowNumber,
                context: nil, characters: key, charactersIgnoringModifiers: key, isARepeat: false, keyCode: 0)))
        }
        let handItem = try XCTUnwrap(menu.items.first { $0.tag == ToolMode.hand.rawValue })
        XCTAssertEqual(handItem.keyEquivalent, "")
        XCTAssertNil(ToolMode.forKey(""))

        for (letter, tool) in [("s", ToolMode.select), ("h", .highlight), ("u", .underline), ("k", .strikeOut),
                               ("n", .note), ("t", .textBox), ("p", .pen), ("e", .eraser)] {
            let item = try XCTUnwrap(menu.items.first { $0.tag == tool.rawValue })
            XCTAssertEqual(item.keyEquivalent, letter, "the menu shows the same letter")
            XCTAssertEqual(item.keyEquivalentModifierMask, [])

            let other: ToolMode = tool == .select ? .pen : .select
            view.tool = other
            try press(letter)
            XCTAssertEqual(view.tool, tool, letter)
            view.tool = other
            try press(letter.uppercased(), .capsLock)
            XCTAssertEqual(view.tool, tool, "\(letter) with Caps Lock")
        }
    }

    // MARK: Command+scroll zoom

    @MainActor func testCommandScrollZoomsAroundCursor() throws {
        let win = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 800, height: 600),
                           styleMask: [.titled], backing: .buffered, defer: false)
        let view = WaddlePDFView(frame: NSRect(x: 0, y: 0, width: 800, height: 600))
        view.displayMode = .singlePageContinuous
        view.minScaleFactor = 0.1
        view.maxScaleFactor = 8.0
        view.document = TestPDF.blank(pages: 4)
        view.documentChanged()
        win.contentView = view
        view.zoomMode = .fitWidth
        view.layoutSubtreeIfNeeded()
        XCTAssertTrue(view.autoScales)
        let fitted = view.scaleFactor

        func wheel(delta: Int32, units: CGScrollEventUnit = .line, flags: CGEventFlags = []) throws -> NSEvent {
            let cg = try XCTUnwrap(CGEvent(scrollWheelEvent2Source: nil, units: units,
                                           wheelCount: 1, wheel1: delta, wheel2: 0, wheel3: 0))
            cg.flags = flags
            // An event without a window reports its place on the screen, measured from the bottom.
            cg.location = CGPoint(x: 200, y: CGDisplayBounds(CGMainDisplayID()).height - 150)
            return try XCTUnwrap(NSEvent(cgEvent: cg))
        }

        // Plain scroll is not intercepted.
        XCTAssertFalse(view.handleScrollWheel(try wheel(delta: 2)))
        XCTAssertEqual(view.scaleFactor, fitted, accuracy: 0.001)
        XCTAssertEqual(view.zoomMode, .fitWidth)

        // ⌘+scroll up zooms in and leaves fit mode.
        let zoomIn = try wheel(delta: 2, flags: .maskCommand)
        let cursor = view.convert(zoomIn.locationInWindow, from: nil)
        XCTAssertTrue(view.bounds.contains(cursor))
        let page = try XCTUnwrap(view.page(for: cursor, nearest: false))
        let under = view.convert(cursor, to: page)
        XCTAssertTrue(view.handleScrollWheel(zoomIn))
        XCTAssertEqual(view.scaleFactor, fitted * pow(1.1, 2), accuracy: 0.01)
        XCTAssertEqual(view.zoomMode, .custom)
        XCTAssertFalse(view.autoScales)
        // The same spot of the page is still under the cursor.
        XCTAssertEqual(view.convert(cursor, to: page).x, under.x, accuracy: 1)
        XCTAssertEqual(view.convert(cursor, to: page).y, under.y, accuracy: 1)

        // ⌘+scroll down zooms back out.
        let zoomed = view.scaleFactor
        XCTAssertTrue(view.handleScrollWheel(try wheel(delta: -2, flags: .maskCommand)))
        XCTAssertEqual(view.scaleFactor, zoomed * pow(1.1, -2), accuracy: 0.01)

        // Trackpad precise scrolling deltas scale by /50 per step.
        let beforePrecise = view.scaleFactor
        XCTAssertTrue(view.handleScrollWheel(try wheel(delta: 50, units: .pixel, flags: .maskCommand)))
        XCTAssertEqual(view.scaleFactor, beforePrecise * 1.1, accuracy: 0.01)
    }

    // MARK: Printing

    @MainActor private func printToPDF(_ doc: WaddleDocument,
                                       extraSettings: [NSPrintInfo.AttributeKey: Any] = [:]) throws -> PDFDocument {
        let url = TestPDF.tempURL("print-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: url) }
        var settings: [NSPrintInfo.AttributeKey: Any] = [
            .jobDisposition: NSPrintInfo.JobDisposition.save,
            .jobSavingURL: url,
        ]
        for (k, v) in extraSettings { settings[k] = v }
        let op = try doc.printOperation(withSettings: settings)
        op.showsPrintPanel = false
        op.showsProgressPanel = false
        XCTAssertTrue(op.run())
        return try XCTUnwrap(PDFDocument(data: Data(contentsOf: url)))
    }

    @MainActor func testPrintAllPagesAndRange() throws {
        let pdf = PDFDocument()
        for i in 0..<4 { pdf.insert(try XCTUnwrap(TestPDF.withText(["Page \(i + 1)"]).page(at: 0)), at: i) }
        let doc = WaddleDocument()
        try doc.read(from: XCTUnwrap(pdf.dataRepresentation()), ofType: "com.adobe.pdf")
        func texts(_ printed: PDFDocument) -> [String?] {
            (0..<printed.pageCount).map { printed.page(at: $0)?.string?.trimmingCharacters(in: .whitespacesAndNewlines) }
        }

        XCTAssertEqual(texts(try printToPDF(doc)), ["Page 1", "Page 2", "Page 3", "Page 4"])

        let range = try printToPDF(doc, extraSettings: [
            .allPages: false,
            .firstPage: 2,
            .lastPage: 3,
        ])
        XCTAssertEqual(texts(range), ["Page 2", "Page 3"])
    }

    @MainActor func testPrintIncludesAnnotationsAndIgnoresViewRotation() throws {
        let plainData = try XCTUnwrap(TestPDF.withText(["Printed content check"]).dataRepresentation())
        let plainDoc = WaddleDocument()
        try plainDoc.read(from: plainData, ofType: "com.adobe.pdf")
        let printedPlain = try printToPDF(plainDoc)
        XCTAssertEqual(printedPlain.pageCount, 1)
        XCTAssertTrue(printedPlain.string?.contains("Printed content check") == true)

        let markedDoc = WaddleDocument()
        try markedDoc.read(from: plainData, ofType: "com.adobe.pdf")
        let page = try XCTUnwrap(markedDoc.pdf?.page(at: 0))
        page.addAnnotation(AnnotationFactory.freeText(
            "Visible print note", in: NSRect(x: 72, y: 400, width: 300, height: 60), color: .blue))
        markedDoc.setViewRotation(90)

        let printedMarked = try printToPDF(markedDoc)
        XCTAssertEqual(markedDoc.pdf?.page(at: 0)?.rotation, 90, "the open document keeps its view rotation")
        XCTAssertEqual(printedMarked.pageCount, 1)

        // Compare rendered bitmaps: the annotation must appear when enabled and hide when disabled,
        // and view rotation must not alter orientation.
        func bitmap(_ pdf: PDFDocument) throws -> Data {
            let p = try XCTUnwrap(pdf.page(at: 0))
            let img = p.thumbnail(of: NSSize(width: 200, height: 260), for: .mediaBox)
            return try XCTUnwrap(img.tiffRepresentation)
        }
        let plainBits = try bitmap(printedPlain)
        XCTAssertNotEqual(plainBits, try bitmap(printedMarked))

        let printedNoAnnots = try printToPDF(markedDoc, extraSettings: [PrintOptions.Key.showAnnotations: false])
        XCTAssertEqual(plainBits, try bitmap(printedNoAnnots), "turning off Show Annotations hides annotations")

        let plainSize = try XCTUnwrap(printedPlain.page(at: 0)).bounds(for: .mediaBox).size
        let markedSize = try XCTUnwrap(printedMarked.page(at: 0)).bounds(for: .mediaBox).size
        XCTAssertEqual(markedSize.width, plainSize.width, accuracy: 1)
        XCTAssertEqual(markedSize.height, plainSize.height, accuracy: 1)
    }

    @MainActor func testPrintValidationForLockedDocument() throws {
        XCTAssertFalse(WaddleDocument().canPrint)

        let locked = WaddleDocument()
        try locked.read(from: TestPDF.encrypted(user: "duck", owner: "duck"), ofType: "com.adobe.pdf")
        XCTAssertEqual(locked.pdf?.isLocked, true)
        XCTAssertFalse(locked.canPrint)

        XCTAssertEqual(locked.pdf?.unlock(withPassword: "duck"), true)
        XCTAssertTrue(locked.canPrint)
    }

    @MainActor func testRotatedEncryptedDocumentPrintsItsPages() throws {
        let doc = WaddleDocument()
        doc.password = "duck"
        try doc.read(from: TestPDF.encrypted(user: "duck", owner: "goose"), ofType: "com.adobe.pdf")
        doc.setViewRotation(90)
        XCTAssertEqual(try printToPDF(doc).string?.contains("Secret"), true)
    }

    @MainActor func testDocumentsHaveIndependentPrintInfo() throws {
        let shared = NSPrintInfo.shared
        let savedOrientation = shared.orientation
        let savedScale = shared.scalingFactor
        let savedPaperSize = shared.paperSize
        defer {
            shared.orientation = savedOrientation
            shared.scalingFactor = savedScale
            shared.paperSize = savedPaperSize
        }

        // Plain WaddleDocument instances get independent copies without marking the document edited.
        let first = WaddleDocument()
        let second = WaddleDocument()
        XCTAssertFalse(first.printInfo === shared)
        XCTAssertFalse(second.printInfo === shared)
        XCTAssertFalse(first.printInfo === second.printInfo)
        XCTAssertFalse(first.isDocumentEdited)
        XCTAssertEqual(first.undoManager?.canUndo, false)

        // Documents opened via NSDocument(contentsOf:ofType:) also get independent copies.
        let (openedA, _, _) = try open(TestPDF.blank(pages: 1))
        let (openedB, _, _) = try open(TestPDF.blank(pages: 1))
        XCTAssertFalse(openedA.printInfo === shared)
        XCTAssertFalse(openedB.printInfo === shared)
        XCTAssertFalse(openedA.printInfo === openedB.printInfo)
        XCTAssertFalse(openedA.isDocumentEdited)

        // Changing Page Setup / printInfo on one document leaves other documents and shared untouched.
        openedA.printInfo.orientation = .landscape
        openedA.printInfo.scalingFactor = 0.65
        openedA.printInfo.paperSize = NSSize(width: 500, height: 700)
        XCTAssertEqual(openedB.printInfo.orientation, savedOrientation)
        XCTAssertEqual(openedB.printInfo.scalingFactor, savedScale, accuracy: 0.001)
        XCTAssertEqual(openedB.printInfo.paperSize, savedPaperSize)
        XCTAssertEqual(shared.orientation, savedOrientation)
        XCTAssertEqual(shared.scalingFactor, savedScale, accuracy: 0.001)
        XCTAssertEqual(shared.paperSize, savedPaperSize)

        // Assigning a new printInfo (as Page Setup does) copies it without marking the PDF edited.
        let custom = NSPrintInfo.shared.copy() as! NSPrintInfo
        custom.scalingFactor = 0.75
        openedA.printInfo = custom
        custom.scalingFactor = 0.25
        XCTAssertEqual(openedA.printInfo.scalingFactor, 0.75, accuracy: 0.001)
        XCTAssertFalse(openedA.isDocumentEdited)
        XCTAssertEqual(openedA.undoManager?.canUndo, false)

        // Printing a landscape PDF configures only that document's printInfo, not shared or other docs.
        let data = NSMutableData()
        var box = CGRect(x: 0, y: 0, width: 960, height: 540)
        let consumer = try XCTUnwrap(CGDataConsumer(data: data as CFMutableData))
        let ctx = try XCTUnwrap(CGContext(consumer: consumer, mediaBox: &box, nil))
        ctx.beginPDFPage(nil)
        ctx.endPDFPage()
        ctx.closePDF()

        let landscapeDoc = WaddleDocument()
        try landscapeDoc.read(from: data as Data, ofType: "com.adobe.pdf")
        shared.orientation = .portrait
        openedB.printInfo.orientation = .portrait
        let op = try landscapeDoc.printOperation(withSettings: [:])
        XCTAssertEqual(op.printInfo.orientation, .landscape)
        XCTAssertEqual(landscapeDoc.printInfo.orientation, .landscape)
        XCTAssertEqual(openedB.printInfo.orientation, .portrait)
        XCTAssertEqual(shared.orientation, .portrait)
    }

    @MainActor func testPageSetupScaleIsUsedForPrinting() throws {
        let doc = WaddleDocument()
        try doc.read(from: TestPDF.withText(["x"]).dataRepresentation()!, ofType: "com.adobe.pdf")
        doc.printInfo.scalingFactor = 0.5
        let info = try doc.printOperation(withSettings: [:]).printInfo
        XCTAssertEqual(info.scalingFactor, 1, "AppKit must not scale it again")
        XCTAssertEqual(PrintOptions.read(from: info).scalingMode, .scale)
        XCTAssertEqual(PrintOptions.read(from: info).scalePercent, 50)
    }

    @MainActor func testPrintOrientationAndOptions() throws {
        // Landscape slide (960x540) with a red block at top-left and blue block at bottom-right.
        let data = NSMutableData()
        var box = CGRect(x: 0, y: 0, width: 960, height: 540)
        let consumer = try XCTUnwrap(CGDataConsumer(data: data as CFMutableData))
        let ctx = try XCTUnwrap(CGContext(consumer: consumer, mediaBox: &box, nil))
        ctx.beginPDFPage(nil)
        ctx.setFillColor(NSColor.white.cgColor)
        ctx.fill(box)
        ctx.setFillColor(NSColor.red.cgColor)
        ctx.fill(CGRect(x: 20, y: 380, width: 240, height: 140))
        ctx.setFillColor(NSColor.blue.cgColor)
        ctx.fill(CGRect(x: 700, y: 20, width: 240, height: 140))
        ctx.endPDFPage()
        ctx.closePDF()

        let landscapeDoc = WaddleDocument()
        try landscapeDoc.read(from: data as Data, ofType: "com.adobe.pdf")
        let landscapeOp = try landscapeDoc.printOperation(withSettings: [:])
        XCTAssertEqual(landscapeOp.printInfo.orientation, .landscape)
        XCTAssertTrue(landscapeOp.printPanel.options.contains(.showsPreview))
        XCTAssertEqual(landscapeOp.printPanel.accessoryControllers.count, 1)

        // Default print of a landscape deck produces upright landscape output (red top-left, blue bottom-right).
        let printedLandscape = try printToPDF(landscapeDoc)
        let lPage = try XCTUnwrap(printedLandscape.page(at: 0))
        let lSize = lPage.bounds(for: .mediaBox).size
        XCTAssertGreaterThan(lSize.width, lSize.height)
        let thumb = lPage.thumbnail(of: NSSize(width: 200, height: 140), for: .mediaBox)
        let rep = try XCTUnwrap(NSBitmapImageRep(data: try XCTUnwrap(thumb.tiffRepresentation)))
        let tl = try XCTUnwrap(rep.colorAt(x: rep.pixelsWide / 8, y: rep.pixelsHigh / 4)?.usingColorSpace(.deviceRGB))
        let br = try XCTUnwrap(rep.colorAt(x: rep.pixelsWide * 7 / 8, y: rep.pixelsHigh * 3 / 4)?.usingColorSpace(.deviceRGB))
        XCTAssertGreaterThan(tl.redComponent, 0.7, "top-left stays red (upright, not rotated 90°)")
        XCTAssertLessThan(tl.blueComponent, 0.3)
        XCTAssertGreaterThan(br.blueComponent, 0.7, "bottom-right stays blue")
        XCTAssertLessThan(br.redComponent, 0.3)

        // Portrait paper with Auto Rotate OFF keeps the slide upright; ON rotates it 90° to fill portrait.
        let portraitNoRotate = try printToPDF(landscapeDoc, extraSettings: [
            .orientation: NSPrintInfo.PaperOrientation.portrait.rawValue,
            PrintOptions.Key.autoRotate: false,
        ])
        let portraitAutoRotate = try printToPDF(landscapeDoc, extraSettings: [
            .orientation: NSPrintInfo.PaperOrientation.portrait.rawValue,
            PrintOptions.Key.autoRotate: true,
        ])
        // Where the centres of the two blocks land, as fractions of the sheet from its top left corner.
        func assertBlocks(_ printed: PDFDocument, red: NSPoint, blue: NSPoint, line: UInt = #line) throws {
            let thumb = try XCTUnwrap(printed.page(at: 0)).thumbnail(of: NSSize(width: 400, height: 400), for: .mediaBox)
            let rep = try XCTUnwrap(NSBitmapImageRep(data: try XCTUnwrap(thumb.tiffRepresentation)))
            func color(_ p: NSPoint) throws -> NSColor {
                try XCTUnwrap(rep.colorAt(x: Int(p.x * CGFloat(rep.pixelsWide)), y: Int(p.y * CGFloat(rep.pixelsHigh)))?
                    .usingColorSpace(.deviceRGB))
            }
            let r = try color(red), b = try color(blue)
            XCTAssertTrue(r.redComponent > 0.7 && r.blueComponent < 0.3, "red block: \(r)", line: line)
            XCTAssertTrue(b.blueComponent > 0.7 && b.redComponent < 0.3, "blue block: \(b)", line: line)
        }
        try assertBlocks(portraitNoRotate, red: NSPoint(x: 0.15, y: 0.36), blue: NSPoint(x: 0.85, y: 0.64))
        try assertBlocks(portraitAutoRotate, red: NSPoint(x: 0.25, y: 0.85), blue: NSPoint(x: 0.75, y: 0.15))

        // Copies per page = 4 prints the slide in each quarter of the sheet. Filling the paper makes
        // the quarters the same whatever margins the default printer has.
        let fourUp = try printToPDF(landscapeDoc, extraSettings: [
            PrintOptions.Key.copiesPerPage: 4,
            PrintOptions.Key.scalingMode: PrintOptions.ScalingMode.scaleToFill.rawValue,
        ])
        for x in [0.0, 0.5] {
            for y in [0.0, 0.5] {
                try assertBlocks(fourUp, red: NSPoint(x: x + 0.06, y: y + 0.08), blue: NSPoint(x: x + 0.44, y: y + 0.42))
            }
        }

        // Portrait document defaults to portrait orientation.
        let portraitData = try XCTUnwrap(TestPDF.blank(pages: 1).dataRepresentation())
        let portraitDoc = WaddleDocument()
        try portraitDoc.read(from: portraitData, ofType: "com.adobe.pdf")
        let portraitOp = try portraitDoc.printOperation(withSettings: [:])
        XCTAssertEqual(portraitOp.printInfo.orientation, .portrait)
        let printedPortrait = try printToPDF(portraitDoc)
        let pSize = try XCTUnwrap(printedPortrait.page(at: 0)).bounds(for: .mediaBox).size
        XCTAssertGreaterThan(pSize.height, pSize.width)

        // Accessory view controller loads cleanly, exposes KVO preview keys and summary items.
        let accessory = try XCTUnwrap(landscapeOp.printPanel.accessoryControllers.first as? PrintAccessoryViewController)
        accessory.representedObject = landscapeOp.printInfo
        accessory.view.layoutSubtreeIfNeeded()
        XCTAssertGreaterThan(accessory.view.fittingSize.width, 100)
        XCTAssertGreaterThan(accessory.view.fittingSize.height, 60)
        let keyPaths = accessory.keyPathsForValuesAffectingPreview()
        for keyPath in keyPaths { XCTAssertNotNil(accessory.value(forKeyPath: keyPath), keyPath) }
        func summary() -> [String?] { accessory.localizedSummaryItems().map { $0[.itemDescription] } }
        XCTAssertEqual(summary(), ["On", "On", "Scale to Fit (Print Entire Image)", "1"])

        // The panel redraws the preview as soon as one of the key paths changes, so by then every
        // control must have written its option to the print info.
        var redrawn: [PrintOptions] = []
        let observer = KeyPathObserver { redrawn.append(PrintOptions.read(from: landscapeOp.printInfo)) }
        for keyPath in keyPaths { accessory.addObserver(observer, forKeyPath: keyPath, context: nil) }
        defer { for keyPath in keyPaths { accessory.removeObserver(observer, forKeyPath: keyPath) } }
        func controls(_ view: NSView) -> [NSControl] {
            view.subviews.flatMap { [$0 as? NSControl].compactMap { $0 } + controls($0) }
        }
        func click(_ title: String) throws {
            try XCTUnwrap(controls(accessory.view).compactMap { $0 as? NSButton }.first { $0.title == title }).performClick(nil)
        }
        var expected = PrintOptions()
        func assertRedrawn(_ what: String, line: UInt = #line) {
            XCTAssertEqual(redrawn.last, expected, what, line: line)
            XCTAssertEqual(PrintOptions.read(from: landscapeOp.printInfo), expected, what, line: line)
            redrawn = []
        }
        try click("Auto Rotate")
        expected.autoRotate = false
        assertRedrawn("Auto Rotate")
        try click("Show Annotations")
        expected.showAnnotations = false
        assertRedrawn("Show Annotations")
        try click("Fill Entire Paper")
        expected.scalingMode = .scaleToFill
        assertRedrawn("Fill Entire Paper")
        let copies = try XCTUnwrap(controls(accessory.view).compactMap { $0 as? NSPopUpButton }.first)
        copies.selectItem(withTag: 4)
        copies.sendAction(copies.action, to: copies.target)
        expected.copiesPerPage = 4
        assertRedrawn("Copies per page")
        XCTAssertEqual(summary(), ["Off", "Off", "Scale to Fit (Fill Entire Paper)", "4"])

        // Scale starts at the size the page had, and takes what is typed.
        let field = try XCTUnwrap(controls(accessory.view).first { ($0 as? NSTextField)?.isEditable == true } as? NSTextField)
        XCTAssertFalse(field.isEnabled)
        let filled = field.stringValue
        try click("Scale:")
        XCTAssertTrue(field.isEnabled)
        XCTAssertEqual(field.stringValue, filled)
        expected.scalingMode = .scale
        expected.scalePercent = try XCTUnwrap(Double(filled.dropLast()))
        assertRedrawn("Scale")
        func type(_ text: String) {
            field.stringValue = text
            accessory.controlTextDidEndEditing(Notification(name: NSControl.textDidEndEditingNotification, object: field))
        }
        type("30")
        expected.scalePercent = 30
        assertRedrawn("a typed percentage")
        XCTAssertEqual(field.stringValue, "30%")
        type("0")
        XCTAssertEqual(field.stringValue, "30%", "out of range")
        XCTAssertEqual(PrintOptions.read(from: landscapeOp.printInfo), expected)
        type("87.5")
        type(field.stringValue)                                 // Return ends the edit twice
        expected.scalePercent = 87.5
        assertRedrawn("a fraction")
        try click("Scale to Fit:")
        expected.scalingMode = .scaleToFill
        assertRedrawn("Scale to Fit keeps the choice under it")
        XCTAssertEqual(summary(), ["Off", "Off", "Scale to Fit (Fill Entire Paper)", "4"])

        let landscapeFit = field.stringValue
        landscapeOp.printInfo.orientation = .portrait
        XCTAssertNotEqual(field.stringValue, landscapeFit)
    }

    // MARK: Link confirmation

    @MainActor func testExternalLinkSchemes() throws {
        for uri in ["http://example.com", "https://example.com/a?b=c", "HTTPS://EXAMPLE.COM",
                    "mailto:duck@example.com", "MAILTO:duck@example.com"] {
            let url = try XCTUnwrap(URL(string: uri))
            XCTAssertTrue(WaddlePDFView.isSafeExternalLink(url), uri)
        }
        for uri in ["file:///etc/passwd", "smb://host/share", "ftp://example.com", "javascript:alert(1)",
                    "custom-handler:run", "other.pdf"] {
            let url = try XCTUnwrap(URL(string: uri))
            XCTAssertFalse(WaddlePDFView.isSafeExternalLink(url), uri)
        }
    }

    @MainActor func testNonWebOrMailLinksAskBeforeOpening() throws {
        let pdf = TestPDF.blank(pages: 2)
        let page0 = try XCTUnwrap(pdf.page(at: 0))
        let page1 = try XCTUnwrap(pdf.page(at: 1))

        func addURILink(_ uri: String, rect: NSRect) {
            let a = PDFAnnotation(bounds: rect, forType: .link, withProperties: nil)
            a.action = PDFActionURL(url: URL(string: uri)!)
            page0.addAnnotation(a)
        }
        let webRect = NSRect(x: 72, y: 650, width: 200, height: 30)
        let mailRect = NSRect(x: 72, y: 600, width: 200, height: 30)
        let fileRect = NSRect(x: 72, y: 550, width: 200, height: 30)
        let customRect = NSRect(x: 72, y: 500, width: 200, height: 30)
        let internalRect = NSRect(x: 72, y: 450, width: 200, height: 30)
        let remoteRect = NSRect(x: 72, y: 400, width: 200, height: 30)

        addURILink("https://example.com", rect: webRect)
        addURILink("mailto:duck@example.com", rect: mailRect)
        addURILink("file:///etc/passwd", rect: fileRect)
        addURILink("custom-handler:run", rect: customRect)

        let internalLink = PDFAnnotation(bounds: internalRect, forType: .link, withProperties: nil)
        internalLink.action = PDFActionGoTo(destination: PDFDestination(page: page1, at: NSPoint(x: 0, y: 792)))
        page0.addAnnotation(internalLink)

        let remoteTarget = URL(fileURLWithPath: "/tmp/other.pdf")
        let remoteLink = PDFAnnotation(bounds: remoteRect, forType: .link, withProperties: nil)
        remoteLink.action = PDFActionRemoteGoTo(pageIndex: 0, at: .zero, fileURL: remoteTarget)
        page0.addAnnotation(remoteLink)

        let relativeRemoteRect = NSRect(x: 72, y: 350, width: 200, height: 30)
        let relativeRemoteLink = PDFAnnotation(bounds: relativeRemoteRect, forType: .link, withProperties: nil)
        relativeRemoteLink.action = PDFActionRemoteGoTo(pageIndex: 0, at: .zero, fileURL: URL(string: "relative.pdf")!)
        page0.addAnnotation(relativeRemoteLink)

        let (doc, view, url) = try open(pdf)
        let docPage0 = try XCTUnwrap(doc.pdf?.page(at: 0))
        let docPage1 = try XCTUnwrap(doc.pdf?.page(at: 1))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        view.go(to: docPage0)

        var prompts: [String] = []
        var allowPrompt = false
        var opened: [URL] = []
        view.confirmOpenLink = { target, reply in
            prompts.append(target)
            reply(allowPrompt)
        }
        view.openExternalURL = { opened.append($0) }

        func center(_ r: NSRect) -> NSPoint {
            view.convert(NSPoint(x: r.midX, y: r.midY), from: docPage0)
        }

        // Web and mail links open directly without asking.
        XCTAssertTrue(view.followLink(at: center(webRect)))
        XCTAssertTrue(view.followLink(at: center(mailRect)))
        XCTAssertEqual(prompts, [])
        XCTAssertEqual(opened.map(\.absoluteString), ["https://example.com", "mailto:duck@example.com"])

        // File and custom-scheme links ask first; Cancel does not open them.
        opened = []
        allowPrompt = false
        XCTAssertTrue(view.followLink(at: center(fileRect)))
        XCTAssertTrue(view.followLink(at: center(customRect)))
        XCTAssertEqual(prompts, ["file:///etc/passwd", "custom-handler:run"])
        XCTAssertEqual(opened, [])

        // Accepting the prompt opens the link.
        prompts = []
        allowPrompt = true
        XCTAssertTrue(view.followLink(at: center(fileRect)))
        XCTAssertEqual(prompts, ["file:///etc/passwd"])
        XCTAssertEqual(opened.map(\.absoluteString), ["file:///etc/passwd"])

        // Remote PDF GoTo asks first (resolving relative paths against the document folder);
        // round-tripped GoToR from Data with a nil URL does not crash.
        prompts = []
        opened = []
        allowPrompt = false
        view.perform(PDFActionRemoteGoTo(pageIndex: 0, at: .zero, fileURL: remoteTarget))
        XCTAssertEqual(prompts, [remoteTarget.absoluteString])
        XCTAssertEqual(opened, [])

        prompts = []
        allowPrompt = true
        view.perform(PDFActionRemoteGoTo(pageIndex: 0, at: .zero, fileURL: remoteTarget))
        XCTAssertEqual(prompts, [remoteTarget.absoluteString])
        XCTAssertEqual(opened, [remoteTarget])

        prompts = []
        opened = []
        view.perform(PDFActionRemoteGoTo(pageIndex: 0, at: .zero, fileURL: URL(string: "other.pdf")!))
        let expectedRelative = URL(fileURLWithPath: "other.pdf", relativeTo: url.deletingLastPathComponent()).standardizedFileURL
        XCTAssertEqual(prompts, [expectedRelative.absoluteString])
        XCTAssertEqual(opened, [expectedRelative])

        prompts = []
        opened = []
        XCTAssertTrue(view.followLink(at: center(relativeRemoteRect)))
        XCTAssertEqual(opened, [])

        // Internal links jump directly without asking or opening externally.
        prompts = []
        opened = []
        XCTAssertTrue(view.followLink(at: center(internalRect)))
        XCTAssertEqual(prompts, [])
        XCTAssertEqual(opened, [])
        XCTAssertTrue(view.currentPage === docPage1)

        // Direct PDFView.perform(PDFActionURL) dispatches through PDFViewDelegate and prompts.
        prompts = []
        opened = []
        allowPrompt = false
        view.perform(PDFActionURL(url: URL(string: "smb://host/share")!))
        XCTAssertEqual(prompts, ["smb://host/share"])
        XCTAssertEqual(opened, [])

        prompts = []
        allowPrompt = true
        view.perform(PDFActionURL(url: URL(string: "smb://host/share")!))
        XCTAssertEqual(prompts, ["smb://host/share"])
        XCTAssertEqual(opened.map(\.absoluteString), ["smb://host/share"])

        // Context menu "Open Link" on an unsafe link routes through confirmation too.
        view.go(to: docPage0)
        prompts = []
        opened = []
        allowPrompt = false
        let rightClick = try XCTUnwrap(NSEvent.mouseEvent(
            with: .rightMouseDown, location: view.convert(center(fileRect), to: nil), modifierFlags: [],
            timestamp: 0, windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0,
            clickCount: 1, pressure: 1))
        if let menu = view.menu(for: rightClick) {
            for item in menu.items where item.title.localizedCaseInsensitiveContains("open") && item.action != nil {
                XCTAssertEqual(item.action, #selector(WaddlePDFView.openContextMenuLink(_:)),
                               "context menu item '\(item.title)' must route through openContextMenuLink")
                _ = view.perform(item.action!, with: item)
                XCTAssertEqual(prompts, ["file:///etc/passwd"])
                XCTAssertEqual(opened, [])
            }
        }
    }

    // MARK: Hand (pan) tool

    @MainActor func testHandToolPansAndFollowsLinks() throws {
        let pdf = TestPDF.blank(pages: 4)
        let page0 = try XCTUnwrap(pdf.page(at: 0))
        let linkRect = NSRect(x: 100, y: 500, width: 160, height: 40)
        let link = PDFAnnotation(bounds: linkRect, forType: .link, withProperties: nil)
        link.action = PDFActionURL(url: URL(string: "https://example.com")!)
        page0.addAnnotation(link)

        let (doc, view, _) = try open(pdf)
        let docPage0 = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.displayMode = .singlePageContinuous
        view.zoomMode = .custom
        view.autoScales = false
        view.scaleFactor = 2.0
        view.layoutSubtreeIfNeeded()
        view.go(to: docPage0)
        view.layoutSubtreeIfNeeded()

        let scrollView = try XCTUnwrap(view.documentView?.enclosingScrollView)
        let clipView = scrollView.contentView

        func mouse(_ type: NSEvent.EventType, at p: NSPoint, button: Int = 0, clicks: Int = 1) throws -> NSEvent {
            try XCTUnwrap(NSEvent.mouseEvent(
                with: type, location: view.convert(p, to: nil), modifierFlags: [], timestamp: 0,
                windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0,
                clickCount: clicks, pressure: type == .leftMouseUp || type == .otherMouseUp ? 0 : 1))
        }

        // Hand tool metadata and cursor.
        XCTAssertFalse(ToolMode.hand.editsAnnotations)
        XCTAssertFalse(ToolMode.hand.hasColor)
        view.tool = .hand
        XCTAssertEqual(view.tool, .hand)
        XCTAssertEqual(view.toolCursor, .openHand)

        // Move to a middle position so both horizontal and vertical panning have room.
        let maxX = max(0, (view.documentView?.frame.width ?? 0) - clipView.bounds.width)
        let maxY = max(0, (view.documentView?.frame.height ?? 0) - clipView.bounds.height)
        XCTAssertGreaterThan(maxX, 100)
        XCTAssertGreaterThan(maxY, 200)
        let midOrigin = NSPoint(x: maxX / 2, y: maxY / 2)
        clipView.scroll(to: midOrigin)
        scrollView.reflectScrolledClipView(clipView)

        // Dragging in Hand tool pans the scroll view 1:1 with the cursor and uses the closed-hand cursor.
        let start = NSPoint(x: 300, y: 300)
        let end = NSPoint(x: 240, y: 380)   // drag left 60 pt, up 80 pt
        let startPage = try XCTUnwrap(view.page(for: start, nearest: true))
        let grabbedInPage = view.convert(start, to: startPage)
        view.mouseDown(with: try mouse(.leftMouseDown, at: start))
        XCTAssertNotNil(view.pan)
        XCTAssertEqual(view.toolCursor, .closedHand)
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: end))
        view.mouseUp(with: try mouse(.leftMouseUp, at: end))
        XCTAssertNil(view.pan)
        XCTAssertEqual(view.toolCursor, .openHand)

        let movedInView = view.convert(grabbedInPage, from: startPage)
        XCTAssertEqual(movedInView.x, end.x, accuracy: 1.5, "grabbed page point follows cursor horizontally 1:1")
        XCTAssertEqual(movedInView.y, end.y, accuracy: 1.5, "grabbed page point follows cursor vertically 1:1")

        // Plain click on a link in Hand tool follows the link; dragging across it does not.
        view.go(to: docPage0)
        view.layoutSubtreeIfNeeded()
        var opened: [URL] = []
        view.openExternalURL = { opened.append($0) }
        let linkCenter = view.convert(NSPoint(x: linkRect.midX, y: linkRect.midY), from: docPage0)

        view.mouseDown(with: try mouse(.leftMouseDown, at: linkCenter))
        view.mouseUp(with: try mouse(.leftMouseUp, at: linkCenter))
        XCTAssertEqual(opened.map(\.absoluteString), ["https://example.com"])

        // Double click does not follow the link a second time.
        opened = []
        view.mouseDown(with: try mouse(.leftMouseDown, at: linkCenter, clicks: 2))
        view.mouseUp(with: try mouse(.leftMouseUp, at: linkCenter, clicks: 2))
        XCTAssertEqual(opened, [])

        // Dragging from a link pans instead of following it.
        opened = []
        let dragEnd = NSPoint(x: linkCenter.x, y: linkCenter.y + 40)
        view.mouseDown(with: try mouse(.leftMouseDown, at: linkCenter))
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: dragEnd))
        view.mouseUp(with: try mouse(.leftMouseUp, at: dragEnd))
        XCTAssertEqual(opened, [])

        // Middle-mouse drag pans in Select mode without following links.
        view.tool = .select
        clipView.scroll(to: midOrigin)
        scrollView.reflectScrolledClipView(clipView)
        let midPage = try XCTUnwrap(view.page(for: start, nearest: true))
        let midGrabbed = view.convert(start, to: midPage)
        let mDown = try XCTUnwrap(NSEvent.mouseEvent(
            with: .otherMouseDown, location: view.convert(start, to: nil), modifierFlags: [], timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0, clickCount: 1, pressure: 1))
        let mDrag = try XCTUnwrap(NSEvent.mouseEvent(
            with: .otherMouseDragged, location: view.convert(end, to: nil), modifierFlags: [], timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0, clickCount: 1, pressure: 1))
        let mUp = try XCTUnwrap(NSEvent.mouseEvent(
            with: .otherMouseUp, location: view.convert(end, to: nil), modifierFlags: [], timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0, clickCount: 1, pressure: 0))
        if mDown.buttonNumber == 2 {
            view.otherMouseDown(with: mDown)
            view.otherMouseDragged(with: mDrag)
            view.otherMouseUp(with: mUp)
            let midMoved = view.convert(midGrabbed, from: midPage)
            XCTAssertEqual(midMoved.x, end.x, accuracy: 1.5)
            XCTAssertEqual(midMoved.y, end.y, accuracy: 1.5)
        }

        // Esc in Hand tool returns to Select tool.
        view.tool = .hand
        view.keyDown(with: try XCTUnwrap(NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil,
            characters: "\u{1B}", charactersIgnoringModifiers: "\u{1B}", isARepeat: false, keyCode: 53)))
        XCTAssertEqual(view.tool, .select)
    }

    // MARK: Mouse wheel scroll speed

    @MainActor func testWheelSpeedSettingAndScaling() throws {
        defer { UserDefaults.standard.removeObject(forKey: Preferences.Key.wheelSpeedPercent) }

        // Default and clamping (25...300%).
        UserDefaults.standard.removeObject(forKey: Preferences.Key.wheelSpeedPercent)
        XCTAssertEqual(Preferences.wheelSpeedPercent, 100)
        Preferences.wheelSpeedPercent = 0
        XCTAssertEqual(Preferences.wheelSpeedPercent, 25)
        Preferences.wheelSpeedPercent = 500
        XCTAssertEqual(Preferences.wheelSpeedPercent, 300)
        Preferences.wheelSpeedPercent = 175
        XCTAssertEqual(Preferences.wheelSpeedPercent, 175)
        UserDefaults.standard.set(10, forKey: Preferences.Key.wheelSpeedPercent)
        XCTAssertEqual(Preferences.wheelSpeedPercent, 25)
        UserDefaults.standard.set(450, forKey: Preferences.Key.wheelSpeedPercent)
        XCTAssertEqual(Preferences.wheelSpeedPercent, 300)

        let (_, view, _) = try open(TestPDF.blank(pages: 6))
        view.displayMode = .singlePageContinuous
        view.zoomMode = .custom
        view.autoScales = false
        view.scaleFactor = 2.0
        view.layoutSubtreeIfNeeded()

        let scrollView = try XCTUnwrap(view.documentView?.enclosingScrollView)
        let clipView = scrollView.contentView
        let maxX = max(0, (view.documentView?.frame.width ?? 0) - clipView.bounds.width)
        let maxY = max(0, (view.documentView?.frame.height ?? 0) - clipView.bounds.height)
        let midOrigin = NSPoint(x: (maxX / 2).rounded(), y: (maxY / 2).rounded())

        func resetToMiddle() -> NSPoint {
            clipView.scroll(to: midOrigin)
            scrollView.reflectScrolledClipView(clipView)
            return clipView.bounds.origin
        }

        func wheel(dy: Int32, dx: Int32 = 0, units: CGScrollEventUnit = .line, flags: CGEventFlags = []) throws -> NSEvent {
            let cg = try XCTUnwrap(CGEvent(scrollWheelEvent2Source: nil, units: units,
                                           wheelCount: dx == 0 ? 1 : 2, wheel1: dy, wheel2: dx, wheel3: 0))
            cg.flags = flags
            cg.location = CGPoint(x: 200, y: CGDisplayBounds(CGMainDisplayID()).height - 150)
            return try XCTUnwrap(NSEvent(cgEvent: cg))
        }

        // At 100%, discrete wheel events pass through untouched.
        Preferences.wheelSpeedPercent = 100
        XCTAssertFalse(view.handleScrollWheel(try wheel(dy: -2)))

        // Measure native AppKit scroll direction for wheel down (dy = -2).
        let nativeStart = resetToMiddle()
        scrollView.scrollWheel(with: try wheel(dy: -2))
        let nativeDownSign = (clipView.bounds.origin.y - nativeStart.y) > 0 ? 1.0 : -1.0
        XCTAssertNotEqual(clipView.bounds.origin.y, nativeStart.y)

        // Trackpad / precision scrolling is NEVER intercepted, even at 300% or 25%.
        for pct in [25, 300] {
            Preferences.wheelSpeedPercent = pct
            let precise = try wheel(dy: -20, units: .pixel)
            XCTAssertTrue(precise.hasPreciseScrollingDeltas)
            XCTAssertFalse(view.handleScrollWheel(precise), "precise scroll must pass through at \(pct)%")
        }

        // Discrete wheel scales proportionally across 50%, 200%, 300% and matches native direction.
        func measureVerticalDelta(percent: Int, dy: Int32) throws -> CGFloat {
            Preferences.wheelSpeedPercent = percent
            let start = resetToMiddle()
            let event = try wheel(dy: dy)
            XCTAssertFalse(event.hasPreciseScrollingDeltas)
            XCTAssertTrue(view.handleScrollWheel(event))
            return clipView.bounds.origin.y - start.y
        }

        let down50 = try measureVerticalDelta(percent: 50, dy: -2)
        let down200 = try measureVerticalDelta(percent: 200, dy: -2)
        let down300 = try measureVerticalDelta(percent: 300, dy: -2)
        let up200 = try measureVerticalDelta(percent: 200, dy: 2)

        XCTAssertGreaterThan(down200 * nativeDownSign, 0, "wheel down matches AppKit's scroll direction")
        XCTAssertEqual(up200, -down200, accuracy: 0.5, "wheel up reverses wheel down")
        XCTAssertEqual(down200 / down50, 4.0, accuracy: 0.05)
        XCTAssertEqual(down300 / down50, 6.0, accuracy: 0.05)

        // Shift+wheel scrolls horizontally.
        Preferences.wheelSpeedPercent = 200
        let shiftStart = resetToMiddle()
        XCTAssertTrue(view.handleScrollWheel(try wheel(dy: -2, flags: .maskShift)))
        XCTAssertEqual(clipView.bounds.origin.y, shiftStart.y, accuracy: 0.01)
        XCTAssertGreaterThan(clipView.bounds.origin.x, shiftStart.x)

        // ⌘+wheel still zooms rather than scrolling when wheel speed != 100%.
        let beforeZoom = view.scaleFactor
        XCTAssertTrue(view.handleScrollWheel(try wheel(dy: 2, flags: .maskCommand)))
        XCTAssertGreaterThan(view.scaleFactor, beforeZoom)
    }
}

/// Observes key paths given by name, the way NSPrintPanel does.
@MainActor private final class KeyPathObserver: NSObject {
    private let onChange: () -> Void

    init(onChange: @escaping () -> Void) { self.onChange = onChange }

    override nonisolated func observeValue(forKeyPath keyPath: String?, of object: Any?,
                                           change: [NSKeyValueChangeKey: Any]?, context: UnsafeMutableRawPointer?) {
        MainActor.assumeIsolated { onChange() }
    }
}
