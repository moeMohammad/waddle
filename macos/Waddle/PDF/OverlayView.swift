import AppKit
import PDFKit

/// Transparent layer over the PDF view: live text selection / markup preview, live smoothed pen stroke,
/// pending annotations while PDFKit renders them, text-box rubber band, selected annotation outline,
/// and the open/selected text box's frame, resize handles and move tab. Never takes clicks.
final class OverlayView: NSView {
    enum SelectionStyle: Equatable {
        case text
        case highlight(NSColor)
        case underline(NSColor)
        case strikeOut(NSColor)
    }

    struct Stroke {
        weak var page: PDFPage?
        var points: [NSPoint]       // PDF page space
        var width: CGFloat          // PDF page points
        var color: NSColor
    }

    enum PendingKind {
        case stroke(points: [NSPoint], width: CGFloat, color: NSColor)
        case markup(bounds: NSRect, type: PDFAnnotationSubtype, color: NSColor)
    }

    struct PendingMark {
        let id: UUID
        weak var page: PDFPage?
        weak var annotation: PDFAnnotation?
        let annotationBounds: NSRect
        let kind: PendingKind
    }

    private(set) var liveStroke: Stroke?
    private(set) var pendingMarks: [PendingMark] = []
    /// Most recent dirty rect passed to `setNeedsDisplay(_:)`, exposed for unit tests.
    private(set) var lastDirtyRect: NSRect = .zero

    var hasPageMarks: Bool { liveStroke != nil || !pendingMarks.isEmpty }

    var rubberBand: NSRect? {
        didSet {
            guard rubberBand != oldValue else { return }
            invalidateViewRect(oldValue, inset: -3)
            invalidateViewRect(rubberBand, inset: -3)
        }
    }

    // Set on every scroll step, usually from nil to nil.
    var selectionRect: NSRect? {
        didSet {
            guard selectionRect != oldValue else { return }
            invalidateViewRect(oldValue, inset: -6)
            invalidateViewRect(selectionRect, inset: -6)
        }
    }

    var selectionQuads: [PageQuad] = [] { didSet { if selectionQuads != oldValue { needsDisplay = true } } }
    var selectionStyle: SelectionStyle = .text { didSet { if selectionStyle != oldValue { needsDisplay = true } } }
    /// View-space rect of an open or selected text box (drawn with solid frame, 8 handles and drag tab).
    var textBoxFrameRect: NSRect? { didSet { if textBoxFrameRect != oldValue { needsDisplay = true } } }

    private var pdfView: WaddlePDFView? { superview as? WaddlePDFView }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    /// Clears active editing state (live stroke, rubber band, selection). Keeps committed pending
    /// marks alive so switching tools immediately after a stroke doesn't blink.
    func reset() {
        clearStroke()
        rubberBand = nil
        selectionRect = nil
        selectionQuads = []
        textBoxFrameRect = nil
    }

    /// Drops any pending marks (e.g. when a new document is loaded).
    func clearPending() {
        guard !pendingMarks.isEmpty else { return }
        let old = pendingMarks
        pendingMarks = []
        for mark in old { invalidate(mark) }
    }

    // MARK: Live stroke

    func updateStroke(page: PDFPage, points: [NSPoint], width: CGFloat, color: NSColor) {
        let previous = liveStroke
        let next = Stroke(page: page, points: points, width: width, color: color)
        liveStroke = next

        guard let pdfView else { return }
        let scale = max(pdfView.scaleFactor, 0.01)
        guard let previous, previous.page === page,
              previous.color == color,
              abs(previous.width - width) * scale < 0.05 else {
            if let previous { invalidate(previous) }
            invalidate(next)
            return
        }

        // Only the changed tail of the smoothed stroke needs repainting.
        let same = StrokeSmoother.firstDifference(between: previous.points, and: points)
        let start = max(same - 1, 0)
        var box = Self.boundingRect(of: previous.points, from: start)
        if let nextBox = Self.boundingRect(of: points, from: start) {
            box = box.map { $0.union(nextBox) } ?? nextBox
        }
        guard let dirtyPageRect = box else { return }
        invalidatePageRect(dirtyPageRect, on: page, margin: max(1, max(previous.width, width) * scale) / 2 + 3)
    }

    func clearStroke() {
        guard let previous = liveStroke else { return }
        liveStroke = nil
        invalidate(previous)
    }

