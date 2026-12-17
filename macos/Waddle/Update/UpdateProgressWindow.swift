import AppKit

/// A small window with a progress bar and a Cancel button, shown while an update downloads
/// and is prepared.
final class UpdateProgressWindow: NSWindowController {
    private let label = NSTextField(labelWithString: "")
    private let bar = NSProgressIndicator()
    private let cancelButton = NSButton(title: "Cancel", target: nil, action: nil)
    var onCancel: (() -> Void)?

    init(message: String) {
        let window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 380, height: 110),
                             styleMask: [.titled], backing: .buffered, defer: false)
        window.title = "Updating Waddle"
        window.isReleasedWhenClosed = false
        super.init(window: window)

        label.stringValue = message
        bar.style = .bar
        bar.isIndeterminate = false
        bar.minValue = 0
        bar.maxValue = 1
        cancelButton.target = self
        cancelButton.action = #selector(cancel(_:))
        cancelButton.keyEquivalent = "\u{1b}"

        let content = NSView()
        for view in [label, bar, cancelButton] as [NSView] {
            view.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(view)
        }
        NSLayoutConstraint.activate([
            content.widthAnchor.constraint(equalToConstant: 380),
            label.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            label.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            label.trailingAnchor.constraint(lessThanOrEqualTo: content.trailingAnchor, constant: -20),
            bar.topAnchor.constraint(equalTo: label.bottomAnchor, constant: 10),
            bar.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            bar.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            cancelButton.topAnchor.constraint(equalTo: bar.bottomAnchor, constant: 12),
            cancelButton.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            cancelButton.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16),
        ])
        window.contentView = content
        window.center()
    }

    required init?(coder: NSCoder) { fatalError() }

    func show() {
        showWindow(nil)
        window?.makeKeyAndOrderFront(nil)
    }

    func setProgress(_ fraction: Double) {
        bar.doubleValue = min(max(fraction, 0), 1)
    }

    /// After the download: verifying, unpacking and copying can't be cancelled halfway.
    func showPreparing(_ message: String) {
        label.stringValue = message
        bar.isIndeterminate = true
        bar.startAnimation(nil)
        cancelButton.isEnabled = false
    }

    @objc private func cancel(_ sender: Any?) {
        cancelButton.isEnabled = false
        onCancel?()
    }
}
