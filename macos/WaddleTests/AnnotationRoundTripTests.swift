import AppKit
import PDFKit
import XCTest
@testable import Waddle

// XCTestCase's initializers are nonisolated, so isolate the tests, not the class.
final class AnnotationRoundTripTests: XCTestCase {
    /// PDFKit adds a Popup for every note; count only the annotations we made.
    @MainActor private func annotations(_ doc: PDFDocument) -> [PDFAnnotation] {
        own(doc.page(at: 0)!)
    }

    @MainActor private func own(_ page: PDFPage) -> [PDFAnnotation] {
        page.annotations.filter { AnnotationFactory.subtype($0) != "Popup" }
    }

    /// The four corners of the bounds, relative to them: top left, top right, bottom left, bottom right.
    @MainActor private func assertQuadPointsCoverBounds(_ a: PDFAnnotation, line: UInt = #line) {
        let w = a.bounds.width, h = a.bounds.height
        let corners = [NSPoint(x: 0, y: h), NSPoint(x: w, y: h), NSPoint(x: 0, y: 0), NSPoint(x: w, y: 0)]
        let points = (a.quadrilateralPoints ?? []).map(\.pointValue)
        XCTAssertEqual(points.count, 4, line: line)
        for (p, corner) in zip(points, corners) {
            XCTAssertEqual(p.x, corner.x, accuracy: 0.5, line: line)
            XCTAssertEqual(p.y, corner.y, accuracy: 0.5, line: line)
        }
    }

    @MainActor func testInkRoundTrip() throws {
        let doc = TestPDF.blank()
        let pts = [NSPoint(x: 100, y: 100), NSPoint(x: 150, y: 180), NSPoint(x: 220, y: 120)]
        let ink = try XCTUnwrap(AnnotationFactory.ink(points: pts, width: 2, color: .red))
        XCTAssertEqual(ink.paths?.count, 1)
        doc.page(at: 0)!.addAnnotation(ink)

        let back = try TestPDF.roundTrip(doc)
        let annots = annotations(back)
        XCTAssertEqual(annots.count, 1)
        let a = try XCTUnwrap(annots.first)
        XCTAssertEqual(AnnotationFactory.subtype(a), "Ink")
        XCTAssertEqual(a.bounds.minX, ink.bounds.minX, accuracy: 0.5)
        XCTAssertEqual(a.bounds.minY, ink.bounds.minY, accuracy: 0.5)
        XCTAssertEqual(a.bounds.width, ink.bounds.width, accuracy: 0.5)
        XCTAssertEqual(a.bounds.height, ink.bounds.height, accuracy: 0.5)
        // The reopened stroke is still where it was drawn (paths are bounds-relative).
        XCTAssertTrue(AnnotationFactory.inkHit(a, at: NSPoint(x: 150, y: 180), tolerance: 1.5))
        XCTAssertFalse(AnnotationFactory.inkHit(a, at: NSPoint(x: 100, y: 170), tolerance: 1.5))
    }

    /// What the eraser and Select hit: every stroke, rounded at its ends and corners, and single dots.
    @MainActor func testInkHit() throws {
        let doc = TestPDF.withInk(strokes: [
            [NSPoint(x: 100, y: 100), NSPoint(x: 200, y: 100), NSPoint(x: 200, y: 200)],
            [NSPoint(x: 300, y: 300)],
            [NSPoint(x: 100, y: 400), NSPoint(x: 160, y: 400), NSPoint(x: 100, y: 400)],
            [NSPoint(x: 400, y: 100), NSPoint(x: 400, y: 100)],
        ])
        let ink = try XCTUnwrap(annotations(doc).first)
        XCTAssertEqual(ink.paths?.count, 4)
        func assertHit(_ x: CGFloat, _ y: CGFloat, _ expected: Bool, _ what: String, line: UInt = #line) {
            XCTAssertEqual(AnnotationFactory.inkHit(ink, at: NSPoint(x: x, y: y), tolerance: 5), expected, what, line: line)
        }
        assertHit(150, 104.8, true, "beside a segment")
        assertHit(150, 105.2, false, "too far beside a segment")
        assertHit(200, 150, true, "the second segment")
        assertHit(150, 150, false, "inside the angle, not on the stroke")
        assertHit(95.2, 100, true, "before the start")
        assertHit(94.8, 100, false, "too far before the start")
        assertHit(96, 96, false, "the ends are round")
        assertHit(200, 204.8, true, "past the end")
        assertHit(200, 205.2, false, "too far past the end")
        assertHit(203.3, 96.7, true, "outside the corner")
        assertHit(204, 96, false, "the corner is round")
        assertHit(303.3, 303.3, true, "a dot")
        assertHit(304, 304, false, "too far from a dot")
        assertHit(130, 400, true, "a stroke that goes back over itself")
        assertHit(164.8, 400, true, "where it turns back")
        assertHit(165.2, 400, false, "too far from where it turns back")
        assertHit(403.3, 103.3, true, "a dot written as two equal points")
        assertHit(250, 250, false, "between the strokes")
    }

