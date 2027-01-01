import AppKit
import PDFKit

/// Page thumbnails. PDFKit's PDFThumbnailView ignores /Rotate (landscape slides from dvips show up
/// as sideways portrait pages), so this draws them with PDFPage.thumbnail, which respects it.
final class ThumbnailViewController: NSViewController, NSTableViewDataSource, NSTableViewDelegate {
    static let box = NSSize(width: 120, height: 160)
    private static let labelHeight: CGFloat = 18
    fileprivate static let padding: CGFloat = 10

    private unowned let pdfView: PDFView
    private let tableView = NSTableView()
    private let cache = NSCache<NSNumber, NSImage>()
    private var syncingSelection = false
    private var editedRows = IndexSet()

    init(pdfView: PDFView) {
        self.pdfView = pdfView
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    /// The thumbnail size for `page`: fits in `box`, with the page's rotation applied.
    static func thumbnailSize(for page: PDFPage) -> NSSize {
        var size = page.bounds(for: .cropBox).size
        if page.rotation % 180 != 0 { size = NSSize(width: size.height, height: size.width) }
        guard size.width > 0, size.height > 0 else { return box }
        let scale = min(box.width / size.width, box.height / size.height)
        return NSSize(width: (size.width * scale).rounded(), height: (size.height * scale).rounded())
    }

    override func loadView() {
        view = tableView.makeSourceListScrollView()
        tableView.backgroundColor = .clear
        tableView.intercellSpacing = .zero
        tableView.dataSource = self
        tableView.delegate = self

        NotificationCenter.default.addObserver(self, selector: #selector(pageChanged(_:)),
                                               name: .PDFViewPageChanged, object: pdfView)
    }

    func reload() {
        cache.removeAllObjects()
        tableView.reloadData()
        pageChanged(nil)
    }

    // MARK: Data

    func numberOfRows(in tableView: NSTableView) -> Int { pdfView.document?.pageCount ?? 0 }

    func tableView(_ tableView: NSTableView, heightOfRow row: Int) -> CGFloat {
        guard let page = pdfView.document?.page(at: row) else { return Self.box.height }
        return Self.thumbnailSize(for: page).height + Self.labelHeight + Self.padding * 2
    }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let id = NSUserInterfaceItemIdentifier("thumb")
        let cell = tableView.makeView(withIdentifier: id, owner: self) as? ThumbnailCell ?? {
            let c = ThumbnailCell()
            c.identifier = id
            return c
        }()
        guard let page = pdfView.document?.page(at: row) else { return cell }
        cell.configure(image: image(for: page, row: row), size: Self.thumbnailSize(for: page),
                       label: PageLabels.name(of: page, index: row))
        return cell
    }

    /// Rendered on demand, so only visible rows cost anything on big documents.
    private func image(for page: PDFPage, row: Int) -> NSImage {
        if let cached = cache.object(forKey: row as NSNumber) { return cached }
        let scale = view.window?.backingScaleFactor ?? 2
        let size = Self.thumbnailSize(for: page)
        let img = page.thumbnail(of: NSSize(width: size.width * scale, height: size.height * scale),
                                 for: .cropBox)
        img.size = size
        cache.setObject(img, forKey: row as NSNumber)
        return img
    }

    // MARK: Selection

    func tableViewSelectionDidChange(_ notification: Notification) {
        guard !syncingSelection, tableView.selectedRow >= 0,
              let page = pdfView.document?.page(at: tableView.selectedRow) else { return }
        pdfView.go(to: page)
    }

    @objc private func pageChanged(_ note: Notification?) {
        guard let doc = pdfView.document, let page = pdfView.currentPage else { return }
        let row = doc.index(for: page)
        guard row < tableView.numberOfRows, row != tableView.selectedRow else { return }
        syncingSelection = true
        tableView.selectRowIndexes([row], byExtendingSelection: false)
        tableView.scrollRowToVisible(row)
        syncingSelection = false
    }

    /// Draws the thumbnails of edited pages again, once per event: an eraser drag or a multi-line
    /// highlight changes a page many times. A row that isn't visible renders when scrolled to.
    func annotationsChanged(on page: PDFPage) {
        guard let row = pdfView.document?.index(for: page), row != NSNotFound else { return }
        if editedRows.isEmpty {
            DispatchQueue.main.async { [weak self] in self?.redrawEditedRows() }
        }
        editedRows.insert(row)
    }

    private func redrawEditedRows() {
        let rows = editedRows.filteredIndexSet { $0 < tableView.numberOfRows }
        editedRows.removeAll()
        for row in rows {
            cache.removeObject(forKey: row as NSNumber)
            // Update the existing cell's image in place instead of reloadData(forRowIndexes:),
            // which replaces the cell view and makes the thumbnail blink.
            guard let page = pdfView.document?.page(at: row),
                  let cell = tableView.view(atColumn: 0, row: row, makeIfNecessary: false) as? ThumbnailCell else {
                continue
            }
            cell.configure(image: image(for: page, row: row), size: Self.thumbnailSize(for: page),
                           label: PageLabels.name(of: page, index: row))
        }
    }
}

/// A page image with its label underneath.
private final class ThumbnailCell: NSTableCellView {
    private let image = NSImageView()
    private let label = NSTextField(labelWithString: "")
    private var width: NSLayoutConstraint!
    private var height: NSLayoutConstraint!

    init() {
        super.init(frame: .zero)
        image.imageScaling = .scaleProportionallyUpOrDown
        image.wantsLayer = true
        image.layer?.borderColor = NSColor.separatorColor.cgColor
        image.layer?.borderWidth = 0.5
        image.layer?.shadowOpacity = 0.2
        label.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        label.textColor = .secondaryLabelColor
        label.alignment = .center
        for v in [image, label] {
            v.translatesAutoresizingMaskIntoConstraints = false
            addSubview(v)
        }
        width = image.widthAnchor.constraint(equalToConstant: ThumbnailViewController.box.width)
        height = image.heightAnchor.constraint(equalToConstant: ThumbnailViewController.box.height)
        NSLayoutConstraint.activate([
            width, height,
            image.topAnchor.constraint(equalTo: topAnchor, constant: ThumbnailViewController.padding),
            image.centerXAnchor.constraint(equalTo: centerXAnchor),
            label.topAnchor.constraint(equalTo: image.bottomAnchor, constant: 2),
            label.leadingAnchor.constraint(equalTo: leadingAnchor),
            label.trailingAnchor.constraint(equalTo: trailingAnchor),
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    func configure(image img: NSImage, size: NSSize, label text: String) {
        image.image = img
        width.constant = size.width
        height.constant = size.height
        label.stringValue = text
    }
}
