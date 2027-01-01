import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuItemValidation {
    private lazy var settings = SettingsWindowController()
    private lazy var updates = UpdateController()
    private var closedDocuments: [URL] = []
    private var isTerminating = false

    static let homepage = URL(string: "https://github.com/moeMohammad/waddle")!

    /// Unit tests run inside the app; they must not get an Open panel.
    private var isRunningTests: Bool {
        ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil
    }

    /// Before documents open, which read the settings: AppKit opens a file named on the command line before
    /// `applicationDidFinishLaunching`.
    func applicationWillFinishLaunching(_ notification: Notification) {
        Preferences.registerDefaults()
        if !isRunningTests { SettingsMigration.migrateFromSandboxContainer() }
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        if !isRunningTests { updates.start() }
        // Launched without files (not from Finder): restore the previous session or show the Open panel.
        let isDefaultLaunch = notification.userInfo?[NSApplication.launchIsDefaultUserInfoKey] as? Bool ?? true
        if !isRunningTests {
            DispatchQueue.main.async { [weak self] in
                guard let self, NSDocumentController.shared.documents.isEmpty else { return }
                self.handleDefaultLaunch(isDefaultLaunch: isDefaultLaunch)
            }
        }
    }

    private func handleDefaultLaunch(isDefaultLaunch: Bool) {
        let action = SessionRestore.launchAction(
            isDefaultLaunch: isDefaultLaunch,
            systemKeepsWindows: UserDefaults.standard.bool(forKey: "NSQuitAlwaysKeepsWindows"),
            restoreSessionEnabled: Preferences.restoreSession,
            saved: Preferences.loadSession()
        )
        switch action {
        case .none, .systemRestores:
            break
        case .showOpenPanel:
            NSDocumentController.shared.openDocument(nil)
        case let .restore(paths, activeIndex):
            Task { await self.restoreTabs(paths: paths, activeIndex: activeIndex) }
        }
    }

    private func restoreTabs(paths: [String], activeIndex: Int) async {
        var opened: [(index: Int, document: NSDocument)] = []
        for (index, path) in paths.enumerated() {
            let url = URL(fileURLWithPath: path)
            if let document = await Self.openDocument(at: url) {
                opened.append((index, document))
            }
        }
        guard !opened.isEmpty else {
            if NSDocumentController.shared.documents.isEmpty {
                NSDocumentController.shared.openDocument(nil)
            }
            return
        }
        let target = opened.first { $0.index == activeIndex }?.document
            ?? opened.last { $0.index < activeIndex }?.document
            ?? opened.first?.document
        if let window = target?.windowControllers.first?.window {
            window.tabGroup?.selectedWindow = window
            window.makeKeyAndOrderFront(nil)
        }
    }

    private static func openDocument(at url: URL) async -> NSDocument? {
        await withCheckedContinuation { continuation in
            NSDocumentController.shared.openDocument(withContentsOf: url, display: true) { document, _, _ in
                continuation.resume(returning: document)
            }
        }
    }

    private func saveCurrentSession() {
        guard !isRunningTests, !isTerminating else { return }
        let snapshot = SessionRestore.capture(
            orderedWindows: NSApp.orderedWindows,
            fallbackDocuments: waddleDocuments
        )
        Preferences.saveSession(snapshot)
    }

    // A PDF reader can't create empty documents.
    func applicationShouldOpenUntitledFile(_ sender: NSApplication) -> Bool { false }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !flag, !isRunningTests { NSDocumentController.shared.openDocument(nil) }
        return true
    }

    @objc func showSettings(_ sender: Any?) { settings.showWindow(sender) }

    @objc func checkForUpdates(_ sender: Any?) { updates.checkNow() }

    private var waddleDocuments: [WaddleDocument] {
        NSDocumentController.shared.documents.compactMap { $0 as? WaddleDocument }
    }

    /// AppKit checks for unsaved documents before the delegate hears about quitting, so text
    /// still being typed has to be committed first.
    @objc func quit(_ sender: Any?) {
        for document in waddleDocuments { document.commitEditing() }
        NSApp.terminate(sender)
    }

    /// Windows stay open when the app quits, so they never get to save their state.
    func applicationWillTerminate(_ notification: Notification) {
        saveCurrentSession()
        isTerminating = true
        for controller in waddleDocuments.flatMap(\.windowControllers) {
            (controller as? DocumentWindowController)?.saveReadingState()
        }
        // Quitting is certain now: start swapping in an update the user agreed to install.
        updates.applicationWillTerminate()
    }

    // MARK: Reopen closed tab

    func documentClosed(_ url: URL) {
        closedDocuments.removeAll { $0 == url }
        closedDocuments.append(url)
        if closedDocuments.count > 20 { closedDocuments.removeFirst() }
        if !isRunningTests, !isTerminating {
            // Update after the closing window leaves orderedWindows so closing the last tab clears the session.
            DispatchQueue.main.async { [weak self] in self?.saveCurrentSession() }
        }
    }

    @objc func reopenClosedTab(_ sender: Any?) {
        guard let url = closedDocuments.popLast() else { return }
        NSDocumentController.shared.openDocument(withContentsOf: url, display: true) { _, _, error in
            if let error { NSApp.presentError(error) }
        }
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(reopenClosedTab(_:)) { return !closedDocuments.isEmpty }
        if item.action == #selector(checkForUpdates(_:)) { return updates.canCheck }
        return true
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
