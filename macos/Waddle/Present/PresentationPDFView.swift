import AppKit
import PDFKit

/// Presentation input: keys, clicker (Page Up/Down, arrows), clicks and scroll wheel.
final class PresentationPDFView: PDFView {
    var onExit: (() -> Void)?
    /// A page number being typed. Return goes there; anything else drops it.
    private var digits = ""
    private var scrollAccumulator: CGFloat = 0
    private let blank = NSView()
    private let counter = NSTextField(labelWithString: "")
    private var counterTask: Task<Void, Never>?

    override init(frame: NSRect) {
        super.init(frame: frame)
        blank.wantsLayer = true
        blank.isHidden = true
        addSubview(blank)

        counter.font = .monospacedDigitSystemFont(ofSize: 15, weight: .medium)
        counter.textColor = .white
        counter.drawsBackground = true
        counter.backgroundColor = NSColor.black.withAlphaComponent(0.6)
        counter.alignment = .center
        counter.alphaValue = 0
        counter.wantsLayer = true
        counter.layer?.cornerRadius = 6
        addSubview(counter)

        NotificationCenter.default.addObserver(self, selector: #selector(pageChanged(_:)),
                                               name: .PDFViewPageChanged, object: self)
    }

    required init?(coder: NSCoder) { fatalError() }

    private func hideScrollers() {
        guard let scroll = documentView?.enclosingScrollView else { return }
        scroll.scrollerStyle = .overlay         // PDFKit leaves room for the other style, and the page is off centre
        scroll.hasVerticalScroller = false
        scroll.hasHorizontalScroller = false
    }

    override func layout() {
        super.layout()
        hideScrollers()
        blank.frame = bounds
        counter.sizeToFit()
        let size = NSSize(width: counter.frame.width + 20, height: counter.frame.height + 8)
        counter.frame = NSRect(x: bounds.maxX - size.width - 24, y: 24, width: size.width, height: size.height)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for t in trackingAreas where t.owner === self { removeTrackingArea(t) }
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .activeAlways, .inVisibleRect],
                                       owner: self, userInfo: nil))
    }

    // MARK: Navigation

    private func next() {
        digits = ""
        if canGoToNextPage { goToNextPage(nil) }
    }

    private func previous() {
        digits = ""
        if canGoToPreviousPage { goToPreviousPage(nil) }
    }

    private func goToPageNumber(_ n: Int) {
        guard let doc = document, n >= 1, n <= doc.pageCount, let page = doc.page(at: n - 1) else { return }
        go(to: page)
    }

    private func toggleBlank(_ color: NSColor) {
        let isSame = !blank.isHidden && blank.layer?.backgroundColor == color.cgColor
        blank.layer?.backgroundColor = color.cgColor
        blank.isHidden = isSame
    }

    override func keyDown(with e: NSEvent) {
        if e.keyCode == 53 { onExit?(); return }                          // Esc
        let key = e.charactersIgnoringModifiers?.lowercased() ?? ""
        // Arabic and other keyboards type their own digits.
        if key.count == 1, let digit = key.first?.wholeNumberValue, digit < 10 {
            digits += "\(digit)"
            return
        }
        let number = Int(digits)
        digits = ""
        switch e.specialKey {
        case .rightArrow?, .downArrow?, .pageDown?: next(); return
        case .leftArrow?, .upArrow?, .pageUp?, .delete?: previous(); return
        case .home?: goToFirstPage(nil); return
        case .end?: goToLastPage(nil); return
        case .carriageReturn?, .enter?, .newline?:
            if let number { goToPageNumber(number) } else { next() }
            return
        default: break
        }
        switch key {
        case " ": next()
        case "b", ".": toggleBlank(.black)
        case "w", ",": toggleBlank(.white)
        default: break
        }
    }

    override func mouseDown(with e: NSEvent) { next() }
    override func rightMouseDown(with e: NSEvent) { previous() }
    override func menu(for event: NSEvent) -> NSMenu? { nil }

    override func scrollWheel(with e: NSEvent) {
        if e.phase == .began { scrollAccumulator = 0 }
        // Momentum after a trackpad swipe would flip many pages.
        guard e.momentumPhase == [] else { return }
        let dy = e.hasPreciseScrollingDeltas ? e.scrollingDeltaY : e.scrollingDeltaY * 10
        scrollAccumulator += dy
        if scrollAccumulator <= -40 { scrollAccumulator = 0; next() }
        if scrollAccumulator >= 40 { scrollAccumulator = 0; previous() }
    }

    // MARK: Page counter

    override func mouseMoved(with e: NSEvent) { showCounter() }

    /// Show "n / total" on every page change; it fades out again after 2 s.
    @objc private func pageChanged(_ note: Notification) {
        showCounter()
    }

    private func updateCounter() {
        guard let doc = document, let page = currentPage else { return }
        counter.stringValue = "\(doc.index(for: page) + 1) / \(doc.pageCount)"
        needsLayout = true
    }

    private func showCounter() {
        updateCounter()
        counter.animator().alphaValue = 1
        counterTask?.cancel()
        counterTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(2))
            guard !Task.isCancelled else { return }
            await NSAnimationContext.runAnimationGroup { ctx in
                ctx.duration = 0.4
                self?.counter.animator().alphaValue = 0
            }
        }
    }
}
