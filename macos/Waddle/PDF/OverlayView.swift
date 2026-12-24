import AppKit

/// Transparent layer over the PDF view: live pen stroke, text-box rubber band, selected annotation.
/// All geometry is in the PDF view's coordinates. It never takes clicks.
final class OverlayView: NSView {
    var strokePoints: [NSPoint] = [] { didSet { needsDisplay = true } }
    var strokeColor: NSColor = .systemRed
    var strokeWidth: CGFloat = 2
    // Set on every scroll step, usually from nil to nil.
    var rubberBand: NSRect? { didSet { if rubberBand != oldValue { needsDisplay = true } } }
    var selectionRect: NSRect? { didSet { if selectionRect != oldValue { needsDisplay = true } } }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }
    override var isOpaque: Bool { false }

    func reset() {
        strokePoints = []
        rubberBand = nil
        selectionRect = nil
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let host = superview else { return }
        if strokePoints.count > 1 {
            let path = NSBezierPath()
            path.move(to: convert(strokePoints[0], from: host))
            for p in strokePoints.dropFirst() { path.line(to: convert(p, from: host)) }
            path.lineWidth = strokeWidth
            path.lineCapStyle = .round
            path.lineJoinStyle = .round
            strokeColor.setStroke()
            path.stroke()
        }
        if let r = rubberBand {
            dashed(convert(r, from: host), color: .secondaryLabelColor)
        }
        if let r = selectionRect {
            dashed(convert(r, from: host).insetBy(dx: -3, dy: -3), color: .controlAccentColor)
        }
    }

    private func dashed(_ r: NSRect, color: NSColor) {
        let path = NSBezierPath(rect: r.integral.insetBy(dx: 0.5, dy: 0.5))
        path.lineWidth = 1.5
        path.setLineDash([4, 3], count: 2, phase: 0)
        color.setStroke()
        path.stroke()
    }
}
