import AppKit
import PDFKit

/// Search from the toolbar field: all matches highlighted, Return / ⌘G next, ⇧Return / ⇧⌘G previous.
final class SearchController: NSObject, NSSearchFieldDelegate, PDFDocumentDelegate {
    private unowned let pdfView: PDFView
    private unowned let field: NSSearchField
    var pdf: PDFDocument? {
        didSet {
            oldValue?.cancelFindString()
            NotificationCenter.default.removeObserver(self)
            // Matches keep their document, and its whole file, in memory. They also point at pages
            // that are gone. The text stays in the field, so Return searches the new document.
            clearMatches()
            searching = false
            query = ""
            if let pdf {
                NotificationCenter.default.addObserver(self, selector: #selector(didEndFind(_:)),
                                                       name: .PDFDocumentDidEndFind, object: pdf)
            }
        }
    }

    private var matches: [PDFSelection] = []
    /// One selection per page that covers all of its matches: PDFKit takes time in proportion to the
    /// square of the number of highlighted selections on screen, so one per match froze the window
    /// for many seconds when a page had a thousand of them.
    private var highlights: [PDFSelection] = []
    private var highlightRows: [ObjectIdentifier: Int] = [:]
    private var highlighted = 0             // how many of `matches` are in `highlights`
    private var current = -1
    private var searching = false
    private var finished = false
    private var query = ""
    private var highlightPending = false

    var onStatusChanged: (() -> Void)?
    var hasMatches: Bool { !matches.isEmpty }
    var matchCount: Int { matches.count }
    var isFinished: Bool { finished }

    init(pdfView: PDFView, field: NSSearchField) {
        self.pdfView = pdfView
        self.field = field
        super.init()
        field.delegate = self
        // The field sends its action while typing, after its own short pause (the debounce).
        field.target = self
        field.action = #selector(fieldChanged(_:))
        field.sendsSearchStringImmediately = false
        field.sendsWholeSearchString = false
        updateFieldMenu()
    }

    // MARK: Options

    var matchCase: Bool {
        get { Preferences.searchMatchCase }
        set { Preferences.searchMatchCase = newValue; optionsChanged() }
    }

    var wholeWord: Bool {
        get { Preferences.searchWholeWord }
        set { Preferences.searchWholeWord = newValue; optionsChanged() }
    }

    private func optionsChanged() {
        updateFieldMenu()
        if !query.isEmpty { search(query) }
    }

