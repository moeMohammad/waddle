import AppKit
import PDFKit

/// Collapsible "Waddle" section in the macOS Print sheet, matching Apple Preview's options:
/// Auto Rotate, Show Annotations, Scale vs Scale to Fit (Print Entire Image / Fill Entire Paper),
/// and Copies per page. Every change updates the live print preview via KVO.
final class PrintAccessoryViewController: NSViewController, NSPrintPanelAccessorizing, NSTextFieldDelegate {
    private let pdf: PDFDocument

    // KVO-observable properties watched by NSPrintPanel to refresh the preview sidebar.
    @objc dynamic var autoRotate: Bool = true
    @objc dynamic var showAnnotations: Bool = true
    @objc dynamic var scalingModeRaw: Int = PrintOptions.ScalingMode.scaleToFit.rawValue
    @objc dynamic var scalePercent: Double = 100
    @objc dynamic var copiesPerPage: Int = 1

    private var autoRotateCheck: NSButton!
    private var showAnnotationsCheck: NSButton!
    private var scaleRadio: NSButton!
    private var scaleField: NSTextField!
    private var scaleToFitRadio: NSButton!
    private var fitEntireRadio: NSButton!
    private var fillPaperRadio: NSButton!
    private var copiesPopup: NSPopUpButton!
    private var printInfoObserver: NSKeyValueObservation?

    init(document: PDFDocument) {
        self.pdf = document
        super.init(nibName: nil, bundle: nil)
        self.title = "Waddle"
    }

    required init?(coder: NSCoder) { fatalError() }

    private var printInfo: NSPrintInfo? { representedObject as? NSPrintInfo }

