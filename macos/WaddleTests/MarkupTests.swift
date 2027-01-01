import AppKit
import PDFKit
import XCTest
@testable import Waddle

final class MarkupTests: XCTestCase {
    // MARK: Helpers

    private static func fromObjects(_ objects: [String]) -> PDFDocument {
        var out = "%PDF-1.7\n"
        var offsets: [Int] = []
        for (i, body) in objects.enumerated() {
            offsets.append(out.utf8.count)
            out += "\(i + 1) 0 obj\n\(body)\nendobj\n"
        }
        let xref = out.utf8.count
        out += "xref\n0 \(objects.count + 1)\n0000000000 65535 f \n"
        for offset in offsets { out += String(format: "%010d 00000 n \n", offset) }
        out += "trailer\n<< /Size \(objects.count + 1) /Root 1 0 R >>\nstartxref\n\(xref)\n%%EOF\n"
        return PDFDocument(data: Data(out.utf8))!
    }

    private static func rawTextPDF(_ content: String, box: String = "0 0 600 800") -> PDFDocument {
        fromObjects([
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [\(box)] /Contents 4 0 R /Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>",
            "<< /Length \(content.utf8.count) >>\nstream\n\(content)\nendstream",
        ])
    }

    @MainActor private func mouse(_ type: NSEvent.EventType, at p: NSPoint, in view: WaddlePDFView,
                                  clicks: Int = 1, flags: NSEvent.ModifierFlags = []) throws -> NSEvent {
        try XCTUnwrap(NSEvent.mouseEvent(
            with: type, location: view.convert(p, to: nil), modifierFlags: flags, timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0,
            clickCount: clicks, pressure: 1))
    }

    @MainActor private func drag(in view: WaddlePDFView, from a: NSPoint, to b: NSPoint) throws {
        view.mouseDown(with: try mouse(.leftMouseDown, at: a, in: view))
        for step in 1...4 {
            let t = CGFloat(step) / 4
            let mid = NSPoint(x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t)
            view.mouseDragged(with: try mouse(.leftMouseDragged, at: mid, in: view))
        }
        view.mouseUp(with: try mouse(.leftMouseUp, at: b, in: view))
    }

    @MainActor private func click(in view: WaddlePDFView, at p: NSPoint, clicks: Int = 1) throws {
        view.mouseDown(with: try mouse(.leftMouseDown, at: p, in: view, clicks: clicks))
        view.mouseUp(with: try mouse(.leftMouseUp, at: p, in: view, clicks: clicks))
    }

