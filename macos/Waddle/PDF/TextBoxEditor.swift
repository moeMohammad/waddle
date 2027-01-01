import AppKit
import PDFKit

/// Coordinates in-place rich-text editing of a FreeText annotation over `WaddlePDFView`.
/// Stays open during zoom, scroll, window deactivation and toolbar style/format changes.
/// Commits on ⌘Return, click beside the box, tool switch, or save; Esc discards all changes.
final class TextBoxEditor: NSObject, NSTextViewDelegate {
    private unowned let pdfView: WaddlePDFView
    let page: PDFPage
    let existing: PDFAnnotation?
    let originalSnapshot: FreeTextSnapshot?

    private(set) var rect: NSRect
    private(set) var style: TextBoxStyle
    private var minHeight: CGFloat
    private let originalRichText: RichText
    private let originalStyle: TextBoxStyle
    private let originalRect: NSRect
    private let editorUndoManager = UndoManager()
    private var finished = false

    let textView: TextBoxTextView
    var onFinish: ((RichText?, TextBoxStyle, NSRect) -> Void)?
    var onGeometryChanged: (() -> Void)?
    var onFormatChanged: (() -> Void)?

    var currentRichText: RichText { textView.extractRichText() }
    var isBlank: Bool { currentRichText.isBlank }

    var hasChanges: Bool {
        if existing == nil { return !currentRichText.isBlank }
        return currentRichText != originalRichText || style != originalStyle || !rectsEqual(rect, originalRect)
    }

    init(pdfView: WaddlePDFView, page: PDFPage, rect: NSRect, existing: PDFAnnotation?,
         richText: RichText, style: TextBoxStyle, originalSnapshot: FreeTextSnapshot?) {
        self.pdfView = pdfView
        self.page = page
        self.existing = existing
        self.originalSnapshot = originalSnapshot
        self.rect = rect
        self.style = style
        self.minHeight = max(style.size * RichText.lineHeightFactor, rect.height)
        self.originalRichText = richText
        self.originalStyle = style
        self.originalRect = rect
        self.textView = TextBoxTextView(frame: pdfView.convert(rect, from: page))
        super.init()

        textView.configure()
        textView.delegate = self
        textView.onCommit = { [weak self] in self?.commit() }
        textView.onCancel = { [weak self] in self?.cancel() }
        textView.onFormatChanged = { [weak self] in self?.onFormatChanged?() }
        textView.onTextOrFormatMutated = { [weak self] in self?.handleContentMutation() }
        textView.load(richText, style: style, shownColor: Self.displayedColor(style.nsColor, darkPages: pdfView.darkPages),
                      scale: pdfView.scaleFactor)
    }

    func begin(caretAt viewPoint: NSPoint? = nil, selectAll: Bool = false) {
        if let existing {
            existing.shouldDisplay = false
            pdfView.annotationsChanged(on: page)
        }
        pdfView.addSubview(textView)
        positionTextView()
        pdfView.window?.makeFirstResponder(textView)
        if let viewPoint {
            placeCaret(at: viewPoint)
        } else if selectAll {
            textView.selectAll(nil)
        } else {
            textView.setSelectedRange(NSRange(location: textView.string.utf16.count, length: 0))
        }
        onGeometryChanged?()
        onFormatChanged?()
    }

    func focus() {
        guard !finished else { return }
        pdfView.window?.makeFirstResponder(textView)
    }

    func placeCaret(at viewPoint: NSPoint) {
        var local = textView.convert(viewPoint, from: pdfView)
        if let lm = textView.layoutManager, let tc = textView.textContainer {
            lm.ensureLayout(for: tc)
            let used = lm.usedRect(for: tc)
            if used.height > 0 {
                local.y = min(max(local.y, used.minY), max(used.minY, used.maxY - 1))
            }
        }
        let index = textView.characterIndexForInsertion(at: local)
        textView.setSelectedRange(NSRange(location: index, length: 0))
        onFormatChanged?()
    }

    // MARK: Live style & format updates

    func setStyle(_ newStyle: TextBoxStyle) {
        guard !finished else { return }
        style = newStyle
        fitBox()
        textView.updateAppearance(style: style,
                                  shownColor: Self.displayedColor(style.nsColor, darkPages: pdfView.darkPages),
                                  scale: pdfView.scaleFactor)
        positionTextView()
        onGeometryChanged?()
    }

    func has(_ format: TextFormat) -> Bool {
        textView.has(format)
    }

    func toggle(_ format: TextFormat, everywhere: Bool = false) {
        guard !finished else { return }
        textView.toggle(format, everywhere: everywhere)
    }

    // MARK: Geometry, scrolling, zoom, dark pages & box dragging

    func setRect(_ newRect: NSRect, minHeight newMinHeight: CGFloat? = nil) {
        guard !finished else { return }
        rect = newRect
        if let newMinHeight { minHeight = newMinHeight }
        positionTextView()
        onGeometryChanged?()
    }

