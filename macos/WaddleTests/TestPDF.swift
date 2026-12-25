import AppKit
import PDFKit
import XCTest
@testable import Waddle

@MainActor
enum TestPDF {
    static let pageSize = NSSize(width: 612, height: 792)

    static func blank(pages: Int = 2) -> PDFDocument {
        let doc = PDFDocument()
        for i in 0..<pages {
            let img = NSImage(size: pageSize, flipped: false) { r in
                NSColor.white.setFill(); r.fill(); return true
            }
            doc.insert(PDFPage(image: img)!, at: i)
        }
        return doc
    }

    /// A one-page PDF with real text, drawn with Core Graphics.
    static func withText(_ lines: [String]) -> PDFDocument {
        let data = NSMutableData()
        var box = CGRect(origin: .zero, size: pageSize)
        let consumer = CGDataConsumer(data: data as CFMutableData)!
        let ctx = CGContext(consumer: consumer, mediaBox: &box, nil)!
        ctx.beginPDFPage(nil)
        let gc = NSGraphicsContext(cgContext: ctx, flipped: false)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = gc
        let attrs: [NSAttributedString.Key: Any] = [.font: NSFont(name: "Helvetica", size: 18)!]
        for (i, line) in lines.enumerated() {
            (line as NSString).draw(at: NSPoint(x: 72, y: 700 - CGFloat(i) * 30), withAttributes: attrs)
        }
        NSGraphicsContext.restoreGraphicsState()
        ctx.endPDFPage()
        ctx.closePDF()
        return PDFDocument(data: data as Data)!
    }

    /// A PDF that needs a password. The owner password lifts the ban on copying.
    static func encrypted(user: String, owner: String, permissions: PDFAccessPermissions = .allowsCommenting,
                          _ pdf: PDFDocument = withText(["Secret"])) -> Data {
        pdf.dataRepresentation(options: [
            PDFDocumentWriteOption.userPasswordOption: user, PDFDocumentWriteOption.ownerPasswordOption: owner,
            PDFDocumentWriteOption.accessPermissionsOption: permissions.rawValue,
        ])!
    }

    /// Four blank pages whose printed numbers are "i", "ii", "1" and an empty one.
    static func withPageLabels() -> PDFDocument {
        fromObjects([
            "<< /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [0 << /S /r >> 2 << /S /D >> 3 << >>] >> >>",
            "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R 6 0 R] /Count 4 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
        ])
    }

    /// One blank page with a signature field.
    static func withSignatureField() -> PDFDocument {
        fromObjects([
            "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [4 0 R] >> >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>",
            "<< /Type /Annot /Subtype /Widget /FT /Sig /T (Signature) /Rect [72 72 272 122] /P 3 0 R >>",
        ])
    }

    /// One blank page with an ink annotation holding these strokes, as another PDF tool could write it.
    static func withInk(strokes: [[NSPoint]]) -> PDFDocument {
        let list = strokes.map { "[" + $0.map { "\($0.x) \($0.y)" }.joined(separator: " ") + "]" }.joined(separator: " ")
        return fromObjects([
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>",
            "<< /Type /Annot /Subtype /Ink /Rect [50 50 450 450] /InkList [\(list)] /C [1 0 0] /P 3 0 R >>",
        ])
    }

    /// One blank page with a text box, as another PDF tool could write it.
    static func withTextBox(defaultAppearance: String) -> PDFDocument {
        fromObjects([
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>",
            "<< /Type /Annot /Subtype /FreeText /Rect [72 500 272 540] /Contents (Text) /DA (\(defaultAppearance)) /P 3 0 R >>",
        ])
    }

    /// Each outline item is the only child of the one before.
    static func withNestedOutline(levels: Int) -> PDFDocument {
        fromObjects([
            "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
            "<< /Type /Outlines /First 5 0 R /Last 5 0 R /Count 1 >>",
        ] + (0..<levels).map { level in
            let child = level + 1 < levels ? "/First \(level + 6) 0 R /Last \(level + 6) 0 R /Count 1 " : ""
            return "<< /Title (Level) /Parent \(level + 4) 0 R \(child)/Dest [3 0 R /Fit] >>"
        })
    }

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

