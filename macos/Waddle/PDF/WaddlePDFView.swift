import AppKit
import PDFKit

/// PDFView with Waddle's tools. Mouse input goes to PDFKit (text selection, links) unless the
/// current tool needs it. The tool handlers live in WaddlePDFView+Tools.swift.
final class WaddlePDFView: PDFView {
    enum ZoomMode: String { case fitWidth, fitPage, actualSize, custom }

    var tool: ToolMode = .select {
        didSet {
            if !commentingAllowed, tool.editsAnnotations {
                tool = .select
                onSelectionChanged?()                       // the toolbar already shows the refused tool
            }
            guard tool != oldValue else { return }
            endEditing()
            registerInterruptedGesture()
            drag = nil
            stroke = nil
            band = nil
            pan = nil
            overlay.reset()
            selected = nil
            window?.invalidateCursorRects(for: self)
        }
    }
    /// An annotation was added, changed or removed.
    var onAnnotationsChanged: ((PDFPage) -> Void)?
    /// The selected annotation, the tool or the document changed.
    var onSelectionChanged: (() -> Void)?
    /// The file URL of the current document, used to resolve relative remote-PDF links.
    var documentFileURL: URL?

    /// Asks before opening a link that isn't http, https or mailto. Tests replace it.
    lazy var confirmOpenLink: (String, @escaping (Bool) -> Void) -> Void = { [weak self] target, reply in
        guard let window = self?.window else { reply(false); return }
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = "Open Link?"
        alert.informativeText = "This document wants to open:\n\n\(target)\n\nOnly continue if you trust it."
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Open")
        alert.beginSheetModal(for: window) { reply($0 == .alertSecondButtonReturn) }
    }

    /// Opens an external URL after any confirmation. Tests replace it.
    lazy var openExternalURL: (URL) -> Void = { url in
        NSWorkspace.shared.open(url)
    }

    var commentingAllowed: Bool { document?.allowsCommenting ?? false }

