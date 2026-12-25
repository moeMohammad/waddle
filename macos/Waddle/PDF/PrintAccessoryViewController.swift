import AppKit
import PDFKit

/// Collapsible "Waddle" section in the macOS Print sheet, matching Apple Preview's options:
/// Auto Rotate, Show Annotations, Scale vs Scale to Fit (Print Entire Image / Fill Entire Paper),
/// and Copies per page. The options live in the panel's print info, where `PrintView` reads them.
final class PrintAccessoryViewController: NSViewController, NSPrintPanelAccessorizing, NSTextFieldDelegate {
    private let pdf: PDFDocument

    /// Counts the changes to `options`. NSPrintPanel observes it to redraw the preview.
    @objc private(set) dynamic var changes = 0

    private var autoRotateCheck: NSButton!
    private var showAnnotationsCheck: NSButton!
    private var scaleRadio: NSButton!
    private var scaleField: NSTextField!
    private var scaleToFitRadio: NSButton!
    private var fitEntireRadio: NSButton!
    private var fillPaperRadio: NSButton!
    private var copiesPopup: NSPopUpButton!
    private var printInfoObservers: [NSKeyValueObservation] = []
    /// The choice under Scale to Fit, which stays the same while Scale is selected.
    private var fitMode = PrintOptions.ScalingMode.scaleToFit

    init(document: PDFDocument) {
        self.pdf = document
        super.init(nibName: nil, bundle: nil)
        self.title = "Waddle"
    }

    required init?(coder: NSCoder) { fatalError() }

    private var printInfo: NSPrintInfo? { representedObject as? NSPrintInfo }
    private var options: PrintOptions {
        get { printInfo.map(PrintOptions.read) ?? PrintOptions() }
        set {
            guard let printInfo else { return }
            newValue.write(to: printInfo)
            changes += 1        // last: the panel reads the print info as soon as this changes
        }
    }

    override var representedObject: Any? {
        didSet {
            printInfoObservers = []
            guard let info = printInfo else { return }
            if isViewLoaded { syncControls() }
            // Keep the displayed fit % current when the user changes Paper Size or Orientation.
            printInfoObservers = [
                info.observe(\.paperSize) { [weak self] _, _ in
                    MainActor.assumeIsolated { self?.updateScaleFieldDisplay() }
                },
                info.observe(\.orientation) { [weak self] _, _ in
                    MainActor.assumeIsolated { self?.updateScaleFieldDisplay() }
                },
            ]
        }
    }