    override var representedObject: Any? {
        didSet {
            printInfoObserver = nil
            guard let info = printInfo else { return }
            let opts = PrintOptions.read(from: info)
            autoRotate = opts.autoRotate
            showAnnotations = opts.showAnnotations
            scalingModeRaw = opts.scalingMode.rawValue
            scalePercent = opts.scalePercent
            copiesPerPage = opts.copiesPerPage
            opts.write(to: info)
            if isViewLoaded { syncControls() }
            // Keep the displayed fit % current when the user changes Paper Size or Orientation.
            printInfoObserver = info.observe(\.paperSize, options: [.new]) { [weak self] _, _ in
                MainActor.assumeIsolated { self?.updateScaleFieldDisplay() }
            }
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
        scaleField.target = self
        scaleField.action = #selector(scaleFieldCommitted(_:))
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
        grid.xPlacement = .leading
        grid.yPlacement = .center
        grid.row(at: 2).yPlacement = .top
        grid.column(at: 0).xPlacement = .leading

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

    // MARK: Sync & persistence

    private func currentOptions() -> PrintOptions {
        PrintOptions(
            autoRotate: autoRotate,
            scalingMode: PrintOptions.ScalingMode(rawValue: scalingModeRaw) ?? .scaleToFit,
            scalePercent: scalePercent,
            showAnnotations: showAnnotations,
            copiesPerPage: copiesPerPage
        )
    }

    private func writeOptions(_ options: PrintOptions) {
        guard let info = printInfo else { return }
        options.write(to: info)
    }

    private func syncControls() {
        let mode = PrintOptions.ScalingMode(rawValue: scalingModeRaw) ?? .scaleToFit
        autoRotateCheck.state = autoRotate ? .on : .off
        showAnnotationsCheck.state = showAnnotations ? .on : .off
        scaleRadio.state = mode == .scale ? .on : .off
        scaleToFitRadio.state = mode != .scale ? .on : .off
        fitEntireRadio.state = mode != .scaleToFill ? .on : .off
        fillPaperRadio.state = mode == .scaleToFill ? .on : .off
        fitEntireRadio.isEnabled = mode != .scale
        fillPaperRadio.isEnabled = mode != .scale
        scaleField.isEnabled = mode == .scale
        copiesPopup.selectItem(withTag: copiesPerPage)
        updateScaleFieldDisplay()
    }

    private func updateScaleFieldDisplay() {
        guard isViewLoaded else { return }
        let mode = PrintOptions.ScalingMode(rawValue: scalingModeRaw) ?? .scaleToFit
        if mode == .scale {
            scaleField.stringValue = "\(Int(round(scalePercent)))%"
        } else if let info = printInfo, let page = pdf.page(at: 0) {
            let pct = PrintOptions.effectiveScalePercent(for: page, info: info, options: currentOptions())
            scaleField.stringValue = "\(Int(round(pct)))%"
        }
    }

    // MARK: Actions (write to printInfo BEFORE assigning @objc dynamic properties so synchronous
    // KVO observers in NSPrintPanel immediately read the updated PrintOptions.)

    @objc private func autoRotateChanged(_ sender: NSButton) {
        let value = sender.state == .on
        var opts = currentOptions()
        opts.autoRotate = value
        writeOptions(opts)
        autoRotate = value
        updateScaleFieldDisplay()
    }

    @objc private func showAnnotationsChanged(_ sender: NSButton) {
        let value = sender.state == .on
        var opts = currentOptions()
        opts.showAnnotations = value
        writeOptions(opts)
        showAnnotations = value
    }

    @objc private func scalingRadioChanged(_ sender: NSButton) {
        var opts = currentOptions()
        if sender.tag == PrintOptions.ScalingMode.scale.rawValue {
            if let info = printInfo, let page = pdf.page(at: 0),
               scalingModeRaw != PrintOptions.ScalingMode.scale.rawValue {
                opts.scalePercent = round(PrintOptions.effectiveScalePercent(for: page, info: info, options: opts))
            }
            opts.scalingMode = .scale
        } else {
            opts.scalingMode = fillPaperRadio.state == .on ? .scaleToFill : .scaleToFit
        }
        writeOptions(opts)
        scalePercent = opts.scalePercent
        scalingModeRaw = opts.scalingMode.rawValue
        syncControls()
    }

    @objc private func fitModeRadioChanged(_ sender: NSButton) {
        guard let mode = PrintOptions.ScalingMode(rawValue: sender.tag) else { return }
        var opts = currentOptions()
        opts.scalingMode = mode
        writeOptions(opts)
        scalingModeRaw = mode.rawValue
        syncControls()
    }

    @objc private func scaleFieldCommitted(_ sender: NSTextField) {
        applyScaleFieldText()
    }

    func controlTextDidEndEditing(_ obj: Notification) {
        applyScaleFieldText()
    }

    private func applyScaleFieldText() {
        let cleaned = scaleField.stringValue.replacingOccurrences(of: "%", with: "").trimmingCharacters(in: .whitespaces)
        if let value = Double(cleaned), value >= 1, value <= 1000 {
            var opts = currentOptions()
            opts.scalePercent = value
            writeOptions(opts)
            scalePercent = value
        }
        updateScaleFieldDisplay()
    }

    @objc private func copiesChanged(_ sender: NSPopUpButton) {
        guard let tag = sender.selectedItem?.tag else { return }
        var opts = currentOptions()
        opts.copiesPerPage = tag
        writeOptions(opts)
        copiesPerPage = tag
        updateScaleFieldDisplay()
    }

    // MARK: NSPrintPanelAccessorizing

    func keyPathsForValuesAffectingPreview() -> Set<String> {
        ["autoRotate", "showAnnotations", "scalingModeRaw", "scalePercent", "copiesPerPage"]
    }

    func localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]] {
        let mode = PrintOptions.ScalingMode(rawValue: scalingModeRaw) ?? .scaleToFit
        let scaleSummary: String
        switch mode {
        case .scale: scaleSummary = "\(Int(round(scalePercent)))%"
        case .scaleToFit: scaleSummary = "Scale to Fit (Print Entire Image)"
        case .scaleToFill: scaleSummary = "Scale to Fit (Fill Entire Paper)"
        }
        return [
            [.itemName: "Auto Rotate", .itemDescription: autoRotate ? "On" : "Off"],
            [.itemName: "Show Annotations", .itemDescription: showAnnotations ? "On" : "Off"],
            [.itemName: "Scale", .itemDescription: scaleSummary],
            [.itemName: "Copies per page", .itemDescription: "\(copiesPerPage)"],
        ]
    }
}