    /// The menu behind the magnifying glass in the search field.
    private func updateFieldMenu() {
        let menu = NSMenu()
        let items: [(String, Selector, Bool)] = [("Match Case", #selector(toggleMatchCase(_:)), matchCase),
                                                 ("Whole Words", #selector(toggleWholeWord(_:)), wholeWord)]
        for (title, action, on) in items {
            let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
            item.target = self
            item.state = on ? .on : .off
            menu.addItem(item)
        }
        (field.cell as? NSSearchFieldCell)?.searchMenuTemplate = menu
    }

    @objc func toggleMatchCase(_ sender: Any?) { matchCase.toggle() }
    @objc func toggleWholeWord(_ sender: Any?) { wholeWord.toggle() }

    /// Whether the characters on either side of a match are not part of a word.
    static func isWholeWord(_ sel: PDFSelection) -> Bool {
        guard let text = sel.string, let before = sel.copy() as? PDFSelection,
              let after = sel.copy() as? PDFSelection else { return true }
        before.extend(atStart: 1)
        after.extend(atEnd: 1)
        // Extending past the end of a line reaches into the next one, which isn't the same word.
        let lines = sel.selectionsByLine().count
        let leading = before.selectionsByLine().count > lines ? nil : before.string?.dropLast(text.count).last
        let trailing = after.selectionsByLine().count > lines ? nil : after.string?.dropFirst(text.count).first
        let inWord: (Character?) -> Bool = { $0.map { $0.isLetter || $0.isNumber } ?? false }
        return !inWord(leading) && !inWord(trailing)
    }

    /// "Match 3 of 47", "No matches", or "" when not searching.
    var status: String {
        if query.isEmpty { return "" }
        if matches.isEmpty { return finished ? "No matches" : "Searching…" }
        let n = current >= 0 ? current + 1 : 0
        return "Match \(n) of \(matches.count)\(finished ? "" : "…")"
    }

    // MARK: Field

    @objc private func fieldChanged(_ sender: NSSearchField) {
        if sender.stringValue != query { search(sender.stringValue) }
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy sel: Selector) -> Bool {
        switch sel {
        case #selector(NSResponder.insertNewline(_:)):
            if field.stringValue != query {
                search(field.stringValue)
            } else if NSApp.currentEvent?.modifierFlags.contains(.shift) == true {
                previous()
            } else {
                next()
            }
            return true
        case #selector(NSResponder.cancelOperation(_:)):
            field.stringValue = ""
            search("")
            pdfView.window?.makeFirstResponder(pdfView)
            return true
        default:
            return false
        }
    }

    // MARK: Search

    func search(_ text: String) {
        guard let pdf else { return }
        pdf.cancelFindString()
        clearMatches()
        query = text
        guard !text.isEmpty else { searching = false; onStatusChanged?(); return }
        searching = true
        pdf.delegate = self
        var options: NSString.CompareOptions = [.diacriticInsensitive]
        if !matchCase { options.insert(.caseInsensitive) }
        pdf.beginFindString(text, withOptions: options)
        onStatusChanged?()
    }

    private func clearMatches() {
        matches = []
        highlights = []
        highlightRows = [:]
        highlighted = 0
        current = -1
        finished = false
        pdfView.highlightedSelections = nil
    }

    func cancel() {
        pdf?.cancelFindString()
        searching = false
    }

    func next() { select(current + 1) }
    func previous() { select(current - 1) }

    private func select(_ i: Int) {
        guard !matches.isEmpty else { NSSound.beep(); return }
        current = (i + matches.count) % matches.count
        let m = matches[current]
        pdfView.setCurrentSelection(m, animate: true)
        pdfView.go(to: m)
        onStatusChanged?()
    }

    nonisolated func didMatchString(_ instance: PDFSelection) {
        nonisolated(unsafe) let sel = instance
        if Thread.isMainThread {
            MainActor.assumeIsolated { add(sel) }
        } else {
            DispatchQueue.main.async { self.add(sel) }
        }
    }

    private func add(_ sel: PDFSelection) {
        guard searching else { return }
        if wholeWord, !Self.isWholeWord(sel) { return }
        matches.append(sel)
        if current < 0 { select(0) }
        scheduleHighlight()
    }

    /// Redraws the highlights at most ~10×/s, so large documents stay responsive.
    private func scheduleHighlight() {
        guard !highlightPending else { return }
        highlightPending = true
        Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(100))
            guard let self else { return }
            self.highlightPending = false
            self.updateHighlights()
            self.onStatusChanged?()
        }
    }

    /// Adds the matches found since the last call to their pages' highlights, and shows them.
    private func updateHighlights() {
        guard let pdf, highlighted < matches.count else { return }
        var added: [Int: [PDFSelection]] = [:]
        for match in matches[highlighted...] {
            guard let page = match.pages.first else { continue }
            let row = highlightRows[ObjectIdentifier(page)] ?? highlights.count
            if row == highlights.count {
                highlightRows[ObjectIdentifier(page)] = row
                let highlight = PDFSelection(document: pdf)
                highlight.color = NSColor.systemYellow.withAlphaComponent(0.45)
                highlights.append(highlight)
            }
            added[row, default: []].append(match)
        }
        for (row, selections) in added { highlights[row].add(selections) }
        highlighted = matches.count
        pdfView.highlightedSelections = highlights
    }

    @objc private func didEndFind(_ note: Notification) {
        guard searching else { return }
        searching = false
        finished = true
        updateHighlights()
        onStatusChanged?()
    }
}
