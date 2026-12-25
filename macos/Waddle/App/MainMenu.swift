import AppKit

/// The whole menu bar, built in code. Items with a nil target go to the first responder,
/// so NSDocument, PDFView and the window controller handle them.
enum MainMenu {
    private static let recents = RecentMenuDelegate()

    static func build() -> NSMenu {
        let main = NSMenu()
        main.addItem(submenu(appMenu()))
        main.addItem(submenu(fileMenu()))
        main.addItem(submenu(editMenu()))
        main.addItem(submenu(viewMenu()))
        main.addItem(submenu(toolsMenu()))
        main.addItem(submenu(presentMenu()))
        let window = windowMenu()
        main.addItem(submenu(window))
        NSApp.windowsMenu = window
        let help = helpMenu()
        main.addItem(submenu(help))
        NSApp.helpMenu = help
        return main
    }

    private static func submenu(_ menu: NSMenu) -> NSMenuItem {
        let item = NSMenuItem(title: menu.title, action: nil, keyEquivalent: "")
        item.submenu = menu
        return item
    }

    private static func item(_ title: String, _ action: Selector?, _ key: String = "",
                             _ mods: NSEvent.ModifierFlags = .command, tag: Int = 0,
                             target: AnyObject? = nil) -> NSMenuItem {
        let i = NSMenuItem(title: title, action: action, keyEquivalent: key)
        i.keyEquivalentModifierMask = mods
        i.tag = tag
        i.target = target
        return i
    }

