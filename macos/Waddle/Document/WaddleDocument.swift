import AppKit
import PDFKit

final class WaddleDocument: NSDocument {
    private(set) var pdf: PDFDocument?
    /// The password that unlocked an encrypted PDF. A reload and a rotated print copy need it again.
    var password: String? {
        didSet {
            guard password != oldValue else { return }
            keepsProtection = nil
            aes256FEK = nil
            usesAES256Reencryption = false
        }
    }
    /// The warnings the user has answered with Save Anyway.
    private var acceptedWarnings: Set<SaveWarning> = []
    private var cipher: String?
    /// Parsed AES-256 `/Encrypt` dictionary from the opened file, used to re-encrypt PDFKit's output on save.
    private var aes256Encryption: PDFAES256Encryption?
    /// Unwrapped 32-byte File Encryption Key for `aes256Encryption`, cached once verified.
    private var aes256FEK: Data?
    /// True when `write(to:ofType:)` should re-encrypt PDFKit's output with `PDFClassicReencryptor`.
    private var usesAES256Reencryption = false
    /// Nil until the first save after reading the file.
    private var keepsProtection: Bool?
    private var printOrientationConfigured = false
    /// Degrees added to every page for viewing. The saved file keeps its own rotation.
    private(set) var viewRotation = 0
    private var watcher: FileWatcher?
    /// Each document keeps its own copy instead of NSDocument's default NSPrintInfo.shared,
    /// and changing Page Setup does not mark the PDF edited (print setup isn't saved in the file).
    private var documentPrintInfo = NSPrintInfo.shared.copy() as! NSPrintInfo

    override var printInfo: NSPrintInfo {
        get { documentPrintInfo }
        set { documentPrintInfo = newValue.copy() as! NSPrintInfo }
    }

    private var windowController: DocumentWindowController? {
        windowControllers.first as? DocumentWindowController
    }

    nonisolated override class var autosavesInPlace: Bool { false }

    // Loaded from data, not a URL: PDFKit reads URLs lazily, and safe-save replaces the file.
    // Concurrent reading is off, so NSDocument calls this on the main thread.
    nonisolated override func read(from data: Data, ofType typeName: String) throws {
        guard let doc = PDFDocument(data: data) else {
            throw CocoaError(.fileReadCorruptFile)
        }
        let parsedAES256 = doc.isEncrypted ? PDFAES256Crypto.parseEncryption(from: data) : nil
        nonisolated(unsafe) let loaded = doc
        MainActor.assumeIsolated {
            FreeTextAnnotation.installDelegate(on: loaded)
            // On a reload, the same password and view rotation still apply.
            if loaded.isLocked, let password { loaded.unlock(withPassword: password) }
            pdf = loaded
            cipher = loaded.isEncrypted ? Self.cipher(in: data) : nil
            aes256Encryption = parsedAES256
            aes256FEK = nil
            usesAES256Reencryption = false
            keepsProtection = nil
            acceptedWarnings.remove(.protection)
            if !loaded.isLocked {
                FreeTextAnnotation.hydrate(document: loaded)
                Self.rotate(loaded, by: viewRotation)
            }
        }
    }

    // NSDocument passes a temporary URL here and swaps it in atomically (safe save).
    // Asynchronous saving is off, so this also runs on the main thread.
    nonisolated override func write(to url: URL, ofType typeName: String) throws {
        let result: Data?? = MainActor.assumeIsolated {
            guard let pdf else { return nil }
            Self.rotate(pdf, by: -viewRotation)
            defer { Self.rotate(pdf, by: viewRotation) }
            let keeps = savingKeepsProtection
            if usesAES256Reencryption, let enc = aes256Encryption, let fek = aes256FEK {
                guard let raw = pdf.dataRepresentation() else { return nil }
                let patched = PDFFreeTextPatcher.patch(pdfKitData: raw, for: pdf)
                guard let encrypted = PDFClassicReencryptor.reencrypt(
                    pdfKitData: patched, encryption: enc, fileEncryptionKey: fek, unlockPassword: password ?? ""
                ) else { return nil }
                return .some(encrypted)
            }
            if !pdf.isEncrypted, PDFFreeTextPatcher.hasFreeText(in: pdf),
               let patched = PDFFreeTextPatcher.dataRepresentation(of: pdf) {
                return .some(patched)
            }
            return pdf.write(to: url, withOptions: keeps ? nil : replacementProtection) ? .some(nil) : nil
        }
        guard let written = result else { throw CocoaError(.fileWriteUnknown) }
        if let data = written {
            try data.write(to: url)
        }
    }