    @MainActor private func pressKey(_ chars: String, code: UInt16 = 0, in view: WaddlePDFView) throws {
        view.keyDown(with: try XCTUnwrap(NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil,
            characters: chars, charactersIgnoringModifiers: chars, isARepeat: false, keyCode: code)))
    }

    // MARK: 1. Spatial text selection (out-of-order, two columns, tiny page)

    @MainActor func testSelectionFollowsThePage() throws {
        let words = ["alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel"]
        func word(_ row: Int, _ k: Int) -> String { words[(row * 3 + k * (row % 2 == 1 ? 5 : 1)) % 8] + "\(row)" }
        func line(_ row: Int) -> String { (0..<4).map { word(row, $0) }.joined(separator: " ") }
        func draw(_ x: Double, _ yFromTop: Double, _ text: String) -> String {
            "BT /F 10 Tf \(x) \(800 - yFromTop) Td (\(text)) Tj ET\n"
        }

        var shuffled = ""
        for i in 0..<20 {
            let row = (i * 7) % 20
            shuffled += draw(50, 100 + 14 * Double(row), line(row))
        }
        let threeLines = [line(3), line(4), line(5)].joined(separator: "\n")

        let helv = try XCTUnwrap(NSFont(name: "Helvetica", size: 10))
        var pieces: [String] = []
        for row in 0..<20 {
            var x = 50.0
            for k in 0..<4 {
                let w = word(row, k)
                pieces.append(draw(x, 100 + 14 * Double(row), w))
                x += Double((w as NSString).size(withAttributes: [.font: helv]).width) + 4
            }
        }
        var mixed = ""
        for i in 0..<80 { mixed += pieces[(i * 37) % 80] }

        var rows = "", columns = ""
        for row in 0..<20 {
            rows += draw(50, 100 + 14 * Double(row), line(row))
            rows += draw(300, 100 + 14 * Double(row), "right " + line(row))
            columns += draw(50, 100 + 14 * Double(row), line(row))
        }
        for row in 0..<20 {
            columns += draw(300, 97 + 14 * Double(row), "right " + line(row))
        }

        // Note: PDF y = 800 - yFromTop (or 80 - yFromTop for tiny page).
        let cases: [(name: String, content: String, box: String, from: NSPoint, to: NSPoint, expected: String)] = [
            ("lines in any order", shuffled, "0 0 600 800", NSPoint(x: 45, y: 800 - 139), NSPoint(x: 400, y: 800 - 167), threeLines),
            ("upwards", shuffled, "0 0 600 800", NSPoint(x: 400, y: 800 - 167), NSPoint(x: 45, y: 800 - 139), threeLines),
            ("words in any order", mixed, "0 0 600 800", NSPoint(x: 45, y: 800 - 139), NSPoint(x: 400, y: 800 - 167), threeLines),
            ("columns drawn row by row", rows, "0 0 600 800", NSPoint(x: 45, y: 800 - 139), NSPoint(x: 260, y: 800 - 167), threeLines),
            ("end beside the column", columns, "0 0 600 800", NSPoint(x: 45, y: 800 - 139), NSPoint(x: 283, y: 800 - 167), threeLines),
            ("along one row", rows, "0 0 600 800", NSPoint(x: 45, y: 800 - 139), NSPoint(x: 560, y: 800 - 139), line(3) + " right " + line(3)),
            ("tiny page", "0.1 0 0 0.1 0 0 cm\n" + shuffled, "0 0 60 80", NSPoint(x: 4.5, y: 80 - 13.9), NSPoint(x: 40, y: 80 - 16.7), threeLines),
        ]

        for c in cases {
            let doc = Self.rawTextPDF(c.content, box: c.box)
            let page = try XCTUnwrap(doc.page(at: 0))
            let pt = PageText(page: page)
            XCTAssertEqual(pt.text(from: c.from, to: c.to), c.expected, c.name)
            let quads = pt.quads(from: c.from, to: c.to)
            XCTAssertFalse(quads.isEmpty, c.name)
            let size = abs(c.from.y - c.to.y) < 1 ? 10.0 : Double(abs(c.from.y - c.to.y)) / 2.8
            let low = Double(min(c.from.y, c.to.y)) - size
            let high = Double(max(c.from.y, c.to.y)) + size
            for q in quads {
                XCTAssertTrue(Double(q.bounds.minY) > low && Double(q.bounds.maxY) < high, "\(c.name): \(q.bounds)")
                XCTAssertTrue(Double(q.bounds.height) > size * 0.8 && Double(q.bounds.height) < size * 1.6,
                              "\(c.name): height \(q.bounds.height) vs size \(size)")
            }
            let hl = try XCTUnwrap(AnnotationFactory.markup(quads: quads, type: .highlight, color: .yellow))
            page.addAnnotation(hl)
            let cleanExpected = c.expected.split(whereSeparator: \.isWhitespace).joined(separator: " ")
            XCTAssertEqual(AnnotationIndex.items(in: doc).first?.quoted, cleanExpected, "\(c.name) quoted")
        }
    }

    // MARK: 2. Bad font heights

    @MainActor func testBadFontHeightIsNormalized() throws {
        let cases: [(name: String, asc: Int, desc: Int)] = [
            ("hugeAscent", 6000, -200),
            ("hugeDescent", 800, -5000),
            ("hugeBoth", 6000, -4000),
            ("tinyHeight", 100, -50),
        ]
        for c in cases {
            let stream = "BT /F 10 Tf 50 700 Td (First line text) Tj ET\nBT /F 10 Tf 50 680 Td (Second line text) Tj ET\n"
            let doc = Self.fromObjects([
                "<< /Type /Catalog /Pages 2 0 R >>",
                "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Contents 4 0 R /Resources << /Font << /F 5 0 R >> >> >>",
                "<< /Length \(stream.utf8.count) >>\nstream\n\(stream)endstream",
                "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /FontDescriptor 6 0 R >>",
                "<< /Type /FontDescriptor /FontName /Helvetica /Flags 32 /FontBBox [-100 \(c.desc) 1000 \(c.asc)] /Ascent \(c.asc) /Descent \(c.desc) /CapHeight 700 /ItalicAngle 0 /StemV 80 >>",
            ])
            let page = try XCTUnwrap(doc.page(at: 0))
            let pt = PageText(page: page)
            let quads = pt.quads(from: NSPoint(x: 48, y: 704), to: NSPoint(x: 200, y: 684))
            XCTAssertEqual(quads.count, 2, c.name)
            for q in quads {
                XCTAssertGreaterThan(q.bounds.height, 8, "\(c.name): too thin \(q.bounds)")
                XCTAssertLessThan(q.bounds.height, 16, "\(c.name): too tall \(q.bounds)")
            }
            XCTAssertEqual(quads[0].bounds.midY, 703.5, accuracy: 3, "\(c.name) line 1 position")
            XCTAssertEqual(quads[1].bounds.midY, 683.5, accuracy: 3, "\(c.name) line 2 position")
            XCTAssertEqual(pt.text(from: NSPoint(x: 48, y: 704), to: NSPoint(x: 200, y: 684)),
                           "First line text\nSecond line text", c.name)
        }
    }

    // MARK: 3. Cross-page selection, live preview & single undo

    @MainActor func testCrossPageSelectionAndSingleUndo() throws {
        let pdf = PDFDocument()
        for p in 0..<3 {
            let lines = (1...6).map { "Page \(p + 1) line \($0) sample words" }
            pdf.insert(try XCTUnwrap(TestPDF.withText(lines).page(at: 0)), at: p)
        }
        let (doc, view, _) = try open(pdf)
        view.zoomMode = .custom
        view.scaleFactor = 0.25
        view.layoutSubtreeIfNeeded()
        let p0 = try XCTUnwrap(doc.pdf?.page(at: 0))
        let p1 = try XCTUnwrap(doc.pdf?.page(at: 1))
        let p2 = try XCTUnwrap(doc.pdf?.page(at: 2))

        // Line i (1-based) in TestPDF.withText is drawn at y = 700 - (i - 1) * 30 (bottom-left of glyph).
        let p0Line5 = view.convert(NSPoint(x: 70, y: 700 - 4 * 30 + 8), from: p0)
        let p2Line2 = view.convert(NSPoint(x: 400, y: 700 - 1 * 30 + 8), from: p2)

        var wanted = ["Page 1 line 5 sample words", "Page 1 line 6 sample words"]
        wanted += (1...6).map { "Page 2 line \($0) sample words" }
        wanted += ["Page 3 line 1 sample words", "Page 3 line 2 sample words"]

        // Select tool: forward and backward cross-page drags produce the exact same text.
        view.tool = .select
        try drag(in: view, from: p0Line5, to: p2Line2)
        XCTAssertEqual(view.textSelection.text().components(separatedBy: "\n"), wanted)

        try drag(in: view, from: p2Line2, to: p0Line5)
        XCTAssertEqual(view.textSelection.text().components(separatedBy: "\n"), wanted)

        // Margin checks: dragging into page 1's top margin takes nothing from page 1.
        let p0Line6 = view.convert(NSPoint(x: 70, y: 700 - 5 * 30 + 8), from: p0)
        let p1TopMargin = view.convert(NSPoint(x: 200, y: 780), from: p1)
        try drag(in: view, from: p0Line6, to: p1TopMargin)
        XCTAssertEqual(view.textSelection.text().components(separatedBy: "\n"), ["Page 1 line 6 sample words"])

        // Dragging from page 0's bottom margin takes nothing from page 0.
        let p0BottomMargin = view.convert(NSPoint(x: 200, y: 20), from: p0)
        let p1Line1 = view.convert(NSPoint(x: 400, y: 708), from: p1)
        try drag(in: view, from: p0BottomMargin, to: p1Line1)
        XCTAssertEqual(view.textSelection.text().components(separatedBy: "\n"), ["Page 2 line 1 sample words"])

        // Highlight tool: live tool-coloured preview while dragging, 1 annotation per page, 1 undo step.
        view.tool = .highlight
        let hlColor = Preferences.color(for: .highlight)
        view.mouseDown(with: try mouse(.leftMouseDown, at: p0Line5, in: view))
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: p2Line2, in: view))
        XCTAssertEqual(view.overlay.selectionStyle, .highlight(hlColor))
        XCTAssertEqual(view.overlay.selectionQuads.count, wanted.count)
        XCTAssertNil(view.currentSelection, "PDFKit's system selection must not be used while dragging")
        view.mouseUp(with: try mouse(.leftMouseUp, at: p2Line2, in: view))

        XCTAssertTrue(view.overlay.selectionQuads.isEmpty)
        for page in [p0, p1, p2] { XCTAssertEqual(page.annotations.count, 1) }
        let quoted = AnnotationIndex.items(in: try XCTUnwrap(doc.pdf)).map(\.quoted).joined(separator: " ")
        XCTAssertEqual(quoted, wanted.joined(separator: " "))

        // Single undo removes all 3 pages' annotations; single redo restores all 3.
        doc.undoManager?.undo()
        for page in [p0, p1, p2] { XCTAssertEqual(page.annotations.count, 0) }
        XCTAssertEqual(doc.undoManager?.canUndo, false)
        doc.undoManager?.redo()
        for page in [p0, p1, p2] { XCTAssertEqual(page.annotations.count, 1) }

        let back = try TestPDF.roundTrip(try XCTUnwrap(doc.pdf))
        for i in 0..<3 { XCTAssertEqual(back.page(at: i)?.annotations.count, 1) }
    }

    // MARK: 4. Live tool-coloured selection while dragging

    @MainActor func testLiveToolColouredPreviewForAllMarkupTools() throws {
        let (doc, view, _) = try open(TestPDF.withText(["First line here", "Second line here"]))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let start = view.convert(NSPoint(x: 70, y: 708), from: page)
        let end = view.convert(NSPoint(x: 240, y: 678), from: page)

        let specs: [(ToolMode, OverlayView.SelectionStyle, String)] = [
            (.highlight, .highlight(Preferences.color(for: .highlight)), "Highlight"),
            (.underline, .underline(Preferences.color(for: .underline)), "Underline"),
            (.strikeOut, .strikeOut(Preferences.color(for: .strikeOut)), "StrikeOut"),
        ]
        for (mode, expectedStyle, subtype) in specs {
            for a in page.annotations { page.removeAnnotation(a) }
            view.tool = mode
            view.mouseDown(with: try mouse(.leftMouseDown, at: start, in: view))
            view.mouseDragged(with: try mouse(.leftMouseDragged, at: end, in: view))
            XCTAssertEqual(view.overlay.selectionStyle, expectedStyle, subtype)
            XCTAssertEqual(view.overlay.selectionQuads.count, 2, subtype)
            view.mouseUp(with: try mouse(.leftMouseUp, at: end, in: view))
            XCTAssertTrue(view.overlay.selectionQuads.isEmpty, subtype)
            XCTAssertEqual(page.annotations.count, 1, subtype)
            let a = try XCTUnwrap(page.annotations.first)
            XCTAssertEqual(AnnotationFactory.subtype(a), subtype)
            XCTAssertEqual(a.quadrilateralPoints?.count, 8, "\(subtype): 2 quads = 8 points")
        }
    }

    // MARK: 5. Scanned pages (upright and 90°-rotated)

    private func makeScanPDF(turnDegrees turn: Int) throws -> PDFDocument {
        // A4 at 200 dpi (1654 x 2339 px), slightly skewed, two columns.
        let srcW = 1654, srcH = 2339
        let uprightRep = try XCTUnwrap(NSBitmapImageRep(
            bitmapDataPlanes: nil, pixelsWide: srcW, pixelsHigh: srcH, bitsPerSample: 8,
            samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .calibratedRGB,
            bytesPerRow: 0, bitsPerPixel: 0))
        NSGraphicsContext.saveGraphicsState()
        let gc = try XCTUnwrap(NSGraphicsContext(bitmapImageRep: uprightRep))
        NSGraphicsContext.current = gc
        NSColor(calibratedRed: 238 / 255, green: 235 / 255, blue: 228 / 255, alpha: 1).setFill()
        NSRect(x: 0, y: 0, width: srcW, height: srcH).fill()

        // Draw in top-down coordinates (matching Linux test) with 0.6° skew.
        let cg = gc.cgContext
        cg.translateBy(x: 0, y: CGFloat(srcH))
        cg.scaleBy(x: 200 / 72.0, y: -200 / 72.0)
        cg.rotate(by: 0.6 * .pi / 180)
        let font = NSFont(name: "Times-Roman", size: 11) ?? NSFont.systemFont(ofSize: 11)
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font,
            .foregroundColor: NSColor(calibratedRed: 50 / 255, green: 50 / 255, blue: 60 / 255, alpha: 1),
        ]
        // NSString.draw uses flipped context because cg y is negated.
        let flippedGC = NSGraphicsContext(cgContext: cg, flipped: true)
        NSGraphicsContext.current = flippedGC
        for row in 0..<20 {
            let y = 100 + 16 * CGFloat(row) - 10
            ("The scanned words of the left" as NSString).draw(at: NSPoint(x: 60, y: y), withAttributes: attrs)
            ("and those of the right column" as NSString).draw(at: NSPoint(x: 330, y: y), withAttributes: attrs)
        }
        NSGraphicsContext.restoreGraphicsState()

        let srcCG = try XCTUnwrap(uprightRep.cgImage)
        // Build a PDF page whose only content is this bitmap (rotated by `turn` degrees if non-zero).
        let pageW: CGFloat = turn == 0 ? 595 : 842
        let pageH: CGFloat = turn == 0 ? 842 : 595
        let data = NSMutableData()
        var box = CGRect(x: 0, y: 0, width: pageW, height: pageH)
        let consumer = try XCTUnwrap(CGDataConsumer(data: data as CFMutableData))
        let pdfCtx = try XCTUnwrap(CGContext(consumer: consumer, mediaBox: &box, nil))
        pdfCtx.beginPDFPage(nil)
        pdfCtx.saveGState()
        if turn == 90 {
            // Clockwise 90°: upright (ux, uy) -> (uy, 595 - ux), lines run DOWN the page.
            pdfCtx.translateBy(x: 0, y: pageH)
            pdfCtx.rotate(by: -.pi / 2)
            pdfCtx.draw(srcCG, in: CGRect(x: 0, y: 0, width: 595, height: 842))
        } else if turn == -90 {
            // Counter-clockwise 90°: upright (ux, uy) -> (842 - uy, ux), lines run UP the page.
            pdfCtx.translateBy(x: pageW, y: 0)
            pdfCtx.rotate(by: .pi / 2)
            pdfCtx.draw(srcCG, in: CGRect(x: 0, y: 0, width: 595, height: 842))
        } else {
            pdfCtx.draw(srcCG, in: CGRect(x: 0, y: 0, width: 595, height: 842))
        }
        pdfCtx.restoreGState()
        pdfCtx.endPDFPage()
        pdfCtx.closePDF()
        return try XCTUnwrap(PDFDocument(data: data as Data))
    }

    @MainActor func testScannedPagesAnd90DegreeRotations() throws {
        // Check upright (0°), lines running down (90° CW), and lines running up (-90° CCW).
        for turn in [0, 90, -90] {
            let doc = try makeScanPDF(turnDegrees: turn)
            let page = try XCTUnwrap(doc.page(at: 0))
            XCTAssertEqual(page.numberOfCharacters, 0, "scan has no embedded text (turn \(turn))")

            // Convert upright top-down coords (x, yFromTop) -> upright PDF (x, 842 - yFromTop) -> turned PDF.
            func toPage(_ x: CGFloat, _ yFromTop: CGFloat) -> NSPoint {
                let ux = x, uy = 842 - yFromTop
                switch turn {
                case 90:  return NSPoint(x: uy, y: 595 - ux)        // CW 90°: (ux,uy) -> (uy, 595 - ux)
                case -90: return NSPoint(x: 842 - uy, y: ux)        // CCW 90°: (ux,uy) -> (842 - uy, ux)
                default:  return NSPoint(x: ux, y: uy)
                }
            }
            func toUprightTopDown(_ p: NSPoint) -> NSPoint {
                let u: NSPoint
                switch turn {
                case 90:  u = NSPoint(x: 595 - p.y, y: p.x)
                case -90: u = NSPoint(x: p.y, y: 842 - p.x)
                default:  u = p
                }
                return NSPoint(x: u.x, y: 842 - u.y)
            }

            let sel = TextSelectionController()
            sel.reset(document: doc)
            sel.begin(page: page, at: toPage(55, 128))
            sel.update(page: page, at: toPage(250, 163))            // rows 2, 3, 4
            XCTAssertEqual(sel.parts.count, 1, "turn \(turn)")
            let quads = try XCTUnwrap(sel.parts.first?.quads)
            XCTAssertEqual(quads.count, 3, "turn \(turn): expected 3 scanned lines, got \(quads.count)")
            for (i, q) in quads.enumerated() {
                let ul = toUprightTopDown(q.ul)
                let lr = toUprightTopDown(q.lr)
                // Verify orientation too: ul is top-left and lr is bottom-right in upright top-down coords!
                XCTAssertLessThan(ul.x, lr.x, "turn \(turn) line \(i): ul.x < lr.x")
                XCTAssertLessThan(ul.y, lr.y, "turn \(turn) line \(i): ul.y < lr.y")
                let midY = (ul.y + lr.y) / 2
                XCTAssertEqual(midY, 129 + 16 * CGFloat(i), accuracy: 5, "turn \(turn) line \(i)")
                XCTAssertGreaterThan(lr.y - ul.y, 7, "turn \(turn) line \(i) height")
                XCTAssertLessThan(lr.y - ul.y, 20, "turn \(turn) line \(i) height")
            }
            XCTAssertEqual(sel.text(), "", "scanned page produces no OCR text (turn \(turn))")

            // Double-click word snap on the scan ("scanned").
            sel.selectWord(on: page, at: toPage(100, 97))
            let wordQuads = sel.parts.first?.quads ?? []
            XCTAssertEqual(wordQuads.count, 1, "turn \(turn) word snap")
            let wUL = toUprightTopDown(wordQuads[0].ul), wLR = toUprightTopDown(wordQuads[0].lr)
            XCTAssertGreaterThan(wLR.x - wUL.x, 25, "turn \(turn) word width")
            XCTAssertLessThan(wLR.x - wUL.x, 70, "turn \(turn) word width")
        }

        // Mixed page: a scan with a small embedded PDF text stamp in the bottom corner.
        // Dragging over the scanned lines away from the stamp still marks the scanned lines.
        let scanDoc = try makeScanPDF(turnDegrees: 0)
        let scanPage = try XCTUnwrap(scanDoc.page(at: 0))
        let stampData = NSMutableData()
        var box = CGRect(x: 0, y: 0, width: 595, height: 842)
        let consumer = try XCTUnwrap(CGDataConsumer(data: stampData as CFMutableData))
        let ctx = try XCTUnwrap(CGContext(consumer: consumer, mediaBox: &box, nil))
        ctx.beginPDFPage(nil)
        if let cgPage = scanPage.pageRef { ctx.drawPDFPage(cgPage) }
        let gc = NSGraphicsContext(cgContext: ctx, flipped: false)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = gc
        ("STAMP" as NSString).draw(at: NSPoint(x: 450, y: 30),
                                   withAttributes: [.font: NSFont(name: "Helvetica", size: 10)!])
        NSGraphicsContext.restoreGraphicsState()
        ctx.endPDFPage()
        ctx.closePDF()
        let mixedDoc = try XCTUnwrap(PDFDocument(data: stampData as Data))
        let mixedPage = try XCTUnwrap(mixedDoc.page(at: 0))
        XCTAssertGreaterThan(mixedPage.numberOfCharacters, 0, "stamp is real PDF text")
        let mixedSel = TextSelectionController()
        mixedSel.reset(document: mixedDoc)
        mixedSel.begin(page: mixedPage, at: NSPoint(x: 55, y: 842 - 128))
        mixedSel.update(page: mixedPage, at: NSPoint(x: 250, y: 842 - 163))
        XCTAssertEqual(mixedSel.parts.first?.quads.count, 3, "scanned lines away from stamp are marked")
        XCTAssertEqual(mixedSel.text(), "", "scanned lines have no OCR text")
    }

    // MARK: 6. Select-tool context menu

    @MainActor func testSelectToolContextMenuMarkup() throws {
        let (doc, view, _) = try open(TestPDF.withText(["Select and mark from menu"]))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.tool = .select

        let start = view.convert(NSPoint(x: 70, y: 708), from: page)
        let end = view.convert(NSPoint(x: 240, y: 708), from: page)

        // With nothing selected, Highlight / Underline / Strike Out are absent.
        let emptyMenu = try XCTUnwrap(view.menu(for: try mouse(.rightMouseDown, at: start, in: view)))
        XCTAssertFalse(emptyMenu.items.map(\.title).contains("Highlight"))

        let choices: [(String, String, ToolMode)] = [
            ("Highlight", "Highlight", .highlight),
            ("Underline", "Underline", .underline),
            ("Strike Out", "StrikeOut", .strikeOut),
        ]
        for (title, subtype, mode) in choices {
            try drag(in: view, from: start, to: end)
            XCTAssertTrue(view.textSelection.hasSelection)
            let menu = try XCTUnwrap(view.menu(for: try mouse(.rightMouseDown, at: start, in: view)))
            let titles = menu.items.map(\.title)
            let copyIdx = try XCTUnwrap(titles.firstIndex(of: "Copy"), "Copy must be present")
            XCTAssertEqual(Array(titles[(copyIdx + 1)..<(copyIdx + 4)]), ["Highlight", "Underline", "Strike Out"])

            let item = try XCTUnwrap(menu.items.first { $0.title == title })
            let countBefore = page.annotations.count
            XCTAssertTrue(NSApp.sendAction(item.action!, to: item.target, from: item))
            XCTAssertFalse(view.textSelection.hasSelection, "marking ends the selection")
            XCTAssertEqual(page.annotations.count, countBefore + 1)
            let added = try XCTUnwrap(page.annotations.last)
            XCTAssertEqual(AnnotationFactory.subtype(added), subtype)
            XCTAssertEqual(AnnotationFactory.color(of: added).hexString, Preferences.color(for: mode).hexString)
            doc.undoManager?.undo()
            XCTAssertEqual(page.annotations.count, countBefore, "one undo step for \(title)")
        }

        // Commenting forbidden: Copy is still offered, but markup items are not.
        let lockedData = TestPDF.encrypted(user: "u", owner: "o", permissions: .allowsContentCopying,
                                           TestPDF.withText(["Read only text"]))
        let (_, lockedView, _) = try open(lockedData, password: "u")
        let lockedPage = try XCTUnwrap(lockedView.document?.page(at: 0))
        try drag(in: lockedView,
                 from: lockedView.convert(NSPoint(x: 70, y: 708), from: lockedPage),
                 to: lockedView.convert(NSPoint(x: 200, y: 708), from: lockedPage))
        let lockedMenu = try XCTUnwrap(lockedView.menu(for: try mouse(.rightMouseDown,
                                                                      at: lockedView.convert(NSPoint(x: 100, y: 708), from: lockedPage),
                                                                      in: lockedView)))
        XCTAssertTrue(lockedMenu.items.map(\.title).contains("Copy"))
        XCTAssertFalse(lockedMenu.items.map(\.title).contains("Highlight"))
    }

    // MARK: 7. Floating MarkupBar on click, recolor, remove, Delete, Esc, no double-mark

    @MainActor func testClickedMarkupOpensBarToRecolorAndRemove() throws {
        let (doc, view, _) = try open(TestPDF.withText(["Clickable marked line of text", "Unmarked second line"]))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let markedPt = NSPoint(x: 150, y: 708)
        let elsewherePt = NSPoint(x: 150, y: 500)

        for tool in [ToolMode.highlight, .underline, .strikeOut, .select] {
            for a in page.annotations { page.removeAnnotation(a) }
            let quads = PageText(page: page).quads(from: NSPoint(x: 70, y: 708), to: NSPoint(x: 280, y: 708))
            let type: PDFAnnotationSubtype = tool == .underline ? .underline : tool == .strikeOut ? .strikeOut : .highlight
            let expectedRemove = tool == .underline ? "Remove Underline" : tool == .strikeOut ? "Remove Strike-out" : "Remove Highlight"
            let annot = try XCTUnwrap(AnnotationFactory.markup(quads: quads, type: type, color: NSColor(hex: "#FFEB3B")!))
            page.addAnnotation(annot)

            view.tool = tool
            let markedView = view.convert(markedPt, from: page)
            let elsewhereView = view.convert(elsewherePt, from: page)

            // Plain click elsewhere never marks anything and keeps bar hidden.
            try click(in: view, at: elsewhereView)
            XCTAssertEqual(page.annotations.count, 1)
            XCTAssertTrue(view.markupBar.isHidden)

            // Plain click on the markup opens the bar without adding a new annotation.
            try click(in: view, at: markedView)
            XCTAssertEqual(page.annotations.count, 1, "plain click never marks (\(tool))")
            XCTAssertFalse(view.markupBar.isHidden, "bar opens on click (\(tool))")
            XCTAssertEqual(view.markupBar.colorButtons.count, 6)
            XCTAssertEqual(view.markupBar.removeButton.title, expectedRemove)
            XCTAssertTrue(view.bounds.contains(view.markupBar.frame), "bar stays inside view")
            XCTAssertFalse(view.markupBar.frame.contains(markedView), "bar does not cover clicked text")

            // Clicking elsewhere closes the bar.
            try click(in: view, at: elsewhereView)
            XCTAssertTrue(view.markupBar.isHidden)

            // Esc closes the bar.
            try click(in: view, at: markedView)
            XCTAssertFalse(view.markupBar.isHidden)
            try pressKey("\u{1B}", code: 53, in: view)
            XCTAssertTrue(view.markupBar.isHidden)

            // Clicking a colour button recolours the annotation and keeps the bar open.
            try click(in: view, at: markedView)
            view.markupBar.colorButtons[1].performClick(nil)            // Green #A5E65A
            XCTAssertFalse(view.markupBar.isHidden)
            XCTAssertTrue(view.markupBar.isSwatchSelected(at: 1))
            XCTAssertEqual(AnnotationFactory.color(of: annot).hexString, "#A5E65A")

            // Scrolling moves the bar along with the text.
            if let clip = view.documentView?.enclosingScrollView?.contentView {
                let beforeY = view.markupBar.frame.origin.y
                let orig = clip.bounds.origin
                clip.scroll(to: NSPoint(x: orig.x, y: orig.y + 15))
                view.documentView?.enclosingScrollView?.reflectScrolledClipView(clip)
                XCTAssertNotEqual(view.markupBar.frame.origin.y, beforeY, accuracy: 0.5)
                clip.scroll(to: orig)
                view.documentView?.enclosingScrollView?.reflectScrolledClipView(clip)
            }

            // Clicking Remove removes the annotation and hides the bar (undoable).
            view.markupBar.removeButton.performClick(nil)
            XCTAssertEqual(page.annotations.count, 0)
            XCTAssertTrue(view.markupBar.isHidden)
            doc.undoManager?.undo()
            XCTAssertEqual(page.annotations.count, 1)

            // Delete key also removes it.
            try click(in: view, at: markedView)
            XCTAssertFalse(view.markupBar.isHidden)
            try pressKey("\u{7F}", code: 51, in: view)
            XCTAssertEqual(page.annotations.count, 0)
            XCTAssertTrue(view.markupBar.isHidden)

            // Double-click on already-marked text does not mark it again.
            doc.undoManager?.undo()
            XCTAssertEqual(page.annotations.count, 1)
            try click(in: view, at: markedView, clicks: 1)
            try click(in: view, at: markedView, clicks: 2)
            XCTAssertEqual(page.annotations.count, 1, "double-click on marked text must not add a second mark (\(tool))")
        }

        // Double-click on unmarked text marks the word; triple-click replaces it with the line in 1 undo step.
        for a in page.annotations { page.removeAnnotation(a) }
        doc.undoManager?.removeAllActions()
        view.tool = .highlight
        let unmarkedWord = view.convert(NSPoint(x: 100, y: 678), from: page)
        try click(in: view, at: unmarkedWord, clicks: 1)
        XCTAssertEqual(page.annotations.count, 0, "single click on unmarked text never marks")
        try click(in: view, at: unmarkedWord, clicks: 2)
        XCTAssertEqual(page.annotations.count, 1, "double-click marks the word")
        let wordQuoted = AnnotationIndex.items(in: try XCTUnwrap(doc.pdf)).first?.quoted
        XCTAssertEqual(wordQuoted, "Unmarked")
        try click(in: view, at: unmarkedWord, clicks: 3)
        XCTAssertEqual(page.annotations.count, 1, "triple-click replaces word mark with full line")
        XCTAssertEqual(AnnotationIndex.items(in: try XCTUnwrap(doc.pdf)).first?.quoted, "Unmarked second line")
        doc.undoManager?.undo()
        XCTAssertEqual(page.annotations.count, 0, "triple-click undo removes the line in one step")

        // Multi-line highlight hit-testing uses individual quads, not the whole bounding box.
        let multiQuads = PageText(page: page).quads(from: NSPoint(x: 200, y: 708), to: NSPoint(x: 130, y: 678))
        XCTAssertEqual(multiQuads.count, 2)
        let multi = try XCTUnwrap(AnnotationFactory.markup(quads: multiQuads, type: .highlight, color: .yellow))
        page.addAnnotation(multi)
        // Left side of line 1 is inside `multi.bounds` but outside its quads: clicking there must not open the bar.
        let unmarkedStartOfLine1 = view.convert(NSPoint(x: 80, y: 708), from: page)
        XCTAssertTrue(multi.bounds.contains(NSPoint(x: 80, y: 708)))
        try click(in: view, at: unmarkedStartOfLine1)
        XCTAssertTrue(view.markupBar.isHidden, "unmarked part of line 1 must not hit multi-line highlight")
        try click(in: view, at: view.convert(NSPoint(x: 220, y: 708), from: page))
        XCTAssertFalse(view.markupBar.isHidden, "marked part of line 1 hits multi-line highlight")

        // Clicking on MarkupBar's background/padding must not bubble to WaddlePDFView or dismiss the bar.
        let barPaddingPt = NSPoint(x: view.markupBar.frame.minX + 2, y: view.markupBar.frame.midY)
        let hitView = try XCTUnwrap(view.hitTest(barPaddingPt))
        XCTAssertTrue(hitView === view.markupBar || hitView.isDescendant(of: view.markupBar))
        hitView.mouseDown(with: try mouse(.leftMouseDown, at: barPaddingPt, in: view))
        hitView.mouseDragged(with: try mouse(.leftMouseDragged, at: NSPoint(x: barPaddingPt.x + 20, y: barPaddingPt.y), in: view))
        hitView.mouseUp(with: try mouse(.leftMouseUp, at: barPaddingPt, in: view))
        XCTAssertFalse(view.markupBar.isHidden, "clicking bar background keeps it open")
        XCTAssertNil(view.textDrag, "clicking bar background does not start a page drag")

        // Unhandled actions in validateMenuItem delegate to PDFView's Objective-C validation.
        XCTAssertFalse(view.canGoBack)
        let goBack = NSMenuItem(title: "Back", action: #selector(PDFView.goBack(_:)), keyEquivalent: "")
        XCTAssertFalse(view.validateMenuItem(goBack), "goBack: must delegate to PDFView and return false when !canGoBack")
    }
}