    /// The document's undo manager; set by the reader before the document is shown.
    var undoManagerForEdits: UndoManager? {
        didSet {
            guard undoManagerForEdits !== oldValue else { return }           // a reload keeps it
            editor = AnnotationEditor(pdfView: self, undoManager: undoManagerForEdits)
            editor.onChange = { [weak self] page in
                self?.overlay.prunePending(for: page)
                self?.onAnnotationsChanged?(page)
            }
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
    struct ActiveStroke {
        let page: PDFPage
        var raw: [NSPoint]        // page space
        var smoothed: [NSPoint]   // page space
        var pressures: [CGFloat]
        var width: CGFloat        // page points
        var color: NSColor
    }

    var drag: (start: NSPoint, original: NSRect, moved: Bool)?
    var pan: (start: NSPoint, last: NSPoint, dragged: Bool)?
    var stroke: ActiveStroke?
    var band: (page: PDFPage, start: NSPoint)?
    var erased: [AnnotationEditor.Removed] = []
    var markupPending = false

    private var applyingZoom = false
    private var zoomingScrollGesture = false
    private var linkDelegate: PDFViewLinkDelegate?
    nonisolated(unsafe) private var scrollMonitor: Any?
    private weak var observedClipView: NSClipView?

    override init(frame: NSRect) {
        super.init(frame: frame)
        let linkDelegate = PDFViewLinkDelegate(view: self)
        self.linkDelegate = linkDelegate
        delegate = linkDelegate
        overlay.autoresizingMask = [.width, .height]
        overlay.frame = bounds
        addSubview(overlay)
        NotificationCenter.default.addObserver(self, selector: #selector(scaleChanged(_:)),
                                               name: .PDFViewScaleChanged, object: self)
    }

    required init?(coder: NSCoder) { fatalError() }

    deinit {
        if let monitor = scrollMonitor { NSEvent.removeMonitor(monitor) }
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window != nil {
            installScrollMonitor()
        } else {
            removeScrollMonitor()
        }
    }

    /// Call after setting `document`. Don't override `document` instead: PDFKit reads it on a
    /// background queue (form-field detection), where a main-actor override traps.
    func documentChanged() {
        overlay.clearPending()
        if !commentingAllowed { tool = .select }
        observeScrolling()
        applyDarkPages()
        onSelectionChanged?()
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
        guard let s = selected else { return }
        // Setting it also shows the colour the annotation has now.
        selected = s.page.annotations.contains { $0 === s.annotation } ? s : nil
    }

    /// Recomputes the selection outline in view coordinates (after scrolling, zooming or moving).
    func refreshOverlay() {
        overlay.selectionRect = selected.map { convert($0.annotation.bounds, from: $0.page) }
        if overlay.hasPageMarks { overlay.needsDisplay = true }
    }

    // MARK: Zoom

    var zoomMode: ZoomMode = .fitWidth {
        didSet { applyZoom() }
    }

    /// Also re-applies a fit mode after the page size changed.
    func applyZoom() {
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
            go(to: page)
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

    // PDFView's internal NSScrollView swallows scrollWheel(with:), so intercept ⌘+scroll first.
    private func installScrollMonitor() {
        guard scrollMonitor == nil else { return }
        scrollMonitor = NSEvent.addLocalMonitorForEvents(matching: .scrollWheel) { [weak self] event in
            guard let self, self.shouldHandleScrollEvent(event), self.handleScrollWheel(event) else {
                return event
            }
            return nil
        }
    }

    private func removeScrollMonitor() {
        if let monitor = scrollMonitor {
            NSEvent.removeMonitor(monitor)
            scrollMonitor = nil
        }
        zoomingScrollGesture = false
    }

    private func shouldHandleScrollEvent(_ event: NSEvent) -> Bool {
        guard let window, event.window === window, window.attachedSheet == nil,
              !isHiddenOrHasHiddenAncestor,
              let hit = window.contentView?.hitTest(event.locationInWindow) else { return false }
        return hit === self || hit.isDescendant(of: self)
    }

    /// Handles ⌘+scroll to zoom around the cursor. Returns true when the event was consumed.
    func handleScrollWheel(_ event: NSEvent) -> Bool {
        guard document != nil else { return false }
        if event.phase == .began { zoomingScrollGesture = false }
        if event.momentumPhase != [] {
            guard zoomingScrollGesture else { return false }
            if event.momentumPhase == .ended || event.momentumPhase == .cancelled {
                zoomingScrollGesture = false
            }
            return true
        }
        if event.phase == .ended || event.phase == .cancelled {
            let consumed = zoomingScrollGesture
            if event.phase == .cancelled { zoomingScrollGesture = false }
            return consumed
        }
        let mods = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        guard mods.contains(.command) else { return false }
        if event.phase != [] { zoomingScrollGesture = true }
        let dy = event.scrollingDeltaY
        guard dy != 0 else { return true }
        let steps = event.hasPreciseScrollingDeltas ? dy / 50.0 : dy
        zoom(by: pow(1.1, steps), around: convert(event.locationInWindow, from: nil))
        return true
    }

    private func zoom(by factor: CGFloat, around point: NSPoint) {
        let target = min(max(scaleFactor * factor, minScaleFactor), maxScaleFactor)
        guard abs(target - scaleFactor) > 1e-6 else { return }
        let anchorPage = page(for: point, nearest: true)
        let anchorInPage = anchorPage.map { convert(point, to: $0) }

        autoScales = false
        scaleFactor = target
        layoutSubtreeIfNeeded()

        if let anchorPage, let anchorInPage, let scrollView = documentView?.enclosingScrollView {
            let clipView = scrollView.contentView
            let afterInClip = clipView.convert(convert(anchorInPage, from: anchorPage), from: self)
            let pointInClip = clipView.convert(point, from: self)
            var origin = clipView.bounds.origin
            origin.x += afterInClip.x - pointInClip.x
            origin.y += afterInClip.y - pointInClip.y
            let constrained = clipView.constrainBoundsRect(NSRect(origin: origin, size: clipView.bounds.size)).origin
            clipView.scroll(to: constrained)
            scrollView.reflectScrolledClipView(clipView)
        }
        refreshOverlay()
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

    // MARK: Keys

    override func keyDown(with e: NSEvent) {
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.capsLock, .numericPad, .function])
        if mods.isEmpty {
            if e.keyCode == 53 {                                           // Esc
                registerInterruptedGesture()
                pan = nil
                if stroke != nil {
                    stroke = nil
                    overlay.clearStroke()
                    return
                }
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
        guard commentingAllowed, let s = selected else { return false }
        registerInterruptedGesture()
        selected = nil
        editor.remove(s.annotation, from: s.page, name: "Delete")
        return true
    }

    // MARK: Cursor

    var toolCursor: NSCursor? {
        switch tool {
        case .hand: pan != nil ? .closedHand : .openHand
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
        if tool == .hand {
            updateHandCursor(at: convert(e.locationInWindow, from: nil))
            return
        }
        super.mouseMoved(with: e)
        toolCursor?.set()
    }

    // MARK: Mouse routing

    override func mouseDown(with e: NSEvent) {
        window?.makeFirstResponder(self)
        let p = convert(e.locationInWindow, from: nil)
        switch tool {
        case .hand:
            beginPan(at: p)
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
            beginTextBox(at: p)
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
        case .hand:
            continuePan(to: p)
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
        case .hand:
            endPan(at: p, event: e)
        case .select:
            if drag != nil { endAnnotationDrag() } else { super.mouseUp(with: e) }
        case .highlight, .underline, .strikeOut:
            super.mouseUp(with: e)
            commitMarkup()
        case .textBox:
            endBand()
        case .pen:
            endStroke()
        case .eraser:
            endErase()
        case .note:
            break
        }
    }

    override func otherMouseDown(with e: NSEvent) {
        guard e.buttonNumber == 2 else { super.otherMouseDown(with: e); return }
        window?.makeFirstResponder(self)
        beginPan(at: convert(e.locationInWindow, from: nil))
    }

    override func otherMouseDragged(with e: NSEvent) {
        guard e.buttonNumber == 2, pan != nil else { super.otherMouseDragged(with: e); return }
        continuePan(to: convert(e.locationInWindow, from: nil))
    }

    override func otherMouseUp(with e: NSEvent) {
        guard e.buttonNumber == 2, pan != nil else { super.otherMouseUp(with: e); return }
        endPan(at: convert(e.locationInWindow, from: nil), followLinks: false)
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        let p = convert(event.locationInWindow, from: nil)
        guard tool == .select, commentingAllowed, let hit = editableAnnotation(at: p) else {
            return pageMenu(super.menu(for: event), at: p)
        }
        selected = hit
        return annotationMenu(for: hit.annotation)
    }

    /// PDFKit's menu for a page sets its own zoom and layout, behind `zoomMode` and `twoUp`. The items the app
    /// has too call the app's own actions, and the layouts it doesn't have go. Link items route through `openLink`.
    private func pageMenu(_ menu: NSMenu?, at point: NSPoint) -> NSMenu? {
        let linkURL = linkAnnotation(at: point)?.url ?? (linkAnnotation(at: point)?.action as? PDFActionURL)?.url
        for item in menu?.items ?? [] {
            switch item.action.map(NSStringFromSelector) {
            case "_setAutoSize:": item.action = #selector(DocumentWindowController.zoomFitWidth(_:))
            case "_setActualSize:": item.action = #selector(DocumentWindowController.zoomActualSize(_:))
            case "_setDoublePageScrolling:": item.action = #selector(DocumentWindowController.toggleTwoPages(_:))
            case "_setSinglePage:", "_setSinglePageScrolling:", "_setDoublePage:": menu?.removeItem(item); continue
            case let sel? where sel.localizedCaseInsensitiveContains("open") && sel.localizedCaseInsensitiveContains("link"):
                guard let url = linkURL else { continue }
                item.action = #selector(openContextMenuLink(_:))
                item.target = self
                item.representedObject = url
                continue
            default: continue
            }
            item.target = nil
        }
        return menu
    }

    /// A text box or note that is open has text that isn't in the document yet.
    var hasUncommittedText: Bool { textBoxEditor?.hasChanges ?? false || noteEditor.hasChanges }

    /// Commits a text box or note being edited (before tool changes, saves, closing).
    func endEditing() {
        textBoxEditor?.commit()
        noteEditor.commit()
    }
}
