import AppKit

final class DocumentSplitViewController: NSSplitViewController {
    let reader: ReaderViewController
    let sidebar: SidebarViewController

    init(document: WaddleDocument) {
        reader = ReaderViewController(document: document)
        sidebar = SidebarViewController(pdfView: reader.pdfView, document: document)
        super.init(nibName: nil, bundle: nil)
        let sidebarItem = NSSplitViewItem(sidebarWithViewController: sidebar)
        sidebarItem.minimumThickness = 180
        sidebarItem.maximumThickness = 320
        addSplitViewItem(sidebarItem)
        addSplitViewItem(NSSplitViewItem(viewController: reader))
        splitView.autosaveName = "WaddleSplit"
    }

    required init?(coder: NSCoder) { fatalError() }

    /// Called once the PDF is readable (after unlocking an encrypted file).
    func showDocument(state: Preferences.FileState?) {
        reader.showDocument(state: state)
        sidebar.reload()
    }
}
