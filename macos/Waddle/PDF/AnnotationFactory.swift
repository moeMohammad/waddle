import AppKit
import PDFKit

/// Pure functions that build and inspect annotations. No view access, so they can be unit-tested.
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

    // MARK: FreeText & RichText

    private final class AppliedBoxMetadata {
        let da: String
        let ds: String?
        let rc: String?

        init(da: String, ds: String?, rc: String?) {
            self.da = da
            self.ds = ds
            self.rc = rc
        }
    }

    /// Authoritative `/DA`, `/DS`, `/RC` after `AnnotationFactory.apply` runs on any `PDFAnnotation`
    /// (including plain `PDFAnnotation` instances not backed by `FreeTextAnnotation`, so `rawDA/DS/RC`
    /// never fall back to a stale `CGPDFPage` dictionary after an edit).
    private static let appliedOverrides = NSMapTable<PDFAnnotation, AppliedBoxMetadata>.weakToStrongObjects()

    static let textFontName = "Helvetica"
    static let textFontSize: CGFloat = 12

    static func freeText(_ text: String, in rect: NSRect, color: NSColor) -> PDFAnnotation {
        freeText(RichText(plain: text), in: rect, style: TextBoxStyle(font: .helvetica, size: textFontSize, color: color))
    }

    static func freeText(_ richText: RichText, in rect: NSRect, style: TextBoxStyle) -> FreeTextAnnotation {
        let a = FreeTextAnnotation(bounds: rect, forType: .freeText, withProperties: nil)
        a.color = .clear
        a.alignment = .left
        setLineWidth(0, on: a)
        apply(richText: richText, style: style, to: a)
        return a
    }

    /// Writes `/Contents` (with `\n`), `/DA` (colour first, `/Helv`|`/TiRo`|`/Cour`), and either `/RC` + `/DS`
    /// (when formatted) or removes both (when plain, so stale `/RC` is never left behind).
    static func apply(richText: RichText, style: TextBoxStyle, to a: PDFAnnotation) {
        a.contents = richText.plain
        a.font = style.font.nsFont(size: style.size)
        a.fontColor = style.nsColor
        // Put the colour operator first so PDFKit never writes /DA as a PDF name.
        let da = style.defaultAppearanceString
        let ds = richText.isFormatted ? style.defaultStyleString : nil
        let rc = richText.isFormatted ? richText.xhtml(style: style) : nil
        a.setValue(da as NSString, forAnnotationKey: .defaultAppearance)
        if let ds, let rc {
            a.setValue(ds as NSString, forAnnotationKey: FreeTextAnnotation.dsKey)
            a.setValue(rc as NSString, forAnnotationKey: FreeTextAnnotation.rcKey)
        } else {
            a.removeValue(forAnnotationKey: FreeTextAnnotation.rcKey)
            a.removeValue(forAnnotationKey: FreeTextAnnotation.dsKey)
        }
        a.removeValue(forAnnotationKey: .appearanceDictionary)
        appliedOverrides.setObject(AppliedBoxMetadata(da: da, ds: ds, rc: rc), forKey: a)
        if let ft = a as? FreeTextAnnotation {
            ft.hydratedFromPDF = true
            ft.originalRawDA = da
            ft.originalRawDS = ds
            ft.originalRawRC = rc
            ft.hasOriginalAppearance = false
            ft.setCustomRendering(richText: richText, style: style, enabled: true)
        }
    }

    /// Applies a full `FreeTextSnapshot` (used by single-step undo/redo and commit).
    static func apply(snapshot: FreeTextSnapshot, to a: PDFAnnotation) {
        a.bounds = snapshot.bounds
        if snapshot.preserveOriginalRich {
            a.contents = snapshot.richText.plain
            a.font = snapshot.style.font.nsFont(size: snapshot.style.size)
            a.fontColor = snapshot.style.nsColor
            let da = snapshot.rawDA ?? snapshot.style.defaultAppearanceString
            a.setValue(da as NSString, forAnnotationKey: .defaultAppearance)
            if let ds = snapshot.rawDS {
                a.setValue(ds as NSString, forAnnotationKey: FreeTextAnnotation.dsKey)
            } else {
                a.removeValue(forAnnotationKey: FreeTextAnnotation.dsKey)
            }
            if let rc = snapshot.rawRC {
                a.setValue(rc as NSString, forAnnotationKey: FreeTextAnnotation.rcKey)
            } else {
                a.removeValue(forAnnotationKey: FreeTextAnnotation.rcKey)
            }
            a.removeValue(forAnnotationKey: .appearanceDictionary)
            appliedOverrides.setObject(AppliedBoxMetadata(da: da, ds: snapshot.rawDS, rc: snapshot.rawRC), forKey: a)
            if let ft = a as? FreeTextAnnotation {
                ft.hydratedFromPDF = true
                ft.originalRawDA = da
                ft.originalRawDS = snapshot.rawDS
                ft.originalRawRC = snapshot.rawRC
                ft.setCustomRendering(richText: snapshot.richText, style: snapshot.style, enabled: true)
            }
        } else {
            apply(richText: snapshot.richText, style: snapshot.style, to: a)
        }
    }

    static func rawRC(of a: PDFAnnotation) -> String? {
        ensureHydrated(a)
        if let ov = appliedOverrides.object(forKey: a) { return ov.rc }
        if let v = a.value(forAnnotationKey: FreeTextAnnotation.rcKey) as? String, !v.isEmpty { return v }
        if let ft = a as? FreeTextAnnotation { return ft.originalRawRC }
        return cgPDFEntry(for: a)?.rc
    }

    static func rawDS(of a: PDFAnnotation) -> String? {
        ensureHydrated(a)
        if let ov = appliedOverrides.object(forKey: a) { return ov.ds }
        if let v = a.value(forAnnotationKey: FreeTextAnnotation.dsKey) as? String, !v.isEmpty { return v }
        if let ft = a as? FreeTextAnnotation { return ft.originalRawDS }
        return cgPDFEntry(for: a)?.ds
    }

    static func rawDA(of a: PDFAnnotation) -> String? {
        ensureHydrated(a)
        if let ov = appliedOverrides.object(forKey: a) { return ov.da }
        if let ft = a as? FreeTextAnnotation, let da = ft.originalRawDA, !da.isEmpty { return da }
        if let entryDA = cgPDFEntry(for: a)?.da, !entryDA.isEmpty { return entryDA }
        return a.value(forAnnotationKey: .defaultAppearance) as? String
    }

    static func richText(of a: PDFAnnotation) -> RichText {
        RichText.read(contents: a.contents ?? "", xhtml: rawRC(of: a), defaultStyle: rawDS(of: a))
    }

    static func textBoxStyle(of a: PDFAnnotation) -> TextBoxStyle {
        let daParsed = rawDA(of: a).map(TextBoxStyle.parseDefaultAppearance)
        let dsParsed = rawDS(of: a).map(TextBoxStyle.parseDefaultStyle)
        let font = daParsed?.font ?? dsParsed?.font ?? a.font.map { TextBoxFont(pdfOrCSSName: $0.fontName) } ?? .helvetica
        let size = daParsed?.size ?? dsParsed?.size ?? a.font?.pointSize ?? textFontSize
        if let rgb = daParsed?.color ?? dsParsed?.color {
            return TextBoxStyle(font: font, size: size, red: rgb.0, green: rgb.1, blue: rgb.2)
        }
        return TextBoxStyle(font: font, size: size, color: color(of: a))
    }

    static func snapshot(of a: PDFAnnotation) -> FreeTextSnapshot {
        let rc = rawRC(of: a)
        let ds = rawDS(of: a)
        let da = rawDA(of: a)
        return FreeTextSnapshot(
            bounds: a.bounds,
            richText: richText(of: a),
            style: textBoxStyle(of: a),
            rawRC: rc,
            rawDS: ds,
            rawDA: da,
            preserveOriginalRich: rc != nil
        )
    }

    private static func ensureHydrated(_ a: PDFAnnotation) {
        if let ft = a as? FreeTextAnnotation, !ft.hydratedFromPDF, let page = ft.page {
            FreeTextAnnotation.hydrate(page: page)
        }
    }

    private static func cgPDFEntry(for a: PDFAnnotation) -> FreeTextAnnotation.RawEntry? {
        guard let page = a.page else { return nil }
        let entries = FreeTextAnnotation.rawFreeTextDictionaries(on: page)
        guard !entries.isEmpty else { return nil }
        let norm = (a.contents ?? "").replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n")
        if let exact = entries.first(where: { entry in
            guard let r = entry.rect else { return false }
            let ec = (entry.contents ?? "").replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n")
            return abs(r.minX - a.bounds.minX) < 1 && abs(r.minY - a.bounds.minY) < 1
                && abs(r.width - a.bounds.width) < 1 && abs(r.height - a.bounds.height) < 1
                && ec == norm
        }) {
            return exact
        }
        if let byRect = entries.first(where: { entry in
            guard let r = entry.rect else { return false }
            return abs(r.minX - a.bounds.minX) < 1 && abs(r.minY - a.bounds.minY) < 1
                && abs(r.width - a.bounds.width) < 1 && abs(r.height - a.bounds.height) < 1
        }) {
            return byRect
        }
        let freeTexts = page.annotations.filter { subtype($0) == "FreeText" }
        if freeTexts.count == entries.count, let idx = freeTexts.firstIndex(where: { $0 === a }) {
            return entries[idx]
        }
        return nil
    }

    // MARK: Editing existing annotations

    static func color(of a: PDFAnnotation) -> NSColor {
        guard subtype(a) == "FreeText" else { return a.color }
        if let da = rawDA(of: a), let rgb = TextBoxStyle.parseDefaultAppearance(da).color {
            return NSColor(srgbRed: rgb.0, green: rgb.1, blue: rgb.2, alpha: 1)
        }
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
            var style = textBoxStyle(of: a)
            let updated = TextBoxStyle(font: style.font, size: style.size, color: color)
            style.red = updated.red; style.green = updated.green; style.blue = updated.blue
            apply(richText: richText(of: a), style: style, to: a)
        case "Highlight":
            a.color = color.withAlphaComponent(0.5)
        default:
            a.color = color
        }
    }

    static func fontSize(of a: PDFAnnotation) -> CGFloat {
        subtype(a) == "FreeText" ? textBoxStyle(of: a).size : (a.font?.pointSize ?? textFontSize)
    }

    static func setFont(_ font: NSFont?, on a: PDFAnnotation) {
        var style = textBoxStyle(of: a)
        if let font {
            style.font = TextBoxFont(pdfOrCSSName: font.fontName)
            style.size = font.pointSize
        }
        apply(richText: richText(of: a), style: style, to: a)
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
