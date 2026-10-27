import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate {
    private lazy var settings = SettingsWindowController()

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

    @objc func showHelp(_ sender: Any?) { NSWorkspace.shared.open(Self.homepage) }

    @objc func showAbout(_ sender: Any?) {
        let credits = NSAttributedString(
            string: "Built with Apple PDFKit.",
            attributes: [.font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize),
                         .foregroundColor: NSColor.secondaryLabelColor])
        NSApp.orderFrontStandardAboutPanel(options: [.credits: credits])
    }
}
