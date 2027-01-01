import AppKit
import PDFKit

/// Manages spatial text selection across one or more pages, with per-page `PageText` and
/// lazy scanned-page detection caching. Matches Linux `SelectionController` + `Document::textAtLocked`.
final class TextSelectionController {
    struct PagePart {
        let page: PDFPage
        let pageIndex: Int
        let quads: [PageQuad]
    }

    private struct Place {
        let page: PDFPage
        let index: Int
        var point: NSPoint
    }

    private final class CachedPage {
        let layout: PageText
        var picture: PageText?
        init(layout: PageText) { self.layout = layout }
    }

    private weak var document: PDFDocument?
    private var cache: [ObjectIdentifier: CachedPage] = [:]
    private var from: Place?
    private var to: Place?
    private var wholePages: [Int: [PageQuad]] = [:]
    private var wholePageText: String?

    private(set) var parts: [PagePart] = []

    var hasSelection: Bool { !parts.isEmpty }
    var startPage: PDFPage? { from?.page }

    func reset(document: PDFDocument?) {
        self.document = document
        cache.removeAll()
        clear()
    }

    func clear() {
        from = nil
        to = nil
        wholePages.removeAll()
        wholePageText = nil
        parts = []
    }

    func begin(page: PDFPage, at point: NSPoint) {
        clear()
        guard let doc = page.document ?? document else { return }
        document = doc
        let idx = doc.index(for: page)
        guard idx != NSNotFound else { return }
        let place = Place(page: page, index: idx, point: point)
        from = place
        to = place
    }

    func update(page: PDFPage, at point: NSPoint) {
        guard from != nil, let doc = page.document ?? document else { return }
        let idx = doc.index(for: page)
        guard idx != NSNotFound else { return }
        to = Place(page: page, index: idx, point: point)
        recompute()
    }

    func selectWord(on page: PDFPage, at point: NSPoint) {
        selectSnap(on: page, at: point, toLines: false)
    }

    func selectLine(on page: PDFPage, at point: NSPoint) {
        selectSnap(on: page, at: point, toLines: true)
    }

    private func selectSnap(on page: PDFPage, at point: NSPoint, toLines: Bool) {
        guard let doc = page.document ?? document else { return }
        document = doc
        let idx = doc.index(for: page)
        guard idx != NSNotFound else { return }
        var a = point, b = point
        textAt(page: page, point: point).snap(from: &a, to: &b, toLines: toLines)
        from = Place(page: page, index: idx, point: a)
        to = Place(page: page, index: idx, point: b)
        recompute()
    }

    func selectPage(_ page: PDFPage) {
        guard let doc = page.document ?? document else { return }
        document = doc
        let idx = doc.index(for: page)
        guard idx != NSNotFound else { return }
        clear()
        from = Place(page: page, index: idx, point: .zero)
        to = from
        let layout = cached(page).layout
        let quads = layout.allQuads()
        wholePageText = layout.allText()
        if !quads.isEmpty {
            parts = [PagePart(page: page, pageIndex: idx, quads: quads)]
        }
    }

    func text() -> String {
        guard hasSelection else { return "" }
        if let wholePageText { return wholePageText }
        var pages: [String] = []
        eachPage { page, _, a, b in
            let s = textAt(page: page, point: a ?? b).text(from: a, to: b)
            if !s.isEmpty { pages.append(s) }
        }
        return pages.joined(separator: "\n")
    }

    func textUnder(_ quads: [PageQuad], on page: PDFPage) -> String {
        cached(page).layout.textUnder(quads)
    }

    // MARK: Internals

    private func cached(_ page: PDFPage) -> CachedPage {
        let key = ObjectIdentifier(page)
        if let entry = cache[key] { return entry }
        let entry = CachedPage(layout: PageText(page: page))
        cache[key] = entry
        return entry
    }

    private func picture(for page: PDFPage) -> PageText {
        let entry = cached(page)
        if let pic = entry.picture { return pic }
        let pic = ScannedPageText.detect(on: page, excluding: entry.layout)
        entry.picture = pic
        return pic
    }

    /// Chooses embedded PDF text when near it, or scanned-page line detection on image pages / away from text.
    func textAt(page: PDFPage, point pt: NSPoint?) -> PageText {
        let near: Double = 8
        let layout = cached(page).layout
        guard let pt else {
            if layout.lineCount > 3 { return layout }
            let pic = picture(for: page)
            return (layout.isEmpty || pic.lineCount > 10) ? pic : layout
        }
        let away = layout.distanceTo(pt)
        if away <= near { return layout }
        let pic = picture(for: page)
        return (layout.isEmpty || pic.distanceTo(pt) < min(away, 2 * near)) ? pic : layout
    }

    private func eachPage(_ body: (PDFPage, Int, NSPoint?, NSPoint?) -> Void) {
        guard let from, let to, let doc = document else { return }
        if from.index == to.index {
            body(from.page, from.index, from.point, to.point)
            return
        }
        let (first, last) = from.index < to.index ? (from, to) : (to, from)
        for idx in first.index...last.index {
            guard let page = doc.page(at: idx) else { continue }
            let a: NSPoint? = idx == first.index ? first.point : nil
            let b: NSPoint? = idx == last.index ? last.point : nil
            body(page, idx, a, b)
        }
    }

    private func recompute() {
        wholePageText = nil
        var result: [PagePart] = []
        eachPage { page, idx, a, b in
            let quads: [PageQuad]
            if a != nil || b != nil {
                quads = textAt(page: page, point: a ?? b).quads(from: a, to: b)
            } else if let known = wholePages[idx] {
                quads = known
            } else {
                let q = textAt(page: page, point: nil).quads(from: nil, to: nil)
                wholePages[idx] = q
                quads = q
            }
            if !quads.isEmpty {
                result.append(PagePart(page: page, pageIndex: idx, quads: quads))
            }
        }
        parts = result
    }
}
