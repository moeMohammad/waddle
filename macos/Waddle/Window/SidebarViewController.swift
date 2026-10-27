import AppKit
import PDFKit

/// Thumbnails | Outline, switched by a segmented control.
final class SidebarViewController: NSViewController {
    private unowned let pdfView: PDFView
    private let thumbnails = PDFThumbnailView()
    private let outline: OutlineViewController
    private let picker = NSSegmentedControl(labels: ["Thumbnails", "Outline"],
                                            trackingMode: .selectOne, target: nil, action: nil)

    init(pdfView: PDFView) {
        self.pdfView = pdfView
        outline = OutlineViewController(pdfView: pdfView)
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        let v = NSView(frame: NSRect(x: 0, y: 0, width: 200, height: 600))
        picker.target = self
        picker.action = #selector(switchPane(_:))
        picker.selectedSegment = 0
        picker.segmentDistribution = .fillEqually
        picker.controlSize = .small
        thumbnails.pdfView = pdfView
        thumbnails.thumbnailSize = NSSize(width: 120, height: 160)
        thumbnails.backgroundColor = .clear
        addChild(outline)
        let outlineView = outline.view
        outlineView.isHidden = true
        for sub in [picker, thumbnails, outlineView] {
            sub.translatesAutoresizingMaskIntoConstraints = false
            v.addSubview(sub)
        }
        NSLayoutConstraint.activate([
            picker.topAnchor.constraint(equalTo: v.safeAreaLayoutGuide.topAnchor, constant: 6),
            picker.leadingAnchor.constraint(equalTo: v.leadingAnchor, constant: 10),
            picker.trailingAnchor.constraint(equalTo: v.trailingAnchor, constant: -10),
        ])
        for pane in [thumbnails, outlineView] {
            NSLayoutConstraint.activate([
                pane.topAnchor.constraint(equalTo: picker.bottomAnchor, constant: 6),
                pane.bottomAnchor.constraint(equalTo: v.bottomAnchor),
                pane.leadingAnchor.constraint(equalTo: v.leadingAnchor),
                pane.trailingAnchor.constraint(equalTo: v.trailingAnchor),
            ])
        }
        view = v
    }

    func reload() {
        thumbnails.pdfView = pdfView
        outline.reload()
        // No table of contents: default to thumbnails.
        if !outline.hasOutline { picker.selectedSegment = 0 }
        switchPane(picker)
    }

    @objc private func switchPane(_ sender: NSSegmentedControl) {
        let showOutline = sender.selectedSegment == 1
        thumbnails.isHidden = showOutline
        outline.view.isHidden = !showOutline
    }
}
