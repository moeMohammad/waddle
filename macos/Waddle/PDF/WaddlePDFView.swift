import AppKit
import PDFKit

/// PDFView with Waddle's tools. Mouse input goes to PDFKit (text selection, links) unless the
/// current tool needs it. The tool handlers live in WaddlePDFView+Tools.swift.
final class WaddlePDFView: PDFView {
    enum ZoomMode: String { case fitWidth, fitPage, actualSize, custom }

    var tool: ToolMode = .select {
        didSet {
            if !commentingAllowed, tool.editsAnnotations { tool = .select }
            guard tool != oldValue else { return }
            endEditing()
            overlay.reset()
            selected = nil
            window?.invalidateCursorRects(for: self)
            onToolChanged?()
        }
    }
    var onToolChanged: (() -> Void)?
    /// An annotation was added, changed or removed.
    var onAnnotationsChanged: (() -> Void)?
    /// The selected annotation changed.
    var onSelectionChanged: (() -> Void)?

    var commentingAllowed: Bool { document?.allowsCommenting ?? false }

    /// The document's undo manager; set by the reader before the document is shown.
    var undoManagerForEdits: UndoManager? {
        didSet {
            guard undoManagerForEdits !== oldValue else { return }           // a reload keeps it
            editor = AnnotationEditor(pdfView: self, undoManager: undoManagerForEdits)
            editor.onChange = { [weak self] in self?.onAnnotationsChanged?() }
            for name in [NSNotification.Name.NSUndoManagerDidUndoChange, .NSUndoManagerDidRedoChange] {
                NotificationCenter.default.addObserver(self, selector: #selector(undoChanged(_:)),
                                                       name: name, object: undoManagerForEdits)
            }
        }
    }
    private(set) var editor = AnnotationEditor(pdfView: nil, undoManager: nil)

    let overlay = OverlayView()
    lazy var noteEditor = NoteEditor(pdfView: self)
    var textBoxEditor: TextBoxEditor?

    // Tool state (used by the extension).
    var selected: (annotation: PDFAnnotation, page: PDFPage)? {
        didSet {
            refreshOverlay()
            onSelectionChanged?()
        }
    }
    var drag: (start: NSPoint, original: NSRect, moved: Bool)?
    var stroke: (page: PDFPage, points: [NSPoint], pressures: [CGFloat])?
    var band: (page: PDFPage, start: NSPoint)?
    var erased: [AnnotationEditor.Removed] = []
    var markupPending = false

    private var applyingZoom = false
    private weak var observedClipView: NSClipView?

    override init(frame: NSRect) {
        super.init(frame: frame)
        overlay.autoresizingMask = [.width, .height]
        overlay.frame = bounds
        addSubview(overlay)
        NotificationCenter.default.addObserver(self, selector: #selector(scaleChanged(_:)),
                                               name: .PDFViewScaleChanged, object: self)
    }

    required init?(coder: NSCoder) { fatalError() }

    /// Call after setting `document`. Don't override `document` instead: PDFKit reads it on a
    /// background queue (form-field detection), where a main-actor override traps.
    func documentChanged() {
        if !commentingAllowed { tool = .select }
        observeScrolling()
        applyDarkPages()
        onToolChanged?()
    }

    // Keep the overlay above PDFKit's own subviews.
    override func didAddSubview(_ subview: NSView) {
        super.didAddSubview(subview)
        if subview !== overlay, overlay.superview === self {
            addSubview(overlay, positioned: .above, relativeTo: nil)
        }
    }

