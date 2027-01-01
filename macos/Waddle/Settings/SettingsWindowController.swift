import AppKit
import SwiftUI

final class SettingsWindowController: NSWindowController {
    init() {
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 460, height: 420),
                              styleMask: [.titled, .closable], backing: .buffered, defer: false)
        window.title = "Waddle Settings"
        window.contentView = NSHostingView(rootView: SettingsView())
        window.center()
        super.init(window: window)
    }

    required init?(coder: NSCoder) { fatalError() }
}

struct SettingsView: View {
    @AppStorage(Preferences.Key.openInTabs) private var openInTabs = true
    @AppStorage(Preferences.Key.rememberLastPage) private var rememberLastPage = true
    @AppStorage(Preferences.Key.restoreSession) private var restoreSession = true
    @AppStorage(Preferences.Key.checkForUpdatesAutomatically) private var checkForUpdates = true
    @AppStorage(Preferences.Key.wheelSpeedPercent) private var wheelSpeedPercent = Preferences.defaultWheelSpeed
    @AppStorage(Preferences.Key.penWidth) private var penWidth = 2.0
    @AppStorage(Preferences.Key.presentationScreen) private var presentationScreen = ""
    // Preferences.registerDefaults has the default colours.
    @AppStorage(Preferences.Key.highlightColor) private var highlight: String?
    @AppStorage(Preferences.Key.underlineColor) private var underline: String?
    @AppStorage(Preferences.Key.strikeColor) private var strike: String?
    @AppStorage(Preferences.Key.noteColor) private var note: String?
    @AppStorage(Preferences.Key.penColor) private var pen: String?
    @AppStorage(Preferences.Key.textColor) private var text: String?
    @State private var screens = NSScreen.screens.map(\.localizedName)

    var body: some View {
        Form {
            Section("General") {
                Toggle("Open documents in tabs", isOn: $openInTabs)
                Toggle("Reopen files where you left off", isOn: $rememberLastPage)
                Toggle("Reopen the previous tabs when Waddle starts without files", isOn: $restoreSession)
                Toggle("Check for updates automatically", isOn: $checkForUpdates)
                Stepper(value: $wheelSpeedPercent, in: Preferences.minWheelSpeed...Preferences.maxWheelSpeed, step: 25) {
                    Text("Mouse wheel speed: \(wheelSpeedPercent)%")
                }
                .help("How far the document moves per mouse wheel notch. The default is 100%.")
            }
            Section("Annotations") {
                ColorPicker("Highlight", selection: color($highlight), supportsOpacity: false)
                ColorPicker("Underline", selection: color($underline), supportsOpacity: false)
                ColorPicker("Strike-out", selection: color($strike), supportsOpacity: false)
                ColorPicker("Note", selection: color($note), supportsOpacity: false)
                ColorPicker("Text box", selection: color($text), supportsOpacity: false)
                ColorPicker("Pen", selection: color($pen), supportsOpacity: false)
                Stepper(value: $penWidth, in: 0.5...12, step: 0.5) {
                    Text("Pen width: \(penWidth, specifier: "%.1f") pt")
                }
            }
            Section("Presentation") {
                Picker("Present on", selection: $presentationScreen) {
                    Text("Same screen as window").tag("")
                    ForEach(screens, id: \.self) { Text($0).tag($0) }
                }
            }
        }
        .formStyle(.grouped)
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didChangeScreenParametersNotification)) { _ in
            screens = NSScreen.screens.map(\.localizedName)
        }
        .frame(width: 460)
        .fixedSize(horizontal: false, vertical: true)
    }

    private func color(_ hex: Binding<String?>) -> Binding<Color> {
        Binding(
            get: { Color(nsColor: hex.wrappedValue.flatMap(NSColor.init(hex:)) ?? .black) },
            set: { hex.wrappedValue = NSColor($0).hexString })
    }
}
