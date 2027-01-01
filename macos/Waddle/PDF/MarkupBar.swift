import AppKit

/// Small floating bar shown next to a clicked highlight, underline or strike-out:
/// six basic colour swatches and a Remove button.
final class MarkupBar: NSView {
    struct Swatch {
        let name: String
        let hex: String
    }

    static let swatches: [Swatch] = [
        Swatch(name: "Yellow", hex: "#FFEB3B"),
        Swatch(name: "Green", hex: "#A5E65A"),
        Swatch(name: "Blue", hex: "#7FDBFF"),
        Swatch(name: "Pink", hex: "#FF9EC4"),
        Swatch(name: "Orange", hex: "#FFB74D"),
        Swatch(name: "Red", hex: "#E53935"),
    ]

    var onColorChosen: ((NSColor) -> Void)?
    var onRemove: (() -> Void)?

    private(set) var colorButtons: [NSButton] = []
    let removeButton = NSButton()
    private let background = NSVisualEffectView()
    private let stack = NSStackView()
    private var activeHex: String = ""

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layer?.cornerRadius = 8
        layer?.masksToBounds = false
        layer?.shadowColor = NSColor.black.cgColor
        layer?.shadowOpacity = 0.22
        layer?.shadowRadius = 6
        layer?.shadowOffset = NSSize(width: 0, height: -2)

        background.material = .popover
        background.blendingMode = .withinWindow
        background.state = .active
        background.wantsLayer = true
        background.layer?.cornerRadius = 8
        background.layer?.masksToBounds = true
        background.layer?.borderWidth = 0.5
        background.layer?.borderColor = NSColor.separatorColor.cgColor
        background.autoresizingMask = [.width, .height]
        addSubview(background)

        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = 4
        stack.edgeInsets = NSEdgeInsets(top: 4, left: 6, bottom: 4, right: 8)
        stack.translatesAutoresizingMaskIntoConstraints = false
        background.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: background.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: background.trailingAnchor),
            stack.topAnchor.constraint(equalTo: background.topAnchor),
            stack.bottomAnchor.constraint(equalTo: background.bottomAnchor),
        ])

        for (index, swatch) in Self.swatches.enumerated() {
            let button = NSButton()
            button.isBordered = false
            button.title = ""
            button.tag = index
            button.target = self
            button.action = #selector(colorClicked(_:))
            button.toolTip = swatch.name
            button.setAccessibilityLabel(swatch.name)
            button.focusRingType = .none
            button.translatesAutoresizingMaskIntoConstraints = false
            NSLayoutConstraint.activate([
                button.widthAnchor.constraint(equalToConstant: 22),
                button.heightAnchor.constraint(equalToConstant: 22),
            ])
            colorButtons.append(button)
            stack.addArrangedSubview(button)
        }

        let divider = NSBox()
        divider.boxType = .separator
        divider.translatesAutoresizingMaskIntoConstraints = false
        divider.heightAnchor.constraint(equalToConstant: 16).isActive = true
        stack.addArrangedSubview(divider)

        removeButton.bezelStyle = .accessoryBarAction
        removeButton.isBordered = false
        removeButton.image = NSImage(systemSymbolName: "trash", accessibilityDescription: "Remove")
        removeButton.imagePosition = .imageLeading
        removeButton.font = .systemFont(ofSize: 12)
        removeButton.target = self
        removeButton.action = #selector(removeClicked(_:))
        removeButton.focusRingType = .none
        stack.addArrangedSubview(removeButton)

        isHidden = true
    }

    required init?(coder: NSCoder) { fatalError() }

    // Swallow clicks on padding/background so they never bubble up to WaddlePDFView.
    override func mouseDown(with event: NSEvent) {}
    override func mouseDragged(with event: NSEvent) {}
    override func mouseUp(with event: NSEvent) {}
    override func rightMouseDown(with event: NSEvent) {}

    static func removeTitle(for subtype: String) -> String {
        switch subtype {
        case "Highlight": "Remove Highlight"
        case "Underline": "Remove Underline"
        case "StrikeOut": "Remove Strike-out"
        default: "Delete Annotation"
        }
    }

    func configure(subtype: String, color: NSColor) {
        let title = Self.removeTitle(for: subtype)
        removeButton.title = title
        removeButton.toolTip = "\(title) (Delete)"
        activeHex = color.hexString.uppercased()
        refreshSwatches()
        layoutSubtreeIfNeeded()
        frame.size = fittingSize
    }

    /// Places the bar next to `viewPoint` (16 pt above, or below if near the top edge),
    /// kept inside `containerBounds`.
    func position(around viewPoint: NSPoint, in containerBounds: NSRect) {
        layoutSubtreeIfNeeded()
        let size = fittingSize
        let room = containerBounds.insetBy(dx: 4, dy: 4)
        let away: CGFloat = 16
        var y = (viewPoint.y + away).rounded()
        if y + size.height > room.maxY {
            y = (viewPoint.y - away - size.height).rounded()
        }
        y = min(max(y, room.minY), max(room.minY, room.maxY - size.height))
        let x = min(max((viewPoint.x - size.width / 2).rounded(), room.minX),
                    max(room.minX, room.maxX - size.width))
        frame = NSRect(origin: NSPoint(x: x, y: y), size: size)
    }

    func isSwatchSelected(at index: Int) -> Bool {
        guard Self.swatches.indices.contains(index) else { return false }
        return Self.swatches[index].hex.uppercased() == activeHex
    }

    private func refreshSwatches() {
        for (index, swatch) in Self.swatches.enumerated() {
            let color = NSColor(hex: swatch.hex) ?? .yellow
            let selected = swatch.hex.uppercased() == activeHex
            colorButtons[index].image = Self.swatchImage(color: color, selected: selected)
            colorButtons[index].state = selected ? .on : .off
        }
    }

    private static func swatchImage(color: NSColor, selected: Bool) -> NSImage {
        NSImage(size: NSSize(width: 20, height: 20), flipped: false) { rect in
            let dot = rect.insetBy(dx: 3, dy: 3)
            color.setFill()
            NSBezierPath(ovalIn: dot).fill()
            NSColor.labelColor.withAlphaComponent(0.35).setStroke()
            let border = NSBezierPath(ovalIn: dot.insetBy(dx: 0.5, dy: 0.5))
            border.lineWidth = 1
            border.stroke()
            if selected {
                NSColor.controlAccentColor.setStroke()
                let ring = NSBezierPath(ovalIn: rect.insetBy(dx: 1, dy: 1))
                ring.lineWidth = 1.75
                ring.stroke()
            }
            return true
        }
    }

    @objc private func colorClicked(_ sender: NSButton) {
        guard Self.swatches.indices.contains(sender.tag),
              let color = NSColor(hex: Self.swatches[sender.tag].hex) else { return }
        onColorChosen?(color)
    }

    @objc private func removeClicked(_ sender: NSButton) {
        onRemove?()
    }
}