    func updateAfterDrag(originalRect: NSRect, delta: NSPoint, pageHandle: (x: Int, y: Int)) {
        guard !finished else { return }
        let pageBounds = page.bounds(for: pdfView.displayBox)
        rect = TextBoxFrame.resized(from: originalRect, delta: delta, pageHandle: pageHandle,
                                    richText: currentRichText, style: style, minHeight: &minHeight,
                                    pageBounds: pageBounds)
        positionTextView()
        onGeometryChanged?()
    }

    /// Keeps the editor aligned after scrolling.
    func followPage() {
        guard !finished else { return }
        positionTextView()
    }

    /// Re-scales the editor cleanly during zoom or dark-page toggle without closing it.
    func updateForLayoutChange() {
        guard !finished else { return }
        textView.updateAppearance(style: style,
                                  shownColor: Self.displayedColor(style.nsColor, darkPages: pdfView.darkPages),
                                  scale: pdfView.scaleFactor)
        positionTextView()
        onGeometryChanged?()
    }

    private func handleContentMutation() {
        guard !finished else { return }
        fitBox()
        positionTextView()
        onGeometryChanged?()
    }

    private func fitBox() {
        let pageBounds = page.bounds(for: pdfView.displayBox)
        rect = TextBoxFrame.fitted(rect, minHeight: minHeight, richText: currentRichText,
                                   style: style, pageBounds: pageBounds)
    }

    private func positionTextView() {
        let viewRect = pdfView.convert(rect, from: page)
        let caretRoom: CGFloat = 2
        let width = max(4, viewRect.width + caretRoom)
        textView.textContainer?.containerSize = NSSize(width: max(4, viewRect.width), height: .greatestFiniteMagnitude)
        var height = max(viewRect.height, 4)
        if let lm = textView.layoutManager, let tc = textView.textContainer {
            lm.ensureLayout(for: tc)
            height = max(height, lm.usedRect(for: tc).height + 2)
        }
        // Keep top edge anchored to viewRect.maxY (unflipped PDFView coordinates).
        textView.frame = NSRect(x: viewRect.minX, y: viewRect.maxY - height, width: width, height: height)
    }

    // MARK: Commit / Cancel

    func commit() { finish(cancelled: false) }
    func cancel() { finish(cancelled: true) }

    private func finish(cancelled: Bool) {
        guard !finished else { return }
        finished = true
        let rich = currentRichText
        let finalStyle = style
        let finalRect = rect
        textView.delegate = nil
        let hadFocus = pdfView.window?.firstResponder === textView
        textView.removeFromSuperview()
        if let existing {
            existing.shouldDisplay = true
            pdfView.annotationsChanged(on: page)
        }
        if hadFocus { pdfView.window?.makeFirstResponder(pdfView) }
        onFinish?(cancelled ? nil : rich, finalStyle, finalRect)
    }

    // MARK: NSTextViewDelegate

    /// Gives the editor its own undo stack while open, so typing doesn't pollute the document's
    /// undo stack (Esc leaves it clean, and commit registers a single document undo step).
    func undoManager(for view: NSTextView) -> UndoManager? {
        editorUndoManager
    }

    /// Keep the box open when another window comes to front or focus moves to a text-box toolbar control.
    func textDidEndEditing(_ notification: Notification) {
        guard !finished, let window = pdfView.window else { return }
        // Another window or sheet came to the front: keep the box open!
        guard window.isKeyWindow else { return }
        let next = window.firstResponder
        if next === textView { return }
        if pdfView.keepsTextBoxOpen?(next) == true { return }
        if pdfView.isBoxDragging { return }
        commit()
    }

    private func rectsEqual(_ a: NSRect, _ b: NSRect) -> Bool {
        abs(a.minX - b.minX) < 0.01 && abs(a.minY - b.minY) < 0.01
            && abs(a.width - b.width) < 0.01 && abs(a.height - b.height) < 0.01
    }

    /// Matches the dark-page luminance inversion applied to `documentView` so text remains readable while typing.
    private static func displayedColor(_ c: NSColor, darkPages: Bool) -> NSColor {
        guard darkPages else { return c }
        let rgb = c.usingColorSpace(.sRGB) ?? .black
        let r = rgb.redComponent, g = rgb.greenComponent, b = rgb.blueComponent
        // Invert luminance while preserving hue (matches CIHueAdjust(pi) + CIColorInvert).
        let y = 0.299 * r + 0.587 * g + 0.114 * b
        let shift = (1.0 - 2.0 * y)
        return NSColor(srgbRed: min(max(r + shift, 0), 1),
                       green: min(max(g + shift, 0), 1),
                       blue: min(max(b + shift, 0), 1), alpha: 1)
    }
}
