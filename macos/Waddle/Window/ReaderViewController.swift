import AppKit
import PDFKit

/// Hosts the WaddlePDFView and remembers how each file was being read.
final class ReaderViewController: NSViewController {
    let pdfView = WaddlePDFView()
    /// Weak: `savePageTask` can still be waiting when the document closes.
    private weak var document: WaddleDocument?
    private var savePageTask: Task<Void, Never>?

    /// Called when the page changes, so the window can update its subtitle.
    var onPageChanged: (() -> Void)?

    init(document: WaddleDocument) {
        self.document = document
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        let container = NSView()
        pdfView.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(pdfView)
        NSLayoutConstraint.activate([
            pdfView.topAnchor.constraint(equalTo: container.safeAreaLayoutGuide.topAnchor),
            pdfView.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            pdfView.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            pdfView.trailingAnchor.constraint(equalTo: container.trailingAnchor),
        ])
        container.frame = NSRect(x: 0, y: 0, width: 800, height: 700)
        view = container
        pdfView.backgroundColor = .underPageBackgroundColor
        NotificationCenter.default.addObserver(self, selector: #selector(pageChanged(_:)),
                                               name: .PDFViewPageChanged, object: pdfView)
    }

    /// `state` is how the document was being read before a reload. Without it, the remembered state counts.
    func showDocument(state: Preferences.FileState?) {
        guard let document, let pdf = document.pdf else { return }
        loadViewIfNeeded()          // loadView starts listening for page changes
        pdfView.undoManagerForEdits = document.undoManager
        pdfView.documentFileURL = document.fileURL
        pdfView.document = pdf
        pdfView.documentChanged()
        pdfView.minScaleFactor = 0.1                 // setting the document resets the limits
        pdfView.maxScaleFactor = 8.0
        let state = state ?? document.fileURL.flatMap { Preferences.fileState(for: $0.path) } ?? Preferences.FileState()
        document.setViewRotation(state.rotation)
        let page = pdf.page(at: min(max(state.page, 0), pdf.pageCount - 1))
        // After the window's first layout; going earlier lands on the wrong page once it resizes.
        DispatchQueue.main.async { [weak self] in self?.apply(state, page: page) }
    }

    private func apply(_ state: Preferences.FileState, page: PDFPage?) {
        pdfView.twoUp = state.twoUp
        switch WaddlePDFView.ZoomMode(rawValue: state.zoomMode) ?? .fitWidth {
        case .custom:
            pdfView.autoScales = false
            pdfView.scaleFactor = CGFloat(state.scale)
            pdfView.zoomMode = .custom
        case let mode:
            pdfView.zoomMode = mode
        }
        if let page { pdfView.go(to: page) }
    }

    var currentPageIndex: Int? {
        guard let pdf = pdfView.document, let page = pdfView.currentPage else { return nil }
        return pdf.index(for: page)
    }

    var pageStatus: String {
        guard let pdf = pdfView.document, let i = currentPageIndex,
              let page = pdf.page(at: i) else { return "" }
        if let label = PageLabels.label(of: page, index: i) {
            return "Page \(label) (\(i + 1) of \(pdf.pageCount))"
        }
        return "Page \(i + 1) of \(pdf.pageCount)"
    }

    @objc private func pageChanged(_ note: Notification) {
        onPageChanged?()
        savePageTask?.cancel()
        savePageTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(1))
            guard !Task.isCancelled else { return }
            self?.saveState()
        }
    }

    var state: Preferences.FileState? {
        guard let document, let i = currentPageIndex else { return nil }
        var state = Preferences.FileState()
        state.page = i
        state.zoomMode = pdfView.zoomMode.rawValue
        state.scale = Double(pdfView.scaleFactor)
        state.rotation = document.viewRotation
        state.twoUp = pdfView.twoUp
        return state
    }

    func saveState() {
        guard let path = document?.fileURL?.path, let state else { return }
        Preferences.setFileState(state, for: path)
    }
}
