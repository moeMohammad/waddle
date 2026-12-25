import AppKit
import PDFKit
import XCTest
@testable import Waddle

/// Changes to annotations, made the way the mouse, the keys and the menus make them.
final class EditingTests: XCTestCase {
    @MainActor private func firstAnnotation(_ pdf: PDFDocument?) throws -> (page: PDFPage, annotation: PDFAnnotation) {
        let page = try XCTUnwrap(pdf?.page(at: 0))
        return (page, try XCTUnwrap(page.annotations.first))
    }

    // MARK: Colour, font and width

    @MainActor func testFontSizeAndColourChangesDontShiftTheColour() throws {
        let doc = TestPDF.withTextBox(defaultAppearance: "0.898 0.282 0.302 rg /Helv 12 Tf")
        let (page, text) = try firstAnnotation(doc)
        let (undo, editor, step) = TestPDF.undoableEditor()
        for size in [14.0, 18, 24] { step { editor.setFontSize(text, size, on: page) } }
        XCTAssertEqual(AnnotationFactory.color(of: text).hexString, "#E5484D")
        undo.undo()
        step { editor.setColor(text, .black, on: page) }
        undo.undo()
        let raw = String(decoding: try XCTUnwrap(doc.dataRepresentation()), as: UTF8.self)
        XCTAssertTrue(TestPDF.hasDefaultAppearance(in: raw, size: 18, color: "0.898 0.282 0.302 rg"),
                      "Found: \(TestPDF.defaultAppearances(in: raw))")
    }

    @MainActor func testUndoOfAFontSizeBringsBackTheFont() throws {
        let doc = TestPDF.withTextBox(defaultAppearance: "/Cour 14 Tf 0 0.5 0 rg")
        let (page, text) = try firstAnnotation(doc)
        let (undo, editor, step) = TestPDF.undoableEditor()
        step { editor.setFontSize(text, 18, on: page) }
        XCTAssertEqual(text.font?.fontName, "Helvetica")
        undo.undo()
        let saved = try firstAnnotation(TestPDF.roundTrip(doc)).annotation
        XCTAssertEqual(saved.font?.fontName, "Courier")
        XCTAssertEqual(AnnotationFactory.fontSize(of: saved), 14, accuracy: 0.01)
        XCTAssertEqual(AnnotationFactory.color(of: saved).hexString, "#008000")
    }

    /// PDFKit clips the drawing to the annotation's bounds.
    @MainActor func testWideningAThinStrokeDrawsAllOfIt() throws {
        let own = TestPDF.blank(pages: 1)
        own.page(at: 0)!.addAnnotation(AnnotationFactory.ink(
            points: [NSPoint(x: 100, y: 400), NSPoint(x: 300, y: 400)], width: 1, color: .black)!)
        for doc in [own, try TestPDF.roundTrip(own)] {
            let (page, ink) = try firstAnnotation(doc)
            let bounds = ink.bounds
            let (undo, editor, step) = TestPDF.undoableEditor()
            step { editor.setLineWidth(ink, 8, on: page) }
            let saved = try XCTUnwrap(TestPDF.roundTrip(doc).page(at: 0))
            let image = NSBitmapImageRep(data: try XCTUnwrap(
                saved.thumbnail(of: TestPDF.pageSize, for: .mediaBox).tiffRepresentation))!
            let scale = CGFloat(image.pixelsHigh) / TestPDF.pageSize.height
            let dark = (0..<image.pixelsHigh).filter {
                image.colorAt(x: Int(200 * scale), y: $0)!.usingColorSpace(.deviceRGB)!.brightnessComponent < 0.5
            }
            XCTAssertEqual(CGFloat(dark.count) / scale, 8, accuracy: 1)
            XCTAssertEqual((CGFloat(dark.first ?? 0) + CGFloat(dark.count) / 2) / scale, 392, accuracy: 1, "the stroke stays put")

            undo.undo()
            XCTAssertEqual(ink.bounds, bounds)
            XCTAssertTrue(AnnotationFactory.inkHit(ink, at: NSPoint(x: 200, y: 400), tolerance: 0.5))
        }
    }

    // MARK: Text boxes

    /// Opens a text box editor of 200 × 40 pt and types five lines into it.
    @MainActor private func typeFiveLines(into view: WaddlePDFView, editing text: PDFAnnotation? = nil) throws {
        let page = try XCTUnwrap(view.document?.page(at: 0))
        if let text {
            view.editTextBox(text, on: page)
        } else {
            view.beginTextBox(at: view.convert(NSPoint(x: 72, y: 540), from: page))
            view.endBand()
        }
        let typing = try XCTUnwrap(view.window?.firstResponder as? NSTextView)
        typing.insertText("1\n2\n3\n4\n5", replacementRange: typing.selectedRange())
    }

    @MainActor func testZoomingWhileTypingKeepsTheHeightOfTheTextBox() throws {
        let (_, view, _) = try open(TestPDF.blank(pages: 1))
        var heights: [CGFloat] = []
        for zoomed in [false, true] {
            view.zoomMode = .actualSize
            try typeFiveLines(into: view)
            if zoomed { view.scaleFactor = 2 } else { view.endEditing() }
            let (page, text) = try firstAnnotation(view.document)
            heights.append(text.bounds.height)
            page.removeAnnotation(text)
        }
        XCTAssertGreaterThan(heights[0], 60)
        XCTAssertEqual(heights[1], heights[0], accuracy: 0.5)
    }

    @MainActor func testEditedTextBoxGrowsWithItsText() throws {
        let (doc, view, _) = try open(TestPDF.withTextBox(defaultAppearance: "0 g /Helv 18 Tf"))
        let text = try firstAnnotation(doc.pdf).annotation
        try typeFiveLines(into: view, editing: text)
        view.endEditing()
        XCTAssertGreaterThan(text.bounds.height, 5 * 18)
        XCTAssertEqual(text.bounds.maxY, 540, accuracy: 0.01)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.05))       // ends the undo group
        XCTAssertEqual(doc.undoManager?.undoActionName, "Edit Text")
        doc.undoManager?.undo()
        XCTAssertEqual(text.bounds, NSRect(x: 72, y: 500, width: 200, height: 40))
        XCTAssertEqual(text.contents, "Text")
    }

    @MainActor func testOnlyReturnCommitsATextBox() throws {
        let (_, view, _) = try open(TestPDF.blank(pages: 1))
        try typeFiveLines(into: view)
        let window = try XCTUnwrap(view.window)
        for (key, code) in [("j", 38), ("\r", 36)] as [(String, UInt16)] {
            XCTAssertNotNil(view.textBoxEditor)
            NSApp.postEvent(try XCTUnwrap(NSEvent.keyEvent(
                with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: window.windowNumber,
                context: nil, characters: key, charactersIgnoringModifiers: key, isARepeat: false, keyCode: code)), atStart: true)
            // Taken from the queue, so that it is the application's current event.
            window.sendEvent(try XCTUnwrap(NSApp.nextEvent(matching: .keyDown, until: nil, inMode: .default, dequeue: true)))
        }
        XCTAssertNil(view.textBoxEditor)
    }
}
