import AppKit
import PDFKit

/// A quadrilateral in PDF page space (points, bottom-left origin).
/// Corners follow PDF /QuadPoints order: upper-left, upper-right, lower-left, lower-right
/// relative to the reading direction of the text.
struct PageQuad: Equatable, Sendable {
    var ul: NSPoint
    var ur: NSPoint
    var ll: NSPoint
    var lr: NSPoint

    var points: [NSPoint] { [ul, ur, ll, lr] }

    var bounds: NSRect {
        let minX = min(min(ul.x, ur.x), min(ll.x, lr.x))
        let maxX = max(max(ul.x, ur.x), max(ll.x, lr.x))
        let minY = min(min(ul.y, ur.y), min(ll.y, lr.y))
        let maxY = max(max(ul.y, ur.y), max(ll.y, lr.y))
        return NSRect(x: minX, y: minY, width: maxX - minX, height: maxY - minY)
    }

    /// Polygon outline in perimeter order (ul -> ur -> lr -> ll).
    var polygon: [NSPoint] { [ul, ur, lr, ll] }

    /// Converts to PDFKit's annotation-relative QuadPoints values (ul, ur, ll, lr).
    func toQuadPoints(relativeTo origin: NSPoint) -> [NSValue] {
        points.map { NSValue(point: NSPoint(x: $0.x - origin.x, y: $0.y - origin.y)) }
    }

    /// Maps all four corners with `transform` (for converting page space <-> view space).
    func mapped(_ transform: (NSPoint) -> NSPoint) -> PageQuad {
        PageQuad(ul: transform(ul), ur: transform(ur), ll: transform(ll), lr: transform(lr))
    }

    /// Whether `point` lies inside the quad or within `tolerance` of its edges.
    func contains(_ point: NSPoint, tolerance: CGFloat) -> Bool {
        guard bounds.insetBy(dx: -tolerance, dy: -tolerance).contains(point) else { return false }
        let poly = polygon
        // Point-in-convex-polygon via consistent cross-product sign (handles CW and CCW).
        var hasPos = false, hasNeg = false
        for i in 0..<4 {
            let a = poly[i], b = poly[(i + 1) % 4]
            let cross = (b.x - a.x) * (point.y - a.y) - (b.y - a.y) * (point.x - a.x)
            if cross > 1e-6 { hasPos = true }
            if cross < -1e-6 { hasNeg = true }
        }
        if !(hasPos && hasNeg) { return true }
        let tolSq = tolerance * tolerance
        for i in 0..<4 {
            if Self.distanceSquared(from: point, toSegment: poly[i], poly[(i + 1) % 4]) <= tolSq {
                return true
            }
        }
        return false
    }

    private static func distanceSquared(from p: NSPoint, toSegment a: NSPoint, _ b: NSPoint) -> CGFloat {
        let dx = b.x - a.x, dy = b.y - a.y
        let lenSq = dx * dx + dy * dy
        if lenSq <= 1e-12 {
            return (p.x - a.x) * (p.x - a.x) + (p.y - a.y) * (p.y - a.y)
        }
        let t = min(max(((p.x - a.x) * dx + (p.y - a.y) * dy) / lenSq, 0), 1)
        let px = a.x + t * dx - p.x, py = a.y + t * dy - p.y
        return px * px + py * py
    }

    /// Extracts page-space quads from a markup annotation's QuadPoints, or falls back to its bounds.
    static func fromAnnotation(_ a: PDFAnnotation) -> [PageQuad] {
        let origin = a.bounds.origin
        let raw = (a.quadrilateralPoints ?? []).map(\.pointValue)
        if raw.count >= 4 {
            return stride(from: 0, to: raw.count - 3, by: 4).map { i in
                func pt(_ idx: Int) -> NSPoint { NSPoint(x: raw[idx].x + origin.x, y: raw[idx].y + origin.y) }
                return PageQuad(ul: pt(i), ur: pt(i + 1), ll: pt(i + 2), lr: pt(i + 3))
            }
        }
        let b = a.bounds
        guard b.width > 0, b.height > 0 else { return [] }
        return [PageQuad(ul: NSPoint(x: b.minX, y: b.maxY), ur: NSPoint(x: b.maxX, y: b.maxY),
                         ll: NSPoint(x: b.minX, y: b.minY), lr: NSPoint(x: b.maxX, y: b.minY))]
    }
}
