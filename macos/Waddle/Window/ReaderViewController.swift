import AppKit
import PDFKit

/// Hosts the WaddlePDFView and remembers the last page per file.
final class ReaderViewController: NSViewController {
    let pdfView = WaddlePDFView()
    private unowned let document: WaddleDocument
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
        pdfView.displayMode = .singlePageContinuous
        pdfView.displayDirection = .vertical
        pdfView.displaysPageBreaks = true
        pdfView.pageShadowsEnabled = true
        pdfView.autoScales = true                    // = fit width in continuous mode
        pdfView.backgroundColor = .underPageBackgroundColor
        pdfView.minScaleFactor = 0.1
        pdfView.maxScaleFactor = 8.0
        NotificationCenter.default.addObserver(self, selector: #selector(pageChanged(_:)),
                                               name: .PDFViewPageChanged, object: pdfView)
    }

    func showDocument() {
        guard let pdf = document.pdf else { return }
        pdfView.undoManagerForEdits = document.undoManager
        pdfView.document = pdf
        pdfView.documentChanged()
        pdfView.minScaleFactor = 0.1
        pdfView.maxScaleFactor = 8.0
        var start = 0
        if let path = document.fileURL?.path, let n = Preferences.lastPage(for: path), n < pdf.pageCount {
            start = n
        }
        // After the window's first layout; going earlier lands on the wrong page once it resizes.
        if let page = pdf.page(at: start) {
            DispatchQueue.main.async { [weak self] in self?.pdfView.go(to: page) }
        }
        onPageChanged?()
    }

    var currentPageIndex: Int? {
        guard let pdf = pdfView.document, let page = pdfView.currentPage else { return nil }
        return pdf.index(for: page)
    }

    var pageStatus: String {
        guard let pdf = pdfView.document, pdf.pageCount > 0, let i = currentPageIndex else { return "" }
        return "Page \(i + 1) of \(pdf.pageCount)"
    }

    @objc private func pageChanged(_ note: Notification) {
        onPageChanged?()
        savePageTask?.cancel()
        savePageTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(1))
            guard !Task.isCancelled else { return }
            self?.saveLastPage()
        }
    }

    func saveLastPage() {
        guard let path = document.fileURL?.path, let i = currentPageIndex else { return }
        Preferences.setLastPage(i, for: path)
    }
}