    /// Hands the live stroke off to a pending mark until PDFKit has rasterized the annotation.
    @discardableResult
    func commitStroke(points: [NSPoint], width: CGFloat, color: NSColor,
                      page: PDFPage, annotation: PDFAnnotation) -> UUID {
        let id = UUID()
        let mark = PendingMark(id: id, page: page, annotation: annotation, annotationBounds: annotation.bounds,
                               kind: .stroke(points: points, width: width, color: color))
        let previous = liveStroke
        liveStroke = nil
        pendingMarks.append(mark)
        // If there was no live stroke (e.g. direct call), invalidate the pending stroke's rect.
        if previous == nil { invalidate(mark) }
        return id
    }

    // MARK: Pending markup & cleanup

    @discardableResult
    func addPendingMarkup(bounds: NSRect, type: PDFAnnotationSubtype, color: NSColor,
                          page: PDFPage, annotation: PDFAnnotation) -> UUID {
        let id = UUID()
        let mark = PendingMark(id: id, page: page, annotation: annotation, annotationBounds: annotation.bounds,
                               kind: .markup(bounds: bounds, type: type, color: color))
        pendingMarks.append(mark)
        invalidate(mark)
        return id
    }

    func removePending(id: UUID) {
        guard let idx = pendingMarks.firstIndex(where: { $0.id == id }) else { return }
        let removed = pendingMarks.remove(at: idx)
        invalidate(removed)
    }

    /// Drops pending marks whose annotations were removed or moved (e.g. quick undo or erase).
    func prunePending(for page: PDFPage) {
        var kept: [PendingMark] = []
        var dropped: [PendingMark] = []
        for mark in pendingMarks {
            guard mark.page === page else { kept.append(mark); continue }
            if let a = mark.annotation,
               page.annotations.contains(where: { $0 === a }),
               a.bounds == mark.annotationBounds {
                kept.append(mark)
            } else {
                dropped.append(mark)
            }
        }
        guard !dropped.isEmpty else { return }
        pendingMarks = kept
        for mark in dropped { invalidate(mark) }
    }

    // MARK: Drawing

    override func draw(_ dirtyRect: NSRect) {
        guard let pdfView else { return }
        drawSelection(from: pdfView)
        for mark in pendingMarks {
            guard let page = mark.page,
                  let a = mark.annotation,
                  page.annotations.contains(where: { $0 === a }) else { continue }
            switch mark.kind {
            case let .stroke(points, width, color):
                drawStroke(points: points, width: width, color: color, on: page, in: pdfView, dirtyRect: dirtyRect)
            case let .markup(bounds, type, color):
                drawMarkup(bounds: bounds, type: type, color: color, on: page, in: pdfView, dirtyRect: dirtyRect)
            }
        }
        if let stroke = liveStroke, let page = stroke.page {
            drawStroke(points: stroke.points, width: stroke.width, color: stroke.color,
                       on: page, in: pdfView, dirtyRect: dirtyRect)
        }
        if let r = rubberBand {
            dashed(convert(r, from: pdfView), color: .secondaryLabelColor)
        }
        if let r = selectionRect {
            dashed(convert(r, from: pdfView).insetBy(dx: -3, dy: -3), color: .controlAccentColor)
        }
        if let r = textBoxFrameRect {
            drawTextBoxFrame(convert(r, from: pdfView))
        }
    }

    private func drawTextBoxFrame(_ rect: NSRect) {
        let frame = TextBoxFrame.frame(for: rect)
        let accent = NSColor.controlAccentColor

        let border = NSBezierPath(rect: frame.integral.insetBy(dx: 0.5, dy: 0.5))
        border.lineWidth = 1.5
        accent.setStroke()
        border.stroke()

        // Eight resize handles.
        let hs = TextBoxFrame.handleSize
        for h in TextBoxFrame.handles(for: frame) {
            let c = TextBoxFrame.handleCenter(h, in: frame)
            let hr = NSRect(x: c.x - hs / 2, y: c.y - hs / 2, width: hs, height: hs)
            NSColor.white.setFill()
            accent.setStroke()
            let box = NSBezierPath(rect: hr)
            box.lineWidth = 1.5
            box.fill()
            box.stroke()
        }

        // Move tab (grip) above the frame (or below if no room above).
        let grip = TextBoxFrame.gripRect(for: frame, in: bounds, isFlipped: isFlipped)
        accent.setFill()
        NSBezierPath(roundedRect: grip, xRadius: 3, yRadius: 3).fill()
        NSColor.white.setFill()
        for gx in -1...1 {
            for gy in [-1, 1] {
                let dot = NSRect(x: grip.midX + CGFloat(gx) * 6 - 1.3,
                                 y: grip.midY + CGFloat(gy) * 2.5 - 1.3,
                                 width: 2.6, height: 2.6)
                NSBezierPath(ovalIn: dot).fill()
            }
        }
    }

