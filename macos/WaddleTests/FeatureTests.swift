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
        let url = TestPDF.tempURL()
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(TestPDF.blank(pages: 1).write(to: url, withOptions: WaddleDocument.writeOptions(password: "duck")))
        let data = try Data(contentsOf: url)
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

        let plain = try TestPDF.roundTrip(TestPDF.blank(pages: 2))
        XCTAssertNil(PageLabels.label(of: try XCTUnwrap(plain.page(at: 1)), index: 1))
    }

    // MARK: Search

    @MainActor func testWholeWordFilter() {
        let doc = TestPDF.withText(["The cat sat on a concatenated caterpillar.", "A line ending in cat", "and more"])
        let matches = doc.findString("cat", withOptions: [.caseInsensitive])
        XCTAssertEqual(matches.count, 4)
        XCTAssertEqual(matches.filter(SearchController.isWholeWord).count, 2, "also at the end of a line")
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

        XCTAssertEqual(search.matchCount, 5 * 20 * 3)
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
        XCTAssertTrue(markdown.hasPrefix("# Annotations: paper.pdf\n"))
        XCTAssertTrue(markdown.contains("## Page 1\n"))
        XCTAssertTrue(markdown.contains("- **Note:** Check this\n"))
        XCTAssertTrue(markdown.contains("- **Drawing**\n"))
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

        let undo = UndoManager()
        undo.groupsByEvent = false
        let editor = AnnotationEditor(pdfView: nil, undoManager: undo)
        func step(_ body: () -> Void) {
            undo.beginUndoGrouping()
            body()
            undo.endUndoGrouping()
        }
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
        try Data("three".utf8).write(to: url)
        await fulfillment(of: [rebuilt], timeout: 5)
        XCTAssertGreaterThanOrEqual(changes, 2)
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
        view.layoutSubtreeIfNeeded()
        view.autoScales = false
        view.scaleFactor = 2.0
        view.zoomMode = .fitWidth
        view.autoScales = false
        view.scaleFactor = 2.0
        view.layoutSubtreeIfNeeded()

        func wheel(delta: Int32, units: CGScrollEventUnit = .line, flags: CGEventFlags = []) throws -> NSEvent {
            let cg = try XCTUnwrap(CGEvent(scrollWheelEvent2Source: nil, units: units,
                                           wheelCount: 1, wheel1: delta, wheel2: 0, wheel3: 0))
            cg.flags = flags
            return try XCTUnwrap(NSEvent(cgEvent: cg))
        }

        // Plain scroll is not intercepted.
        XCTAssertFalse(view.handleScrollWheel(try wheel(delta: 2)))
        XCTAssertEqual(view.scaleFactor, 2.0, accuracy: 0.001)

        // ⌘+scroll up zooms in and leaves fit mode.
        XCTAssertTrue(view.handleScrollWheel(try wheel(delta: 2, flags: .maskCommand)))
        XCTAssertEqual(view.scaleFactor, 2.0 * pow(1.1, 2), accuracy: 0.01)
        XCTAssertEqual(view.zoomMode, .custom)
        XCTAssertFalse(view.autoScales)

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
        let data = try XCTUnwrap(TestPDF.blank(pages: 4).dataRepresentation())
        let doc = WaddleDocument()
        try doc.read(from: data, ofType: "com.adobe.pdf")

        let all = try printToPDF(doc)
        XCTAssertEqual(all.pageCount, 4)

        let range = try printToPDF(doc, extraSettings: [
            .allPages: false,
            .firstPage: 2,
            .lastPage: 3,
        ])
        XCTAssertEqual(range.pageCount, 2)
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
        let printItem = NSMenuItem(title: "Print…", action: #selector(NSDocument.printDocument(_:)), keyEquivalent: "p")
        let setupItem = NSMenuItem(title: "Page Setup…", action: #selector(NSDocument.runPageLayout(_:)), keyEquivalent: "p")

        let empty = WaddleDocument()
        XCTAssertFalse(empty.validateUserInterfaceItem(printItem))
        XCTAssertFalse(empty.validateUserInterfaceItem(setupItem))

        let url = TestPDF.tempURL("locked-print")
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(TestPDF.blank(pages: 1).write(to: url, withOptions: WaddleDocument.writeOptions(password: "duck")))
        let locked = WaddleDocument()
        try locked.read(from: Data(contentsOf: url), ofType: "com.adobe.pdf")
        XCTAssertEqual(locked.pdf?.isLocked, true)
        XCTAssertFalse(locked.validateUserInterfaceItem(printItem))
        XCTAssertFalse(locked.validateUserInterfaceItem(setupItem))

        XCTAssertEqual(locked.pdf?.unlock(withPassword: "duck"), true)
        XCTAssertTrue(locked.validateUserInterfaceItem(printItem))
        XCTAssertTrue(locked.validateUserInterfaceItem(setupItem))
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
        XCTAssertTrue(landscapeOp.printPanel.options.contains(.showsOrientation))
        XCTAssertTrue(landscapeOp.printPanel.options.contains(.showsPaperSize))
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
        let pNoRotThumb = try XCTUnwrap(portraitNoRotate.page(at: 0)).thumbnail(of: NSSize(width: 140, height: 200), for: .mediaBox)
        let pAutoThumb = try XCTUnwrap(portraitAutoRotate.page(at: 0)).thumbnail(of: NSSize(width: 140, height: 200), for: .mediaBox)
        XCTAssertNotEqual(pNoRotThumb.tiffRepresentation, pAutoThumb.tiffRepresentation)

        // Copies per page = 4 produces a different tiled layout than 1 copy per page.
        let fourUp = try printToPDF(landscapeDoc, extraSettings: [PrintOptions.Key.copiesPerPage: 4])
        let fourThumb = try XCTUnwrap(fourUp.page(at: 0)).thumbnail(of: NSSize(width: 200, height: 140), for: .mediaBox)
        XCTAssertNotEqual(thumb.tiffRepresentation, fourThumb.tiffRepresentation)

        // Portrait document defaults to portrait orientation.
        let portraitData = try XCTUnwrap(
            TestPDF.blank(pages: 1, size: NSSize(width: 612, height: 792)).dataRepresentation())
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
        XCTAssertFalse(accessory.keyPathsForValuesAffectingPreview().isEmpty)
        XCTAssertEqual(accessory.localizedSummaryItems().count, 4)
    }
}
