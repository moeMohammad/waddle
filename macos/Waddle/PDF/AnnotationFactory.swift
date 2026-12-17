import AppKit
import PDFKit

/// Pure functions that build annotations. No view access, so they can be unit-tested.
enum AnnotationFactory {
    static let editableTypes: Set<String> = ["Highlight", "Underline", "StrikeOut", "Text", "FreeText", "Ink"]

    /// `annotation.type` and `PDFAnnotationSubtype.rawValue` can differ by a leading slash.
    static func subtype(_ a: PDFAnnotation) -> String {
        (a.type ?? "").trimmingCharacters(in: CharacterSet(charactersIn: "/"))
    }

    /// Only these may be erased, moved or deleted. Links, form widgets and popups never are.
    static func isEditable(_ a: PDFAnnotation) -> Bool { editableTypes.contains(subtype(a)) }

    static func markupType(for tool: ToolMode) -> PDFAnnotationSubtype? {
        switch tool {
        case .highlight: .highlight
        case .underline: .underline
        case .strikeOut: .strikeOut
        default: nil
        }
    }

    static func markup(for selection: PDFSelection, type: PDFAnnotationSubtype,
                       color: NSColor) -> [(PDFPage, PDFAnnotation)] {
        var result: [(PDFPage, PDFAnnotation)] = []
        for line in selection.selectionsByLine() {
            for page in line.pages {
                let b = line.bounds(for: page)
                guard b.width > 0.5, b.height > 0.5 else { continue }
                result.append((page, markup(bounds: b, type: type, color: color)))
            }
        }
        return result
    }

    static func markup(bounds b: NSRect, type: PDFAnnotationSubtype, color: NSColor) -> PDFAnnotation {
        let a = PDFAnnotation(bounds: b, forType: type, withProperties: nil)
        a.color = (type == .highlight) ? color.withAlphaComponent(0.5) : color
        // QuadPoints are REQUIRED for other readers (MuPDF/Linux Waddle, Acrobat, Firefox).
        // Annotation-relative; PDFKit writes them in page space. Order: TL, TR, BL, BR.
        a.quadrilateralPoints = [
            NSValue(point: NSPoint(x: 0, y: b.height)),
            NSValue(point: NSPoint(x: b.width, y: b.height)),
            NSValue(point: NSPoint(x: 0, y: 0)),
            NSValue(point: NSPoint(x: b.width, y: 0)),
        ]
        return a
    }

    static let noteSize: CGFloat = 20

    static func note(at p: NSPoint, color: NSColor, contents: String = "") -> PDFAnnotation {
        let s = noteSize
        let a = PDFAnnotation(bounds: NSRect(x: p.x - s / 2, y: p.y - s / 2, width: s, height: s),
                              forType: .text, withProperties: nil)
        a.color = color
        a.iconType = .note
        a.contents = contents
        return a
    }

    static let textFontName = "Helvetica"
    static let textFontSize: CGFloat = 12

    static func freeText(_ text: String, in rect: NSRect, color: NSColor) -> PDFAnnotation {
        let a = PDFAnnotation(bounds: rect, forType: .freeText, withProperties: nil)
        a.contents = text
        // A standard PDF font looks the same in every reader.
        a.font = NSFont(name: textFontName, size: textFontSize) ?? .systemFont(ofSize: textFontSize)
        a.fontColor = color
        a.color = .clear
        a.alignment = .left
        let border = PDFBorder()
        border.lineWidth = 0
        a.border = border
        // In a document loaded from data, PDFKit writes its own /DA ("/Helvetica 12 Tf …") as a
        // *name*, which MuPDF (Linux Waddle) can't parse when it regenerates the appearance. PDFKit
        // treats any value starting with "/" as a name, so put the colour operator first.
        // macOS 26 ignores this value and writes a proper string of its own instead
        // ("/Helvetica 12 Tf 0 0 1 rg"), which MuPDF reads the same way.
        a.setValue(defaultAppearance(color: color) as NSString, forAnnotationKey: .defaultAppearance)
        return a
    }

    static func defaultAppearance(color: NSColor, size: CGFloat = textFontSize) -> String {
        let c = color.usingColorSpace(.sRGB) ?? .black
        return String(format: "%.3f %.3f %.3f rg /Helv %g Tf",
                      c.redComponent, c.greenComponent, c.blueComponent, size)
    }

    // MARK: Editing existing annotations

    static func color(of a: PDFAnnotation) -> NSColor {
        subtype(a) == "FreeText" ? (a.fontColor ?? .black) : a.color
    }

