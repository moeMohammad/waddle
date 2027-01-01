import AppKit
import PDFKit
import os

/// Snapshot of a FreeText annotation's editable state, so all changes during an open session
/// (text, formatting, font, size, colour, move, resize) undo and redo as one step.
struct FreeTextSnapshot: Equatable {
    var bounds: NSRect
    var richText: RichText
    var style: TextBoxStyle
    /// Preserved verbatim when a box loaded from another program was only moved/resized (or undone back to).
    var rawRC: String?
    var rawDS: String?
    var rawDA: String?
    var preserveOriginalRich: Bool
}

/// Custom FreeText annotation that renders rich text (bold, italic, underline, lists) and clean
/// multi-line text per paragraph via CoreText without emitting stray newline glyphs in MuPDF.
///
/// NOTE: PDFKit instantiates `PDFAnnotation` subclasses loaded from PDF data via a private
/// Objective-C initializer that bypasses Swift stored-property initializers, so all per-instance
/// state lives in `stateLock` keyed by `ObjectIdentifier(self)` and is removed in `deinit`.
nonisolated final class FreeTextAnnotation: PDFAnnotation {
    static let rcKey = PDFAnnotationKey(rawValue: "/RC")
    static let dsKey = PDFAnnotationKey(rawValue: "/DS")

    private struct State: Sendable {
        var useCustomDrawing: Bool = false
        var richText: RichText = RichText()
        var style: TextBoxStyle = TextBoxStyle()
        var hydratedFromPDF: Bool = false
        var originalRawRC: String?
        var originalRawDS: String?
        var originalRawDA: String?
        var hasOriginalAppearance: Bool = false
    }

    private static let stateLock = OSAllocatedUnfairLock<[ObjectIdentifier: State]>(initialState: [:])

    deinit {
        let key = ObjectIdentifier(self)
        Self.stateLock.withLock { _ = $0.removeValue(forKey: key) }
    }

    private func withState<T: Sendable>(_ body: @Sendable (inout State) -> T) -> T {
        let key = ObjectIdentifier(self)
        return Self.stateLock.withLock { dict in
            var s = dict[key] ?? State()
            let result = body(&s)
            dict[key] = s
            return result
        }
    }

    private func readState<T: Sendable>(_ body: @Sendable (State) -> T) -> T {
        let key = ObjectIdentifier(self)
        return Self.stateLock.withLock { body($0[key] ?? State()) }
    }

    var hydratedFromPDF: Bool {
        get { readState(\.hydratedFromPDF) }
        set { withState { $0.hydratedFromPDF = newValue } }
    }

    var originalRawRC: String? {
        get { readState(\.originalRawRC) }
        set { withState { $0.originalRawRC = newValue } }
    }

    var originalRawDS: String? {
        get { readState(\.originalRawDS) }
        set { withState { $0.originalRawDS = newValue } }
    }

    var originalRawDA: String? {
        get { readState(\.originalRawDA) }
        set { withState { $0.originalRawDA = newValue } }
    }

    var hasOriginalAppearance: Bool {
        get { readState(\.hasOriginalAppearance) }
        set { withState { $0.hasOriginalAppearance = newValue } }
    }

    func setCustomRendering(richText: RichText, style: TextBoxStyle, enabled: Bool = true) {
        withState {
            $0.useCustomDrawing = enabled
            $0.richText = richText
            $0.style = style
        }
    }

    var usesCustomRendering: Bool {
        readState(\.useCustomDrawing)
    }

    override func draw(with box: PDFDisplayBox, in context: CGContext) {
        let state = readState { $0 }
        if state.useCustomDrawing {
            drawBackgroundAndBorder(in: bounds, textColor: state.style.cgColor, context: context)
            state.richText.draw(in: bounds, style: state.style, context: context)
            return
        }
        if !hasAppearanceStream {
            let da = state.originalRawDA ?? (value(forAnnotationKey: .defaultAppearance) as? String)
            let parsedDA = da.map(TextBoxStyle.parseDefaultAppearance)
            let parsedDS = state.originalRawDS.map(TextBoxStyle.parseDefaultStyle)
            let font = parsedDA?.font ?? parsedDS?.font ?? .helvetica
            let size = parsedDA?.size ?? parsedDS?.size ?? 12
            let rgb = parsedDA?.color ?? parsedDS?.color ?? (0, 0, 0)
            let style = TextBoxStyle(font: font, size: size, red: rgb.0, green: rgb.1, blue: rgb.2)
            let rich = RichText.read(contents: contents ?? "", xhtml: state.originalRawRC, defaultStyle: state.originalRawDS)
            drawBackgroundAndBorder(in: bounds, textColor: style.cgColor, context: context)
            rich.draw(in: bounds, style: style, context: context)
            return
        }
        super.draw(with: box, in: context)
    }

    private func drawBackgroundAndBorder(in rect: CGRect, textColor: CGColor, context: CGContext) {
        guard rect.width > 0, rect.height > 0 else { return }
        context.saveGState()
        defer { context.restoreGState() }
        let fill = color.usingColorSpace(.sRGB) ?? color
        if fill.alphaComponent > 0 {
            context.setFillColor(fill.cgColor)
            context.fill(rect)
        }
        let lineWidth = border?.lineWidth ?? 0
        if lineWidth > 0 {
            context.setStrokeColor(textColor)
            context.setLineWidth(lineWidth)
            if let dash = border?.dashPattern as? [CGFloat], !dash.isEmpty {
                context.setLineDash(phase: 0, lengths: dash)
            }
            context.stroke(rect.insetBy(dx: lineWidth / 2, dy: lineWidth / 2))
        }
    }

    /// Installs the delegate that instantiates `FreeTextAnnotation` for loaded `/FreeText` annotations.
    @MainActor
    static func installDelegate(on document: PDFDocument) {
        if document.delegate == nil {
            document.delegate = FreeTextDocumentDelegate.shared
        }
    }

    /// Hydrates every page that has PDF annotations in `document` before any edits occur.
    /// Pages without `/Annots` in their `CGPDFDictionary` are skipped without touching `page.annotations`.
    @MainActor
    static func hydrate(document: PDFDocument) {
        guard !document.isLocked else { return }
        installDelegate(on: document)
        for i in 0..<document.pageCount {
            guard let page = document.page(at: i), pageHasFreeTextInCGPDF(page) else { continue }
            hydrate(page: page)
        }
    }

    private static func pageHasFreeTextInCGPDF(_ page: PDFPage) -> Bool {
        !rawFreeTextDictionaries(on: page).isEmpty
    }

    /// Reads raw `/RC`, `/DS`, `/DA` and `/AP` presence from `CGPDFPage` for every loaded FreeText
    /// annotation on `page`. Matches entries by geometry + contents first (falling back to order
    /// only when counts still align) so deleting or adding a sibling never mis-maps `/RC`/`/DS`/`/DA`.
    @MainActor
    static func hydrate(page: PDFPage) {
        let freeTexts = page.annotations.compactMap { $0 as? FreeTextAnnotation }
        guard freeTexts.contains(where: { !$0.hydratedFromPDF }) else { return }
        let rawEntries = rawFreeTextDictionaries(on: page)
        guard !rawEntries.isEmpty else {
            for a in freeTexts { a.hydratedFromPDF = true }
            return
        }
        var used = Set<Int>()
        // Mark entries already matched by previously hydrated annotations.
        for a in freeTexts where a.hydratedFromPDF {
            if let idx = matchRawEntry(for: a, in: rawEntries, excluding: used) { used.insert(idx) }
        }
        for (i, a) in freeTexts.enumerated() where !a.hydratedFromPDF {
            a.hydratedFromPDF = true
            let entryIndex: Int?
            if let matched = matchRawEntry(for: a, in: rawEntries, excluding: used) {
                entryIndex = matched
            } else if freeTexts.count == rawEntries.count, !used.contains(i) {
                entryIndex = i
            } else {
                entryIndex = nil
            }
            guard let idx = entryIndex else { continue }
            used.insert(idx)
            let entry = rawEntries[idx]
            a.originalRawRC = entry.rc
            a.originalRawDS = entry.ds
            a.originalRawDA = entry.da
            a.hasOriginalAppearance = entry.hasAP
            // When the loaded annotation has no /AP stream, use our CoreText renderer for both
            // rich and plain multi-line boxes (avoiding PDFKit's stray newline glyph).
            if !entry.hasAP {
                let style = AnnotationFactory.textBoxStyle(of: a)
                let rich = RichText.read(contents: a.contents ?? "", xhtml: entry.rc, defaultStyle: entry.ds)
                a.setCustomRendering(richText: rich, style: style, enabled: true)
            }
        }
    }

    @MainActor
    private static func matchRawEntry(for a: PDFAnnotation, in entries: [RawEntry], excluding used: Set<Int>) -> Int? {
        let normContents = normalizeLineEndings(a.contents ?? "")
        // Prefer exact rect + contents match.
        for (i, e) in entries.enumerated() where !used.contains(i) {
            guard rectsNear(e.rect, a.bounds), normalizeLineEndings(e.contents ?? "") == normContents else { continue }
            return i
        }
        // Fallback: rect-only match (e.g. if contents differed only by encoding).
        for (i, e) in entries.enumerated() where !used.contains(i) {
            if rectsNear(e.rect, a.bounds) { return i }
        }
        return nil
    }

    private static func rectsNear(_ a: NSRect?, _ b: NSRect) -> Bool {
        guard let a else { return false }
        return abs(a.minX - b.minX) < 1 && abs(a.minY - b.minY) < 1
            && abs(a.width - b.width) < 1 && abs(a.height - b.height) < 1
    }

    private static func normalizeLineEndings(_ s: String) -> String {
        s.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n")
    }

    struct RawEntry {
        var rect: NSRect?
        var contents: String?
        var rc: String?
        var ds: String?
        var da: String?
        var hasAP: Bool
    }

    static func rawFreeTextDictionaries(on page: PDFPage) -> [RawEntry] {
        guard let cgPage = page.pageRef, let pageDict = cgPage.dictionary else { return [] }
        var annotsArray: CGPDFArrayRef?
        guard CGPDFDictionaryGetArray(pageDict, "Annots", &annotsArray), let arr = annotsArray else { return [] }
        var result: [RawEntry] = []
        let count = CGPDFArrayGetCount(arr)
        for i in 0..<count {
            var dict: CGPDFDictionaryRef?
            guard CGPDFArrayGetDictionary(arr, i, &dict), let d = dict else { continue }
            var subtype: UnsafePointer<CChar>?
            guard CGPDFDictionaryGetName(d, "Subtype", &subtype), let subtype,
                  String(cString: subtype) == "FreeText" else { continue }
            var apDict: CGPDFDictionaryRef?
            let hasAP = CGPDFDictionaryGetDictionary(d, "AP", &apDict)
            result.append(RawEntry(
                rect: pdfRect(in: d),
                contents: pdfString(forKey: "Contents", in: d),
                rc: pdfString(forKey: "RC", in: d),
                ds: pdfString(forKey: "DS", in: d),
                da: pdfString(forKey: "DA", in: d),
                hasAP: hasAP
            ))
        }
        return result
    }

    private static func pdfString(forKey key: String, in dict: CGPDFDictionaryRef) -> String? {
        var str: CGPDFStringRef?
        guard CGPDFDictionaryGetString(dict, key, &str), let s = str,
              let cf = CGPDFStringCopyTextString(s) else { return nil }
        return cf as String
    }

    private static func pdfRect(in dict: CGPDFDictionaryRef) -> NSRect? {
        var arr: CGPDFArrayRef?
        guard CGPDFDictionaryGetArray(dict, "Rect", &arr), let arr, CGPDFArrayGetCount(arr) == 4 else { return nil }
        var vals: [CGPDFReal] = [0, 0, 0, 0]
        for i in 0..<4 {
            guard CGPDFArrayGetNumber(arr, i, &vals[i]) else { return nil }
        }
        return NSRect(x: min(vals[0], vals[2]), y: min(vals[1], vals[3]),
                      width: abs(vals[2] - vals[0]), height: abs(vals[3] - vals[1]))
    }
}

/// Instantiates `FreeTextAnnotation` for `/FreeText` annotations loaded from PDF data.
nonisolated final class FreeTextDocumentDelegate: NSObject, PDFDocumentDelegate, Sendable {
    static let shared = FreeTextDocumentDelegate()

    func `class`(forAnnotationType annotationType: String) -> AnyClass {
        if annotationType == "FreeText" || annotationType == "/FreeText" {
            return FreeTextAnnotation.self
        }
        return PDFAnnotation.self
    }
}
