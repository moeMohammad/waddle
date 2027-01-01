import AppKit

/// Builds the window toolbar and keeps the tool picker, colour well, text style and text format buttons in sync.
final class ToolbarController: NSObject, NSToolbarDelegate, NSComboBoxDelegate {
    enum ID {
        static let zoom = NSToolbarItem.Identifier("zoom")
        static let tools = NSToolbarItem.Identifier("tools")
        static let color = NSToolbarItem.Identifier("color")
        static let textFont = NSToolbarItem.Identifier("textFont")
        static let textSize = NSToolbarItem.Identifier("textSize")
        static let textFormat = NSToolbarItem.Identifier("textFormat")
        static let present = NSToolbarItem.Identifier("present")
        static let search = NSToolbarItem.Identifier("search")
    }

    private static let presetSizes = [9, 10, 12, 14, 18, 24, 36]
    private static let formatSpecs: [(format: TextFormat, symbol: String, label: String, tip: String)] = [
        (.bold, "bold", "Bold", "Bold (⌘B)"),
        (.italic, "italic", "Italic", "Italic (⌘I)"),
        (.underline, "underline", "Underline", "Underline (⌘U)"),
        (.bulletedList, "list.bullet", "Bulleted List", "Bulleted List"),
        (.numberedList, "list.number", "Numbered List", "Numbered List"),
    ]