    override func loadView() {
        let root = NSView()
        root.translatesAutoresizingMaskIntoConstraints = false

        autoRotateCheck = NSButton(checkboxWithTitle: "Auto Rotate", target: self, action: #selector(autoRotateChanged(_:)))
        showAnnotationsCheck = NSButton(checkboxWithTitle: "Show Annotations", target: self,
                                        action: #selector(showAnnotationsChanged(_:)))

        scaleRadio = NSButton(radioButtonWithTitle: "Scale:", target: self, action: #selector(scalingRadioChanged(_:)))
        scaleRadio.tag = PrintOptions.ScalingMode.scale.rawValue

        scaleField = NSTextField(string: "100%")
        scaleField.alignment = .right
        scaleField.delegate = self
        scaleField.widthAnchor.constraint(equalToConstant: 72).isActive = true

        scaleToFitRadio = NSButton(radioButtonWithTitle: "Scale to Fit:", target: self,
                                   action: #selector(scalingRadioChanged(_:)))
        scaleToFitRadio.tag = PrintOptions.ScalingMode.scaleToFit.rawValue

        fitEntireRadio = NSButton(radioButtonWithTitle: "Print Entire Image", target: self,
                                  action: #selector(fitModeRadioChanged(_:)))
        fitEntireRadio.tag = PrintOptions.ScalingMode.scaleToFit.rawValue

        fillPaperRadio = NSButton(radioButtonWithTitle: "Fill Entire Paper", target: self,
                                  action: #selector(fitModeRadioChanged(_:)))
        fillPaperRadio.tag = PrintOptions.ScalingMode.scaleToFill.rawValue

        let copiesLabel = NSTextField(labelWithString: "Copies per page:")
        copiesPopup = NSPopUpButton()
        for count in PrintOptions.allowedCopiesPerPage {
            copiesPopup.addItem(withTitle: "\(count)")
            copiesPopup.lastItem?.tag = count
        }
        copiesPopup.target = self
        copiesPopup.action = #selector(copiesChanged(_:))
        copiesPopup.widthAnchor.constraint(equalToConstant: 72).isActive = true

        let fitStack = NSStackView(views: [fitEntireRadio, fillPaperRadio])
        fitStack.orientation = .vertical
        fitStack.alignment = .leading
        fitStack.spacing = 4

        let grid = NSGridView(views: [
            [autoRotateCheck, showAnnotationsCheck],
            [scaleRadio, scaleField],
            [scaleToFitRadio, fitStack],
            [copiesLabel, copiesPopup],
        ])
        grid.translatesAutoresizingMaskIntoConstraints = false
        grid.rowSpacing = 8
        grid.columnSpacing = 14
        grid.yPlacement = .center
        grid.row(at: 2).yPlacement = .top

        root.addSubview(grid)
        NSLayoutConstraint.activate([
            grid.topAnchor.constraint(equalTo: root.topAnchor, constant: 10),
            grid.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -10),
            grid.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 12),
            grid.trailingAnchor.constraint(lessThanOrEqualTo: root.trailingAnchor, constant: -12),
        ])

        self.view = root
        syncControls()
    }

    // MARK: Showing the options

    private func syncControls() {
        let options = self.options
        let mode = options.scalingMode
        if mode != .scale { fitMode = mode }
        autoRotateCheck.state = options.autoRotate ? .on : .off
        showAnnotationsCheck.state = options.showAnnotations ? .on : .off
        scaleRadio.state = mode == .scale ? .on : .off
        scaleToFitRadio.state = mode != .scale ? .on : .off
        fitEntireRadio.state = fitMode == .scaleToFit ? .on : .off
        fillPaperRadio.state = fitMode == .scaleToFill ? .on : .off
        fitEntireRadio.isEnabled = mode != .scale
        fillPaperRadio.isEnabled = mode != .scale
        scaleField.isEnabled = mode == .scale
        copiesPopup.selectItem(withTag: options.copiesPerPage)
        updateScaleFieldDisplay()
    }

    private func updateScaleFieldDisplay() {
        guard isViewLoaded else { return }
        let options = self.options
        if options.scalingMode == .scale {
            scaleField.stringValue = Self.percent(options.scalePercent)
        } else if let info = printInfo, let page = pdf.page(at: 0) {
            let pct = PrintOptions.effectiveScalePercent(for: page, info: info, options: options)
            scaleField.stringValue = "\(Int(round(pct)))%"
        }
    }

    /// With up to two decimals: ending an edit can read the field twice, so it must show what was typed.
    private static func percent(_ value: Double) -> String { String(format: "%g%%", (value * 100).rounded() / 100) }

    // MARK: Actions

    @objc private func autoRotateChanged(_ sender: NSButton) {
        options.autoRotate = sender.state == .on
        updateScaleFieldDisplay()
    }

    @objc private func showAnnotationsChanged(_ sender: NSButton) {
        options.showAnnotations = sender.state == .on
    }

    @objc private func scalingRadioChanged(_ sender: NSButton) {
        var opts = options
        if sender.tag == PrintOptions.ScalingMode.scale.rawValue {
            if opts.scalingMode != .scale, let info = printInfo, let page = pdf.page(at: 0) {
                opts.scalePercent = round(PrintOptions.effectiveScalePercent(for: page, info: info, options: opts))
            }
            opts.scalingMode = .scale
        } else {
            opts.scalingMode = fitMode
        }
        options = opts
        syncControls()
    }

    @objc private func fitModeRadioChanged(_ sender: NSButton) {
        guard let mode = PrintOptions.ScalingMode(rawValue: sender.tag) else { return }
        options.scalingMode = mode
        syncControls()
    }

    func controlTextDidEndEditing(_ obj: Notification) {
        applyScaleFieldText()
    }

    private func applyScaleFieldText() {
        let cleaned = scaleField.stringValue.replacingOccurrences(of: "%", with: "").trimmingCharacters(in: .whitespaces)
        if let value = Double(cleaned), value >= 1, value <= 1000 {
            options.scalePercent = value
        }
        updateScaleFieldDisplay()
    }

    @objc private func copiesChanged(_ sender: NSPopUpButton) {
        guard let tag = sender.selectedItem?.tag else { return }
        options.copiesPerPage = tag
        updateScaleFieldDisplay()
    }

    // MARK: NSPrintPanelAccessorizing

    func keyPathsForValuesAffectingPreview() -> Set<String> { [#keyPath(changes)] }

    func localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]] {
        let options = self.options
        let scaleSummary: String
        switch options.scalingMode {
        case .scale: scaleSummary = Self.percent(options.scalePercent)
        case .scaleToFit: scaleSummary = "Scale to Fit (Print Entire Image)"
        case .scaleToFill: scaleSummary = "Scale to Fit (Fill Entire Paper)"
        }
        return [
            [.itemName: "Auto Rotate", .itemDescription: options.autoRotate ? "On" : "Off"],
            [.itemName: "Show Annotations", .itemDescription: options.showAnnotations ? "On" : "Off"],
            [.itemName: "Scale", .itemDescription: scaleSummary],
            [.itemName: "Copies per page", .itemDescription: "\(options.copiesPerPage)"],
        ]
    }
}
