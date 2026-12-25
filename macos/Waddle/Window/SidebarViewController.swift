import AppKit
import PDFKit

/// Thumbnails, outline, bookmarks and annotations, switched by a segmented control.
final class SidebarViewController: NSViewController {
    private enum Pane: Int { case thumbnails, outline, bookmarks, annotations }

    private unowned let pdfView: WaddlePDFView
    private unowned let document: WaddleDocument
    private let thumbnails: ThumbnailViewController
    private let outline: OutlineViewController
    private let bookmarks = ListPaneViewController(
        emptyText: "No bookmarks. Press ⌘D to bookmark the current page.", removeTitle: "Remove Bookmark")
    private let annotations = ListPaneViewController(
        emptyText: "No annotations", removeTitle: "Delete Annotation", footerTitle: "Export to Markdown…")
    private let picker = NSSegmentedControl()
    private var bookmarkedPages: [Int] = []
    private var annotationItems: [AnnotationItem] = []
    private var annotationsStale = true

    /// The Export button at the bottom of the annotation list.
    var onExportAnnotations: (() -> Void)?

    init(pdfView: WaddlePDFView, document: WaddleDocument) {
        self.pdfView = pdfView
        self.document = document
        thumbnails = ThumbnailViewController(pdfView: pdfView)
        outline = OutlineViewController(pdfView: pdfView)
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    private var panes: [NSViewController] { [thumbnails, outline, bookmarks, annotations] }

    override func loadView() {
        let v = NSView(frame: NSRect(x: 0, y: 0, width: 200, height: 600))
        let segments = [("square.grid.2x2", "Thumbnails"), ("list.bullet.indent", "Outline"),
                        ("bookmark", "Bookmarks"), ("highlighter", "Annotations")]
        picker.segmentCount = segments.count
        picker.trackingMode = .selectOne
        for (i, (symbol, title)) in segments.enumerated() {
            picker.setImage(NSImage(systemSymbolName: symbol, accessibilityDescription: title), forSegment: i)
            picker.setToolTip(title, forSegment: i)
        }
        picker.target = self
        picker.action = #selector(switchPane(_:))
        picker.selectedSegment = 0
        picker.segmentDistribution = .fillEqually
        picker.controlSize = .small
        picker.translatesAutoresizingMaskIntoConstraints = false
        v.addSubview(picker)
        NSLayoutConstraint.activate([
            picker.topAnchor.constraint(equalTo: v.safeAreaLayoutGuide.topAnchor, constant: 6),
            picker.leadingAnchor.constraint(equalTo: v.leadingAnchor, constant: 10),
            picker.trailingAnchor.constraint(equalTo: v.trailingAnchor, constant: -10),
        ])
        for pane in panes {
            addChild(pane)
            let paneView = pane.view
            paneView.isHidden = pane !== thumbnails
            paneView.translatesAutoresizingMaskIntoConstraints = false
            v.addSubview(paneView)
            NSLayoutConstraint.activate([
                paneView.topAnchor.constraint(equalTo: picker.bottomAnchor, constant: 6),
                paneView.bottomAnchor.constraint(equalTo: v.bottomAnchor),
                paneView.leadingAnchor.constraint(equalTo: v.leadingAnchor),
                paneView.trailingAnchor.constraint(equalTo: v.trailingAnchor),
            ])
        }
        view = v

        bookmarks.onSelect = { [weak self] row in self?.goToBookmark(row) }
        bookmarks.onRemove = { [weak self] row in self?.removeBookmark(row) }
        annotations.onSelect = { [weak self] row in self?.revealAnnotation(row) }
        annotations.onRemove = { [weak self] row in self?.removeAnnotation(row) }
        annotations.onFooter = { [weak self] in self?.onExportAnnotations?() }
        pdfView.onAnnotationsChanged = { [weak self] page in
            self?.thumbnails.annotationsChanged(on: page)
            self?.annotationsChanged()
        }
    }

    func reload() {
        _ = view
        thumbnails.reload()
        outline.reload()
        reloadBookmarks()
        annotationItems = []        // they'd keep the old document in memory while the list is hidden
        annotations.show([])
        annotationsChanged()
        // No table of contents: default to thumbnails.
        if !outline.hasOutline, picker.selectedSegment == Pane.outline.rawValue { picker.selectedSegment = 0 }
        switchPane(picker)
    }

    func reloadThumbnails() { thumbnails.reload() }

    @objc private func switchPane(_ sender: NSSegmentedControl) {
        for (i, pane) in panes.enumerated() { pane.view.isHidden = i != sender.selectedSegment }
        reloadAnnotationsIfNeeded()
    }

    // MARK: Bookmarks

    func reloadBookmarks() {
        guard let pdf = pdfView.document, let path = document.fileURL?.path else { return }
        bookmarkedPages = Preferences.bookmarks(for: path).filter { $0 < pdf.pageCount }
        bookmarks.show(bookmarkedPages.map { i in
            let name = pdf.page(at: i).map { PageLabels.name(of: $0, index: i) } ?? "\(i + 1)"
            return .init(title: "Page \(name)", detail: "")
        })
    }

    private func goToBookmark(_ row: Int) {
        if let page = pdfView.document?.page(at: bookmarkedPages[row]) { pdfView.go(to: page) }
    }

    private func removeBookmark(_ row: Int) {
        guard let path = document.fileURL?.path else { return }
        Preferences.setBookmarks(Preferences.toggled(bookmarkedPages[row], in: bookmarkedPages), for: path)
        reloadBookmarks()
    }

    // MARK: Annotations

    /// Listing means loading every page, so a hidden list only notes that it is out of date.
    private func annotationsChanged() {
        annotationsStale = true
        reloadAnnotationsIfNeeded()
    }

    private func reloadAnnotationsIfNeeded() {
        guard annotationsStale, !annotations.view.isHidden, let pdf = pdfView.document else { return }
        annotationsStale = false
        annotationItems = AnnotationIndex.items(in: pdf)
        annotations.show(annotationItems.map { item in
            .init(title: "\(item.kind), page \(item.pageName)",
                  detail: item.quoted.isEmpty ? item.note : item.quoted)
        })
    }

    private func revealAnnotation(_ row: Int) {
        let item = annotationItems[row]
        pdfView.reveal(item.annotation, on: item.page)
    }

    private func removeAnnotation(_ row: Int) {
        let item = annotationItems[row]
        if pdfView.selected?.annotation === item.annotation { pdfView.selected = nil }
        pdfView.editor.remove(item.annotation, from: item.page, name: "Delete")
    }
}