    private func drawStroke(points: [NSPoint], width: CGFloat, color: NSColor, on page: PDFPage,
                            in pdfView: WaddlePDFView, dirtyRect: NSRect) {
        guard !points.isEmpty else { return }
        let viewWidth = width * pdfView.scaleFactor
        let margin = max(1, viewWidth) / 2 + 2
        let clipInPDFView = convert(dirtyRect.insetBy(dx: -margin, dy: -margin), to: pdfView)
        let pageClip = pdfView.convert(clipInPDFView, to: page).standardized

        let path = NSBezierPath()
        if points.count == 1 {
            let p = points[0]
            guard pageClip.contains(p) else { return }
            let a = convert(pdfView.convert(p, from: page), from: pdfView)
            let b = convert(pdfView.convert(NSPoint(x: p.x + StrokeSmoother.dotLength,
                                                    y: p.y + StrokeSmoother.dotLength), from: page), from: pdfView)
            path.move(to: a)
            path.line(to: b)
        } else {
            var open = false
            for i in 1..<points.count {
                let a = points[i - 1], b = points[i]
                let visible = max(a.x, b.x) >= pageClip.minX && min(a.x, b.x) <= pageClip.maxX
                           && max(a.y, b.y) >= pageClip.minY && min(a.y, b.y) <= pageClip.maxY
                if visible {
                    if !open { path.move(to: convert(pdfView.convert(a, from: page), from: pdfView)) }
                    path.line(to: convert(pdfView.convert(b, from: page), from: pdfView))
                }
                open = visible
            }
        }
        guard !path.isEmpty else { return }
        path.lineWidth = viewWidth
        path.lineCapStyle = .round
        path.lineJoinStyle = .round
        Self.displayedColor(color, darkPages: pdfView.darkPages).setStroke()
        path.stroke()
    }

    private func drawMarkup(bounds: NSRect, type: PDFAnnotationSubtype, color: NSColor, on page: PDFPage,
                            in pdfView: WaddlePDFView, dirtyRect: NSRect) {
        let viewRect = convert(pdfView.convert(bounds, from: page), from: pdfView).standardized
        guard viewRect.intersects(dirtyRect.insetBy(dx: -2, dy: -2)) else { return }
        let shown = Self.displayedColor(color, darkPages: pdfView.darkPages)
        switch type {
        case .highlight:
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current?.cgContext.setBlendMode(pdfView.darkPages ? .screen : .multiply)
            shown.withAlphaComponent(0.5).setFill()
            viewRect.fill()
            NSGraphicsContext.restoreGraphicsState()
        case .underline, .strikeOut:
            let y = type == .underline ? bounds.minY + max(0.5, bounds.height * 0.08) : bounds.midY
            let a = convert(pdfView.convert(NSPoint(x: bounds.minX, y: y), from: page), from: pdfView)
            let b = convert(pdfView.convert(NSPoint(x: bounds.maxX, y: y), from: page), from: pdfView)
            let path = NSBezierPath()
            path.move(to: a)
            path.line(to: b)
            path.lineWidth = max(1, bounds.height * 0.06 * pdfView.scaleFactor)
            shown.setStroke()
            path.stroke()
        default:
            break
        }
    }

    private func drawSelection(from host: NSView) {
        guard !selectionQuads.isEmpty else { return }
        for raw in selectionQuads {
            let q = raw.mapped { convert($0, from: host) }
            switch selectionStyle {
            case .text:
                NSColor.selectedTextBackgroundColor.withAlphaComponent(0.45).setFill()
                quadPath(q).fill()
            case .highlight(let color):
                color.withAlphaComponent(0.5).setFill()
                quadPath(q).fill()
            case .underline(let color):
                color.withAlphaComponent(0.18).setFill()
                quadPath(q).fill()
                strokeMarkupLine(q, fractionUp: 1.0 / 7.0, color: color)
            case .strikeOut(let color):
                color.withAlphaComponent(0.18).setFill()
                quadPath(q).fill()
                strokeMarkupLine(q, fractionUp: 3.0 / 7.0, color: color)
            }
        }
    }

    private func quadPath(_ q: PageQuad) -> NSBezierPath {
        let path = NSBezierPath()
        path.move(to: q.ul)
        path.line(to: q.ur)
        path.line(to: q.lr)
        path.line(to: q.ll)
        path.close()
        return path
    }

