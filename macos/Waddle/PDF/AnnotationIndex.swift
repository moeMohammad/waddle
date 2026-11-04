import AppKit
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
        let quoted = isMarkup ? page.selection(for: a.bounds)?.string ?? "" : ""
        return AnnotationItem(annotation: a, page: page, pageIndex: index,
                              pageName: page.label ?? "\(index + 1)", kind: kinds[subtype] ?? subtype,
                              quoted: clean(quoted), note: clean(a.contents ?? ""))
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

    /// Speaker notes: the text of the sticky notes on a page.
    static func speakerNotes(on page: PDFPage) -> String {
        page.annotations
            .filter { AnnotationFactory.subtype($0) == "Text" }
            .compactMap { $0.contents }
            .filter { !$0.isEmpty }
            .joined(separator: "\n\n")
    }
}
