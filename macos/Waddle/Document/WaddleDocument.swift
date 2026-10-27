import AppKit
import PDFKit
import UniformTypeIdentifiers

final class WaddleDocument: NSDocument {
    private(set) var pdf: PDFDocument?
    /// The password that unlocked an encrypted PDF, so saving can keep the file encrypted.
    var password: String?
    private var signatureWarningShown = false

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
            pdf = loaded
            password = nil
        }
    }

    // NSDocument passes a temporary URL here and swaps it in atomically (safe save).
    // Asynchronous saving is off, so this also runs on the main thread.
    nonisolated override func write(to url: URL, ofType typeName: String) throws {
        let ok = MainActor.assumeIsolated {
            guard let pdf else { return false }
            return pdf.write(to: url, withOptions: Self.writeOptions(password: password))
        }
        guard ok else { throw CocoaError(.fileWriteUnknown) }
    }

    static func writeOptions(password: String?) -> [PDFDocumentWriteOption: Any]? {
        guard let password, !password.isEmpty else { return nil }
        return [.ownerPasswordOption: password, .userPasswordOption: password]
    }

    override func makeWindowControllers() {
        addWindowController(DocumentWindowController(document: self))
    }

    override func printOperation(withSettings printSettings: [NSPrintInfo.AttributeKey: Any]) throws -> NSPrintOperation {
        guard let op = pdf?.printOperation(for: printInfo, scalingMode: .pageScaleToFit, autoRotate: true) else {
            throw CocoaError(.featureUnsupported)
        }
        op.showsPrintPanel = true
        return op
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
        confirmSignatureLoss { super.save(sender) }
    }

    override func saveAs(_ sender: Any?) {
        confirmSignatureLoss { super.saveAs(sender) }
    }

    private func confirmSignatureLoss(then proceed: @escaping () -> Void) {
        guard !signatureWarningShown, hasSignatureFields, let window = windowForSheet else {
            proceed(); return
        }
        let alert = NSAlert()
        alert.messageText = "This PDF contains signature fields"
        alert.informativeText = "Saving rewrites the whole file, so any digital signatures will no longer be valid."
        alert.addButton(withTitle: "Save Anyway")
        alert.addButton(withTitle: "Cancel")
        alert.beginSheetModal(for: window) { [weak self] response in
            guard response == .alertFirstButtonReturn else { return }
            self?.signatureWarningShown = true
            proceed()
        }
    }
}