    private func strokeMarkupLine(_ q: PageQuad, fractionUp t: CGFloat, color: NSColor) {
        let start = NSPoint(x: q.ll.x + (q.ul.x - q.ll.x) * t, y: q.ll.y + (q.ul.y - q.ll.y) * t)
        let end = NSPoint(x: q.lr.x + (q.ur.x - q.lr.x) * t, y: q.lr.y + (q.ur.y - q.lr.y) * t)
        let height = hypot(q.ul.x - q.ll.x, q.ul.y - q.ll.y)
        let path = NSBezierPath()
        path.move(to: start)
        path.line(to: end)
        path.lineWidth = max(1, height / 16)
        path.lineCapStyle = .butt
        color.setStroke()
        path.stroke()
    }

    private func dashed(_ r: NSRect, color: NSColor) {
        let path = NSBezierPath(rect: r.integral.insetBy(dx: 0.5, dy: 0.5))
        path.lineWidth = 1.5
        path.setLineDash([4, 3], count: 2, phase: 0)
        color.setStroke()
        path.stroke()
    }

    /// Luminance inversion matching `CIColorInvert` + `CIHueAdjust(pi)` used by dark pages.
    static func displayedColor(_ color: NSColor, darkPages: Bool) -> NSColor {
        guard darkPages, let srgb = color.usingColorSpace(.sRGB) else { return color }
        let r = srgb.redComponent, g = srgb.greenComponent, b = srgb.blueComponent
        let shift = 1 - 2 * (0.299 * r + 0.587 * g + 0.114 * b)
        return NSColor(srgbRed: min(max(r + shift, 0), 1),
                       green: min(max(g + shift, 0), 1),
                       blue: min(max(b + shift, 0), 1),
                       alpha: srgb.alphaComponent)
    }

    // MARK: Dirty-rect invalidation

    private func invalidate(_ stroke: Stroke) {
        guard let page = stroke.page, let pdfView,
              let box = Self.boundingRect(of: stroke.points, from: 0) else { return }
        let scale = max(pdfView.scaleFactor, 0.01)
        invalidatePageRect(box, on: page, margin: max(1, stroke.width * scale) / 2 + 3)
    }

    private func invalidate(_ mark: PendingMark) {
        guard let page = mark.page, let pdfView else { return }
        let scale = max(pdfView.scaleFactor, 0.01)
        switch mark.kind {
        case let .stroke(points, width, _):
            guard let box = Self.boundingRect(of: points, from: 0) else { return }
            invalidatePageRect(box, on: page, margin: max(1, width * scale) / 2 + 3)
        case let .markup(bounds, _, _):
            invalidatePageRect(bounds, on: page, margin: 3)
        }
    }

    private func invalidatePageRect(_ pageRect: NSRect, on page: PDFPage, margin: CGFloat) {
        guard let pdfView else { return }
        // Convert opposite corners so zero-width or zero-height segments never collapse to .zero.
        let p0 = convert(pdfView.convert(NSPoint(x: pageRect.minX, y: pageRect.minY), from: page), from: pdfView)
        let p1 = convert(pdfView.convert(NSPoint(x: pageRect.maxX, y: pageRect.maxY), from: page), from: pdfView)
        let inOverlay = NSRect(x: min(p0.x, p1.x), y: min(p0.y, p1.y),
                               width: abs(p1.x - p0.x), height: abs(p1.y - p0.y))
            .insetBy(dx: -margin, dy: -margin).integral
        let clipped = inOverlay.intersection(bounds)
        guard !clipped.isEmpty else { return }
        lastDirtyRect = clipped
        setNeedsDisplay(clipped)
    }

    private func invalidateViewRect(_ rectInPDFView: NSRect?, inset: CGFloat) {
        guard let rectInPDFView, let pdfView else { return }
        let inOverlay = convert(rectInPDFView, from: pdfView).standardized.insetBy(dx: inset, dy: inset).integral
        let clipped = inOverlay.intersection(bounds)
        guard !clipped.isEmpty else { return }
        lastDirtyRect = clipped
        setNeedsDisplay(clipped)
    }

    private static func boundingRect(of points: [NSPoint], from start: Int) -> NSRect? {
        guard start < points.count else { return nil }
        var minX = points[start].x, maxX = minX
        var minY = points[start].y, maxY = minY
        if points.count == 1 {
            maxX += StrokeSmoother.dotLength
            maxY += StrokeSmoother.dotLength
        } else {
            for i in (start + 1)..<points.count {
                let p = points[i]
                if p.x < minX { minX = p.x }
                if p.x > maxX { maxX = p.x }
                if p.y < minY { minY = p.y }
                if p.y > maxY { maxY = p.y }
            }
        }
        return NSRect(x: minX, y: minY, width: maxX - minX, height: maxY - minY)
    }
}
