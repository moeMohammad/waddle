import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuItemValidation {
    private lazy var settings = SettingsWindowController()
    private var closedDocuments: [URL] = []

    static let homepage = URL(string: "https://github.com/moeMohammad/waddle")!

    /// Unit tests run inside the app; they must not get an Open panel.
    private var isRunningTests: Bool {
        ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        Preferences.registerDefaults()
        NSWindow.allowsAutomaticWindowTabbing = true
        // Launched without files (not from Finder): show the Open panel like Preview does.
        let isDefaultLaunch = notification.userInfo?[NSApplication.launchIsDefaultUserInfoKey] as? Bool ?? true
        if isDefaultLaunch, !isRunningTests {
            DispatchQueue.main.async {
                if NSDocumentController.shared.documents.isEmpty {
                    NSDocumentController.shared.openDocument(nil)
                }
            }
        }
    }

    // A PDF reader can't create empty documents.
    func applicationShouldOpenUntitledFile(_ sender: NSApplication) -> Bool { false }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !flag, !isRunningTests { NSDocumentController.shared.openDocument(nil) }
        return true
    }

    @objc func showSettings(_ sender: Any?) { settings.showWindow(sender) }

    private var waddleDocuments: [WaddleDocument] {
        NSDocumentController.shared.documents.compactMap { $0 as? WaddleDocument }
    }

    /// AppKit checks for unsaved documents before the delegate hears about quitting, so a text box
    /// still being typed has to be committed first.
    @objc func quit(_ sender: Any?) {
        for document in waddleDocuments { document.commitEditing() }
        NSApp.terminate(sender)
    }

    /// Windows stay open when the app quits, so they never get to save their state.
    func applicationWillTerminate(_ notification: Notification) {
        for controller in waddleDocuments.flatMap(\.windowControllers) {
            (controller as? DocumentWindowController)?.saveReadingState()
        }
    }

    // MARK: Reopen closed tab

    func documentClosed(_ url: URL) {
        closedDocuments.removeAll { $0 == url }
        closedDocuments.append(url)
        if closedDocuments.count > 20 { closedDocuments.removeFirst() }
    }

    @objc func reopenClosedTab(_ sender: Any?) {
        guard let url = closedDocuments.popLast() else { return }
        // The sandbox allows a closed file again through the recent list, which holds its access.
        let recent = NSDocumentController.shared.recentDocumentURLs.first { $0.path == url.path }
        NSDocumentController.shared.openDocument(withContentsOf: recent ?? url, display: true) { _, _, error in
            if let error { NSApp.presentError(error) }
        }
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        item.action == #selector(reopenClosedTab(_:)) ? !closedDocuments.isEmpty : true
    }

    @objc func showHelp(_ sender: Any?) { NSWorkspace.shared.open(Self.homepage) }

    @objc func showAbout(_ sender: Any?) {
        let credits = NSAttributedString(
            string: "Built with Apple PDFKit.",
            attributes: [.font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize),
                         .foregroundColor: NSColor.secondaryLabelColor])
        NSApp.orderFrontStandardAboutPanel(options: [.credits: credits])
    }
}