    static func setColor(_ color: NSColor, on a: PDFAnnotation) {
        switch subtype(a) {
        case "FreeText":
            a.fontColor = color
            a.setValue(defaultAppearance(color: color, size: fontSize(of: a)) as NSString,
                       forAnnotationKey: .defaultAppearance)
        case "Highlight":
            a.color = color.withAlphaComponent(0.5)
        default:
            a.color = color
        }
    }

    static func fontSize(of a: PDFAnnotation) -> CGFloat { a.font?.pointSize ?? textFontSize }

    static func setFontSize(_ size: CGFloat, on a: PDFAnnotation) {
        let color = a.fontColor ?? .black
        a.font = NSFont(name: textFontName, size: size) ?? .systemFont(ofSize: size)
        a.fontColor = color
        a.setValue(defaultAppearance(color: color, size: size) as NSString, forAnnotationKey: .defaultAppearance)
    }

    static func lineWidth(of a: PDFAnnotation) -> CGFloat { a.border?.lineWidth ?? 1 }

    static func setLineWidth(_ width: CGFloat, on a: PDFAnnotation) {
        let border = PDFBorder()
        border.lineWidth = width
        a.border = border
        for path in a.paths ?? [] { path.lineWidth = width }
    }

    /// `points` are in page space. Ink paths are stored relative to the annotation's bounds origin.
    static func ink(points: [NSPoint], width: CGFloat, color: NSColor) -> PDFAnnotation? {
        guard points.count >= 2 else { return nil }
        let path = NSBezierPath()
        path.move(to: points[0])
        for p in points.dropFirst() { path.line(to: p) }
        let bounds = path.bounds.insetBy(dx: -width * 2, dy: -width * 2)
        path.transform(using: AffineTransform(translationByX: -bounds.minX, byY: -bounds.minY))
        path.lineWidth = width
        path.lineCapStyle = .round
        path.lineJoinStyle = .round
        let a = PDFAnnotation(bounds: bounds, forType: .ink, withProperties: nil)
        a.add(path)
        a.color = color
        let border = PDFBorder()
        border.lineWidth = width
        a.border = border
        return a
    }

    /// Averages each point with its neighbours (window of 3) to take the jitter out of a stroke.
    static func smooth(_ pts: [NSPoint]) -> [NSPoint] {
        guard pts.count > 2 else { return pts }
        var out = [pts[0]]
        for i in 1..<(pts.count - 1) {
            out.append(NSPoint(x: (pts[i - 1].x + pts[i].x + pts[i + 1].x) / 3,
                               y: (pts[i - 1].y + pts[i].y + pts[i + 1].y) / 3))
        }
        out.append(pts[pts.count - 1])
        return out
    }

    /// Stroke width from the base width and the average pen pressure (clamped to 0.5×–1.5×).
    static func penWidth(base: CGFloat, pressures: [CGFloat]) -> CGFloat {
        guard !pressures.isEmpty else { return base }
        let avg = pressures.reduce(0, +) / CGFloat(pressures.count)
        return base * min(max(avg, 0.5), 1.5)
    }

    /// Whether page-space point `p` is within `tolerance` of an ink stroke of `a`.
    static func inkHit(_ a: PDFAnnotation, at p: NSPoint, tolerance: CGFloat) -> Bool {
        let origin = a.bounds.origin
        let local = NSPoint(x: p.x - origin.x, y: p.y - origin.y)
        for path in a.paths ?? [] {
            let pts = polyline(path)
            if pts.count == 1, hypot(pts[0].x - local.x, pts[0].y - local.y) <= tolerance { return true }
            for (s, e) in zip(pts, pts.dropFirst())
            where distance(local, segmentFrom: s, to: e) <= tolerance {
                return true
            }
        }
        return false
    }

    static func polyline(_ path: NSBezierPath) -> [NSPoint] {
        let flat = path.flattened
        var pts: [NSPoint] = []
        var buf = [NSPoint](repeating: .zero, count: 3)
        for i in 0..<flat.elementCount {
            switch flat.element(at: i, associatedPoints: &buf) {
            case .moveTo, .lineTo: pts.append(buf[0])
            default: break
            }
        }
        return pts
    }

    static func distance(_ p: NSPoint, segmentFrom a: NSPoint, to b: NSPoint) -> CGFloat {
        let dx = b.x - a.x, dy = b.y - a.y
        let len2 = dx * dx + dy * dy
        guard len2 > 0 else { return hypot(p.x - a.x, p.y - a.y) }
        let t = max(0, min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2))
        return hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy))
    }
}
