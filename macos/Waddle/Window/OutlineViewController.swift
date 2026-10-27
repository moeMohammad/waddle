import AppKit
import PDFKit

/// The table of contents. PDFOutline children are copied into our own nodes once,
/// because NSOutlineView needs stable item identity.
final class OutlineViewController: NSViewController, NSOutlineViewDataSource, NSOutlineViewDelegate {
    final class Node {
        let label: String
        let outline: PDFOutline
        let children: [Node]
        init(_ o: PDFOutline) {
            outline = o
            label = o.label ?? ""
            children = (0..<o.numberOfChildren).compactMap { o.child(at: $0).map(Node.init) }
        }
    }

    private unowned let pdfView: PDFView
    private let outlineView = NSOutlineView()
    private let emptyLabel = NSTextField(labelWithString: "No table of contents")
    private var roots: [Node] = []

    var hasOutline: Bool { !roots.isEmpty }

    init(pdfView: PDFView) {
        self.pdfView = pdfView
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        let column = NSTableColumn(identifier: .init("label"))
        column.resizingMask = .autoresizingMask
        outlineView.addTableColumn(column)
        outlineView.outlineTableColumn = column
        outlineView.headerView = nil
        outlineView.style = .sourceList
        outlineView.dataSource = self
        outlineView.delegate = self
        outlineView.target = self
        outlineView.action = #selector(rowClicked(_:))
        outlineView.columnAutoresizingStyle = .uniformColumnAutoresizingStyle

        let scroll = NSScrollView()
        scroll.documentView = outlineView
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.autohidesScrollers = true

        let v = NSView()
        for sub in [scroll, emptyLabel] as [NSView] {
            sub.translatesAutoresizingMaskIntoConstraints = false
            v.addSubview(sub)
        }
        emptyLabel.textColor = .secondaryLabelColor
        emptyLabel.alignment = .center
        NSLayoutConstraint.activate([
            scroll.topAnchor.constraint(equalTo: v.topAnchor),
            scroll.bottomAnchor.constraint(equalTo: v.bottomAnchor),
            scroll.leadingAnchor.constraint(equalTo: v.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: v.trailingAnchor),
            emptyLabel.centerXAnchor.constraint(equalTo: v.centerXAnchor),
            emptyLabel.topAnchor.constraint(equalTo: v.topAnchor, constant: 20),
        ])
        view = v
    }

    func reload() {
        _ = view
        if let root = pdfView.document?.outlineRoot {
            roots = Node(root).children
        } else {
            roots = []
        }
        emptyLabel.isHidden = hasOutline
        outlineView.reloadData()
    }

    func outlineView(_ outlineView: NSOutlineView, numberOfChildrenOfItem item: Any?) -> Int {
        (item as? Node)?.children.count ?? roots.count
    }

    func outlineView(_ outlineView: NSOutlineView, child index: Int, ofItem item: Any?) -> Any {
        (item as? Node)?.children[index] ?? roots[index]
    }

    func outlineView(_ outlineView: NSOutlineView, isItemExpandable item: Any) -> Bool {
        !((item as? Node)?.children.isEmpty ?? true)
    }

    func outlineView(_ outlineView: NSOutlineView, viewFor tableColumn: NSTableColumn?, item: Any) -> NSView? {
        let id = NSUserInterfaceItemIdentifier("cell")
        let cell = outlineView.makeView(withIdentifier: id, owner: self) as? NSTableCellView ?? {
            let c = NSTableCellView()
            c.identifier = id
            let tf = NSTextField(labelWithString: "")
            tf.lineBreakMode = .byTruncatingTail
            tf.translatesAutoresizingMaskIntoConstraints = false
            c.addSubview(tf)
            c.textField = tf
            NSLayoutConstraint.activate([
                tf.leadingAnchor.constraint(equalTo: c.leadingAnchor, constant: 2),
                tf.trailingAnchor.constraint(equalTo: c.trailingAnchor, constant: -2),
                tf.centerYAnchor.constraint(equalTo: c.centerYAnchor),
            ])
            return c
        }()
        let node = item as? Node
        cell.textField?.stringValue = node?.label ?? ""
        cell.toolTip = node?.label
        return cell
    }

    @objc private func rowClicked(_ sender: Any?) {
        guard let node = outlineView.item(atRow: outlineView.clickedRow) as? Node else { return }
        if let dest = node.outline.destination {
            pdfView.go(to: dest)
        } else if let action = node.outline.action {
            pdfView.perform(action)
        }
    }
}
