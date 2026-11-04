import AppKit
import PDFKit

final class DocumentWindowController: NSWindowController, NSWindowDelegate, NSMenuItemValidation {
    private let split: DocumentSplitViewController
    private var toolbarController: ToolbarController!
    private var search: SearchController!
    private var presentation: PresentationController?
    private var presenter: PresenterWindowController?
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
        window.titlebarSeparatorStyle = .automatic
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
        pdfView.onToolChanged = { [weak self] in self?.toolChanged() }
        pdfView.onSelectionChanged = { [weak self] in self?.toolChanged() }
        split.sidebar.onExportAnnotations = { [weak self] in self?.exportAnnotations(nil) }

        if let pdf = document.pdf, pdf.isLocked {
            // Wait until the window is on screen, then ask for the password as a sheet.
            DispatchQueue.main.async { [weak self] in self?.askPassword(retry: false) }
        } else {
            showDocument()
        }
    }

    required init?(coder: NSCoder) { fatalError() }

    private func showDocument() {
        split.showDocument()
        search.pdf = waddleDocument.pdf
        toolChanged()
        updateSubtitle()
        window?.makeFirstResponder(pdfView)
        waddleDocument.watchCurrentFile()
    }

    /// NSDocument calls this whenever the URL changes, which is how Save As reaches the watcher.
    override func synchronizeWindowTitleWithDocumentName() {
        super.synchronizeWindowTitleWithDocumentName()
        waddleDocument.watchCurrentFile()
    }

    /// The file was re-read: from disk after an outside change, or by Revert to Saved.
    func documentReloaded() {
        reader.saveState()
        pdfView.selected = nil
        fileNote = ""
        showDocument()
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
        let parts = [fileNote, search?.status ?? "", reader.pageStatus].filter { !$0.isEmpty }
        window?.subtitle = parts.joined(separator: " · ")
    }

    func setTool(_ t: ToolMode) {
        pdfView.tool = t
        window?.makeFirstResponder(pdfView)
    }

    private func toolChanged() {
        let selectedColor = pdfView.commentingAllowed ? pdfView.selected.map { AnnotationFactory.color(of: $0.annotation) } : nil
        toolbarController.update(tool: pdfView.tool, commentingAllowed: pdfView.commentingAllowed,
                                 selectedColor: selectedColor)
    }

    /// Returns false when no annotation is selected.
    func changeSelectedColor(_ color: NSColor) -> Bool {
        guard pdfView.commentingAllowed, let s = pdfView.selected else { return false }
        pdfView.editor.setColor(s.annotation, color, on: s.page)
        return true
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
        pdfView.refreshZoom()
        if let page { pdfView.go(to: page) }
        split.sidebar.reloadThumbnails()
        reader.saveState()
    }

    @objc func toggleTwoPages(_ sender: Any?) {
        pdfView.twoUp.toggle()
        reader.saveState()
    }

    @objc func toggleBookmark(_ sender: Any?) {
        guard let path = waddleDocument.fileURL?.path, let i = reader.currentPageIndex else { return }
        Preferences.setBookmarks(Preferences.toggled(i, in: Preferences.bookmarks(for: path)), for: path)
        split.sidebar.reloadBookmarks()
    }

    @objc func toggleSearchMatchCase(_ sender: Any?) { search.toggleMatchCase(sender) }
    @objc func toggleSearchWholeWord(_ sender: Any?) { search.toggleWholeWord(sender) }

    @objc func exportAnnotations(_ sender: Any?) {
        guard let window, let pdf = pdfView.document else { return }
        let title = waddleDocument.displayName ?? "Document"
        let panel = NSSavePanel()
        panel.nameFieldStringValue = (title as NSString).deletingPathExtension + " annotations.md"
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
        guard presentation == nil, presenter == nil, let window, let pdf = pdfView.document, pdf.pageCount > 0,
              let page = fromStart ? pdf.page(at: 0) : (pdfView.currentPage ?? pdf.page(at: 0))
        else { return }
        let screen = PresentationController.screen(named: Preferences.presentationScreen)
            ?? window.screen ?? NSScreen.main
        guard let screen else { return }
        let p = PresentationController()
        p.onExit = { [weak self] page in
            guard let self else { return }
            self.presentation = nil
            self.presenter?.finish()
            self.presenter = nil
            self.returnFromPresenting(to: page)
        }
        p.onPageChanged = { [weak self] page in self?.presenter?.show(page: page) }
        presentation = p
        p.start(document: pdf, at: page, on: screen)
        // The presenter needs a screen the audience doesn't see.
        let others = NSScreen.screens.filter { $0 != screen }
        if Preferences.presenterView, !others.isEmpty {
            let own = others.contains { $0 == window.screen } ? window.screen : others.first
            openPresenter(pdf, at: page, screen: own, audience: p)
        }
    }

    /// Presenter view alone, as a normal window: for rehearsing, also on a single screen.
    @objc func rehearse(_ sender: Any?) {
        guard presentation == nil, presenter == nil, let pdf = pdfView.document, pdf.pageCount > 0,
              let page = pdfView.currentPage ?? pdf.page(at: 0) else { return }
        openPresenter(pdf, at: page, screen: nil, audience: nil)
    }

    private func openPresenter(_ pdf: PDFDocument, at page: PDFPage, screen: NSScreen?,
                               audience: PresentationController?) {
        let p = PresenterWindowController(document: pdf, page: page, screen: screen, audience: audience)
        p.onExit = { [weak self] page in
            guard let self else { return }
            self.presenter = nil
            if let audience {
                audience.stop()
            } else {
                self.returnFromPresenting(to: page)
            }
        }
        presenter = p
        p.start()
    }

    private func returnFromPresenting(to page: PDFPage?) {
        if let page { pdfView.go(to: page) }
        window?.makeKeyAndOrderFront(nil)
        window?.makeFirstResponder(pdfView)
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        let hasPDF = pdfView.document != nil
        switch item.action {
        case #selector(selectTool(_:)):
            let t = ToolMode(rawValue: item.tag) ?? .select
            item.state = t == pdfView.tool ? .on : .off
            // Never let a letter key equivalent eat typing in a text field.
            if window?.firstResponder is NSText { return false }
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
            return pdfView.selected != nil
        case #selector(findNext(_:)), #selector(findPrevious(_:)):
            return search.hasMatches
        case #selector(presentFromCurrentPage(_:)), #selector(presentFromStart(_:)), #selector(rehearse(_:)):
            return hasPDF && presentation == nil && presenter == nil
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
        default:
            return hasPDF
        }
    }

    // MARK: NSWindowDelegate

    func windowWillClose(_ notification: Notification) {
        presentation?.stop()
        presenter?.finish()
        search.cancel()
        reader.saveState()
        if let url = waddleDocument.fileURL { (NSApp.delegate as? AppDelegate)?.documentClosed(url) }
    }
}
