import AppKit
import PDFKit

/// Pure functions that build annotations. No view access, so they can be unit-tested.
enum AnnotationFactory {
    static let editableTypes: Set<String> = ["Highlight", "Underline", "StrikeOut", "Text", "FreeText", "Ink"]
    static let markupTypes: Set<String> = ["Highlight", "Underline", "StrikeOut"]

    /// `annotation.type` and `PDFAnnotationSubtype.rawValue` can differ by a leading slash.
    nonisolated static func subtype(_ a: PDFAnnotation) -> String {
        (a.type ?? "").trimmingCharacters(in: CharacterSet(charactersIn: "/"))
    }

    /// Only these may be erased, moved or deleted. Links, form widgets and popups never are.
    static func isEditable(_ a: PDFAnnotation) -> Bool { editableTypes.contains(subtype(a)) }

    static func isMarkup(_ a: PDFAnnotation) -> Bool { markupTypes.contains(subtype(a)) }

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
        setColor(color, on: a)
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

    static func markup(quads: [PageQuad], type: PDFAnnotationSubtype, color: NSColor) -> PDFAnnotation? {
        let valid = quads.filter { $0.bounds.width > 0.01 || $0.bounds.height > 0.01 }
        guard let first = valid.first else { return nil }
        let bounds = valid.dropFirst().reduce(first.bounds) { $0.union($1.bounds) }
        guard bounds.width > 0.01, bounds.height > 0.01 else { return nil }
        let a = PDFAnnotation(bounds: bounds, forType: type, withProperties: nil)
        setColor(color, on: a)
        a.quadrilateralPoints = valid.flatMap { $0.toQuadPoints(relativeTo: bounds.origin) }
        return a
    }

    static func markupHit(_ a: PDFAnnotation, at p: NSPoint, tolerance: CGFloat) -> Bool {
        let quads = PageQuad.fromAnnotation(a)
        if quads.isEmpty { return a.bounds.insetBy(dx: -tolerance, dy: -tolerance).contains(p) }
        return quads.contains { $0.contains(p, tolerance: tolerance) }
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

    nonisolated static let textFontName = "Helvetica"
    nonisolated static let textFontSize: CGFloat = 12

    static func freeText(_ text: String, in rect: NSRect, color: NSColor) -> PDFAnnotation {
        let a = FreeTextAnnotation(bounds: rect, forType: .freeText, withProperties: nil)
        a.contents = text
        // A standard PDF font looks the same in every reader.
        a.font = NSFont(name: textFontName, size: textFontSize)
        a.fontColor = color
        a.color = .clear
        a.alignment = .left
        setLineWidth(0, on: a)
        // In a document loaded from data, PDFKit writes its own /DA ("/Helvetica 12 Tf …") as a
        // *name*, which MuPDF (Linux Waddle) can't parse when it regenerates the appearance. PDFKit
        // treats any value starting with "/" as a name, so put the colour operator first.
        // macOS 26 ignores this value and writes a proper string of its own instead
        // ("/Helvetica 12 Tf 0 0 1 rg"), which MuPDF reads the same way.
        setDefaultAppearance(color: color, on: a)
        return a
    }

    /// Uses the annotation's font.
    private static func setDefaultAppearance(color: NSColor, on a: PDFAnnotation) {
        let c = color.usingColorSpace(.sRGB) ?? .black
        let font = a.font.map(\.fontName) ?? textFontName
        let value = String(format: "%.3f %.3f %.3f rg /%@ %g Tf", c.redComponent, c.greenComponent, c.blueComponent,
                           font == textFontName ? "Helv" : font, fontSize(of: a))
        a.setValue(value as NSString, forAnnotationKey: .defaultAppearance)
    }

    // MARK: Editing existing annotations

    nonisolated static func color(of a: PDFAnnotation) -> NSColor {
        guard subtype(a) == "FreeText" else { return a.color }
        guard let color = a.fontColor else { return .black }
        // PDFKit returns the numbers in /DA as Generic RGB or grey. They are sRGB, so converting would shift them.
        var parts = [CGFloat](repeating: 0, count: color.numberOfComponents)
        color.getComponents(&parts)
        let isRGB = parts.count > 2                             // the last one is the alpha
        return NSColor(srgbRed: parts[0], green: parts[isRGB ? 1 : 0], blue: parts[isRGB ? 2 : 0], alpha: 1)
    }

    static func setColor(_ color: NSColor, on a: PDFAnnotation) {
        switch subtype(a) {
        case "FreeText":
            a.fontColor = color
            setDefaultAppearance(color: color, on: a)
            a.removeValue(forAnnotationKey: .appearanceDictionary)
        case "Highlight":
            a.color = color.withAlphaComponent(0.5)
        default:
            a.color = color
        }
    }

    static func fontSize(of a: PDFAnnotation) -> CGFloat { a.font?.pointSize ?? textFontSize }

    static func setFont(_ font: NSFont?, on a: PDFAnnotation) {
        let color = color(of: a)
        a.font = font
        setColor(color, on: a)
    }

    static func lineWidth(of a: PDFAnnotation) -> CGFloat { a.border?.lineWidth ?? 1 }

    static func setLineWidth(_ width: CGFloat, on a: PDFAnnotation) {
        let border = PDFBorder()
        border.lineWidth = width
        a.border = border
        for path in a.paths ?? [] { path.lineWidth = width }
    }

    /// The bounds an ink annotation needs at this line width. PDFKit clips the drawing to them.
    static func inkBounds(of a: PDFAnnotation, width: CGFloat) -> NSRect {
        (a.paths ?? []).reduce(a.bounds) { bounds, path in
            bounds.union(path.bounds.offsetBy(dx: a.bounds.minX, dy: a.bounds.minY).insetBy(dx: -width * 2, dy: -width * 2))
        }
    }

    /// Changes the bounds of an ink annotation without moving its strokes on the page.
    static func setInkBounds(_ bounds: NSRect, on a: PDFAnnotation) {
        let shift = AffineTransform(translationByX: a.bounds.minX - bounds.minX, byY: a.bounds.minY - bounds.minY)
        for path in a.paths ?? [] { path.transform(using: shift) }
        a.bounds = bounds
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
        setLineWidth(width, on: a)
        return a
    }

    /// Stroke width from the base width and the average pen pressure (0 to 1), at least half the base.
    static func penWidth(base: CGFloat, pressures: [CGFloat]) -> CGFloat {
        let avg = pressures.reduce(0, +) / CGFloat(pressures.count)
        return base * max(avg, 0.5)
    }

    /// Whether page-space point `p` is within `tolerance` of an ink stroke of `a`.
    static func inkHit(_ a: PDFAnnotation, at p: NSPoint, tolerance: CGFloat) -> Bool {
        let origin = a.bounds.origin
        let local = NSPoint(x: p.x - origin.x, y: p.y - origin.y)
        return (a.paths ?? []).contains { path in
            // Stroking a path of one point gives nothing, but other PDF tools write dots that way.
            if path.elementCount == 1 {
                return hypot(path.currentPoint.x - local.x, path.currentPoint.y - local.y) <= tolerance
            }
            return path.cgPath.copy(strokingWithWidth: tolerance * 2, lineCap: .round, lineJoin: .round, miterLimit: 0)
                .contains(local)
        }
    }
}