    /// The string values of every /DA entry in a saved file, e.g. "0 g /Helv 12 Tf".
    /// PDFKit's spelling differs by macOS version: macOS 26 writes "/Helvetica 12 Tf 0 g" after a
    /// line break, macOS 27 keeps ours ("0.000 0.000 0.000 rg /Helv 12 Tf"). MuPDF reads both the
    /// same way, so tests check the parts, not the exact bytes.
    static func defaultAppearanceStrings(in raw: String) -> [String] {
        raw.matches(of: try! Regex(#"/DA\s*\(([^)]*)\)"#)).compactMap { $0.output[1].substring.map(String.init) }
    }

    /// True if some /DA string sets this font size and colour ("r g b rg" or "gray g") in
    /// Helvetica, in any order. The colour's numbers must be equal, but "0" and "0.000" are the same.
    static func hasDefaultAppearance(in raw: String, size: Int, color: String) -> Bool {
        let wanted = color.split(separator: " ")
        return defaultAppearanceStrings(in: raw).contains { da in
            let tokens = da.split(whereSeparator: \.isWhitespace)
            guard let end = tokens.firstIndex(of: wanted.last!) else { return false }
            return tokens[..<end].suffix(wanted.count - 1).map { Double($0) } == wanted.dropLast().map { Double($0) }
                && da.range(of: #"/Helv(etica)?\s+\#(size)\s+Tf"#, options: .regularExpression) != nil
        }
    }

    /// Every "/DA …" entry in a saved file, for assertion messages.
    static func defaultAppearances(in raw: String) -> String {
        let found = raw.components(separatedBy: "/DA").dropFirst().map { String($0.prefix(40)) }
        return found.isEmpty ? "no /DA in the file (compressed object streams?)" : found.map { "/DA\($0)" }.joined(separator: " | ")
    }

    /// An editor whose undo steps don't wait for the run loop: each `step` is one of them.
    static func undoableEditor() -> (undo: UndoManager, editor: AnnotationEditor, step: (() -> Void) -> Void) {
        let undo = UndoManager()
        undo.groupsByEvent = false
        let editor = AnnotationEditor(pdfView: nil, undoManager: undo)
        return (undo, editor, { change in
            undo.beginUndoGrouping()
            change()
            undo.endUndoGrouping()
        })
    }

    static func tempURL(_ name: String = UUID().uuidString) -> URL {
        FileManager.default.temporaryDirectory.appendingPathComponent(name + ".pdf")
    }

    static func roundTrip(_ doc: PDFDocument, options: [PDFDocumentWriteOption: Any]? = nil) throws -> PDFDocument {
        let url = tempURL()
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertTrue(doc.write(to: url, withOptions: options))
        // Load from data, like WaddleDocument does.
        return try XCTUnwrap(PDFDocument(data: Data(contentsOf: url)))
    }
}

extension XCTestCase {
    /// Opens a copy of `pdf` from a temporary file. The window stays off screen.
    @MainActor func open(_ pdf: PDFDocument) throws -> (doc: WaddleDocument, view: WaddlePDFView, url: URL) {
        try open(XCTUnwrap(pdf.dataRepresentation()))
    }

    @MainActor func open(_ data: Data, password: String? = nil) throws
        -> (doc: WaddleDocument, view: WaddlePDFView, url: URL) {
        let url = TestPDF.tempURL()
        try data.write(to: url)
        let doc = try WaddleDocument(contentsOf: url, ofType: "com.adobe.pdf")
        if let password {
            XCTAssertEqual(doc.pdf?.unlock(withPassword: password), true)
            doc.password = password
        }
        doc.makeWindowControllers()
        addTeardownBlock { @MainActor in
            doc.close()
            try FileManager.default.removeItem(at: url)
        }
        return (doc, try XCTUnwrap(doc.windowControllers.first as? DocumentWindowController).pdfView, url)
    }

    @MainActor func wait(for condition: () -> Bool) {
        let deadline = Date(timeIntervalSinceNow: 5)
        while !condition(), Date() < deadline { RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.02)) }
    }
}
