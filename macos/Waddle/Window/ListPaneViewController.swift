import AppKit

/// A simple sidebar list, used for bookmarks and annotations.
final class ListPaneViewController: NSViewController, NSTableViewDataSource, NSTableViewDelegate {
    struct Row {
        let title: String
        let detail: String
    }

    private let tableView = NSTableView()
    private let emptyLabel: NSTextField
    private let removeTitle: String
    private let footerTitle: String?
    private var rows: [Row] = []

    var onSelect: ((Int) -> Void)?
    var onRemove: ((Int) -> Void)?
    var onFooter: (() -> Void)?

    init(emptyText: String, removeTitle: String, footerTitle: String? = nil) {
        emptyLabel = NSTextField(wrappingLabelWithString: emptyText)
        self.removeTitle = removeTitle
        self.footerTitle = footerTitle
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        let column = NSTableColumn(identifier: .init("row"))
        column.resizingMask = .autoresizingMask
        tableView.addTableColumn(column)
        tableView.headerView = nil
        tableView.style = .sourceList
        tableView.usesAutomaticRowHeights = true
        tableView.columnAutoresizingStyle = .uniformColumnAutoresizingStyle
        tableView.dataSource = self
        tableView.delegate = self
        tableView.target = self
        tableView.action = #selector(rowClicked(_:))
        let menu = NSMenu()
        let remove = NSMenuItem(title: removeTitle, action: #selector(removeClicked(_:)), keyEquivalent: "")
        remove.target = self
        menu.addItem(remove)
        tableView.menu = menu

        let scroll = NSScrollView()
        scroll.documentView = tableView
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false

        emptyLabel.textColor = .secondaryLabelColor
        emptyLabel.alignment = .center

        let v = NSView()
        var subviews: [NSView] = [scroll, emptyLabel]
        var bottom = v.bottomAnchor
        var constraints: [NSLayoutConstraint] = []
        if let footerTitle {
            let button = NSButton(title: footerTitle, target: self, action: #selector(footerClicked(_:)))
            button.controlSize = .small
            subviews.append(button)
            bottom = button.topAnchor
            constraints += [button.centerXAnchor.constraint(equalTo: v.centerXAnchor),
                            button.bottomAnchor.constraint(equalTo: v.bottomAnchor, constant: -8)]
        }
        for sub in subviews {
            sub.translatesAutoresizingMaskIntoConstraints = false
            v.addSubview(sub)
        }
        constraints += [
            scroll.topAnchor.constraint(equalTo: v.topAnchor),
            scroll.bottomAnchor.constraint(equalTo: bottom, constant: footerTitle == nil ? 0 : -6),
            scroll.leadingAnchor.constraint(equalTo: v.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: v.trailingAnchor),
            emptyLabel.topAnchor.constraint(equalTo: v.topAnchor, constant: 20),
            emptyLabel.leadingAnchor.constraint(equalTo: v.leadingAnchor, constant: 12),
            emptyLabel.trailingAnchor.constraint(equalTo: v.trailingAnchor, constant: -12),
        ]
        NSLayoutConstraint.activate(constraints)
        view = v
    }

    func show(_ newRows: [Row]) {
        _ = view
        rows = newRows
        emptyLabel.isHidden = !rows.isEmpty
        tableView.deselectAll(nil)
        tableView.reloadData()
    }

    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let id = NSUserInterfaceItemIdentifier("listRow")
        let cell = tableView.makeView(withIdentifier: id, owner: self) as? ListRowCell ?? {
            let c = ListRowCell()
            c.identifier = id
            return c
        }()
        cell.configure(rows[row])
        return cell
    }

    /// Also covers the arrow keys and VoiceOver, which never send the table's click action.
    func tableViewSelectionDidChange(_ notification: Notification) {
        guard tableView.selectedRow >= 0 else { return }
        onSelect?(tableView.selectedRow)
    }

    /// Clicking the row that is already selected goes there again.
    @objc private func rowClicked(_ sender: Any?) {
        guard tableView.clickedRow >= 0 else { return }
        onSelect?(tableView.clickedRow)
    }

    @objc private func removeClicked(_ sender: Any?) {
        guard tableView.clickedRow >= 0 else { return }
        onRemove?(tableView.clickedRow)
    }

    @objc private func footerClicked(_ sender: Any?) { onFooter?() }
}

private final class ListRowCell: NSTableCellView {
    private let title = NSTextField(labelWithString: "")
    private let detail = NSTextField(wrappingLabelWithString: "")

    init() {
        super.init(frame: .zero)
        title.font = .systemFont(ofSize: NSFont.smallSystemFontSize, weight: .semibold)
        title.lineBreakMode = .byTruncatingTail
        detail.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        detail.textColor = .secondaryLabelColor
        detail.maximumNumberOfLines = 3
        detail.lineBreakMode = .byTruncatingTail
        detail.cell?.truncatesLastVisibleLine = true
        for v in [title, detail] {
            v.translatesAutoresizingMaskIntoConstraints = false
            addSubview(v)
        }
        detail.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        NSLayoutConstraint.activate([
            title.topAnchor.constraint(equalTo: topAnchor, constant: 5),
            title.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 6),
            title.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -6),
            detail.topAnchor.constraint(equalTo: title.bottomAnchor, constant: 1),
            detail.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 6),
            detail.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -6),
            detail.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -5),
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    func configure(_ row: ListPaneViewController.Row) {
        title.stringValue = row.title
        detail.stringValue = row.detail
        detail.isHidden = row.detail.isEmpty
    }
}
