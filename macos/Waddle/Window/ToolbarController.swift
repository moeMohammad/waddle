import AppKit

/// Builds the window toolbar and keeps the tool picker and colour well in sync with the view.
final class ToolbarController: NSObject, NSToolbarDelegate {
    private enum ID {
        static let zoom = NSToolbarItem.Identifier("zoom")
        static let tools = NSToolbarItem.Identifier("tools")
        static let color = NSToolbarItem.Identifier("color")
        static let present = NSToolbarItem.Identifier("present")
        static let search = NSToolbarItem.Identifier("search")
    }

    private weak var owner: DocumentWindowController?
    private var toolGroup: NSToolbarItemGroup?
    private let colorWell = NSColorWell(style: .minimal)
    let searchItem = NSSearchToolbarItem(itemIdentifier: ID.search)

    init(owner: DocumentWindowController) {
        self.owner = owner
        super.init()
        colorWell.target = self
        colorWell.action = #selector(colorChanged(_:))
        colorWell.toolTip = "Tool colour"
        searchItem.searchField.placeholderString = "Search"
        searchItem.preferredWidthForSearchField = 200
    }

    func makeToolbar() -> NSToolbar {
        let tb = NSToolbar(identifier: "WaddleToolbar")
        tb.delegate = self
        tb.displayMode = .iconOnly
        return tb
    }

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.toggleSidebar, .sidebarTrackingSeparator, ID.zoom, .flexibleSpace, ID.tools, ID.color,
         .flexibleSpace, ID.present, ID.search]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        toolbarDefaultItemIdentifiers(toolbar)
    }

    func toolbar(_ toolbar: NSToolbar, itemForItemIdentifier id: NSToolbarItem.Identifier,
                 willBeInsertedIntoToolbar flag: Bool) -> NSToolbarItem? {
        switch id {
        case ID.zoom:
            let group = NSToolbarItemGroup(
                itemIdentifier: id,
                images: [symbol("minus.magnifyingglass", "Zoom Out"), symbol("plus.magnifyingglass", "Zoom In")],
                selectionMode: .momentary, labels: ["Zoom Out", "Zoom In"],
                target: self, action: #selector(zoomClicked(_:)))
            group.label = "Zoom"
            return group
        case ID.tools:
            let tools = ToolMode.allCases
            let group = NSToolbarItemGroup(
                itemIdentifier: id, images: tools.map { symbol($0.symbolName, $0.title) }, selectionMode: .selectOne,
                labels: tools.map(\.title), target: self, action: #selector(toolClicked(_:)))
            group.label = "Tools"
            for (sub, tool) in zip(group.subitems, tools) {
                sub.toolTip = tool.key.isEmpty ? tool.title : "\(tool.title) (\(tool.key.uppercased()))"
                sub.autovalidates = false               // it would enable the tools that `update` disables
            }
            group.selectedIndex = owner?.tool.rawValue ?? ToolMode.select.rawValue
            toolGroup = group
            return group
        case ID.color:
            let item = NSToolbarItem(itemIdentifier: id)
            item.view = colorWell
            item.label = "Colour"
            item.toolTip = "Tool colour"
            return item
        case ID.present:
            let item = NSToolbarItem(itemIdentifier: id)
            item.image = symbol("play.rectangle", "Present")
            item.label = "Present"
            item.toolTip = "Present from Current Page (⌥⌘P)"
            item.action = #selector(DocumentWindowController.presentFromCurrentPage(_:))
            return item
        case ID.search:
            return searchItem
        default:
            return nil
        }
    }

    private func symbol(_ name: String, _ label: String) -> NSImage {
        NSImage(systemSymbolName: name, accessibilityDescription: label) ?? NSImage()
    }

    /// Reflects the current tool and whether annotation tools are allowed.
    func update(tool: ToolMode, commentingAllowed: Bool, selectedColor: NSColor?) {
        toolGroup?.selectedIndex = tool.rawValue
        if let group = toolGroup {
            for (sub, t) in zip(group.subitems, ToolMode.allCases) {
                sub.isEnabled = commentingAllowed || !t.editsAnnotations
            }
        }
        // With an annotation selected, the well shows and changes that annotation's colour.
        colorWell.isEnabled = tool.hasColor || selectedColor != nil
        colorWell.color = selectedColor ?? (tool.hasColor ? Preferences.color(for: tool) : .clear)
    }

    @objc private func zoomClicked(_ sender: NSToolbarItemGroup) {
        if sender.selectedIndex == 0 { owner?.zoomOutView(sender) } else { owner?.zoomInView(sender) }
    }

    @objc private func toolClicked(_ sender: NSToolbarItemGroup) {
        guard let tool = ToolMode(rawValue: sender.selectedIndex) else { return }
        owner?.setTool(tool)
    }

    @objc private func colorChanged(_ sender: NSColorWell) {
        if owner?.changeSelectedColor(sender.color) == true { return }
        guard let tool = owner?.tool, tool.hasColor else { return }
        Preferences.setColor(sender.color, for: tool)
    }
}
