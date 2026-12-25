import AppKit
import PDFKit
import UniformTypeIdentifiers

final class WaddleDocument: NSDocument {
    private(set) var pdf: PDFDocument?
    /// The password that unlocked an encrypted PDF, so saving can keep the file encrypted.
    var password: String?
    private var signatureWarningShown = false
    private var printOrientationConfigured = false
    /// Degrees added to every page for viewing. The saved file keeps its own rotation.
    private(set) var viewRotation = 0
    private var watcher: FileWatcher?

    private var windowController: DocumentWindowController? {
        windowControllers.first as? DocumentWindowController
    }

    nonisolated override class var autosavesInPlace: Bool { false }
    override class var readableTypes: [String] { [UTType.pdf.identifier] }
    override class var writableTypes: [String] { [UTType.pdf.identifier] }
    override class func isNativeType(_ type: String) -> Bool { true }

    // Loaded from data, not a URL: PDFKit reads URLs lazily, and safe-save replaces the file.
    // Concurrent reading is off, so NSDocument calls this on the main thread.
    nonisolated override func read(from data: Data, ofType typeName: String) throws {
        guard let doc = PDFDocument(data: data) else {
            throw CocoaError(.fileReadCorruptFile)
        }
        nonisolated(unsafe) let loaded = doc
        MainActor.assumeIsolated {
            // On a reload, the same password and view rotation still apply.
            if loaded.isLocked, let password { loaded.unlock(withPassword: password) }
            pdf = loaded
            if !loaded.isLocked { Self.rotate(loaded, by: viewRotation) }
        }
    }

    // NSDocument passes a temporary URL here and swaps it in atomically (safe save).
    // Asynchronous saving is off, so this also runs on the main thread.
    nonisolated override func write(to url: URL, ofType typeName: String) throws {
        let ok = MainActor.assumeIsolated {
            guard let pdf else { return false }
            Self.rotate(pdf, by: -viewRotation)
            defer { Self.rotate(pdf, by: viewRotation) }
            return pdf.write(to: url, withOptions: Self.writeOptions(password: password))
        }
        guard ok else { throw CocoaError(.fileWriteUnknown) }
    }

    static func writeOptions(password: String?) -> [PDFDocumentWriteOption: Any]? {
        guard let password, !password.isEmpty else { return nil }
        return [.ownerPasswordOption: password, .userPasswordOption: password]
    }

    // MARK: View rotation

    func setViewRotation(_ degrees: Int) {
        let target = ((degrees % 360) + 360) % 360
        guard target != viewRotation, let pdf else { return }
        Self.rotate(pdf, by: target - viewRotation)
        viewRotation = target
    }

    private static func rotate(_ pdf: PDFDocument, by degrees: Int) {
        guard degrees % 360 != 0 else { return }
        for i in 0..<pdf.pageCount {
            guard let page = pdf.page(at: i) else { continue }
            page.rotation = ((page.rotation + degrees) % 360 + 360) % 360
        }
    }

    // MARK: Changes on disk

    /// Called when the window has the document's current URL, also after Save As.
    func watchCurrentFile() {
        guard let url = fileURL else { return }
        guard watcher?.url != url else { return }
        watcher?.stop()
        watcher = FileWatcher(url: url) { [weak self] in self?.fileChangedOnDisk() }
        watcher?.start()
    }

    private func fileChangedOnDisk() {
        guard let url = fileURL, let type = fileType else { return }
        let date = (try? FileManager.default.attributesOfItem(atPath: url.path))?[.modificationDate] as? Date
        guard date != fileModificationDate else { return }          // our own save
        guard !isDocumentEdited else {
            windowController?.showFileNote("Changed on disk, not reloaded: you have unsaved annotations")
            return
        }
        do {
            try revert(toContentsOf: url, ofType: type)
        } catch {
            windowController?.showFileNote("Could not reload the changed file")   // retried on the next change
        }
    }

    override func revert(toContentsOf url: URL, ofType typeName: String) throws {
        try super.revert(toContentsOf: url, ofType: typeName)
        undoManager?.removeAllActions()
        windowController?.documentReloaded()
    }

    override func close() {
        watcher?.stop()
        watcher = nil
        super.close()
    }

    // MARK: Text being typed

    /// Commits a text box or note that is still open, so it is part of what gets saved. Undo registration
    /// marks the document edited only when the event ends, which is too late for a save or close.
    func commitEditing() {
        guard let view = windowController?.pdfView else { return }
        let changed = view.hasUncommittedText
        view.endEditing()
        if changed { updateChangeCount(.changeDone) }
    }

    override func canClose(withDelegate delegate: Any, shouldClose shouldCloseSelector: Selector?,
                           contextInfo: UnsafeMutableRawPointer?) {
        commitEditing()
        super.canClose(withDelegate: delegate, shouldClose: shouldCloseSelector, contextInfo: contextInfo)
    }