    @MainActor func testHighlightKeepsQuadPoints() throws {
        let doc = TestPDF.blank()
        let rect = NSRect(x: 72, y: 600, width: 200, height: 18)
        let h = AnnotationFactory.markup(bounds: rect, type: .highlight, color: .yellow)
        doc.page(at: 0)!.addAnnotation(h)

        let back = try TestPDF.roundTrip(doc)
        let a = try XCTUnwrap(annotations(back).first)
        XCTAssertEqual(AnnotationFactory.subtype(a), "Highlight")
        assertQuadPointsCoverBounds(a)
        XCTAssertEqual(a.bounds.minX, rect.minX, accuracy: 0.5)
        XCTAssertEqual(a.bounds.minY, rect.minY, accuracy: 0.5)
        XCTAssertEqual(a.bounds.width, rect.width, accuracy: 0.5)
        XCTAssertEqual(a.bounds.height, rect.height, accuracy: 0.5)
    }

    @MainActor func testMarkupFromSelectionCoversText() throws {
        let doc = TestPDF.withText(["The quick brown fox", "jumps over the lazy dog"])
        let page = try XCTUnwrap(doc.page(at: 0))
        let sel = try XCTUnwrap(doc.findString("quick brown", withOptions: []).first)
        let items = AnnotationFactory.markup(for: sel, type: .underline, color: .red)
        XCTAssertEqual(items.count, 1)
        let a = items[0].1
        let textBounds = sel.bounds(for: page)
        XCTAssertEqual(a.bounds.minX, textBounds.minX, accuracy: 0.5)
        XCTAssertEqual(a.bounds.maxX, textBounds.maxX, accuracy: 0.5)
        XCTAssertEqual(a.bounds.minY, textBounds.minY, accuracy: 0.5)
        XCTAssertEqual(a.bounds.maxY, textBounds.maxY, accuracy: 0.5)

        let multi = try XCTUnwrap(doc.findString("fox", withOptions: []).first)
        multi.extend(atEnd: 10)
        XCTAssertEqual(AnnotationFactory.markup(for: multi, type: .highlight, color: .yellow).count, 2)
    }

    @MainActor func testFreeTextRoundTrip() throws {
        let doc = TestPDF.blank()
        let ft = AnnotationFactory.freeText("Hello Waddle", in: NSRect(x: 72, y: 500, width: 200, height: 40),
                                            color: .blue)
        doc.page(at: 0)!.addAnnotation(ft)
        let a = try XCTUnwrap(annotations(try TestPDF.roundTrip(doc)).first)
        XCTAssertEqual(AnnotationFactory.subtype(a), "FreeText")
        XCTAssertEqual(a.contents, "Hello Waddle")
        XCTAssertEqual(a.font?.fontName, "Helvetica")
    }

