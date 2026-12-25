import AppKit
import PDFKit

/// A borderless text view over the page, for typing a free-text annotation.
/// Commits on ⌘Return, when it loses focus, or when the view zooms; follows the page when it scrolls.
/// Esc cancels.
final class TextBoxEditor: NSObject, NSTextViewDelegate {
    private unowned let pdfView: WaddlePDFView
    private let page: PDFPage
    private let rect: NSRect
    private let textView: NSTextView
    private let original: String
    /// The view's scale when the box was opened. A zoom commits the box when the view already has its new scale.
    private let scale: CGFloat
    private var finished = false

    var hasChanges: Bool { textView.string != original }

    /// Called once: the text (nil when cancelled) and the box in page space, grown to fit the text.
    var onFinish: ((String?, NSRect) -> Void)?

    init(pdfView: WaddlePDFView, page: PDFPage, rect: NSRect, text: String, color: NSColor, fontSize: CGFloat) {
        self.pdfView = pdfView
        self.page = page
        self.rect = rect
        original = text
        scale = pdfView.scaleFactor
        textView = NSTextView(frame: pdfView.convert(rect, from: page))
        super.init()
        textView.isRichText = false
        textView.allowsUndo = true
        textView.font = NSFont(name: AnnotationFactory.textFontName, size: fontSize * scale)
        textView.textColor = color
        textView.insertionPointColor = color
        textView.backgroundColor = NSColor.white.withAlphaComponent(0.92)
        textView.textContainer?.lineFragmentPadding = 2 * scale
        textView.wantsLayer = true
        textView.layer?.borderColor = NSColor.controlAccentColor.cgColor
        textView.layer?.borderWidth = 1
        textView.string = text
        textView.delegate = self
    }

    func begin() {
        pdfView.addSubview(textView)
        pdfView.window?.makeFirstResponder(textView)
        textView.selectAll(nil)
    }

    /// Keeps the editor over its spot on the page while the view scrolls.
    func followPage() {
        guard !finished else { return }
        let r = pdfView.convert(rect, from: page)
        textView.setFrameOrigin(NSPoint(x: r.minX, y: r.maxY - textView.frame.height))
    }

    func commit() { finish(cancelled: false) }
    func cancel() { finish(cancelled: true) }

    private func finish(cancelled: Bool) {
        guard !finished else { return }
        finished = true
        let text = textView.string
        var final = rect
        // Grow the box downwards (page space: origin is at the bottom) if the text is taller.
        if let lm = textView.layoutManager, let tc = textView.textContainer {
            lm.ensureLayout(for: tc)
            let needed = lm.usedRect(for: tc).height / scale + 4
            if needed > final.height {
                final.origin.y = final.maxY - needed
                final.size.height = needed
            }
        }
        textView.delegate = nil
        let hadFocus = pdfView.window?.firstResponder === textView
        textView.removeFromSuperview()
        if hadFocus { pdfView.window?.makeFirstResponder(pdfView) }
        onFinish?(cancelled ? nil : text, final)
    }

    func textDidEndEditing(_ notification: Notification) { commit() }

    // The text view grows as text is typed; keep its top edge where the box starts.
    func textDidChange(_ notification: Notification) { followPage() }

    func textView(_ textView: NSTextView, doCommandBy sel: Selector) -> Bool {
        if sel == #selector(NSResponder.cancelOperation(_:)) {
            cancel()
            return true
        }
        // ⌘Return arrives as noop:, and so does every other ⌘ shortcut nobody handles.
        if let e = NSApp.currentEvent, e.type == .keyDown, e.modifierFlags.contains(.command),
           e.specialKey == .carriageReturn || e.specialKey == .enter {
            commit()
            return true
        }
        return false
    }
}
