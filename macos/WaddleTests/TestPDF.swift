import AppKit
import PDFKit
import XCTest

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
