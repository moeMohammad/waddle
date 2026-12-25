import PDFKit

/// Printed page numbers ("iv", "A-3"), which can differ from a page's position in the file.
enum PageLabels {
    /// The label of the page at `index`, or nil when it is just the page's position.
    static func label(of page: PDFPage, index: Int) -> String? {
        guard let label = page.label, !label.isEmpty, label != "\(index + 1)" else { return nil }
        return label
    }

    /// What to call the page at `index`: its label, or its position if it has none.
    static func name(of page: PDFPage, index: Int) -> String { label(of: page, index: index) ?? "\(index + 1)" }

    /// A printed label wins over a position, as in other PDF readers.
    static func page(matching text: String, in doc: PDFDocument) -> PDFPage? {
        let wanted = text.trimmingCharacters(in: .whitespaces)
        guard !wanted.isEmpty else { return nil }
        for i in 0..<doc.pageCount {
            if let page = doc.page(at: i), page.label?.caseInsensitiveCompare(wanted) == .orderedSame {
                return page
            }
        }
        guard let n = Int(wanted), n >= 1, n <= doc.pageCount else { return nil }
        return doc.page(at: n - 1)
    }
}
