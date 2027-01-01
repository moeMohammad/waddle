import AppKit
import PDFKit
import XCTest
@testable import Waddle

/// Smoothing, live pen rendering, dirty-rect invalidation, pending overlay handoff and thumbnail updates.
final class PenDrawingTests: XCTestCase {
    // MARK: StrokeSmoother

    @MainActor func testSmoothCircleReducesQuantizationAndKeepsEnds() {
        // A circle quantized to whole pixels, like a slow mouse produces.
        var raw: [NSPoint] = []
        for i in 0...300 {
            let p = NSPoint(x: (100 + 60 * cos(Double(i) * 0.02)).rounded(),
                            y: (100 + 60 * sin(Double(i) * 0.02)).rounded())
            if raw.last != p { raw.append(p) }
        }
        func roughness(_ line: [NSPoint]) -> Double {
            var worst = 0.0
            for p in line.dropFirst(10).dropLast(10) {
                worst = max(worst, abs(hypot(Double(p.x) - 100, Double(p.y) - 100) - 60))
            }
            return worst
        }

        let line = StrokeSmoother.smooth(raw, pixel: 1)
        XCTAssertLessThan(roughness(line), 0.6 * roughness(raw))
        XCTAssertEqual(line.first, raw.first)
        XCTAssertEqual(line.last, raw.last)

        // A circle bends steadily, so change in turn angle from step to step measures wobble.
        func turn(_ a: NSPoint, _ b: NSPoint, _ c: NSPoint) -> Double {
            let a1 = atan2(Double(b.y - a.y), Double(b.x - a.x))
            let a2 = atan2(Double(c.y - b.y), Double(c.x - b.x))
            var deg = (a2 - a1) * 180 / .pi
            while deg > 180 { deg -= 360 }
            while deg < -180 { deg += 360 }
            return deg
        }
        var wobble = 0.0
        let count = line.count - 21
        for i in 10..<(line.count - 11) {
            wobble += abs(turn(line[i], line[i + 1], line[i + 2]) - turn(line[i - 1], line[i], line[i + 1])) / Double(count)
        }
        XCTAssertLessThan(wobble, 0.6)

        // Adding one more input point leaves all but the tail of the smoothed line unchanged.
        let shorter = StrokeSmoother.smooth(Array(raw.dropLast()), pixel: 1)
        let diff = StrokeSmoother.firstDifference(between: shorter, and: line)
        XCTAssertGreaterThan(diff, shorter.count - 30)

        // Simplification drops redundant points while keeping the curve within tolerance.
        let stored = StrokeSmoother.simplify(line, tolerance: 0.05)
        XCTAssertLessThan(stored.count, line.count / 2)
        XCTAssertEqual(stored.first, line.first)
        XCTAssertEqual(stored.last, line.last)
        for p in line {
            var nearest = Double.greatestFiniteMagnitude
            for i in 1..<stored.count {
                let a = stored[i - 1], b = stored[i]
                let abx = Double(b.x - a.x), aby = Double(b.y - a.y)
                let len2 = abx * abx + aby * aby
                let f = len2 > 0 ? min(max(((Double(p.x - a.x) * abx) + (Double(p.y - a.y) * aby)) / len2, 0), 1) : 0
                nearest = min(nearest, hypot(Double(p.x - a.x) - abx * f, Double(p.y - a.y) - aby * f))
            }
            XCTAssertLessThanOrEqual(nearest, 0.0501)
        }
    }

    @MainActor func testFastSparsePenBecomesSmoothCurve() {
        let sparse = (0...12).map { i in
            NSPoint(x: 100 + 60 * cos(Double(i) * 0.5), y: 100 + 60 * sin(Double(i) * 0.5))
        }
        let curve = StrokeSmoother.smooth(sparse, pixel: 1)
        XCTAssertGreaterThan(curve.count, sparse.count * 5)
        for i in 2..<curve.count {
            let a1 = atan2(Double(curve[i - 1].y - curve[i - 2].y), Double(curve[i - 1].x - curve[i - 2].x))
            let a2 = atan2(Double(curve[i].y - curve[i - 1].y), Double(curve[i].x - curve[i - 1].x))
            var deg = abs(a2 - a1) * 180 / .pi
            if deg > 180 { deg = 360 - deg }
            XCTAssertLessThan(deg, 6)
        }
    }