    override func makeWindowControllers() {
        addWindowController(DocumentWindowController(document: self))
    }

    override func validateUserInterfaceItem(_ item: NSValidatedUserInterfaceItem) -> Bool {
        if item.action == #selector(printDocument(_:)) || item.action == #selector(runPageLayout(_:)) {
            guard let pdf else { return false }
            return !pdf.isLocked && pdf.pageCount > 0
        }
        return super.validateUserInterfaceItem(item)
    }

    override func runPageLayout(_ sender: Any?) {
        configureDefaultPrintOrientationIfNeeded()
        super.runPageLayout(sender)
    }

    override func printOperation(withSettings printSettings: [NSPrintInfo.AttributeKey: Any]) throws -> NSPrintOperation {
        commitEditing()
        guard let pdf, !pdf.isLocked, pdf.pageCount > 0 else {
            throw CocoaError(.featureUnsupported)
        }
        configureDefaultPrintOrientationIfNeeded()
        let info = (printInfo.copy() as? NSPrintInfo) ?? printInfo
        info.leftMargin = 0
        info.rightMargin = 0
        info.topMargin = 0
        info.bottomMargin = 0
        info.scalingFactor = 1
        info.horizontalPagination = .clip
        info.verticalPagination = .clip
        info.dictionary().addEntries(from: printSettings)

        let printable = printablePDF(from: pdf)
        let view = PrintView(document: printable, printInfo: info, jobTitle: displayName ?? "Document")
        let op = NSPrintOperation(view: view, printInfo: info)
        op.showsPrintPanel = true
        op.showsProgressPanel = true
        op.printPanel.options = [
            .showsCopies,
            .showsPageRange,
            .showsPaperSize,
            .showsOrientation,
            .showsPreview,
        ]
        op.printPanel.addAccessoryController(PrintAccessoryViewController(document: printable))
        return op
    }

    /// Matches the initial paper orientation to the document's first page so landscape decks
    /// preview and print upright instead of being auto-rotated 90° onto portrait paper.
    private func configureDefaultPrintOrientationIfNeeded() {
        guard !printOrientationConfigured, let pdf, !pdf.isLocked, let first = pdf.page(at: 0) else { return }
        printOrientationConfigured = true
        let box = first.bounds(for: .cropBox)
        let docRotation = ((first.rotation - viewRotation) % 180 + 180) % 180
        let landscape = docRotation == 90 ? box.height > box.width : box.width > box.height
        printInfo.orientation = landscape ? .landscape : .portrait
    }

    /// Returns a document without temporary view rotation so rotated viewing doesn't affect printing.
    private func printablePDF(from pdf: PDFDocument) -> PDFDocument {
        guard viewRotation != 0 else { return pdf }
        Self.rotate(pdf, by: -viewRotation)
        defer { Self.rotate(pdf, by: viewRotation) }
        guard let data = pdf.dataRepresentation(), let copy = PDFDocument(data: data) else { return pdf }
        return copy
    }

    // MARK: Signatures

    /// PDFKit rewrites the whole file on save, which invalidates digital signatures.
    var hasSignatureFields: Bool {
        guard let pdf else { return false }
        for i in 0..<pdf.pageCount {
            guard let page = pdf.page(at: i) else { continue }
            if page.annotations.contains(where: { $0.widgetFieldType == .signature }) { return true }
        }
        return false
    }

    override func save(_ sender: Any?) {
        commitEditing()
        super.save(sender)
    }

    override func saveAs(_ sender: Any?) {
        commitEditing()
        super.saveAs(sender)
    }

    /// Every save ends up here: the menu items and the Save button of a close, quit or update prompt.
    /// A cancelled save cancels the close or quit that asked for it.
    override func save(to url: URL, ofType typeName: String, for operation: NSDocument.SaveOperationType,
                       completionHandler: @escaping (Error?) -> Void) {
        let save = { super.save(to: url, ofType: typeName, for: operation, completionHandler: completionHandler) }
        guard !signatureWarningShown, hasSignatureFields else { save(); return }
        askAboutSignatures { [weak self] saveAnyway in
            guard saveAnyway else { completionHandler(CocoaError(.userCancelled)); return }
            self?.signatureWarningShown = true
            save()
        }
    }

    /// Shows the signature warning and reports whether to save anyway. Tests replace it.
    lazy var askAboutSignatures: (@escaping (Bool) -> Void) -> Void = { [unowned self] reply in
        guard let window = windowForSheet else { reply(true); return }
        let alert = NSAlert()
        alert.messageText = "This PDF contains signature fields"
        alert.informativeText = "Saving rewrites the whole file, so any digital signatures will no longer be valid."
        alert.addButton(withTitle: "Save Anyway")
        alert.addButton(withTitle: "Cancel")
        alert.beginSheetModal(for: window) { reply($0 == .alertFirstButtonReturn) }
    }
}
