import PDFKit

/// One annotation as shown in the sidebar and in the Markdown export.
struct AnnotationItem {
    let annotation: PDFAnnotation
    let page: PDFPage
    let pageIndex: Int
    let pageName: String
    let kind: String
    /// The page text a markup covers; empty for other kinds.
    let quoted: String
    /// The text the user typed.
    let note: String
}

/// Lists a document's annotations. Pure functions, so they can be unit-tested.
enum AnnotationIndex {
    private static let kinds = ["Highlight": "Highlight", "Underline": "Underline", "StrikeOut": "Strike-out",
                                "Text": "Note", "FreeText": "Text box", "Ink": "Drawing"]

    static func items(in doc: PDFDocument) -> [AnnotationItem] {
        var out: [AnnotationItem] = []
        for i in 0..<doc.pageCount {
            guard let page = doc.page(at: i) else { continue }
            for a in page.annotations where AnnotationFactory.isEditable(a) {
                out.append(item(a, on: page, index: i))
            }
        }
        return out
    }

    private static func item(_ a: PDFAnnotation, on page: PDFPage, index: Int) -> AnnotationItem {
        let subtype = AnnotationFactory.subtype(a)
        let isMarkup = ["Highlight", "Underline", "StrikeOut"].contains(subtype)
        let quoted = isMarkup ? markedText(a, on: page)?.string ?? "" : ""
        return AnnotationItem(annotation: a, page: page, pageIndex: index,
                              pageName: PageLabels.name(of: page, index: index), kind: kinds[subtype] ?? subtype,
                              quoted: clean(quoted), note: clean(a.contents ?? ""))
    }

    /// The Linux and Windows apps mark several lines with one annotation that has a quad per line. Its bounds also
    /// hold text the user didn't mark, before the start of the first line and after the end of the last one.
    private static func markedText(_ a: PDFAnnotation, on page: PDFPage) -> PDFSelection? {
        let points = (a.quadrilateralPoints ?? []).map(\.pointValue)
        guard points.count > 4 else { return page.selection(for: a.bounds) }
        let first = points.prefix(4), last = points.suffix(4)
        let start = NSPoint(x: a.bounds.minX + first.map(\.x).min()!, y: a.bounds.minY + first.map(\.y).reduce(0, +) / 4)
        let end = NSPoint(x: a.bounds.minX + last.map(\.x).max()!, y: a.bounds.minY + last.map(\.y).reduce(0, +) / 4)
        return page.selection(from: start, to: end)
    }

    private static func clean(_ s: String) -> String {
        s.split(whereSeparator: \.isWhitespace).joined(separator: " ")
    }

    /// The same format as the Linux app: one section per page.
    static func markdown(title: String, items: [AnnotationItem]) -> String {
        var out = "# Annotations: \(title)\n"
        var lastPage = -1
        for item in items {
            if item.pageIndex != lastPage {
                lastPage = item.pageIndex
                out += "\n## Page \(item.pageName)\n\n"
            }
            if item.quoted.isEmpty, item.note.isEmpty {
                out += "- **\(item.kind)**\n"                         // a drawing has no text
            } else if item.quoted.isEmpty {
                out += "- **\(item.kind):** \(item.note)\n"
            } else {
                out += "- **\(item.kind):** \"\(item.quoted)\"\n"
                if !item.note.isEmpty { out += "  - Note: \(item.note)\n" }
            }
        }
        return out
    }
}
