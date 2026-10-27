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
        nonisolated(unsafe) var wasMain = true
        let done = DispatchSemaphore(value: 0)
        // A real background thread (`DispatchQueue.sync` may run the block on the caller's thread).
        Thread {
            wasMain = Thread.isMainThread
            seen = unsafeView.perform(NSSelectorFromString("document"))?.takeUnretainedValue()
            done.signal()
        }.start()
        done.wait()
        XCTAssertFalse(wasMain)
        XCTAssertTrue(seen === doc)
    }
}
