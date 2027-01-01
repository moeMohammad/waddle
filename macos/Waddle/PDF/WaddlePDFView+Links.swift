import AppKit
import PDFKit

/// Separate PDFViewDelegate object: PDFView itself implements some PDFViewDelegate methods
/// and forwards them to its delegate, so setting `pdfView.delegate = pdfView` recurses infinitely.
final class PDFViewLinkDelegate: NSObject, PDFViewDelegate {
    weak var view: WaddlePDFView?

    init(view: WaddlePDFView) {
        self.view = view
    }

    func pdfViewWillClick(onLink sender: PDFView, with url: URL) {
        view?.openLink(url)
    }

    func pdfViewOpenPDF(_ sender: PDFView, forRemoteGoToAction action: PDFActionRemoteGoTo) {
        view?.openRemoteGoTo(action)
    }
}

/// Link handling: web and mail links open directly; any other external link asks first.
extension WaddlePDFView {
    /// `http`, `https` and `mailto` open directly. Anything else a PDF link can name
    /// (`file:`, `smb:`, custom URL handlers, remote PDFs) needs confirmation first.
    static func isSafeExternalLink(_ url: URL) -> Bool {
        guard let scheme = url.scheme?.lowercased() else { return false }
        return scheme == "http" || scheme == "https" || scheme == "mailto"
    }

    func openLink(_ url: URL) {
        if Self.isSafeExternalLink(url) {
            openExternalURL(url)
            return
        }
        confirmOpenLink(url.absoluteString) { [weak self] open in
            guard open else { return }
            self?.openExternalURL(url)
        }
    }

    func openRemoteGoTo(_ action: PDFActionRemoteGoTo) {
        // PDFKit's Objective-C header marks `URL` nonnull, but it can return nil when the PDF was
        // loaded from Data and the /GoToR path is relative; KVC avoids crashing in Swift bridging.
        guard let rawURL = action.value(forKey: "URL") as? URL else { return }
        let url = resolvedRemoteURL(rawURL)
        confirmOpenLink(url.absoluteString) { [weak self] open in
            guard open else { return }
            self?.openExternalURL(url)
        }
    }

    private func resolvedRemoteURL(_ url: URL) -> URL {
        guard url.scheme == nil, let base = documentFileURL?.deletingLastPathComponent() else { return url }
        return URL(fileURLWithPath: url.path, relativeTo: base).standardizedFileURL
    }

    /// The topmost link annotation at view point `p`, if any.
    func linkAnnotation(at p: NSPoint) -> PDFAnnotation? {
        guard let page = page(for: p, nearest: false) else { return nil }
        let pp = convert(p, to: page)
        return page.annotations.reversed().first {
            AnnotationFactory.subtype($0) == "Link" && $0.bounds.contains(pp)
        }
    }

    /// Follows a link annotation, asking before opening anything other than a web or mail address.
    @discardableResult
    func followLink(at p: NSPoint) -> Bool {
        guard let link = linkAnnotation(at: p) else { return false }
        if let action = link.action {
            perform(action)
            return true
        }
        if let url = link.url {
            openLink(url)
            return true
        }
        return false
    }

    @objc func openContextMenuLink(_ sender: NSMenuItem) {
        guard let url = sender.representedObject as? URL else { return }
        openLink(url)
    }
}
