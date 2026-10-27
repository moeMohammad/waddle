import AppKit
import PDFKit

/// Full-screen, one page at a time, on a chosen screen. Uses the same PDFDocument as the tab.
final class PresentationController {
    private let view = PresentationPDFView()
    private var window: PresentationWindow?
    private var activity: NSObjectProtocol?
    private var stopped = false
    var onExit: ((PDFPage?) -> Void)?

    /// The screen with this localized name, or nil for "same screen as the window"
    /// (also when that screen is no longer connected).
    static func screen(named name: String) -> NSScreen? {
        guard !name.isEmpty else { return nil }
        return NSScreen.screens.first { $0.localizedName == name }
    }

    func start(document: PDFDocument, at page: PDFPage, on screen: NSScreen) {
        // A borderless window above the menu bar and Dock covers just that screen,
        // so the presenter's other screen keeps working normally.
        let w = PresentationWindow(contentRect: screen.frame, styleMask: .borderless,
                                   backing: .buffered, defer: false)
        w.level = NSWindow.Level(rawValue: NSWindow.Level.mainMenu.rawValue + 1)
        w.collectionBehavior = [.fullScreenAuxiliary, .canJoinAllSpaces]
        w.backgroundColor = .black
        w.isReleasedWhenClosed = false
        w.hasShadow = false
        w.setFrame(screen.frame, display: false)
        view.frame = NSRect(origin: .zero, size: screen.frame.size)
        view.autoresizingMask = [.width, .height]
        w.contentView = view

        view.document = document
        view.displayMode = .singlePage
        view.displaysPageBreaks = false
        view.pageShadowsEnabled = false
        view.autoScales = true                    // fit the whole page on screen
        view.backgroundColor = .black
        view.hideScrollers()
        view.go(to: page)
        view.onExit = { [weak self] in self?.stop() }

        window = w
        w.makeKeyAndOrderFront(nil)
        w.makeFirstResponder(view)
        NSApp.activate()
        NSCursor.setHiddenUntilMouseMoves(true)
        activity = ProcessInfo.processInfo.beginActivity(
            options: [.idleDisplaySleepDisabled, .userInitiated], reason: "Presenting")
    }

    func stop() {
        guard !stopped else { return }
        stopped = true
        let page = view.currentPage
        view.onExit = nil
        window?.orderOut(nil)
        window?.close()
        view.document = nil
        window = nil
        if let activity { ProcessInfo.processInfo.endActivity(activity) }
        activity = nil
        onExit?(page)                             // the tab jumps to the page you ended on
        onExit = nil
    }
}

/// A borderless window has to opt in to keyboard focus.
final class PresentationWindow: NSWindow {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
}