    /// Documents are loaded from data, where PDFKit used to write /DA as a name (unreadable by MuPDF).
    @MainActor func testFreeTextDefaultAppearanceIsAString() throws {
        let loaded = try XCTUnwrap(PDFDocument(data: try XCTUnwrap(TestPDF.blank().dataRepresentation())))
        loaded.page(at: 0)!.addAnnotation(
            AnnotationFactory.freeText("Hi", in: NSRect(x: 72, y: 500, width: 100, height: 30), color: .blue))
        let url = TestPDF.tempURL()
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(loaded.write(to: url))
        let raw = String(decoding: try Data(contentsOf: url), as: UTF8.self)
        XCTAssertTrue(TestPDF.hasDefaultAppearance(in: raw, size: 12, color: "0 0 1 rg"),
                      "DA must be a string with the font and colour. Found: \(TestPDF.defaultAppearances(in: raw))")
        XCTAssertNil(raw.range(of: #"/DA\s*/"#, options: .regularExpression),
                     "DA must not be a name. Found: \(TestPDF.defaultAppearances(in: raw))")
        let back = try XCTUnwrap(PDFDocument(url: url)?.page(at: 0)?.annotations.first)
        XCTAssertEqual(back.font?.fontName, "Helvetica")
        XCTAssertEqual(back.fontColor?.usingColorSpace(.sRGB)?.blueComponent ?? 0, 1, accuracy: 0.01)
    }

    /// Multi-line FreeText boxes (new and edited) must draw per paragraph without emitting a
    /// newline glyph into `/AP/N` (which MuPDF renders as a stray `!` at the end of every line).
    @MainActor func testMultiLineFreeTextHasNoStrayNewlineGlyphs() throws {
        let blankData = try XCTUnwrap(TestPDF.blank(pages: 1).dataRepresentation())
        let (doc, _, url) = try open(blankData)
        let pdf = try XCTUnwrap(doc.pdf)
        let page = try XCTUnwrap(pdf.page(at: 0))

        let multiline = "Line one\nLine two\n\nCafé • a long wrapped paragraph that spans more than one line\r\nLine five"
        let box = AnnotationFactory.freeText(multiline, in: NSRect(x: 72, y: 400, width: 180, height: 140), color: .blue)
        XCTAssertTrue(box is FreeTextAnnotation)
        XCTAssertFalse(box.hasAppearanceStream)
        page.addAnnotation(box)

        try doc.write(to: url, ofType: "com.adobe.pdf")

        // Round-tripped through WaddleDocument, FreeText annotations instantiate as FreeTextAnnotation
        // and keep their saved appearance stream until edited.
        let reloaded = WaddleDocument()
        try reloaded.read(from: Data(contentsOf: url), ofType: "com.adobe.pdf")
        let saved = try XCTUnwrap(reloaded.pdf?.page(at: 0)?.annotations.first)
        XCTAssertTrue(saved is FreeTextAnnotation)
        XCTAssertTrue(saved.hasAppearanceStream)
        XCTAssertEqual(saved.contents, multiline.replacingOccurrences(of: "\r\n", with: "\n"))

        try assertNoStrayBangInMuPDF(at: url, expectedSubstrings: ["Line one", "Line two", "Café", "Line five"])
    }

    /// Editing an existing FreeText annotation loaded from disk (e.g. from MuPDF) replaces its
    /// appearance cleanly without stray `!` glyphs, while leaving untouched ones with their `/AP`.
    @MainActor func testEditedMuPDFFreeTextHasNoStrayNewlineGlyphs() throws {
        let fixture = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "mupdf-annots", withExtension: "pdf"))
        let (doc, _, url) = try open(Data(contentsOf: fixture))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let freeText = try XCTUnwrap(page.annotations.first { AnnotationFactory.subtype($0) == "FreeText" })
        XCTAssertTrue(freeText is FreeTextAnnotation)
        XCTAssertTrue(freeText.hasAppearanceStream, "untouched loaded box keeps its saved appearance")

        let editor = AnnotationEditor(pdfView: nil, undoManager: nil)
        let edited = "First line\nSecond line\n\nThird line"
        let bigger = NSRect(x: freeText.bounds.minX, y: freeText.bounds.minY - 80, width: 220, height: 120)
        editor.setText(freeText, edited, bounds: bigger, on: page)
        XCTAssertFalse(freeText.hasAppearanceStream, "editing text clears stale appearance stream")

        editor.setColor(freeText, .blue, on: page)
        XCTAssertFalse(freeText.hasAppearanceStream)