    // MARK: Encryption

    /// Without password options, PDFKit writes the file's own encryption again for RC4 and AES-128.
    /// For password-locked AES-256 (V=5, R=5/6) files PDFKit drops or downgrades the encryption, so Waddle
    /// unwraps the original File Encryption Key and re-encrypts PDFKit's output with the original `/Encrypt`
    /// dictionary verbatim. Exotic V=5 variants that can't be re-encrypted fall back to the warning + 128-bit path.
    private var savingKeepsProtection: Bool {
        if let keepsProtection { return keepsProtection }
        guard let pdf, pdf.isEncrypted else { return true }
        var keeps = false
        var useReencrypt = false
        if let data = pdf.dataRepresentation() {
            if Self.savedDataKeepsProtection(data, matching: pdf, password: password, cipher: cipher) {
                keeps = true
            } else if let enc = aes256Encryption,
                      let fek = PDFAES256Crypto.unwrapFileEncryptionKey(password: password ?? "", encryption: enc),
                      let reencrypted = PDFClassicReencryptor.reencrypt(
                          pdfKitData: data, encryption: enc, fileEncryptionKey: fek, unlockPassword: password ?? ""
                      ),
                      Self.savedDataKeepsProtection(reencrypted, matching: pdf, password: password, cipher: cipher) {
                aes256FEK = fek
                useReencrypt = true
                keeps = true
            }
        }
        usesAES256Reencryption = useReencrypt
        keepsProtection = keeps
        return keeps
    }

    private static func savedDataKeepsProtection(_ data: Data, matching pdf: PDFDocument,
                                                 password: String?, cipher: String?) -> Bool {
        guard let saved = PDFDocument(data: data) else { return false }
        var keeps = saved.isEncrypted && saved.isLocked == (password != nil) && Self.cipher(in: data) == cipher
        if let password { saved.unlock(withPassword: password) }
        keeps = keeps && saved.permissionsStatus == pdf.permissionsStatus
            && saved.accessPermissions == pdf.accessPermissions
        return keeps
    }

    /// The closest PDFKit can get when it can't keep the protection: the password that was typed, with the rights it
    /// gave. PDFKit only writes 128-bit RC4 here, and the file's other password is not known.
    private var replacementProtection: [PDFDocumentWriteOption: Any] {
        guard let pdf, pdf.permissionsStatus != .owner else {
            return [.ownerPasswordOption: password ?? "", .userPasswordOption: password ?? ""]
        }
        // The owner password must differ from the user password, or that one would lift the restrictions.
        var options: [PDFDocumentWriteOption: Any] = [.ownerPasswordOption: UUID().uuidString,
                                                      .accessPermissionsOption: pdf.accessPermissions.rawValue]
        options[.userPasswordOption] = password
        return options
    }

    /// The AES version an encrypted file names; RC4 files name none. PDFKit has no API for it.
    private static func cipher(in data: Data) -> String? {
        ["/AESV3", "/AESV2"].first { data.range(of: Data($0.utf8)) != nil }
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
        guard !isDocumentEdited, windowController?.pdfView.hasUncommittedText != true else {
            windowController?.showFileNote("Changed on disk, not reloaded: you have unsaved annotations")
            return
        }
        windowController?.pdfView.endEditing()      // an editor without changes would stay open on the old document
        do {
            try revert(toContentsOf: url, ofType: type)
        } catch {
            windowController?.showFileNote("Could not reload the changed file")   // retried on the next change
        }
    }