    @MainActor func testSmallLettersDoNotShrink() {
        let loops = (0..<200).map { i in
            NSPoint(x: Double(i) * 0.3 + 4 * cos(Double(i) * 0.25), y: 4 * sin(Double(i) * 0.25))
        }
        let small = StrokeSmoother.smooth(loops, pixel: 1)
        let minY = small.map(\.y).min() ?? 0
        let maxY = small.map(\.y).max() ?? 0
        XCTAssertGreaterThan(maxY - minY, 0.88 * 8)
    }

    @MainActor func testSmoothingScalesWithZoomAndHandlesEdgeCases() {
        XCTAssertEqual(StrokeSmoother.smooth([], pixel: 1), [])
        XCTAssertEqual(StrokeSmoother.smooth([NSPoint(x: 1, y: 2)], pixel: 1), [NSPoint(x: 1, y: 2)])
        XCTAssertEqual(StrokeSmoother.smooth([NSPoint(x: 1, y: 2), NSPoint(x: 1, y: 2), NSPoint(x: 1, y: 2)], pixel: 1),
                       [NSPoint(x: 1, y: 2)])
        XCTAssertEqual(StrokeSmoother.smooth([NSPoint(x: 1, y: 2), NSPoint(x: 5, y: 2)], pixel: 1),
                       [NSPoint(x: 1, y: 2), NSPoint(x: 5, y: 2)])
        XCTAssertEqual(StrokeSmoother.simplify([NSPoint(x: 1, y: 2)], tolerance: 0.05), [NSPoint(x: 1, y: 2)])

        // Zoomed in (smaller pixel size in points) preserves sharper small features than zoomed out.
        let zigzag = (0...20).map { i in NSPoint(x: CGFloat(i) * 2, y: (i % 2 == 0) ? 0 : 4) }
        let zoomedIn = StrokeSmoother.smooth(zigzag, pixel: 0.25)
        let zoomedOut = StrokeSmoother.smooth(zigzag, pixel: 2.0)
        let spanIn = (zoomedIn.map(\.y).max() ?? 0) - (zoomedIn.map(\.y).min() ?? 0)
        let spanOut = (zoomedOut.map(\.y).max() ?? 0) - (zoomedOut.map(\.y).min() ?? 0)
        XCTAssertGreaterThan(spanIn, spanOut)
    }

    // MARK: Live overlay, dirty rects, pressure & pending handoff

    @MainActor private func mouse(_ type: NSEvent.EventType, at p: NSPoint, pressure: Float = 1,
                                  in view: WaddlePDFView) throws -> NSEvent {
        try XCTUnwrap(NSEvent.mouseEvent(
            with: type, location: view.convert(p, to: nil), modifierFlags: [], timestamp: 0,
            windowNumber: view.window?.windowNumber ?? 0, context: nil, eventNumber: 0,
            clickCount: 1, pressure: pressure))
    }

    @MainActor func testLiveStrokeIsSmoothedRedrawsDirtyRectAndRoundTrips() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        view.tool = .pen

        // Draw a long jittery stroke across the page with stylus pressure.
        let baseWidth = Preferences.penWidth
        let rawPagePts = (0...40).map { i in
            NSPoint(x: 80 + CGFloat(i) * 6, y: 400 + CGFloat(i % 2 == 0 ? 3 : -3))
        }
        let firstView = view.convert(rawPagePts[0], from: page)
        view.mouseDown(with: try mouse(.leftMouseDown, at: firstView, pressure: 0.6, in: view))
        XCTAssertNotNil(view.overlay.liveStroke)

        for pt in rawPagePts.dropFirst() {
            let vp = view.convert(pt, from: page)
            view.mouseDragged(with: try mouse(.leftMouseDragged, at: vp, pressure: 0.6, in: view))
        }

