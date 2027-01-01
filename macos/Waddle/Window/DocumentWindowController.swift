import AppKit
import PDFKit

final class DocumentWindowController: NSWindowController, NSWindowDelegate, NSMenuItemValidation {
    private let split: DocumentSplitViewController
    private var toolbarController: ToolbarController!
    private var search: SearchController!
    private var presentation: PresentationController?
    private var fileNote = ""

    private var reader: ReaderViewController { split.reader }
    var pdfView: WaddlePDFView { split.reader.pdfView }
    var tool: ToolMode { pdfView.tool }
    /// Kept from init: `document` is only set after NSDocument adds this controller.
    private unowned let waddleDocument: WaddleDocument

    init(document: WaddleDocument) {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1100, height: 800),
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered, defer: false)
        window.tabbingIdentifier = "WaddleDocumentWindow"
        window.tabbingMode = Preferences.openInTabs ? .preferred : .automatic
        window.toolbarStyle = .unified
        window.minSize = NSSize(width: 480, height: 360)
        split = DocumentSplitViewController(document: document)
        waddleDocument = document
        super.init(window: window)
        window.delegate = self
        contentViewController = split
        window.setContentSize(NSSize(width: 1100, height: 800))
        window.center()
        window.setFrameAutosaveName("WaddleDocumentWindow")   // restores the last frame, if any

        toolbarController = ToolbarController(owner: self)
        window.toolbar = toolbarController.makeToolbar()
        search = SearchController(pdfView: pdfView, field: toolbarController.searchItem.searchField)
        search.onStatusChanged = { [weak self] in self?.updateSubtitle() }
        reader.onPageChanged = { [weak self] in self?.updateSubtitle() }
        pdfView.onSelectionChanged = { [weak self] in self?.toolChanged() }
        pdfView.keepsTextBoxOpen = { [weak self] responder in
            self?.toolbarController.keepsTextBoxOpen(responder) ?? false
        }
        split.sidebar.onExportAnnotations = { [weak self] in self?.exportAnnotations(nil) }

        if let pdf = document.pdf, pdf.isLocked {
            // Wait until the window is on screen, then ask for the password as a sheet.
            DispatchQueue.main.async { [weak self] in self?.askPassword(retry: false) }
        } else {
            showDocument()
        }
    }

    required init?(coder: NSCoder) { fatalError() }

    private func showDocument(state: Preferences.FileState? = nil) {
        split.showDocument(state: state)
        search.pdf = waddleDocument.pdf
        toolChanged()
        updateSubtitle()
        window?.makeFirstResponder(pdfView)
        waddleDocument.watchCurrentFile()
    }

    /// NSDocument calls this whenever the URL changes, which is how Save As reaches the watcher.
    override func synchronizeWindowTitleWithDocumentName() {
        super.synchronizeWindowTitleWithDocumentName()
        pdfView.documentFileURL = waddleDocument.fileURL
        waddleDocument.watchCurrentFile()
        split.sidebar.reloadBookmarks()
    }

    /// The file was re-read: from disk after an outside change, or by Revert to Saved.
    func documentReloaded() {
        let state = reader.state
        pdfView.selected = nil
        fileNote = ""
        showDocument(state: state)
    }

    func showFileNote(_ note: String) {
        fileNote = note
        updateSubtitle()
    }

    // MARK: Password

    private func askPassword(retry: Bool) {
        let doc = waddleDocument
        guard let window, let pdf = doc.pdf else { return }
        let alert = NSAlert()
        alert.messageText = "“\(doc.displayName ?? "")” is password protected"
        alert.informativeText = retry ? "The password was wrong. Try again." : "Enter the password to open it."
        let field = NSSecureTextField(frame: NSRect(x: 0, y: 0, width: 240, height: 24))
        alert.accessoryView = field
        alert.addButton(withTitle: "Open")
        alert.addButton(withTitle: "Cancel")
        alert.window.initialFirstResponder = field
        alert.beginSheetModal(for: window) { [weak self] response in
            guard let self else { return }
            if response != .alertFirstButtonReturn {
                doc.close()
            } else if pdf.unlock(withPassword: field.stringValue) {
                doc.password = field.stringValue
                self.showDocument()
            } else {
                DispatchQueue.main.async { self.askPassword(retry: true) }
            }
        }
    }

    // MARK: Status

    func saveReadingState() { reader.saveState() }

    func updateSubtitle() {
        let parts = [fileNote, search.status, reader.pageStatus].filter { !$0.isEmpty }
        window?.subtitle = parts.joined(separator: " · ")
    }

    func setTool(_ t: ToolMode) {
        pdfView.tool = t
        window?.makeFirstResponder(pdfView)
    }

    private func toolChanged() {
        let activeStyle = pdfView.commentingAllowed ? pdfView.activeTextBoxStyle : nil
        let toolbarStyle = activeStyle ?? (pdfView.tool == .textBox ? Preferences.textStyle : nil)
        let selectedColor: NSColor? = if let activeStyle {
            activeStyle.nsColor
        } else if pdfView.commentingAllowed, let s = pdfView.selected {
            AnnotationFactory.color(of: s.annotation)
        } else {
            nil
        }
        let formats = Set(TextFormat.allCases.filter { pdfView.hasTextBoxFormat($0) })
        toolbarController.update(
            tool: pdfView.tool,
            commentingAllowed: pdfView.commentingAllowed,
            selectedColor: selectedColor,
            textStyle: toolbarStyle,
            showsTextFormat: pdfView.hasOpenOrSelectedTextBox,
            activeFormats: formats
        )
    }

    private func refreshAllToolbars() {
        for case let controller as DocumentWindowController in
            NSDocumentController.shared.documents.flatMap(\.windowControllers) {
            controller.toolChanged()
        }
    }

    /// Returns false when no annotation or open text box is active.
    func changeSelectedColor(_ color: NSColor) -> Bool {
        guard pdfView.commentingAllowed else { return false }
        if pdfView.hasOpenOrSelectedTextBox {
            Preferences.setColor(color, for: .textBox)
            pdfView.applyTextBoxStyle { style in
                let updated = TextBoxStyle(font: style.font, size: style.size, color: color)
                style.red = updated.red; style.green = updated.green; style.blue = updated.blue
            }
            refreshAllToolbars()
            return true
        }
        guard let s = pdfView.selected else { return false }
        pdfView.editor.setColor(s.annotation, color, on: s.page)
        return true
    }

    func changeTextFont(_ font: TextBoxFont) {
        Preferences.textFont = font
        pdfView.applyTextBoxStyle { $0.font = font }
        refreshAllToolbars()
    }

    func changeTextSize(_ size: CGFloat) {
        let clamped = min(max(size, 4), 96)
        Preferences.textFontSize = clamped
        pdfView.applyTextBoxStyle { $0.size = clamped }
        refreshAllToolbars()
    }

    func toggleTextBoxFormat(_ format: TextFormat) {
        pdfView.toggleTextBoxFormat(format)
    }

    func focusTextBox() {
        pdfView.textBoxEditor?.focus()
    }

    // MARK: Actions

    @objc func showFind(_ sender: Any?) { toolbarController.searchItem.beginSearchInteraction() }
    @objc func findNext(_ sender: Any?) { search.next() }
    @objc func findPrevious(_ sender: Any?) { search.previous() }

    @objc func zoomActualSize(_ sender: Any?) { pdfView.zoomMode = .actualSize }
    @objc func zoomInView(_ sender: Any?) { pdfView.zoomIn(sender) }
    @objc func zoomOutView(_ sender: Any?) { pdfView.zoomOut(sender) }
    @objc func zoomFitWidth(_ sender: Any?) { pdfView.zoomMode = .fitWidth }
    @objc func zoomFitPage(_ sender: Any?) { pdfView.zoomMode = .fitPage }

    /// Edit ▸ Delete: removes the selected annotation.
    @objc func delete(_ sender: Any?) { pdfView.deleteSelectedAnnotation() }

    /// A setting of the app, like on Linux: every open document follows it.
    @objc func toggleDarkPages(_ sender: Any?) {
        let on = !pdfView.darkPages
        Preferences.darkPages = on
        for case let controller as DocumentWindowController in
            NSDocumentController.shared.documents.flatMap(\.windowControllers) {
            controller.pdfView.darkPages = on
        }
    }

    @objc func navigateBack(_ sender: Any?) { pdfView.goBack(sender) }
    @objc func navigateForward(_ sender: Any?) { pdfView.goForward(sender) }

    @objc func rotateLeft(_ sender: Any?) { rotate(by: -90) }
    @objc func rotateRight(_ sender: Any?) { rotate(by: 90) }

    private func rotate(by degrees: Int) {
        let page = pdfView.currentPage
        waddleDocument.setViewRotation(waddleDocument.viewRotation + degrees)
        pdfView.layoutDocumentView()
        pdfView.applyZoom()
        if let page { pdfView.go(to: page) }
        pdfView.textBoxEditor?.updateForLayoutChange()
        pdfView.refreshOverlay()
        split.sidebar.reloadThumbnails()
        reader.saveState()
    }

    @objc func toggleTwoPages(_ sender: Any?) {
        pdfView.twoUp.toggle()
        reader.saveState()
    }

    @objc func toggleBookmark(_ sender: Any?) {
        guard let path = waddleDocument.fileURL?.path, let i = reader.currentPageIndex else { return }
        setBookmarks(Preferences.toggled(i, in: Preferences.bookmarks(for: path)))
    }

    func setBookmarks(_ pages: [Int]) {
        guard let path = waddleDocument.fileURL?.path else { return }
        Preferences.setBookmarks(pages, for: path)
        split.sidebar.reloadBookmarks()
    }

    @objc func toggleSearchMatchCase(_ sender: Any?) { search.toggleMatchCase(sender) }
    @objc func toggleSearchWholeWord(_ sender: Any?) { search.toggleWholeWord(sender) }

    @objc func printCurrentDocument(_ sender: Any?) { waddleDocument.printDocument(sender) }
    @objc func pageSetup(_ sender: Any?) { waddleDocument.runPageLayout(sender) }

    @objc func exportAnnotations(_ sender: Any?) {
        guard let window, let pdf = pdfView.document else { return }
        waddleDocument.commitEditing()
        let title: String = waddleDocument.displayName
        let panel = NSSavePanel()
        // Not from the title, which has no ".pdf" to remove when Finder hides it.
        let name = waddleDocument.fileURL?.deletingPathExtension().lastPathComponent ?? title
        panel.nameFieldStringValue = name + " annotations.md"
        panel.beginSheetModal(for: window) { response in
            guard response == .OK, let url = panel.url else { return }
            let text = AnnotationIndex.markdown(title: title, items: AnnotationIndex.items(in: pdf))
            do {
                try text.write(to: url, atomically: true, encoding: .utf8)
            } catch {
                NSApp.presentError(error)
            }
        }
    }

    @objc func selectTool(_ sender: NSMenuItem) {
        guard let t = ToolMode(rawValue: sender.tag) else { return }
        setTool(t)
    }

    @objc func goToPagePrompt(_ sender: Any?) {
        guard let window, let pdf = pdfView.document, pdf.pageCount > 0 else { return }
        let alert = NSAlert()
        alert.messageText = "Go to Page"
        alert.informativeText = "Enter a printed page number, or a position from 1 to \(pdf.pageCount)."
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 120, height: 24))
        field.placeholderString = reader.currentPageIndex.map { "\($0 + 1)" } ?? ""
        alert.accessoryView = field
        alert.addButton(withTitle: "Go")
        alert.addButton(withTitle: "Cancel")
        alert.window.initialFirstResponder = field
        alert.beginSheetModal(for: window) { [weak self] response in
            guard response == .alertFirstButtonReturn, let self else { return }
            guard let page = PageLabels.page(matching: field.stringValue, in: pdf) else {
                NSSound.beep(); return
            }
            self.pdfView.go(to: page)
            self.window?.makeFirstResponder(self.pdfView)
        }
    }

    @objc func presentFromCurrentPage(_ sender: Any?) { present(fromStart: false) }
    @objc func presentFromStart(_ sender: Any?) { present(fromStart: true) }

    private func present(fromStart: Bool) {
        guard presentation == nil, let window, let pdf = pdfView.document,
              let page = fromStart ? pdf.page(at: 0) : (pdfView.currentPage ?? pdf.page(at: 0))
        else { return }
        let screen = PresentationController.screen(named: Preferences.presentationScreen)
            ?? window.screen ?? NSScreen.main
        guard let screen else { return }
        let p = PresentationController()
        p.onExit = { [weak self] page in
            guard let self else { return }
            self.presentation = nil
            // The tab has another document by now if the file was reloaded, maybe with fewer pages.
            if let page, let pdf = self.pdfView.document, let current = pdf.page(at: min(page, pdf.pageCount - 1)) {
                self.pdfView.go(to: current)
            }
            self.window?.makeKeyAndOrderFront(nil)
            self.window?.makeFirstResponder(self.pdfView)
        }
        presentation = p
        p.start(document: pdf, at: page, on: screen)
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        let hasPDF = pdfView.document != nil
        switch item.action {
        case #selector(selectTool(_:)):
            let t = ToolMode(rawValue: item.tag) ?? .select
            item.state = t == pdfView.tool ? .on : .off
            // Never let a letter key equivalent eat typing in a text field.
            if !t.key.isEmpty, window?.firstResponder is NSText { return false }
            return hasPDF && (pdfView.commentingAllowed || !t.editsAnnotations)
        case #selector(toggleDarkPages(_:)):
            item.state = pdfView.darkPages ? .on : .off
            return hasPDF
        case #selector(zoomFitWidth(_:)):
            item.state = pdfView.zoomMode == .fitWidth ? .on : .off
            return hasPDF
        case #selector(zoomFitPage(_:)):
            item.state = pdfView.zoomMode == .fitPage ? .on : .off
            return hasPDF
        case #selector(delete(_:)):
            return pdfView.selected != nil && pdfView.commentingAllowed
        case #selector(findNext(_:)), #selector(findPrevious(_:)):
            return search.hasMatches
        case #selector(presentFromCurrentPage(_:)), #selector(presentFromStart(_:)):
            return hasPDF && presentation == nil
        case #selector(navigateBack(_:)):
            return pdfView.canGoBack
        case #selector(navigateForward(_:)):
            return pdfView.canGoForward
        case #selector(toggleTwoPages(_:)):
            item.state = pdfView.twoUp ? .on : .off
            return hasPDF
        case #selector(toggleBookmark(_:)):
            let path = waddleDocument.fileURL?.path ?? ""
            let marked = reader.currentPageIndex.map { Preferences.bookmarks(for: path).contains($0) } ?? false
            item.title = marked ? "Remove Bookmark" : "Add Bookmark"
            return hasPDF && !path.isEmpty
        case #selector(toggleSearchMatchCase(_:)):
            item.state = search.matchCase ? .on : .off
            return true
        case #selector(toggleSearchWholeWord(_:)):
            item.state = search.wholeWord ? .on : .off
            return true
        case #selector(printCurrentDocument(_:)), #selector(pageSetup(_:)):
            return waddleDocument.canPrint
        default:
            return hasPDF
        }
    }

    // MARK: NSWindowDelegate

    /// Settings or another window may have changed the tool's colour.
    func windowDidBecomeKey(_ notification: Notification) { toolChanged() }

    func windowWillClose(_ notification: Notification) {
        presentation?.stop()
        search.cancel()
        reader.saveState()
        if let url = waddleDocument.fileURL { (NSApp.delegate as? AppDelegate)?.documentClosed(url) }
    }
}