    private weak var owner: DocumentWindowController?
    private weak var toolbar: NSToolbar?
    private var toolGroup: NSToolbarItemGroup?
    let colorWell = NSColorWell(style: .minimal)
    let fontPopup = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 112, height: 24), pullsDown: false)
    let sizeCombo = NSComboBox(frame: NSRect(x: 0, y: 0, width: 78, height: 24))
    let formatControl: NSSegmentedControl
    let searchItem = NSSearchToolbarItem(itemIdentifier: ID.search)
    private var updatingControls = false

    init(owner: DocumentWindowController) {
        self.owner = owner
        let images = Self.formatSpecs.map {
            NSImage(systemSymbolName: $0.symbol, accessibilityDescription: $0.label) ?? NSImage()
        }
        formatControl = NSSegmentedControl(images: images, trackingMode: .selectAny, target: nil, action: nil)
        super.init()

        colorWell.target = self
        colorWell.action = #selector(colorChanged(_:))
        colorWell.toolTip = "Tool colour"

        fontPopup.refusesFirstResponder = true
        fontPopup.bezelStyle = .texturedRounded
        fontPopup.controlSize = .regular
        for font in TextBoxFont.allCases {
            fontPopup.addItem(withTitle: font.displayName)
            fontPopup.lastItem?.representedObject = font
        }
        fontPopup.translatesAutoresizingMaskIntoConstraints = false
        fontPopup.widthAnchor.constraint(greaterThanOrEqualToConstant: 112).isActive = true
        fontPopup.target = self
        fontPopup.action = #selector(fontChanged(_:))
        fontPopup.toolTip = "Text box font"

        sizeCombo.isEditable = true
        sizeCombo.completes = false
        sizeCombo.usesDataSource = false
        sizeCombo.controlSize = .regular
        sizeCombo.alignment = .center
        sizeCombo.translatesAutoresizingMaskIntoConstraints = false
        sizeCombo.widthAnchor.constraint(equalToConstant: 78).isActive = true
        sizeCombo.addItems(withObjectValues: Self.presetSizes.map { "\($0)" })
        sizeCombo.delegate = self
        sizeCombo.target = self
        sizeCombo.action = #selector(sizeCommitted(_:))
        sizeCombo.toolTip = "Text box size (pt)"

        formatControl.refusesFirstResponder = true
        formatControl.target = self
        formatControl.action = #selector(formatClicked(_:))
        for (i, spec) in Self.formatSpecs.enumerated() {
            formatControl.setToolTip(spec.tip, forSegment: i)
            formatControl.setWidth(32, forSegment: i)
        }

        searchItem.searchField.placeholderString = "Search"
        searchItem.preferredWidthForSearchField = 200
    }

    func makeToolbar() -> NSToolbar {
        let tb = NSToolbar(identifier: "WaddleToolbar")
        tb.delegate = self
        tb.displayMode = .iconOnly
        toolbar = tb
        return tb
    }

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.toggleSidebar, .sidebarTrackingSeparator, ID.zoom, .flexibleSpace, ID.tools, ID.color,
         .flexibleSpace, ID.present, ID.search]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.toggleSidebar, .sidebarTrackingSeparator, ID.zoom, .flexibleSpace, ID.tools, ID.color,
         ID.textFont, ID.textSize, ID.textFormat, ID.present, ID.search]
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
        case ID.textFont:
            let item = NSToolbarItem(itemIdentifier: id)
            item.view = fontPopup
            item.label = "Font"
            item.toolTip = "Text box font"
            return item
        case ID.textSize:
            let item = NSToolbarItem(itemIdentifier: id)
            item.view = sizeCombo
            item.label = "Size"
            item.toolTip = "Text box size"
            return item
        case ID.textFormat:
            let item = NSToolbarItem(itemIdentifier: id)
            item.view = formatControl
            item.label = "Format"
            item.toolTip = "Text formatting"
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

    /// True when focus moved to one of the text-box toolbar controls (so the open text box stays open).
    func keepsTextBoxOpen(_ responder: NSResponder?) -> Bool {
        guard let responder else { return false }
        if responder === sizeCombo || responder === sizeCombo.currentEditor()
            || responder === fontPopup || responder === colorWell || responder === formatControl {
            return true
        }
        if let view = responder as? NSView {
            return view.isDescendant(of: sizeCombo) || view.isDescendant(of: fontPopup)
                || view.isDescendant(of: colorWell) || view.isDescendant(of: formatControl)
        }
        return false
    }

    /// Reflects the current tool, commenting permission, colour, text-box style and active rich formats.
    func update(tool: ToolMode, commentingAllowed: Bool, selectedColor: NSColor?,
                textStyle: TextBoxStyle?, showsTextFormat: Bool, activeFormats: Set<TextFormat>) {
        updatingControls = true
        defer { updatingControls = false }

        toolGroup?.selectedIndex = tool.rawValue
        if let group = toolGroup {
            for (sub, t) in zip(group.subitems, ToolMode.allCases) {
                sub.isEnabled = commentingAllowed || !t.editsAnnotations
            }
        }

        let showsTextStyle = commentingAllowed && (tool == .textBox || textStyle != nil)
        let showFormats = commentingAllowed && showsTextFormat
        setToolbarItem(ID.textFont, visible: showsTextStyle, after: ID.color)
        setToolbarItem(ID.textSize, visible: showsTextStyle, after: ID.textFont)
        setToolbarItem(ID.textFormat, visible: showFormats, after: ID.textSize)

        if let style = textStyle {
            if let idx = TextBoxFont.allCases.firstIndex(of: style.font) {
                fontPopup.selectItem(at: idx)
            }
            let sizeText = formatSize(style.size)
            if sizeCombo.currentEditor() == nil, sizeCombo.stringValue != sizeText {
                sizeCombo.stringValue = sizeText
            }
        }
        fontPopup.isEnabled = showsTextStyle
        sizeCombo.isEnabled = showsTextStyle

        for (i, spec) in Self.formatSpecs.enumerated() {
            formatControl.setSelected(activeFormats.contains(spec.format), forSegment: i)
        }
        formatControl.isEnabled = showFormats

        colorWell.isEnabled = commentingAllowed && (tool.hasColor || selectedColor != nil)
        colorWell.color = selectedColor ?? (tool.hasColor ? Preferences.color(for: tool) : .clear)
    }

    private func setToolbarItem(_ id: NSToolbarItem.Identifier, visible: Bool, after anchor: NSToolbarItem.Identifier) {
        guard let toolbar else { return }
        let existingIndex = toolbar.items.firstIndex { $0.itemIdentifier == id }
        if visible {
            guard existingIndex == nil else { return }
            let insertAt = toolbar.items.firstIndex { $0.itemIdentifier == anchor }.map { $0 + 1 }
                ?? toolbar.items.firstIndex { $0.itemIdentifier == ID.color }.map { $0 + 1 }
                ?? toolbar.items.count
            toolbar.insertItem(withItemIdentifier: id, at: insertAt)
        } else if let idx = existingIndex {
            toolbar.removeItem(at: idx)
        }
    }

    private func formatSize(_ size: CGFloat) -> String {
        abs(size - size.rounded()) < 0.01 ? "\(Int(size.rounded()))" : String(format: "%.1f", Double(size))
    }

    // MARK: Actions

    @objc private func zoomClicked(_ sender: NSToolbarItemGroup) {
        if sender.selectedIndex == 0 { owner?.zoomOutView(sender) } else { owner?.zoomInView(sender) }
    }

    @objc private func toolClicked(_ sender: NSToolbarItemGroup) {
        guard let tool = ToolMode(rawValue: sender.selectedIndex) else { return }
        owner?.setTool(tool)
    }

    @objc private func colorChanged(_ sender: NSColorWell) {
        guard !updatingControls else { return }
        if owner?.changeSelectedColor(sender.color) == true { return }
        guard let tool = owner?.tool, tool.hasColor else { return }
        Preferences.setColor(sender.color, for: tool)
    }

    @objc private func fontChanged(_ sender: NSPopUpButton) {
        guard !updatingControls, let font = sender.selectedItem?.representedObject as? TextBoxFont else { return }
        owner?.changeTextFont(font)
        owner?.focusTextBox()
    }

    @objc private func sizeCommitted(_ sender: NSComboBox) {
        guard !updatingControls else { return }
        applySizeFromCombo(returnFocus: false)
    }

    func comboBoxSelectionDidChange(_ notification: Notification) {
        guard !updatingControls else { return }
        let idx = sizeCombo.indexOfSelectedItem
        guard idx >= 0 && idx < Self.presetSizes.count else { return }
        let size = CGFloat(Self.presetSizes[idx])
        owner?.changeTextSize(size)
        owner?.focusTextBox()
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
        if control === sizeCombo,
           commandSelector == #selector(NSResponder.insertNewline(_:)) {
            applySizeFromCombo(returnFocus: true)
            return true
        }
        return false
    }

    private func applySizeFromCombo(returnFocus: Bool) {
        let raw = sizeCombo.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            .replacingOccurrences(of: "pt", with: "", options: .caseInsensitive)
            .trimmingCharacters(in: .whitespaces)
        guard let value = Double(raw), value > 0 else { return }
        owner?.changeTextSize(CGFloat(value))
        if returnFocus { owner?.focusTextBox() }
    }

    @objc private func formatClicked(_ sender: NSSegmentedControl) {
        guard !updatingControls else { return }
        let idx = sender.selectedSegment
        guard idx >= 0 && idx < Self.formatSpecs.count else { return }
        owner?.toggleTextBoxFormat(Self.formatSpecs[idx].format)
    }
}