    private func observeScrolling() {
        guard let clip = documentView?.enclosingScrollView?.contentView, clip !== observedClipView else { return }
        if let old = observedClipView {
            NotificationCenter.default.removeObserver(self, name: NSView.boundsDidChangeNotification, object: old)
        }
        clip.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(scrolled(_:)),
                                               name: NSView.boundsDidChangeNotification, object: clip)
        observedClipView = clip
    }

    @objc private func scrolled(_ note: Notification) {
        // Not a commit: focusing the text view scrolls it into view, which lands here too.
        textBoxEditor?.followPage()
        refreshOverlay()
    }

    @objc private func undoChanged(_ note: Notification) {
        if let s = selected, !s.page.annotations.contains(where: { $0 === s.annotation }) { selected = nil }
        refreshOverlay()
    }

    /// Recomputes the selection outline in view coordinates (after scrolling, zooming or moving).
    func refreshOverlay() {
        if let s = selected, tool == .select {
            overlay.selectionRect = convert(s.annotation.bounds, from: s.page)
        } else {
            overlay.selectionRect = nil
        }
    }

    // MARK: Zoom

    var zoomMode: ZoomMode = .fitWidth {
        didSet { applyZoom() }
    }

    private func applyZoom() {
        applyingZoom = true
        defer { applyingZoom = false }
        switch zoomMode {
        case .fitWidth:
            autoScales = true
        case .actualSize:
            autoScales = false
            scaleFactor = 1.0
        case .fitPage:
            autoScales = false
            guard let page = currentPage else { break }
            var r = page.bounds(for: displayBox).size
            if page.rotation % 180 != 0 { r = NSSize(width: r.height, height: r.width) }
            if twoUp { r.width *= 2 }
            let s = bounds.size
            guard r.width > 0, r.height > 0 else { break }
            scaleFactor = min(s.width / r.width, s.height / r.height) * 0.97
            if let page = currentPage { go(to: page) }
        case .custom:
            break
        }
    }

    override func zoomIn(_ sender: Any?) {
        super.zoomIn(sender)
        autoScales = false
        zoomMode = .custom
    }

    override func zoomOut(_ sender: Any?) {
        super.zoomOut(sender)
        autoScales = false
        zoomMode = .custom
    }

    @objc private func scaleChanged(_ note: Notification) {
        textBoxEditor?.commit()
        refreshOverlay()
        // Pinch or ⌘-scroll: leave the fit modes.
        guard !applyingZoom else { return }
        if (zoomMode == .fitWidth && !autoScales) || zoomMode == .fitPage || zoomMode == .actualSize {
            zoomMode = .custom
        }
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        if zoomMode == .fitPage {
            DispatchQueue.main.async { [weak self] in
                if self?.zoomMode == .fitPage { self?.applyZoom() }
            }
        }
    }

    // MARK: Dark pages

    var darkPages = Preferences.darkPages { didSet { applyDarkPages() } }

    private func applyDarkPages() {
        guard let pages = documentView else { return }
        pages.wantsLayer = true
        if darkPages, let invert = CIFilter(name: "CIColorInvert"), let hue = CIFilter(name: "CIHueAdjust") {
            hue.setValue(Double.pi, forKey: kCIInputAngleKey)
            pages.contentFilters = [invert, hue]
        } else {
            pages.contentFilters = []
        }
    }

    // MARK: Two pages

    var twoUp = false {
        didSet {
            guard twoUp != oldValue else { return }
            let page = currentPage
            displayMode = twoUp ? .twoUpContinuous : .singlePageContinuous
            applyZoom()
            if let page { go(to: page) }
        }
    }

    /// Re-applies a fit mode after the page size changed.
    func refreshZoom() { applyZoom() }

    // MARK: Keys

    override func keyDown(with e: NSEvent) {
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.capsLock, .numericPad, .function])
        if mods.isEmpty {
            if e.keyCode == 53 {                                           // Esc
                if selected != nil { selected = nil } else { tool = .select }
                return
            }
            if e.specialKey == .delete || e.specialKey == .deleteForward {
                if deleteSelectedAnnotation() { return }
            }
            if let ch = e.charactersIgnoringModifiers?.lowercased(), let t = ToolMode.forKey(ch) {
                tool = t
                return
            }
        }
        super.keyDown(with: e)
    }

    @discardableResult
    func deleteSelectedAnnotation() -> Bool {
        guard let s = selected else { return false }
        selected = nil
        editor.remove(s.annotation, from: s.page, name: "Delete")
        return true
    }

    // MARK: Cursor

    private var toolCursor: NSCursor? {
        switch tool {
        case .highlight, .underline, .strikeOut: .iBeam
        case .pen, .textBox: .crosshair
        case .note, .eraser: .arrow
        case .select: nil
        }
    }

    override func resetCursorRects() {
        if let c = toolCursor { addCursorRect(bounds, cursor: c) } else { super.resetCursorRects() }
    }

    override func mouseMoved(with e: NSEvent) {
        super.mouseMoved(with: e)
        toolCursor?.set()
    }

    // MARK: Mouse routing

    override func mouseDown(with e: NSEvent) {
        window?.makeFirstResponder(self)
        let p = convert(e.locationInWindow, from: nil)
        switch tool {
        case .select:
            if !beginAnnotationDrag(at: p, event: e) {
                selected = nil
                super.mouseDown(with: e)
            }
        case .highlight, .underline, .strikeOut:
            markupPending = true
            super.mouseDown(with: e)
            // PDFKit may track the drag inside mouseDown; if the button is already up, commit now.
            if NSEvent.pressedMouseButtons & 1 == 0 { commitMarkup() }
        case .note:
            placeOrEditNote(at: p)
        case .textBox:
            beginTextBox(at: p, event: e)
        case .pen:
            beginStroke(at: p, event: e)
        case .eraser:
            erased = []
            erase(at: p)
        }
    }

    override func mouseDragged(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil)
        switch tool {
        case .select:
            if drag != nil { continueAnnotationDrag(to: p) } else { super.mouseDragged(with: e) }
        case .highlight, .underline, .strikeOut:
            super.mouseDragged(with: e)
        case .textBox:
            continueBand(to: p)
        case .pen:
            continueStroke(to: p, event: e)
        case .eraser:
            erase(at: p)
        case .note:
            break
        }
    }

    override func mouseUp(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil)
        switch tool {
        case .select:
            if drag != nil { endAnnotationDrag(event: e) } else { super.mouseUp(with: e) }
        case .highlight, .underline, .strikeOut:
            super.mouseUp(with: e)
            commitMarkup()
        case .textBox:
            endBand(at: p)
        case .pen:
            endStroke()
        case .eraser:
            endErase()
        case .note:
            break
        }
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        let p = convert(event.locationInWindow, from: nil)
        guard tool == .select, commentingAllowed, let hit = editableAnnotation(at: p) else {
            return super.menu(for: event)
        }
        selected = hit
        return annotationMenu(for: hit.annotation)
    }

    /// Commits a text box being edited (before tool changes, saves, closing, scrolling).
    func endEditing() {
        textBoxEditor?.commit()
    }
}