    override func revert(toContentsOf url: URL, ofType typeName: String) throws {
        try super.revert(toContentsOf: url, ofType: typeName)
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
        // An open undo group means that something was committed in this same event: the close button
        // closes a note's popover first.
        let changed = view.hasUncommittedText || (undoManager?.groupingLevel ?? 0) > 0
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

    var canPrint: Bool {
        guard let pdf else { return false }
        return !pdf.isLocked && pdf.pageCount > 0
    }

    override func runPageLayout(_ sender: Any?) {
        configureDefaultPrintOrientationIfNeeded()
        super.runPageLayout(sender)
    }

    override func printOperation(withSettings printSettings: [NSPrintInfo.AttributeKey: Any]) throws -> NSPrintOperation {
        commitEditing()
        guard let pdf, canPrint else {
            throw CocoaError(.featureUnsupported)
        }
        configureDefaultPrintOrientationIfNeeded()
        let info = printInfo.copy() as! NSPrintInfo
        info.leftMargin = 0
        info.rightMargin = 0
        info.topMargin = 0
        info.bottomMargin = 0
        // Page Setup's Scale. PrintView does the scaling, from the options in the print sheet.
        if info.scalingFactor != 1 {
            var options = PrintOptions.read(from: info)
            options.scalingMode = .scale
            options.scalePercent = info.scalingFactor * 100
            options.write(to: info)
            info.scalingFactor = 1
        }
        info.horizontalPagination = .clip
        info.verticalPagination = .clip
        info.dictionary().addEntries(from: printSettings)

        let printable = printablePDF(from: pdf)
        let view = PrintView(document: printable, printInfo: info, jobTitle: displayName)
        let op = NSPrintOperation(view: view, printInfo: info)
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
        if let password { copy.unlock(withPassword: password) }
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
        let warnings: [SaveWarning] = (savingKeepsProtection ? [] : [.protection]) + (hasSignatureFields ? [.signatures] : [])
        guard let warning = warnings.first(where: { !acceptedWarnings.contains($0) }) else {
            let bookmarks = fileURL.map { Preferences.bookmarks(for: $0.path) } ?? []
            super.save(to: url, ofType: typeName, for: operation) { [self] error in
                if error == nil {
                    windowController?.showFileNote("")      // about a change on disk
                    if operation == .saveAsOperation { windowController?.setBookmarks(bookmarks) }
                }
                completionHandler(error)
            }
            return
        }
        askBeforeSaving(warning) { [self] saveAnyway in
            guard saveAnyway else { completionHandler(CocoaError(.userCancelled)); return }
            acceptedWarnings.insert(warning)
            save(to: url, ofType: typeName, for: operation, completionHandler: completionHandler)
        }
    }

    enum SaveWarning {
        case protection, signatures

        var title: String {
            switch self {
            case .protection: "Waddle can't keep this PDF's protection"
            case .signatures: "This PDF contains signature fields"
            }
        }

        var text: String {
            switch self {
            case .protection:
                "After saving, only the password you typed will open the file. Any other password, such as the "
                    + "owner's, stops working, and the encryption is weaker (128-bit instead of 256-bit)."
            case .signatures:
                "Saving rewrites the whole file, so any digital signatures will no longer be valid."
            }
        }
    }

    /// Shows a warning and reports whether to save anyway. Tests replace it.
    lazy var askBeforeSaving: (SaveWarning, @escaping (Bool) -> Void) -> Void = { [unowned self] warning, reply in
        guard let window = windowForSheet else { reply(false); return }
        let alert = NSAlert()
        alert.messageText = warning.title
        alert.informativeText = warning.text
        alert.addButton(withTitle: "Save Anyway")
        alert.addButton(withTitle: "Cancel")
        alert.beginSheetModal(for: window) { reply($0 == .alertFirstButtonReturn) }
    }
}