    private static func appMenu() -> NSMenu {
        let m = NSMenu(title: "Waddle")
        let app = NSApp.delegate
        m.addItem(item("About Waddle", #selector(AppDelegate.showAbout(_:)), target: app))
        m.addItem(item("Check for Updates…", #selector(AppDelegate.checkForUpdates(_:)), target: app))
        m.addItem(.separator())
        m.addItem(item("Settings…", #selector(AppDelegate.showSettings(_:)), ",", target: app))
        m.addItem(.separator())
        let services = NSMenu(title: "Services")
        m.addItem(submenu(services))
        NSApp.servicesMenu = services
        m.addItem(.separator())
        m.addItem(item("Hide Waddle", #selector(NSApplication.hide(_:)), "h"))
        m.addItem(item("Hide Others", #selector(NSApplication.hideOtherApplications(_:)), "h", [.command, .option]))
        m.addItem(item("Show All", #selector(NSApplication.unhideAllApplications(_:))))
        m.addItem(.separator())
        m.addItem(item("Quit Waddle", #selector(AppDelegate.quit(_:)), "q", target: app))
        return m
    }

    private static func fileMenu() -> NSMenu {
        let m = NSMenu(title: "File")
        m.addItem(item("Open…", #selector(NSDocumentController.openDocument(_:)), "o"))
        let recent = NSMenu(title: "Open Recent")
        recent.delegate = recents
        m.addItem(submenu(recent))
        m.addItem(.separator())
        m.addItem(item("Close", #selector(NSWindow.performClose(_:)), "w"))
        m.addItem(item("Reopen Closed Tab", #selector(AppDelegate.reopenClosedTab(_:)), "t", [.command, .shift],
                       target: NSApp.delegate))
        m.addItem(item("Save", #selector(NSDocument.save(_:)), "s"))
        m.addItem(item("Save As…", #selector(NSDocument.saveAs(_:)), "s", [.command, .shift]))
        m.addItem(item("Revert to Saved", #selector(NSDocument.revertToSaved(_:))))
        m.addItem(.separator())
        m.addItem(item("Export Annotations…", #selector(DocumentWindowController.exportAnnotations(_:))))
        m.addItem(.separator())
        m.addItem(item("Page Setup…", #selector(DocumentWindowController.pageSetup(_:)), "p", [.command, .shift]))
        m.addItem(item("Print…", #selector(DocumentWindowController.printCurrentDocument(_:)), "p"))
        return m
    }

    private static func editMenu() -> NSMenu {
        let m = NSMenu(title: "Edit")
        m.addItem(item("Undo", Selector(("undo:")), "z"))
        m.addItem(item("Redo", Selector(("redo:")), "z", [.command, .shift]))
        m.addItem(.separator())
        m.addItem(item("Cut", #selector(NSText.cut(_:)), "x"))
        m.addItem(item("Copy", #selector(NSText.copy(_:)), "c"))
        m.addItem(item("Paste", #selector(NSText.paste(_:)), "v"))
        m.addItem(item("Select All", #selector(NSText.selectAll(_:)), "a"))
        // No key equivalent: ⌫ in a menu would also swallow Backspace in text fields.
        // WaddlePDFView handles Delete/Backspace itself.
        m.addItem(item("Delete", #selector(NSText.delete(_:))))
        m.addItem(.separator())
        m.addItem(item("Find…", #selector(DocumentWindowController.showFind(_:)), "f"))
        m.addItem(item("Find Next", #selector(DocumentWindowController.findNext(_:)), "g"))
        m.addItem(item("Find Previous", #selector(DocumentWindowController.findPrevious(_:)), "g", [.command, .shift]))
        m.addItem(item("Match Case", #selector(DocumentWindowController.toggleSearchMatchCase(_:))))
        m.addItem(item("Whole Words", #selector(DocumentWindowController.toggleSearchWholeWord(_:))))
        return m
    }

    private static func viewMenu() -> NSMenu {
        let m = NSMenu(title: "View")
        m.addItem(item("Show Sidebar", #selector(NSSplitViewController.toggleSidebar(_:)), "s", [.command, .control]))
        m.addItem(.separator())
        m.addItem(item("Actual Size", #selector(DocumentWindowController.zoomActualSize(_:)), "0"))
        m.addItem(item("Zoom In", #selector(DocumentWindowController.zoomInView(_:)), "+"))
        let zoomInAlt = item("Zoom In", #selector(DocumentWindowController.zoomInView(_:)), "=")
        zoomInAlt.isHidden = true
        zoomInAlt.allowsKeyEquivalentWhenHidden = true
        m.addItem(zoomInAlt)
        m.addItem(item("Zoom Out", #selector(DocumentWindowController.zoomOutView(_:)), "-"))
        m.addItem(item("Fit Width", #selector(DocumentWindowController.zoomFitWidth(_:)), "1"))
        m.addItem(item("Fit Page", #selector(DocumentWindowController.zoomFitPage(_:)), "2"))
        m.addItem(item("Two Pages", #selector(DocumentWindowController.toggleTwoPages(_:)), "3"))
        m.addItem(.separator())
        m.addItem(item("Rotate Left", #selector(DocumentWindowController.rotateLeft(_:)), "l"))
        m.addItem(item("Rotate Right", #selector(DocumentWindowController.rotateRight(_:)), "r"))
        m.addItem(.separator())
        m.addItem(item("Back", #selector(DocumentWindowController.navigateBack(_:)), "["))
        m.addItem(item("Forward", #selector(DocumentWindowController.navigateForward(_:)), "]"))
        m.addItem(item("Go to Page…", #selector(DocumentWindowController.goToPagePrompt(_:)), "g", [.command, .option]))
        m.addItem(item("Add Bookmark", #selector(DocumentWindowController.toggleBookmark(_:)), "d"))
        m.addItem(.separator())
        m.addItem(item("Dark Pages", #selector(DocumentWindowController.toggleDarkPages(_:)), "d", [.command, .shift]))
        m.addItem(.separator())
        m.addItem(item("Enter Full Screen", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]))
        return m
    }

    private static func toolsMenu() -> NSMenu {
        let m = NSMenu(title: "Tools")
        for tool in ToolMode.allCases {
            // The letter is shown here, but DocumentWindowController disables these items while a
            // text field has focus, so the menu never swallows typed letters.
            m.addItem(item(tool.title, #selector(DocumentWindowController.selectTool(_:)),
                           tool.key, [], tag: tool.rawValue))
        }
        return m
    }

    private static func presentMenu() -> NSMenu {
        let m = NSMenu(title: "Present")
        m.addItem(item("Present from Current Page",
                       #selector(DocumentWindowController.presentFromCurrentPage(_:)), "p", [.command, .option]))
        m.addItem(item("Present from Start",
                       #selector(DocumentWindowController.presentFromStart(_:)), "p", [.command, .option, .shift]))
        return m
    }

    private static func windowMenu() -> NSMenu {
        let m = NSMenu(title: "Window")
        m.addItem(item("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m"))
        m.addItem(item("Zoom", #selector(NSWindow.performZoom(_:))))
        m.addItem(.separator())
        m.addItem(item("Bring All to Front", #selector(NSApplication.arrangeInFront(_:))))
        return m
    }

    private static func helpMenu() -> NSMenu {
        let m = NSMenu(title: "Help")
        m.addItem(item("Waddle Help", #selector(AppDelegate.showHelp(_:)), "?", target: NSApp.delegate))
        return m
    }
}

/// Fills File ▸ Open Recent from NSDocumentController each time it opens.
final class RecentMenuDelegate: NSObject, NSMenuDelegate {
    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        for url in NSDocumentController.shared.recentDocumentURLs {
            let i = NSMenuItem(title: FileManager.default.displayName(atPath: url.path),
                               action: #selector(openRecent(_:)), keyEquivalent: "")
            i.target = self
            i.representedObject = url
            i.image = NSWorkspace.shared.icon(forFile: url.path)
            i.image?.size = NSSize(width: 16, height: 16)
            i.toolTip = url.path
            menu.addItem(i)
        }
        if menu.items.isEmpty == false { menu.addItem(.separator()) }
        menu.addItem(NSMenuItem(title: "Clear Menu",
                                action: #selector(NSDocumentController.clearRecentDocuments(_:)),
                                keyEquivalent: ""))
    }

    @objc func openRecent(_ sender: NSMenuItem) {
        guard let url = sender.representedObject as? URL else { return }
        NSDocumentController.shared.openDocument(withContentsOf: url, display: true) { _, _, error in
            if let error { NSApp.presentError(error) }
        }
    }
}
