import AppKit

/// UserDefaults keys and typed accessors.
enum Preferences {
    enum Key {
        static let openInTabs = "openInTabs"
        static let presentationScreen = "presentationScreen"
        static let highlightColor = "highlightColor"
        static let underlineColor = "underlineColor"
        static let strikeColor = "strikeColor"
        static let noteColor = "noteColor"
        static let penColor = "penColor"
        static let textColor = "textColor"
        static let penWidth = "penWidth"
        static let rememberLastPage = "rememberLastPage"
        static let lastPages = "lastPages"
        static let lastPagesOrder = "lastPagesOrder"
    }

    static let maxRememberedFiles = 500
    private static var defaults: UserDefaults { .standard }

    static func registerDefaults() {
        defaults.register(defaults: [
            Key.openInTabs: true,
            Key.presentationScreen: "",
            Key.highlightColor: "#FFD84D",
            Key.underlineColor: "#E5484D",
            Key.strikeColor: "#E5484D",
            Key.noteColor: "#FFCC00",
            Key.penColor: "#E5484D",
            Key.textColor: "#000000",
            Key.penWidth: 2.0,
            Key.rememberLastPage: true,
        ])
    }

    static var openInTabs: Bool { defaults.bool(forKey: Key.openInTabs) }
    static var presentationScreen: String { defaults.string(forKey: Key.presentationScreen) ?? "" }
    static var rememberLastPage: Bool { defaults.bool(forKey: Key.rememberLastPage) }

    static var penWidth: CGFloat {
        let w = defaults.double(forKey: Key.penWidth)
        return w > 0 ? CGFloat(w) : 2
    }

    static func colorKey(for tool: ToolMode) -> String? {
        switch tool {
        case .highlight: Key.highlightColor
        case .underline: Key.underlineColor
        case .strikeOut: Key.strikeColor
        case .note: Key.noteColor
        case .textBox: Key.textColor
        case .pen: Key.penColor
        case .select, .eraser: nil
        }
    }

    static func color(for tool: ToolMode) -> NSColor {
        guard let key = colorKey(for: tool), let hex = defaults.string(forKey: key),
              let c = NSColor(hex: hex) else { return .black }
        return c
    }

    static func setColor(_ color: NSColor, for tool: ToolMode) {
        guard let key = colorKey(for: tool) else { return }
        defaults.set(color.hexString, forKey: key)
    }

    // MARK: Last page per file

    static func lastPage(for path: String) -> Int? {
        guard rememberLastPage else { return nil }
        return (defaults.dictionary(forKey: Key.lastPages) as? [String: Int])?[path]
    }

    static func setLastPage(_ page: Int, for path: String) {
        guard rememberLastPage else { return }
        var pages = defaults.dictionary(forKey: Key.lastPages) as? [String: Int] ?? [:]
        var order = defaults.stringArray(forKey: Key.lastPagesOrder) ?? []
        pages[path] = page
        order.removeAll { $0 == path }
        order.append(path)
        while order.count > maxRememberedFiles {
            pages.removeValue(forKey: order.removeFirst())
        }
        defaults.set(pages, forKey: Key.lastPages)
        defaults.set(order, forKey: Key.lastPagesOrder)
    }
}

extension NSColor {
    convenience init?(hex: String) {
        var s = hex.trimmingCharacters(in: .whitespaces)
        if s.hasPrefix("#") { s.removeFirst() }
        guard s.count == 6, let v = UInt32(s, radix: 16) else { return nil }
        self.init(srgbRed: CGFloat((v >> 16) & 0xFF) / 255,
                  green: CGFloat((v >> 8) & 0xFF) / 255,
                  blue: CGFloat(v & 0xFF) / 255, alpha: 1)
    }

    var hexString: String {
        let c = usingColorSpace(.sRGB) ?? .black
        let r = Int((c.redComponent * 255).rounded())
        let g = Int((c.greenComponent * 255).rounded())
        let b = Int((c.blueComponent * 255).rounded())
        return String(format: "#%02X%02X%02X", r, g, b)
    }
}
