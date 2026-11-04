import AppKit
import PDFKit

/// The presenter's own screen: current and next slide, elapsed time and speaker notes (the sticky
/// notes on the page). Without an audience window it works alone, for rehearsing.
final class PresenterWindowController: NSWindowController, NSWindowDelegate {
    private let pdf: PDFDocument
    private let audience: PresentationController?
    private var index: Int
    private let currentImage = NSImageView()
    private let nextImage = NSImageView()
    private let position = NSTextField(labelWithString: "")
    private let clock = NSTextField(labelWithString: "00:00")
    private let nextCaption = NSTextField(labelWithString: "Next")
    private let notes = NSTextView()
    private var timer: Timer?
    private var started = Date()
    private var exited = false

    /// Called once, with the page the presenter ended on.
    var onExit: ((PDFPage?) -> Void)?

    init(document: PDFDocument, page: PDFPage, screen: NSScreen?, audience: PresentationController?) {
        pdf = document
        self.audience = audience
        index = max(0, document.index(for: page))
        let frame = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1100, height: 700)
        let window = NSWindow(contentRect: frame, styleMask: [.titled, .closable, .miniaturizable, .resizable],
                              backing: .buffered, defer: false)
        window.title = audience == nil ? "Presenter View (Rehearsal)" : "Presenter View"
        window.minSize = NSSize(width: 640, height: 420)
        window.isReleasedWhenClosed = false
        window.appearance = NSAppearance(named: .darkAqua)
        super.init(window: window)
        window.delegate = self
        if let screen {
            window.setFrame(screen.visibleFrame, display: false)
        } else {
            window.center()
        }
        buildContent(in: window)
    }

    required init?(coder: NSCoder) { fatalError() }

    private func buildContent(in window: NSWindow) {
        let content = PresenterContentView()
        content.onKey = { [weak self] e in self?.key(e) }
        content.wantsLayer = true
        content.layer?.backgroundColor = NSColor.black.cgColor
        window.contentView = content

        for image in [currentImage, nextImage] {
            image.imageScaling = .scaleProportionallyUpOrDown
            image.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            image.setContentCompressionResistancePriority(.defaultLow, for: .vertical)
        }
        position.font = .monospacedDigitSystemFont(ofSize: 18, weight: .medium)
        position.textColor = .white
        clock.font = .monospacedDigitSystemFont(ofSize: 28, weight: .semibold)
        clock.textColor = .white
        clock.alignment = .right
        clock.toolTip = "Press R to restart the timer"
        nextCaption.textColor = .secondaryLabelColor

        notes.isEditable = false
        notes.drawsBackground = false
        notes.textColor = .white
        notes.font = .systemFont(ofSize: 17)
        notes.textContainerInset = NSSize(width: 4, height: 4)
        let notesScroll = NSScrollView()
        notesScroll.documentView = notes
        notesScroll.hasVerticalScroller = true
        notesScroll.drawsBackground = false
        notes.autoresizingMask = [.width]

        for v in [currentImage, nextImage, position, clock, nextCaption, notesScroll] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            position.topAnchor.constraint(equalTo: content.topAnchor, constant: 14),
            position.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 18),
            clock.centerYAnchor.constraint(equalTo: position.centerYAnchor),
            clock.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -18),

            currentImage.topAnchor.constraint(equalTo: position.bottomAnchor, constant: 14),
            currentImage.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 18),
            currentImage.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -18),
            currentImage.widthAnchor.constraint(equalTo: content.widthAnchor, multiplier: 0.62),

            nextCaption.topAnchor.constraint(equalTo: currentImage.topAnchor),
            nextCaption.leadingAnchor.constraint(equalTo: currentImage.trailingAnchor, constant: 18),

            nextImage.topAnchor.constraint(equalTo: nextCaption.bottomAnchor, constant: 6),
            nextImage.leadingAnchor.constraint(equalTo: nextCaption.leadingAnchor),
            nextImage.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -18),
            nextImage.heightAnchor.constraint(equalTo: content.heightAnchor, multiplier: 0.38),

            notesScroll.topAnchor.constraint(equalTo: nextImage.bottomAnchor, constant: 12),
            notesScroll.leadingAnchor.constraint(equalTo: nextCaption.leadingAnchor),
            notesScroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -18),
            notesScroll.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -18),
        ])
        window.initialFirstResponder = content
    }

    func start() {
        started = Date()
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        window?.makeKeyAndOrderFront(nil)
        window?.layoutIfNeeded()
        refresh()
    }

    /// The audience window moved to another page.
    func show(page: PDFPage) {
        let i = pdf.index(for: page)
        guard i >= 0, i != index else { return }
        index = i
        refresh()
    }

    private func tick() {
        let seconds = Int(Date().timeIntervalSince(started))
        clock.stringValue = String(format: "%02d:%02d", seconds / 60, seconds % 60)
    }

    private func refresh() {
        let total = pdf.pageCount
        position.stringValue = "Slide \(index + 1) of \(total)"
        currentImage.image = image(at: index, in: currentImage)
        nextImage.image = index + 1 < total ? image(at: index + 1, in: nextImage) : nil
        nextCaption.stringValue = index + 1 < total ? "Next" : "End of presentation"
        notes.string = pdf.page(at: index).map(AnnotationIndex.speakerNotes(on:)) ?? ""
    }

    private func image(at i: Int, in view: NSImageView) -> NSImage? {
        guard let page = pdf.page(at: i) else { return nil }
        let scale = window?.backingScaleFactor ?? 2
        let size = NSSize(width: max(view.bounds.width, 200) * scale, height: max(view.bounds.height, 150) * scale)
        return page.thumbnail(of: size, for: .cropBox)
    }

    private func key(_ e: NSEvent) {
        if e.charactersIgnoringModifiers?.lowercased() == "r" {
            started = Date()
            tick()
        } else if let audience {
            audience.forward(e)
        } else if e.keyCode == 53 {
            window?.close()
        } else {
            switch e.specialKey {
            case .rightArrow?, .downArrow?, .pageDown?, .carriageReturn?, .enter?, .newline?: go(to: index + 1)
            case .leftArrow?, .upArrow?, .pageUp?, .delete?: go(to: index - 1)
            case .home?: go(to: 0)
            case .end?: go(to: pdf.pageCount - 1)
            default:
                if e.charactersIgnoringModifiers == " " { go(to: index + 1) }
            }
        }
    }

    private func go(to i: Int) {
        guard i >= 0, i < pdf.pageCount, i != index else { return }
        index = i
        refresh()
    }

    func windowDidResize(_ notification: Notification) { refresh() }

    func windowWillClose(_ notification: Notification) { finish() }

    /// Ends the session from either side, without closing a window that is already closing.
    func finish() {
        guard !exited else { return }
        exited = true
        timer?.invalidate()
        timer = nil
        let page = pdf.page(at: index)
        window?.delegate = nil
        window?.close()
        onExit?(page)
        onExit = nil
    }
}

private final class PresenterContentView: NSView {
    var onKey: ((NSEvent) -> Void)?
    override var acceptsFirstResponder: Bool { true }
    override func keyDown(with e: NSEvent) { onKey?(e) }
}
