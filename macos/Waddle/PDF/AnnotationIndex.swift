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
            var pageText: PageText?
            for a in page.annotations where AnnotationFactory.isEditable(a) {
                let subtype = AnnotationFactory.subtype(a)
                let quoted: String
                if AnnotationFactory.isMarkup(a) {
                    let pt = pageText ?? {
                        let built = PageText(page: page)
                        pageText = built
                        return built
                    }()
                    quoted = pt.textUnder(PageQuad.fromAnnotation(a))
                } else {
                    quoted = ""
                }
                out.append(AnnotationItem(annotation: a, page: page, pageIndex: i,
                                          pageName: PageLabels.name(of: page, index: i),
                                          kind: kinds[subtype] ?? subtype,
                                          quoted: clean(quoted), note: clean(a.contents ?? "")))
            }
        }
        return out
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