        try doc.write(to: url, ofType: "com.adobe.pdf")
        try assertNoStrayBangInMuPDF(at: url, expectedSubstrings: ["First line", "Second line", "Third line"])
    }

    /// Styling (fill colour, border, alignment) renders on a FreeTextAnnotation without an appearance stream.
    @MainActor func testFreeTextDrawsFillBorderAndAlignment() throws {
        let doc = TestPDF.blank(pages: 1)
        let page = try XCTUnwrap(doc.page(at: 0))
        let rect = NSRect(x: 72, y: 500, width: 200, height: 80)
        let box = AnnotationFactory.freeText("Centered\nText", in: rect, color: .black)
        box.color = NSColor(srgbRed: 1, green: 1, blue: 0, alpha: 1)
        box.alignment = .center
        AnnotationFactory.setLineWidth(2, on: box)
        page.addAnnotation(box)

        let back = try TestPDF.roundTrip(doc)
        let savedPage = try XCTUnwrap(back.page(at: 0))
        let image = savedPage.thumbnail(of: TestPDF.pageSize, for: .mediaBox)
        let rep = try XCTUnwrap(NSBitmapImageRep(data: try XCTUnwrap(image.tiffRepresentation)))
        let scale = CGFloat(rep.pixelsWide) / TestPDF.pageSize.width
        // Check a point inside the bottom-right corner of the box has the yellow fill colour,
        // and a point outside stays white.
        let sampleX = Int((rect.maxX - 10) * scale)
        let sampleY = Int((TestPDF.pageSize.height - (rect.minY + 10)) * scale)
        let pixel = try XCTUnwrap(rep.colorAt(x: sampleX, y: sampleY)?.usingColorSpace(.deviceRGB))
        XCTAssertGreaterThan(pixel.redComponent, 0.8)
        XCTAssertGreaterThan(pixel.greenComponent, 0.8)
        XCTAssertGreaterThan(pixel.redComponent - pixel.blueComponent, 0.5)
        let outside = try XCTUnwrap(rep.colorAt(x: Int((rect.maxX + 20) * scale), y: sampleY)?.usingColorSpace(.deviceRGB))
        XCTAssertGreaterThan(outside.blueComponent, 0.95)
        // Check border stroke on the bottom edge of the box is darker than the fill.
        let borderX = Int(rect.midX * scale)
        let borderY = Int((TestPDF.pageSize.height - rect.minY - 1) * scale)
        let hasBorderPixel = (-2...2).contains { dy in
            rep.colorAt(x: borderX, y: borderY + dy)?.usingColorSpace(.deviceRGB)
                .map { $0.brightnessComponent < 0.5 } ?? false
        }
        XCTAssertTrue(hasBorderPixel, "border stroke should be drawn")
    }

    /// Runs `mutool draw -F text` when installed to verify MuPDF sees clean lines with no stray `!`.
    private func assertNoStrayBangInMuPDF(at url: URL, expectedSubstrings: [String], line: UInt = #line) throws {
        let candidates = ["/opt/homebrew/bin/mutool", "/usr/local/bin/mutool"]
        guard let mutool = candidates.first(where: { FileManager.default.isExecutableFile(atPath: $0) }) else {
            return
        }
        let process = Process()
        process.executableURL = URL(fileURLWithPath: mutool)
        process.arguments = ["draw", "-F", "text", url.path]
        let out = Pipe(), err = Pipe()
        process.standardOutput = out
        process.standardError = err
        try process.run()
        process.waitUntilExit()
        XCTAssertEqual(process.terminationStatus, 0, line: line)
        let text = String(decoding: out.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        XCTAssertFalse(text.contains("!"), "MuPDF extracted stray '!': \(text)", line: line)
        for expected in expectedSubstrings {
            XCTAssertTrue(text.contains(expected), "MuPDF text missing '\(expected)': \(text)", line: line)
        }
    }

    @MainActor func testNoteRoundTrip() throws {
        let doc = TestPDF.blank()
        doc.page(at: 0)!.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 300, y: 300), color: .yellow,
                                                              contents: "Remember this"))
        let a = try XCTUnwrap(annotations(try TestPDF.roundTrip(doc)).first)
        XCTAssertEqual(AnnotationFactory.subtype(a), "Text")
        XCTAssertEqual(a.contents, "Remember this")
    }

    @MainActor func testUndoRedo() {
        let doc = TestPDF.blank()
        let page = doc.page(at: 0)!
        let (um, editor, step) = TestPDF.undoableEditor()

        step { editor.add(AnnotationFactory.note(at: NSPoint(x: 50, y: 50), color: .yellow), to: page, name: "Note") }
        XCTAssertEqual(own(page).count, 1)
        um.undo()
        XCTAssertEqual(own(page).count, 0)
        um.redo()
        XCTAssertEqual(own(page).count, 1)

        // Move, then undo the move.
        let a = own(page)[0]
        let old = a.bounds
        step { editor.setBounds(a, old.offsetBy(dx: 30, dy: 0), from: old, on: page) }
        XCTAssertEqual(a.bounds, old.offsetBy(dx: 30, dy: 0))
        um.undo()
        XCTAssertEqual(a.bounds, old)
    }

    /// The sidebar redraws only the thumbnail of the page it is told about.
    @MainActor func testEveryChangeNamesItsPage() throws {
        let doc = TestPDF.blank(pages: 3)
        let first = try XCTUnwrap(doc.page(at: 0)), last = try XCTUnwrap(doc.page(at: 2))
        let (um, editor, step) = TestPDF.undoableEditor()
        var changed: [Int] = []
        editor.onChange = { changed.append(doc.index(for: $0)) }

        let note = AnnotationFactory.note(at: NSPoint(x: 50, y: 50), color: .yellow)
        step { editor.add(note, to: last, name: "Note") }
        XCTAssertEqual(changed, [2])
        step { editor.setContents(note, "text", on: last) }
        um.undo()
        um.redo()
        XCTAssertEqual(changed, [2, 2, 2, 2])
        changed = []
        step { editor.remove(note, from: last, name: "Delete") }
        XCTAssertEqual(changed, [2])
        changed = []
        um.undo()
        XCTAssertEqual(Set(changed), [2])

        let ink = try XCTUnwrap(AnnotationFactory.ink(points: [NSPoint(x: 10, y: 10), NSPoint(x: 90, y: 90)], width: 2, color: .red))
        changed = []
        first.addAnnotation(ink)
        step { editor.registerAdded(ink, on: first, name: "Pen") }
        XCTAssertEqual(changed, [0])

        let text = AnnotationFactory.freeText("Hi", in: NSRect(x: 72, y: 500, width: 100, height: 30), color: .black)
        first.addAnnotation(text)
        let edits: [(String, () -> Void)] = [
            ("move", { editor.setBounds(ink, ink.bounds.offsetBy(dx: 5, dy: 0), from: ink.bounds, on: first) }),
            ("colour", { editor.setColor(ink, .blue, on: first) }),
            ("line width", { editor.setLineWidth(ink, 4, on: first) }),
            ("font size", { editor.setFontSize(text, 18, on: first) }),
        ]
        for (name, edit) in edits {
            changed = []
            step(edit)
            XCTAssertEqual(changed, [0], name)
        }
    }

    @MainActor func testEraseDragIsOneUndoStep() {
        let doc = TestPDF.blank()
        let page = doc.page(at: 0)!
        let (um, editor, step) = TestPDF.undoableEditor()
        let a1 = AnnotationFactory.note(at: NSPoint(x: 50, y: 50), color: .yellow)
        let a2 = AnnotationFactory.note(at: NSPoint(x: 90, y: 50), color: .yellow)
        page.addAnnotation(a1)
        page.addAnnotation(a2)
        let removed = [editor.detach(a1, from: page), editor.detach(a2, from: page)]
        XCTAssertEqual(own(page).count, 0)
        step { editor.registerRemoved(removed, name: "Erase") }
        um.undo()
        XCTAssertEqual(own(page).count, 2)
        um.redo()
        XCTAssertEqual(own(page).count, 0)
    }

    @MainActor func testIsEditable() {
        let r = NSRect(x: 0, y: 0, width: 20, height: 20)
        for t: PDFAnnotationSubtype in [.highlight, .underline, .strikeOut, .text, .freeText, .ink] {
            XCTAssertTrue(AnnotationFactory.isEditable(PDFAnnotation(bounds: r, forType: t, withProperties: nil)),
                          t.rawValue)
        }
        for t: PDFAnnotationSubtype in [.link, .widget, .popup] {
            XCTAssertFalse(AnnotationFactory.isEditable(PDFAnnotation(bounds: r, forType: t, withProperties: nil)),
                           t.rawValue)
        }
    }

    @MainActor func testEncryptedSaveKeepsPassword() throws {
        let url = TestPDF.tempURL()
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(TestPDF.blank().write(to: url, withOptions: [.ownerPasswordOption: "pw", .userPasswordOption: "pw"]))
        let doc = WaddleDocument()
        try doc.read(from: Data(contentsOf: url), ofType: "com.adobe.pdf")
        let encrypted = try XCTUnwrap(doc.pdf)
        XCTAssertTrue(encrypted.isLocked)
        XCTAssertTrue(encrypted.unlock(withPassword: "pw"))
        doc.password = "pw"
        doc.setViewRotation(90)
        encrypted.page(at: 0)!.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 50, y: 50), color: .yellow))
        try doc.write(to: url, ofType: "com.adobe.pdf")

        let again = try XCTUnwrap(PDFDocument(data: Data(contentsOf: url)))
        XCTAssertTrue(again.isEncrypted)
        XCTAssertTrue(again.isLocked)
        XCTAssertFalse(again.unlock(withPassword: "wrong"))
        XCTAssertTrue(again.unlock(withPassword: "pw"))
        XCTAssertEqual(annotations(again).count, 1)
        XCTAssertEqual(again.page(at: 0)?.rotation, 0)
    }

    @MainActor func testSmoothingAndPressure() {
        let pts = [NSPoint(x: 0, y: 0), NSPoint(x: 3, y: 3), NSPoint(x: 6, y: 0)]
        let smoothed = StrokeSmoother.smooth(pts, pixel: 1)
        XCTAssertEqual(smoothed.first, pts.first)
        XCTAssertEqual(smoothed.last, pts.last)
        XCTAssertGreaterThan(smoothed.count, 3)
        XCTAssertEqual(AnnotationFactory.penWidth(base: 2, pressures: [0.1]), 1)
        XCTAssertEqual(AnnotationFactory.penWidth(base: 2, pressures: [1]), 2)
    }

    @MainActor func testHexColors() {
        XCTAssertEqual(NSColor(hex: "#FFD84D")?.hexString, "#FFD84D")
        XCTAssertNil(NSColor(hex: "nope"))
    }

    /// Writes one file with every annotation type, for checking in other readers (MuPDF, Firefox).
    @MainActor func testWriteCrossPlatformSample() throws {
        let doc = TestPDF.withText(["Highlighted words here", "Underlined words here", "Struck words here"])
        let page = try XCTUnwrap(doc.page(at: 0))
        let specs: [(String, PDFAnnotationSubtype, NSColor)] = [
            ("Highlighted", .highlight, NSColor(hex: "#FFD84D")!),
            ("Underlined", .underline, NSColor(hex: "#E5484D")!),
            ("Struck", .strikeOut, NSColor(hex: "#E5484D")!),
        ]
        for (word, type, color) in specs {
            let sel = try XCTUnwrap(doc.findString(word, withOptions: []).first)
            for (p, a) in AnnotationFactory.markup(for: sel, type: type, color: color) { p.addAnnotation(a) }
        }
        page.addAnnotation(AnnotationFactory.note(at: NSPoint(x: 400, y: 700), color: .yellow, contents: "Note"))
        page.addAnnotation(AnnotationFactory.freeText("Text box", in: NSRect(x: 72, y: 500, width: 200, height: 30),
                                                      color: .blue))
        let ink = AnnotationFactory.ink(points: [NSPoint(x: 100, y: 300), NSPoint(x: 200, y: 400),
                                                NSPoint(x: 300, y: 300)], width: 4, color: .red)!
        page.addAnnotation(ink)
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("waddle-crossplatform.pdf")
        XCTAssertTrue(doc.write(to: url))
        print("WADDLE_SAMPLE \(url.path)")

        let saved = annotations(try XCTUnwrap(PDFDocument(data: Data(contentsOf: url))))
        XCTAssertEqual(saved.map(AnnotationFactory.subtype),
                       ["Highlight", "Underline", "StrikeOut", "Text", "FreeText", "Ink"])
        for a in saved.prefix(3) { assertQuadPointsCoverBounds(a) }
    }

    /// Annotations made by MuPDF (the engine of the Linux and Windows apps) can be found, erased and moved.
    @MainActor func testMuPDFAnnotationsAreEditable() throws {
        let url = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "mupdf-annots", withExtension: "pdf"))
        let doc = try XCTUnwrap(PDFDocument(data: Data(contentsOf: url)))
        let page = try XCTUnwrap(doc.page(at: 0))
        let editable = page.annotations.filter(AnnotationFactory.isEditable)
        XCTAssertEqual(Set(editable.map(AnnotationFactory.subtype)), ["Ink", "Highlight", "Text", "FreeText"])

        let ink = try XCTUnwrap(editable.first { AnnotationFactory.subtype($0) == "Ink" })
        // MuPDF drew the peak at (200, 300) in top-down space = (200, 492) in PDF space.
        XCTAssertTrue(AnnotationFactory.inkHit(ink, at: NSPoint(x: 200, y: 492), tolerance: 3))
        let hl = try XCTUnwrap(editable.first { AnnotationFactory.subtype($0) == "Highlight" })
        XCTAssertEqual(hl.quadrilateralPoints?.count, 4)
        let inkColor = ink.color.hexString

        let editor = AnnotationEditor(pdfView: nil, undoManager: nil)
        editor.setBounds(ink, ink.bounds.offsetBy(dx: 50, dy: 0), from: ink.bounds, on: page)
        XCTAssertTrue(AnnotationFactory.inkHit(ink, at: NSPoint(x: 250, y: 492), tolerance: 3))
        let note = try XCTUnwrap(editable.first { AnnotationFactory.subtype($0) == "Text" })
        let (um, undoable, step) = TestPDF.undoableEditor()
        step { undoable.remove(note, from: page, name: "Erase") }
        // MuPDF's popup goes with its note, and comes back on undo.
        XCTAssertFalse(page.annotations.contains { AnnotationFactory.subtype($0) == "Popup" })
        um.undo()
        XCTAssertTrue(page.annotations.contains { AnnotationFactory.subtype($0) == "Popup" })
        um.redo()
        XCTAssertFalse(page.annotations.contains { AnnotationFactory.subtype($0) == "Text" })
        XCTAssertFalse(page.annotations.contains { AnnotationFactory.subtype($0) == "Popup" },
                       "\(page.annotations.map { AnnotationFactory.subtype($0) })")

        let back = try TestPDF.roundTrip(doc)
        let savedPage = try XCTUnwrap(back.page(at: 0))
        let saved = savedPage.annotations
        XCTAssertEqual(saved.map(AnnotationFactory.subtype).sorted(), ["FreeText", "Highlight", "Ink"])
        let savedInk = try XCTUnwrap(saved.first { AnnotationFactory.subtype($0) == "Ink" })
        XCTAssertTrue(AnnotationFactory.inkHit(savedInk, at: NSPoint(x: 250, y: 492), tolerance: 3))
        XCTAssertEqual(savedInk.color.hexString, inkColor)
        // Also in the appearance, which other readers draw: PDFKit can leave the stroke grey there.
        let image = savedPage.thumbnail(of: TestPDF.pageSize, for: .mediaBox)
        let rep = try XCTUnwrap(NSBitmapImageRep(data: try XCTUnwrap(image.tiffRepresentation)))
        let scale = CGFloat(rep.pixelsWide) / TestPDF.pageSize.width
        let peak = (Int(250 * scale), Int((TestPDF.pageSize.height - 492) * scale))
        let isRed = (-4...4).contains { dy in
            rep.colorAt(x: peak.0, y: peak.1 + dy)?.usingColorSpace(.deviceRGB)
                .map { $0.redComponent - $0.greenComponent > 0.3 } ?? false
        }
        XCTAssertTrue(isRed, "the moved stroke is drawn in its colour")
    }
}
