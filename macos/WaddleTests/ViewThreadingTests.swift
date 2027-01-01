import AppKit
import PDFKit
import XCTest
@testable import Waddle

final class ViewThreadingTests: XCTestCase {
    /// PDFKit's form-field detection reads `pdfView.document` on a background queue (scanned or
    /// flat PDFs). A main-actor override of that getter traps there, which crashed Waddle on open.
    @MainActor func testDocumentGetterIsSafeOffTheMainThread() {
        let view = WaddlePDFView(frame: NSRect(x: 0, y: 0, width: 400, height: 500))
        let doc = TestPDF.blank()
        view.document = doc
        nonisolated(unsafe) let unsafeView = view
        nonisolated(unsafe) var seen: AnyObject?
        let done = DispatchSemaphore(value: 0)
        // A real background thread (`DispatchQueue.sync` may run the block on the caller's thread).
        Thread {
            seen = unsafeView.perform(NSSelectorFromString("document"))?.takeUnretainedValue()
            done.signal()
        }.start()
        done.wait()
        XCTAssertTrue(seen === doc)
    }

    /// Landscape slides stored as portrait pages with /Rotate get landscape thumbnails.
    @MainActor func testThumbnailSizeFollowsRotation() {
        let page = TestPDF.blank(pages: 1).page(at: 0)!
        let portrait = ThumbnailViewController.thumbnailSize(for: page)
        XCTAssertLessThanOrEqual(portrait.height, ThumbnailViewController.box.height)
        XCTAssertLessThan(portrait.width, portrait.height)
        for rotation in [90, 270] {
            page.rotation = rotation
            let s = ThumbnailViewController.thumbnailSize(for: page)
            XCTAssertEqual(s.width, ThumbnailViewController.box.width, "rotation \(rotation)")
            XCTAssertGreaterThan(s.width, s.height, "rotation \(rotation)")
            let img = page.thumbnail(of: s, for: .cropBox)
            XCTAssertGreaterThan(img.size.width, img.size.height, "rotation \(rotation)")
        }
    }

    /// PDFKit calls `PDFAnnotation.draw(with:in:)` on background threads when rendering tiles or saving.
    @MainActor func testFreeTextDrawIsSafeOffTheMainThread() throws {
        let box = AnnotationFactory.freeText(
            "Line one\nLine two\n\nLine four",
            in: NSRect(x: 10, y: 10, width: 180, height: 100),
            color: .blue
        )
        box.color = NSColor(srgbRed: 1, green: 1, blue: 0.8, alpha: 1)
        box.alignment = .center
        AnnotationFactory.setLineWidth(1, on: box)

        nonisolated(unsafe) let unsafeBox = box
        let done = DispatchSemaphore(value: 0)
        nonisolated(unsafe) var drew = false
        Thread {
            let colorSpace = CGColorSpaceCreateDeviceRGB()
            if let ctx = CGContext(
                data: nil, width: 200, height: 120, bitsPerComponent: 8, bytesPerRow: 0,
                space: colorSpace, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
            ) {
                unsafeBox.draw(with: .cropBox, in: ctx)
                drew = true
            }
            done.signal()
        }.start()
        done.wait()
        XCTAssertTrue(drew)
    }
}
