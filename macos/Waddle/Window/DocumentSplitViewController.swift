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
        sidebarItem.canCollapse = true
        addSplitViewItem(sidebarItem)
        addSplitViewItem(NSSplitViewItem(viewController: reader))
        splitView.autosaveName = "WaddleSplit"
    }

    required init?(coder: NSCoder) { fatalError() }

    /// Called once the PDF is readable (after unlocking an encrypted file).
    func showDocument() {
        reader.showDocument()
        sidebar.reload()
    }

    var isSidebarVisible: Bool { !(splitViewItems.first?.isCollapsed ?? true) }

    override func validateUserInterfaceItem(_ item: NSValidatedUserInterfaceItem) -> Bool {
        if item.action == #selector(toggleSidebar(_:)), let menuItem = item as? NSMenuItem {
            menuItem.title = isSidebarVisible ? "Hide Sidebar" : "Show Sidebar"
        }
        return super.validateUserInterfaceItem(item)
    }
}
