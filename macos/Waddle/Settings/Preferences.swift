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
        static let textFont = "textFont"
        static let textFontSize = "textFontSize"
        static let penWidth = "penWidth"
        static let rememberLastPage = "rememberLastPage"
        static let restoreSession = "restoreSession"
        static let sessionPaths = "sessionPaths"
        static let sessionActiveIndex = "sessionActiveIndex"
        static let wheelSpeedPercent = "wheelSpeedPercent"
        static let lastPages = "lastPages"
        static let fileStates = "fileStates"
        static let fileStatesOrder = "fileStatesOrder"
        static let bookmarks = "bookmarks"
        static let darkPages = "darkPages"
        static let searchMatchCase = "searchMatchCase"
        static let searchWholeWord = "searchWholeWord"
        static let checkForUpdatesAutomatically = "checkForUpdatesAutomatically"
        static let lastUpdateCheck = "lastUpdateCheck"
        static let skippedUpdateVersion = "skippedUpdateVersion"
        static let updateFailedVersion = UpdateInstaller.failedVersionKey
    }

    /// How a file was last being read.
    struct FileState: Equatable {
        var page = 0
        var zoomMode = WaddlePDFView.ZoomMode.fitWidth.rawValue
        var scale = 1.0
        var rotation = 0
        var twoUp = false

        init() {}

        init(dictionary d: [String: Any]) {
            page = d["page"] as? Int ?? 0
            zoomMode = d["zoomMode"] as? String ?? zoomMode
            scale = d["scale"] as? Double ?? 1
            rotation = d["rotation"] as? Int ?? 0
            twoUp = d["twoUp"] as? Bool ?? false
        }

        var dictionary: [String: Any] {
            ["page": page, "zoomMode": zoomMode, "scale": scale, "rotation": rotation, "twoUp": twoUp]
        }
    }

    static let maxRememberedFiles = 500
    static let minWheelSpeed = 25
    static let maxWheelSpeed = 300
    static let defaultWheelSpeed = 100
    private static var defaults: UserDefaults { .standard }

    static func registerDefaults(in defaults: UserDefaults = .standard) {
        defaults.register(defaults: [
            Key.openInTabs: true,
            Key.highlightColor: "#FFD84D",
            Key.underlineColor: "#E5484D",
            Key.strikeColor: "#E5484D",
            Key.noteColor: "#FFCC00",
            Key.penColor: "#E5484D",
            Key.textColor: "#000000",
            Key.textFont: TextBoxFont.helvetica.rawValue,
            Key.textFontSize: 12.0,
            Key.penWidth: 2.0,
            Key.rememberLastPage: true,
            Key.restoreSession: true,
            Key.wheelSpeedPercent: defaultWheelSpeed,
            Key.checkForUpdatesAutomatically: true,
        ])
    }

    static var openInTabs: Bool { defaults.bool(forKey: Key.openInTabs) }
    static var presentationScreen: String { defaults.string(forKey: Key.presentationScreen) ?? "" }
    static var rememberLastPage: Bool { defaults.bool(forKey: Key.rememberLastPage) }
    static var restoreSession: Bool { defaults.bool(forKey: Key.restoreSession) }

    static var sessionPaths: [String] { defaults.stringArray(forKey: Key.sessionPaths) ?? [] }
    static var sessionActiveIndex: Int { defaults.integer(forKey: Key.sessionActiveIndex) }

    static func saveSession(_ snapshot: SessionRestore.Snapshot, in defaults: UserDefaults = .standard) {
        let normalized = SessionRestore.normalized(paths: snapshot.paths, activeIndex: snapshot.activeIndex)
        defaults.set(normalized.paths, forKey: Key.sessionPaths)
        defaults.set(normalized.activeIndex, forKey: Key.sessionActiveIndex)
    }

    static func loadSession(from defaults: UserDefaults = .standard) -> SessionRestore.Snapshot {
        let paths = defaults.stringArray(forKey: Key.sessionPaths) ?? []
        let activeIndex = defaults.integer(forKey: Key.sessionActiveIndex)
        return SessionRestore.normalized(paths: paths, activeIndex: activeIndex)
    }

    /// Scroll speed multiplier for discrete mouse wheel notches, clamped to 25...300%.
    static var wheelSpeedPercent: Int {
        get {
            guard defaults.object(forKey: Key.wheelSpeedPercent) != nil else { return defaultWheelSpeed }
            return min(max(defaults.integer(forKey: Key.wheelSpeedPercent), minWheelSpeed), maxWheelSpeed)
        }
        set {
            defaults.set(min(max(newValue, minWheelSpeed), maxWheelSpeed), forKey: Key.wheelSpeedPercent)
        }
    }

    static var darkPages: Bool {
        get { defaults.bool(forKey: Key.darkPages) }
        set { defaults.set(newValue, forKey: Key.darkPages) }
    }

    static var searchMatchCase: Bool {
        get { defaults.bool(forKey: Key.searchMatchCase) }
        set { defaults.set(newValue, forKey: Key.searchMatchCase) }
    }

    static var searchWholeWord: Bool {
        get { defaults.bool(forKey: Key.searchWholeWord) }
        set { defaults.set(newValue, forKey: Key.searchWholeWord) }
    }

    // MARK: Updates

    static var checkForUpdatesAutomatically: Bool { defaults.bool(forKey: Key.checkForUpdatesAutomatically) }

    /// When the last update check succeeded. Failed checks don't count.
    static var lastUpdateCheck: Date? {
        get { defaults.object(forKey: Key.lastUpdateCheck) as? Date }
        set { defaults.set(newValue, forKey: Key.lastUpdateCheck) }
    }

    /// The version the user chose to skip. Automatic checks don't offer it again.
    static var skippedUpdateVersion: String? {
        get { defaults.string(forKey: Key.skippedUpdateVersion) }
        set { defaults.set(newValue, forKey: Key.skippedUpdateVersion) }
    }

    /// Set when an update couldn't replace the app: by the swap script, or by the app if the script didn't start.
    static var updateFailedVersion: String? {
        get { defaults.string(forKey: Key.updateFailedVersion) }
        set { defaults.set(newValue, forKey: Key.updateFailedVersion) }
    }

    static var penWidth: CGFloat {
        let w = defaults.double(forKey: Key.penWidth)
        return w > 0 ? CGFloat(w) : 2
    }

    static var textFont: TextBoxFont {
        get { defaults.string(forKey: Key.textFont).flatMap(TextBoxFont.init(rawValue:)) ?? .helvetica }
        set { defaults.set(newValue.rawValue, forKey: Key.textFont) }
    }

    static var textFontSize: CGFloat {
        get {
            let s = defaults.double(forKey: Key.textFontSize)
            return s >= 4 ? CGFloat(min(s, 96)) : AnnotationFactory.textFontSize
        }
        set { defaults.set(Double(min(max(newValue, 4), 96)), forKey: Key.textFontSize) }
    }

    static var textStyle: TextBoxStyle {
        TextBoxStyle(font: textFont, size: textFontSize, color: color(for: .textBox))
    }

    static func setTextStyle(_ style: TextBoxStyle) {
        textFont = style.font
        textFontSize = style.size
        setColor(style.nsColor, for: .textBox)
    }

    static func colorKey(for tool: ToolMode) -> String? {
        switch tool {
        case .highlight: Key.highlightColor
        case .underline: Key.underlineColor
        case .strikeOut: Key.strikeColor
        case .note: Key.noteColor
        case .textBox: Key.textColor
        case .pen: Key.penColor
        case .hand, .select, .eraser: nil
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

    // MARK: Per file

    static func fileState(for path: String) -> FileState? {
        guard rememberLastPage else { return nil }
        if let d = defaults.dictionary(forKey: Key.fileStates)?[path] as? [String: Any] {
            return FileState(dictionary: d)
        }
        // Older versions stored only the page.
        guard let page = (defaults.dictionary(forKey: Key.lastPages) as? [String: Int])?[path] else { return nil }
        var state = FileState()
        state.page = page
        return state
    }

    static func setFileState(_ state: FileState, for path: String) {
        guard rememberLastPage else { return }
        var states = defaults.dictionary(forKey: Key.fileStates) ?? [:]
        var order = defaults.stringArray(forKey: Key.fileStatesOrder) ?? []
        states[path] = state.dictionary
        order.removeAll { $0 == path }
        order.append(path)
        while order.count > maxRememberedFiles {
            states.removeValue(forKey: order.removeFirst())
        }
        defaults.set(states, forKey: Key.fileStates)
        defaults.set(order, forKey: Key.fileStatesOrder)
    }

    /// Sorted page indexes.
    static func bookmarks(for path: String) -> [Int] {
        (defaults.dictionary(forKey: Key.bookmarks) as? [String: [Int]])?[path] ?? []
    }

    static func setBookmarks(_ pages: [Int], for path: String) {
        var all = defaults.dictionary(forKey: Key.bookmarks) as? [String: [Int]] ?? [:]
        all[path] = pages.isEmpty ? nil : pages
        defaults.set(all, forKey: Key.bookmarks)
    }

    static func toggled(_ page: Int, in pages: [Int]) -> [Int] {
        pages.contains(page) ? pages.filter { $0 != page } : (pages + [page]).sorted()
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