        // The live stroke in OverlayView is already the smoothed line in page coordinates.
        let live = try XCTUnwrap(view.overlay.liveStroke)
        let expectedSmoothed = StrokeSmoother.smooth(view.stroke!.raw, pixel: 1 / view.scaleFactor)
        XCTAssertEqual(live.points.count, expectedSmoothed.count)
        XCTAssertEqual(live.points.first, expectedSmoothed.first)
        XCTAssertEqual(live.points.last, expectedSmoothed.last)
        // Pressure is reflected live, not only on mouse-up.
        XCTAssertEqual(live.width, baseWidth * 0.6, accuracy: 0.01)

        // Adding one more point at the end invalidates only a small region around the pen tip,
        // not the whole overlay.
        let tipPage = NSPoint(x: 330, y: 400)
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: view.convert(tipPage, from: page),
                                          pressure: 0.6, in: view))
        let dirty = view.overlay.lastDirtyRect
        XCTAssertFalse(dirty.isEmpty)
        XCTAssertLessThan(dirty.width, view.overlay.bounds.width * 0.5)
        XCTAssertLessThan(dirty.height, view.overlay.bounds.height * 0.5)
        XCTAssertTrue(dirty.contains(view.overlay.convert(view.convert(tipPage, from: page), from: view)))

        // Lifting the pen hands the finished stroke off to a pending overlay mark while PDFKit renders.
        view.mouseUp(with: try mouse(.leftMouseUp, at: view.convert(tipPage, from: page), pressure: 0.6, in: view))
        XCTAssertNil(view.overlay.liveStroke)
        XCTAssertEqual(view.overlay.pendingMarks.count, 1)
        XCTAssertEqual(page.annotations.count, 1)
        let ink = try XCTUnwrap(page.annotations.first)
        XCTAssertEqual(AnnotationFactory.subtype(ink), "Ink")
        XCTAssertEqual(AnnotationFactory.lineWidth(of: ink), baseWidth * 0.6, accuracy: 0.01)

        // Once PDFKit has rendered on the subsequent runloop + CA commit, the pending mark clears.
        wait { view.overlay.pendingMarks.isEmpty }
        XCTAssertTrue(view.overlay.pendingMarks.isEmpty)

        // The simplified smoothed stroke survives saving and reopening cleanly.
        let back = try TestPDF.roundTrip(try XCTUnwrap(doc.pdf))
        let saved = try XCTUnwrap(back.page(at: 0)?.annotations.first)
        XCTAssertEqual(AnnotationFactory.subtype(saved), "Ink")
        XCTAssertTrue(AnnotationFactory.inkHit(saved, at: NSPoint(x: 200, y: 400), tolerance: 3))
        XCTAssertTrue(AnnotationFactory.inkHit(saved, at: tipPage, tolerance: 2))
    }

    @MainActor func testSingleClickPenMakesADotAndUndoPrunesPendingStroke() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        view.tool = .pen

        let dotPage = NSPoint(x: 200, y: 450)
        let dotView = view.convert(dotPage, from: page)
        view.mouseDown(with: try mouse(.leftMouseDown, at: dotView, in: view))
        view.mouseUp(with: try mouse(.leftMouseUp, at: dotView, in: view))
        XCTAssertEqual(page.annotations.count, 1)
        XCTAssertEqual(view.overlay.pendingMarks.count, 1)

        // Immediate undo before handoff completes must remove the pending overlay mark right away.
        doc.undoManager?.undo()
        XCTAssertEqual(page.annotations.count, 0)
        XCTAssertTrue(view.overlay.pendingMarks.isEmpty)
    }

    @MainActor func testEscCancelsActiveStroke() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        view.tool = .pen

        let p1 = view.convert(NSPoint(x: 100, y: 400), from: page)
        let p2 = view.convert(NSPoint(x: 160, y: 400), from: page)
        view.mouseDown(with: try mouse(.leftMouseDown, at: p1, in: view))
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: p2, in: view))
        XCTAssertNotNil(view.overlay.liveStroke)

        view.keyDown(with: try XCTUnwrap(NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil,
            characters: "\u{1B}", charactersIgnoringModifiers: "\u{1B}", isARepeat: false, keyCode: 53)))
        XCTAssertNil(view.stroke)
        XCTAssertNil(view.overlay.liveStroke)
        view.mouseUp(with: try mouse(.leftMouseUp, at: p2, in: view))
        XCTAssertEqual(page.annotations.count, 0)
    }

    @MainActor func testMarkupUsesPendingOverlayUntilPDFKitCreatesLayer() throws {
        let (doc, view, _) = try open(TestPDF.withText(["Smooth handoff for markup"]))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        view.tool = .highlight
        view.currentSelection = try XCTUnwrap(doc.pdf?.findString("handoff", withOptions: []).first)
        view.markupPending = true

        view.commitMarkup()
        XCTAssertEqual(page.annotations.count, 1)
        XCTAssertEqual(view.overlay.pendingMarks.count, 1)

        wait { view.overlay.pendingMarks.isEmpty }
        XCTAssertTrue(view.overlay.pendingMarks.isEmpty)
    }

    @MainActor func testThumbnailUpdatesInPlaceWithoutReplacingCell() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 2))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        let win = try XCTUnwrap(view.window)
        let split = try XCTUnwrap(win.contentViewController as? DocumentSplitViewController)
        let thumbVC = try XCTUnwrap(split.sidebar.children.first as? ThumbnailViewController)
        win.layoutIfNeeded()

        let scroll = try XCTUnwrap(thumbVC.view as? NSScrollView)
        let table = try XCTUnwrap(scroll.documentView as? NSTableView)
        table.layoutSubtreeIfNeeded()
        let cellBefore = try XCTUnwrap(table.view(atColumn: 0, row: 0, makeIfNecessary: false))

        let ink = try XCTUnwrap(AnnotationFactory.ink(
            points: [NSPoint(x: 100, y: 400), NSPoint(x: 500, y: 400)], width: 12, color: .red))
        view.editor.add(ink, to: page, name: "Pen")
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.05))

        let cellAfter = try XCTUnwrap(table.view(atColumn: 0, row: 0, makeIfNecessary: false))
        XCTAssertTrue(cellBefore === cellAfter, "Updating a thumbnail must reuse the existing cell view")
    }

    @MainActor func testHorizontalStrokeAndRotatedPageInvalidateDirtyRect() throws {
        let (doc, view, _) = try open(TestPDF.blank(pages: 1))
        let page = try XCTUnwrap(doc.pdf?.page(at: 0))
        page.rotation = 90
        view.zoomMode = .actualSize
        view.layoutSubtreeIfNeeded()
        view.tool = .pen

        // Strictly horizontal in page space (zero-height bbox) on a 90°-rotated page.
        let p1 = NSPoint(x: 100, y: 300)
        let p2 = NSPoint(x: 200, y: 300)
        view.mouseDown(with: try mouse(.leftMouseDown, at: view.convert(p1, from: page), in: view))
        view.mouseDragged(with: try mouse(.leftMouseDragged, at: view.convert(p2, from: page), in: view))
        let dirty = view.overlay.lastDirtyRect
        XCTAssertFalse(dirty.isEmpty)
        XCTAssertTrue(dirty.contains(view.overlay.convert(view.convert(p2, from: page), from: view)))

        view.mouseUp(with: try mouse(.leftMouseUp, at: view.convert(p2, from: page), in: view))
        let ink = try XCTUnwrap(page.annotations.first)
        XCTAssertTrue(AnnotationFactory.inkHit(ink, at: NSPoint(x: 150, y: 300), tolerance: 2))
        wait { view.overlay.pendingMarks.isEmpty }
    }

    @MainActor func testDarkPagesDisplayedColor() {
        let whiteOnDark = OverlayView.displayedColor(.black, darkPages: true).usingColorSpace(.sRGB)
        XCTAssertEqual(whiteOnDark?.redComponent ?? 0, 1, accuracy: 0.01)
        XCTAssertEqual(whiteOnDark?.greenComponent ?? 0, 1, accuracy: 0.01)
        XCTAssertEqual(whiteOnDark?.blueComponent ?? 0, 1, accuracy: 0.01)

        let unchanged = OverlayView.displayedColor(.black, darkPages: false).usingColorSpace(.sRGB)
        XCTAssertEqual(unchanged?.redComponent ?? 1, 0, accuracy: 0.01)
    }
}
