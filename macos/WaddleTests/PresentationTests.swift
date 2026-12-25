import AppKit
import PDFKit
import XCTest
@testable import Waddle

final class PresentationTests: XCTestCase {
    /// Return goes to the page number typed just before it.
    @MainActor func testTypedPageNumbers() throws {
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 800, height: 600), styleMask: .borderless,
                              backing: .buffered, defer: false)
        let view = PresentationPDFView()
        window.contentView = view
        let pdf = TestPDF.blank(pages: 20)
        view.document = pdf
        view.displayMode = .singlePage

        func page(after keys: String) throws -> Int {
            view.go(to: try XCTUnwrap(pdf.page(at: 0)))
            for key in keys {
                view.keyDown(with: try XCTUnwrap(NSEvent.keyEvent(
                    with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil,
                    characters: String(key), charactersIgnoringModifiers: String(key), isARepeat: false, keyCode: 0)))
            }
            return pdf.index(for: try XCTUnwrap(view.currentPage)) + 1
        }
        XCTAssertEqual(try page(after: "12\r"), 12)
        XCTAssertEqual(try page(after: "\u{661}\u{665}\r"), 15, "Arabic digits")
        XCTAssertEqual(try page(after: "\r"), 2)
        XCTAssertEqual(try page(after: "1\u{F703}2\r"), 2, "the arrow key drops the 1")
        XCTAssertEqual(try page(after: "1b\r"), 2)
    }
}
