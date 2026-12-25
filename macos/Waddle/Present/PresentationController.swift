import AppKit
import PDFKit

/// Full-screen, one page at a time, on a chosen screen. Uses the same PDFDocument as the tab.
final class PresentationController {
    private let view = PresentationPDFView()
    private var window: PresentationWindow?
    private var activity: NSObjectProtocol?
    /// Called with the number of the page the presentation ended on.
    var onExit: ((Int?) -> Void)?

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
        w.contentView = view

        view.document = document
        view.displayMode = .singlePage
        view.displaysPageBreaks = false
        view.pageShadowsEnabled = false
        view.autoScales = true                    // fit the whole page on screen
        view.backgroundColor = .black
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
        let page = view.currentPage.flatMap { view.document?.index(for: $0) }
        view.onExit = nil
        window?.close()
        view.document = nil
        if let activity { ProcessInfo.processInfo.endActivity(activity) }
        onExit?(page)                             // the tab jumps to the page you ended on
    }
}

/// A borderless window has to opt in to keyboard focus.
final class PresentationWindow: NSWindow {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
}
