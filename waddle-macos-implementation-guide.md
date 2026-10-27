# Waddle for macOS: Implementation Guide (Swift / AppKit / PDFKit)

This guide is written for a coding agent to implement **Waddle for macOS** from an empty folder. It is the companion to the Linux guide (`waddle-implementation-guide.md`, C++/Qt/MuPDF). The two apps share no code, but they share the **name, logo, features, keyboard behaviour and file format**: both write standard PDF annotations, so a file annotated on one opens correctly on the other.

---

## 0. Instructions for the implementing agent

Read this section first and follow it throughout.

1. **Platform.** This must be built on a Mac running **macOS 14 (Sonoma) or newer** with **Xcode** installed. It cannot be built on Linux. If you are not on a Mac, stop and tell the user.
2. **Work from the command line.** Generate the Xcode project with **XcodeGen** from `project.yml` (section 3), and build and test with `xcodebuild`. Never depend on clicking in Xcode. The only GUI steps are the manual checks you hand to the user at the end of each milestone.
3. **Follow the milestones in order** (section 14). A milestone is done only when all of these are true:
   - `scripts/build.sh` succeeds with no errors.
   - `scripts/test.sh` passes.
   - You have given the user that milestone's manual checklist and their results are in.
4. **Don't change the fixed decisions in section 2** without asking the user.
5. **No third-party Swift packages.** Use only Apple frameworks: AppKit, PDFKit, UniformTypeIdentifiers and SwiftUI (for the Settings window only). The command-line tools XcodeGen and librsvg are allowed for building.
6. **Placeholder.** `YOURNAME` stands for the user's GitHub username. Ask the user for it at the start and replace it everywhere, including in file names. If they don't answer, keep `YOURNAME`.
7. **Code style.** Put one main type per file and keep files under roughly 400 lines. No storyboards or XIBs; build all UI in code.
8. **Checking APIs.** If a PDFKit or AppKit call in this guide doesn't compile, read the real SDK headers instead of guessing:
   ```bash
   SDK=$(xcrun --sdk macosx --show-sdk-path)
   ls "$SDK/System/Library/Frameworks/PDFKit.framework/Headers/"
   grep -n "beginFindString" "$SDK/System/Library/Frameworks/PDFKit.framework/Headers/PDFDocument.h"
   ```
   Lines marked **⚠ Verify** below are details known to vary or be underdocumented. Check each one with a quick test before relying on it.

---

## 1. Goals and feature parity with Linux

| Feature | Linux (C++/Qt/MuPDF) | macOS (Swift/PDFKit) | How on macOS |
|---|---|---|---|
| Rendering, zoom, scroll, sharp on every display | Hand-built | **Built in** | `PDFView` |
| Tabs | `QTabWidget` + single-instance socket | **Built in** | Native window tabs on `NSDocument` windows |
| Open from Finder into the running app | Hand-built socket | **Built in** | `NSDocumentController` |
| Text selection, copy | Hand-built | **Built in** | `PDFView` |
| Search with all results highlighted | Hand-built | Mostly built in | `PDFDocument.beginFindString` + `highlightedSelections` |
| Thumbnails | Hand-built | **Built in** | `PDFThumbnailView` |
| Outline (table of contents) | Hand-built | Small amount of code | `PDFOutline` + `NSOutlineView` |
| Links | Hand-built | **Built in** | `PDFView` |
| Highlight / underline / strike-out | MuPDF annotations | Small amount of code | `PDFAnnotation` |
| Sticky notes, text boxes | MuPDF annotations | Moderate | `PDFAnnotation` + popover or overlay editor |
| Pen (ink) and eraser | Hand-built | Moderate | Overlay view + ink `PDFAnnotation` |
| Undo / redo | MuPDF journal | Small amount of code | `NSDocument.undoManager` |
| Unsaved-changes prompts, Save, Save As, Revert | Hand-built | **Built in** | `NSDocument` |
| Presentation mode | Hand-built | Moderate | Second `PDFView` in full-screen mode |
| Print | Not in v1 | **Built in** | `PDFDocument.printOperation` |

Non-goals for v1 are the same as on Linux: editing the existing text or images of a PDF, filling forms, and digital signatures.

---

## 2. Fixed decisions

| Decision | Choice | Reason |
|---|---|---|
| Language | Swift 6 language mode, default actor isolation `MainActor` | AppKit and PDFKit are main-thread APIs; this removes most concurrency friction. |
| UI framework | **AppKit**, code only | `PDFView` is an `NSView`, and `NSDocument` gives tabs, saving, undo and recent files for free. SwiftUI is used only for the Settings window. |
| PDF engine | **PDFKit** (Apple) | Built into macOS. No AGPL obligations: the macOS app can use any license. |
| App type | Document-based (`NSDocument`), viewer and editor of PDF | Gives tabs, Finder integration and save prompts. |
| Saving | Explicit save, `autosavesInPlace = false` | Matches the Linux app: the user's file never changes without Cmd-S. |
| Document loading | `PDFDocument(data:)`, the whole file in memory | Safe with NSDocument's safe-save (see pitfall 1). |
| Sandbox | App Sandbox on, user-selected files read/write | Safer; works with `NSDocument`. |
| Minimum macOS | 14.0 | |
| App ID | `io.github.YOURNAME.Waddle` | Same as on Linux. |
| Signing | Ad-hoc ("Sign to Run Locally"), automatic on every build | Free; no Apple account needed for the user's own Mac. |

---

## 3. Tooling and project setup

### 3.1 Install tools (once)

```bash
xcode-select --install || true          # command-line tools (skip if Xcode is installed)
sudo xcodebuild -license accept          # needed once after installing Xcode
brew install xcodegen librsvg            # project generator, SVG → PNG for icons
```

### 3.2 Repository layout

If the Linux app already lives in the same repository, use this layout:

```
waddle/
├── linux/                      # the C++ app
├── macos/                      # this app
└── shared/
    └── icons/waddle.svg        # master logo, used by both apps
```

Otherwise, put `macos/` at the repository root and keep a copy of the logo SVG in `macos/shared/`.

### 3.3 macOS project layout

```
macos/
├── project.yml
├── Waddle/
│   ├── App/
│   │   ├── main.swift
│   │   ├── AppDelegate.swift
│   │   └── MainMenu.swift
│   ├── Document/
│   │   └── WaddleDocument.swift
│   ├── Window/
│   │   ├── DocumentWindowController.swift
│   │   ├── DocumentSplitViewController.swift
│   │   ├── ReaderViewController.swift        # hosts WaddlePDFView
│   │   ├── SidebarViewController.swift       # Thumbnails | Outline switcher
│   │   ├── OutlineViewController.swift
│   │   └── ToolbarController.swift
│   ├── PDF/
│   │   ├── WaddlePDFView.swift               # PDFView subclass: tool input routing
│   │   ├── OverlayView.swift                 # live pen stroke, rubber band, selection outline
│   │   ├── ToolMode.swift
│   │   ├── AnnotationFactory.swift           # pure functions that build annotations (unit-tested)
│   │   ├── AnnotationEditor.swift            # add/remove/move with undo
│   │   ├── NoteEditor.swift                  # popover for sticky notes
│   │   ├── TextBoxEditor.swift               # overlay NSTextView for free text
│   │   └── SearchController.swift
│   ├── Present/
│   │   ├── PresentationController.swift
│   │   └── PresentationPDFView.swift
│   ├── Settings/
│   │   ├── Preferences.swift                 # UserDefaults keys
│   │   └── SettingsWindowController.swift    # SwiftUI Form in NSHostingView
│   └── Resources/
│       ├── Assets.xcassets/                  # AppIcon (generated, section 12)
│       ├── Info.plist                        # generated by XcodeGen
│       └── Waddle.entitlements               # generated by XcodeGen
├── WaddleTests/
│   ├── AnnotationRoundTripTests.swift
│   └── TestPDF.swift
└── scripts/
    ├── make-icons.sh
    ├── build.sh
    ├── test.sh
    ├── install.sh
    └── make-dmg.sh
```

### 3.4 `project.yml`

```yaml
name: Waddle
options:
  bundleIdPrefix: io.github.YOURNAME
  deploymentTarget:
    macOS: "14.0"
  createIntermediateGroups: true

settings:
  base:
    MARKETING_VERSION: "0.1.0"        # user-facing version; bump for every release
    CURRENT_PROJECT_VERSION: "1"      # build number; bump for every release
    SWIFT_VERSION: "6.0"

targets:
  Waddle:
    type: application
    platform: macOS
    sources:
      - Waddle
    info:
      path: Waddle/Resources/Info.plist
      properties:
        CFBundleDisplayName: Waddle
        CFBundleShortVersionString: $(MARKETING_VERSION)
        CFBundleVersion: $(CURRENT_PROJECT_VERSION)
        LSApplicationCategoryType: public.app-category.productivity
        NSHumanReadableCopyright: "© 2026 YOURNAME"
        NSPrincipalClass: NSApplication
        CFBundleDocumentTypes:
          - CFBundleTypeName: PDF Document
            CFBundleTypeRole: Editor
            LSHandlerRank: Default
            LSItemContentTypes: [com.adobe.pdf]
            NSDocumentClass: $(PRODUCT_MODULE_NAME).WaddleDocument
    entitlements:
      path: Waddle/Resources/Waddle.entitlements
      properties:
        com.apple.security.app-sandbox: true
        com.apple.security.files.user-selected.read-write: true
    settings:
      base:
        PRODUCT_BUNDLE_IDENTIFIER: io.github.YOURNAME.Waddle
        PRODUCT_NAME: Waddle
        ASSETCATALOG_COMPILER_APPICON_NAME: AppIcon
        CODE_SIGN_STYLE: Manual
        CODE_SIGN_IDENTITY: "-"          # ad-hoc = "Sign to Run Locally"
        DEVELOPMENT_TEAM: ""
        ENABLE_HARDENED_RUNTIME: YES
        SWIFT_DEFAULT_ACTOR_ISOLATION: MainActor
        SWIFT_APPROACHABLE_CONCURRENCY: YES

  WaddleTests:
    type: bundle.unit-test
    platform: macOS
    sources:
      - WaddleTests
    dependencies:
      - target: Waddle
    settings:
      base:
        CODE_SIGN_IDENTITY: "-"
        SWIFT_DEFAULT_ACTOR_ISOLATION: MainActor

schemes:
  Waddle:
    build:
      targets:
        Waddle: all
    test:
      targets:
        - WaddleTests
```

> **⚠ Verify:** `SWIFT_DEFAULT_ACTOR_ISOLATION` and `SWIFT_APPROACHABLE_CONCURRENCY` need Xcode 26 or newer. If the installed Xcode rejects them, remove both lines, set `SWIFT_VERSION: "5.0"`, and mark UI classes `@MainActor` by hand.

### 3.5 Scripts

`scripts/build.sh`:
```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
xcodegen generate --quiet
xcodebuild -project Waddle.xcodeproj -scheme Waddle -configuration Release \
  -derivedDataPath build -quiet build
echo "Built: $(pwd)/build/Build/Products/Release/Waddle.app"
```

`scripts/test.sh`:
```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
xcodegen generate --quiet
xcodebuild -project Waddle.xcodeproj -scheme Waddle -configuration Debug \
  -derivedDataPath build -quiet test
```

`scripts/install.sh` (installs into /Applications and registers it with Finder):
```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
./scripts/build.sh
APP=build/Build/Products/Release/Waddle.app
osascript -e 'quit app "Waddle"' 2>/dev/null || true
rm -rf /Applications/Waddle.app
ditto "$APP" /Applications/Waddle.app
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f /Applications/Waddle.app
echo "Installed to /Applications/Waddle.app"
```

Run `chmod +x scripts/*.sh` once. Add `build/` and `Waddle.xcodeproj/` to `.gitignore`; the project is generated from `project.yml`.

---

## 4. Architecture

```
NSApplication
 ├── AppDelegate ─────────────── launch behaviour, Settings window, Present menu actions
 ├── NSDocumentController ────── open panel, Finder opens, recent files (automatic)
 └── WaddleDocument (NSDocument), one per open PDF
      ├── pdf: PDFDocument
      ├── undoManager ────────── annotation undo/redo; marks the document edited
      └── DocumentWindowController (window: tabbingMode = .preferred → native tabs)
           ├── NSToolbar ──────── sidebar toggle, zoom, tool picker, colour, search field
           └── DocumentSplitViewController
                ├── SidebarViewController ── PDFThumbnailView | OutlineViewController
                └── ReaderViewController
                     └── WaddlePDFView (PDFView subclass)
                          ├── OverlayView ───── live pen stroke, rubber band, selected annotation
                          ├── AnnotationEditor ─ add/remove/move with undo
                          ├── NoteEditor / TextBoxEditor
                          └── SearchController
PresentationController ── PresentationPDFView (same PDFDocument), full screen on a chosen NSScreen
```

**Threading:** everything runs on the main thread. PDFKit's asynchronous search is the only callback that might arrive elsewhere (section 8.2).

**Coordinates:** PDF *page space* is in points (1/72 inch) with the origin at the **bottom left** of the page. Always convert with `pdfView.convert(_:to: page)` and `pdfView.convert(_:from: page)`, never by hand. Store every annotation geometry in page space.

---

## 5. App shell

### 5.1 `main.swift`

```swift
import AppKit

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.mainMenu = MainMenu.build()
app.run()
```

### 5.2 `AppDelegate.swift`

```swift
import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate {
    private lazy var settings = SettingsWindowController()

    func applicationDidFinishLaunching(_ notification: Notification) {
        Preferences.registerDefaults()
        NSWindow.allowsAutomaticWindowTabbing = true
        // If launched without files (not from Finder), show the Open panel like Preview does.
        DispatchQueue.main.async {
            if NSDocumentController.shared.documents.isEmpty {
                NSDocumentController.shared.openDocument(nil)
            }
        }
    }

    // A PDF reader can't create empty documents.
    func applicationShouldOpenUntitledFile(_ sender: NSApplication) -> Bool { false }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !flag { NSDocumentController.shared.openDocument(nil) }
        return true
    }

    @objc func showSettings(_ sender: Any?) { settings.showWindow(sender) }
}
```

**Don't implement `application(_:open:)`.** It would take over from `NSDocumentController`, and opening from Finder would stop working.

### 5.3 `MainMenu.swift`

Build the whole menu bar in code. Actions with a `nil` target go to the first responder, so `NSDocument`, `PDFView` and the window controller handle them automatically.

| Menu | Item | Key | Action (target nil unless noted) |
|---|---|---|---|
| **Waddle** | About Waddle | | `orderFrontStandardAboutPanel(_:)` |
| | Settings… | ⌘, | `AppDelegate.showSettings(_:)` |
| | Hide Waddle / Hide Others / Show All | ⌘H / ⌥⌘H | `hide:` / `hideOtherApplications:` / `unhideAllApplications:` |
| | Quit Waddle | ⌘Q | `terminate:` |
| **File** | Open… | ⌘O | `openDocument:` |
| | Open Recent ▸ | | built in `menuNeedsUpdate` from `NSDocumentController.shared.recentDocumentURLs`, plus "Clear Menu" → `clearRecentDocuments:` |
| | Close | ⌘W | `performClose:` |
| | Save | ⌘S | `saveDocument:` |
| | Save As… | ⇧⌘S | `saveDocumentAs:` |
| | Revert to Saved | | `revertDocumentToSaved:` |
| | Print… | ⌘P | `printDocument:` |
| **Edit** | Undo / Redo | ⌘Z / ⇧⌘Z | `undo:` / `redo:` |
| | Copy | ⌘C | `copy:` |
| | Select All | ⌘A | `selectAll:` |
| | Delete | ⌫ | `delete:` (removes the selected annotation) |
| | Find… | ⌘F | `showFind:` |
| | Find Next / Find Previous | ⌘G / ⇧⌘G | `findNext:` / `findPrevious:` |
| **View** | Show/Hide Sidebar | ⌃⌘S | `toggleSidebar:` |
| | Actual Size | ⌘0 | `zoomActualSize:` |
| | Zoom In / Zoom Out | ⌘+ / ⌘- | `zoomIn:` / `zoomOut:` |
| | Fit Width / Fit Page | ⌘1 / ⌘2 | `zoomFitWidth:` / `zoomFitPage:` |
| | Go to Page… | ⌥⌘G | `goToPagePrompt:` |
| | Enter Full Screen | ⌃⌘F | `toggleFullScreen:` |
| **Tools** | Select / Highlight / Underline / Strike-out / Note / Text Box / Pen / Eraser | S H U K N T P E (no modifier) | `selectTool:` with `tag = ToolMode.rawValue` |
| **Present** | Present from Current Page | ⌥⌘P | `presentFromCurrentPage:` |
| | Present from Start | ⇧⌥⌘P | `presentFromStart:` |
| **Window** | (system items) | | `NSApp.windowsMenu = windowMenu` |
| **Help** | Waddle Help | | open the project homepage with `NSWorkspace.shared.open` |

Notes:
- Set `NSApp.windowsMenu` to the Window menu. AppKit then adds **Show Tab Bar, Show All Tabs, Show Next/Previous Tab (⌃Tab), Move Tab to New Window and Merge All Windows** automatically.
- Tool shortcuts without modifiers only fire while `WaddlePDFView` is first responder. Handle them in `WaddlePDFView.keyDown`, not as menu key equivalents, so typing in the search field or a note never switches tools. In the menu, show the letter for display only by assigning `keyEquivalent` with `keyEquivalentModifierMask = []`. **⚠ Verify** that this doesn't intercept typing in text fields. If it does, drop the letters from the menu and keep them in `keyDown` only.
- About panel: `orderFrontStandardAboutPanel` reads the icon, name, version and copyright from the bundle automatically. Pass credits with `NSApplication.AboutPanelOptionKey.credits`: "Built with Apple PDFKit."

---

## 6. Document

### 6.1 `WaddleDocument.swift`

```swift
import AppKit
import PDFKit
import UniformTypeIdentifiers

final class WaddleDocument: NSDocument {
    private(set) var pdf: PDFDocument?

    override class var autosavesInPlace: Bool { false }
    override class var readableTypes: [String] { [UTType.pdf.identifier] }
    override class var writableTypes: [String] { [UTType.pdf.identifier] }
    override class func isNativeType(_ type: String) -> Bool { true }

    override func read(from data: Data, ofType typeName: String) throws {
        guard let doc = PDFDocument(data: data) else {
            throw CocoaError(.fileReadCorruptFile)
        }
        pdf = doc
    }

    // NSDocument passes a temporary URL here and swaps it in atomically (safe save).
    override func write(to url: URL, ofType typeName: String) throws {
        guard let pdf, pdf.write(to: url) else {
            throw CocoaError(.fileWriteUnknown)
        }
    }

    override func makeWindowControllers() {
        addWindowController(DocumentWindowController(document: self))
    }

    override func printOperation(withSettings printSettings: [NSPrintInfo.AttributeKey: Any]) throws -> NSPrintOperation {
        guard let op = pdf?.printOperation(for: printInfo, scalingMode: .pageScaleToFit, autoRotate: true) else {
            throw CocoaError(.featureUnsupported)
        }
        op.showsPrintPanel = true
        return op
    }
}
```

> **⚠ Verify:** with default MainActor isolation, the compiler may complain that some `NSDocument` overrides are `nonisolated`. If so, follow its suggested fix: mark that override `nonisolated` (and for `read(from:ofType:)`, assign to `pdf` through `MainActor.assumeIsolated { }`, which is safe because concurrent reading is off).

### 6.2 Encrypted PDFs

After `read`, if `pdf.isLocked`, `DocumentWindowController` shows a password sheet before displaying anything:
```swift
let alert = NSAlert()
alert.messageText = "“\(document.displayName ?? "")” is password protected"
let field = NSSecureTextField(frame: NSRect(x: 0, y: 0, width: 240, height: 24))
alert.accessoryView = field
alert.addButton(withTitle: "Open"); alert.addButton(withTitle: "Cancel")
alert.beginSheetModal(for: window) { response in
    if response == .alertFirstButtonReturn, pdf.unlock(withPassword: field.stringValue) { /* show it */ }
    else { /* wrong password: ask again, or close the document on Cancel */ }
}
```
> **⚠ Verify:** saving an unlocked encrypted PDF may write it **without** encryption. Test this. If it does, warn the user before the first save of an encrypted file ("Saving will remove the password from this copy") and offer Save As instead.

### 6.3 Undo and the "edited" state

- All annotation changes go through `AnnotationEditor` (section 9.1), which registers undo on `document.undoManager`.
- `NSDocument` watches its undo manager, so a registered undo **automatically** marks the document as edited. That shows the dot in the tab and close button and triggers the "Do you want to save…" prompt. **Don't** also call `updateChangeCount`, or edits get counted twice.
- The window's undo manager is the document's automatically, so ⌘Z works without extra wiring.

### 6.4 Per-file state

Keep `Preferences.lastPages: [String: Int]` in `UserDefaults`, keyed by the file's path and limited to the 500 most recent files. Save the page index when the page changes (debounced to 1 s) and when the window closes. Restore it after the PDF view gets its document.

---

## 7. Window, tabs, layout

### 7.1 `DocumentWindowController.swift`

```swift
import AppKit

final class DocumentWindowController: NSWindowController, NSWindowDelegate {
    init(document: WaddleDocument) {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1100, height: 800),
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered, defer: false)
        window.tabbingIdentifier = "WaddleDocumentWindow"
        window.tabbingMode = Preferences.openInTabs ? .preferred : .automatic
        window.setFrameAutosaveName("WaddleDocumentWindow")
        window.toolbarStyle = .unified
        window.titlebarSeparatorStyle = .automatic
        super.init(window: window)
        window.delegate = self
        contentViewController = DocumentSplitViewController(document: document)
        window.toolbar = ToolbarController.makeToolbar(for: self)
        window.center()
    }
    required init?(coder: NSCoder) { fatalError() }
}
```

- `tabbingMode = .preferred` makes every new document open as a **tab** in the existing window, whatever the system "Prefer tabs" setting says. A setting called "Open documents in tabs" (on by default) switches between `.preferred` and `.automatic`.
- Users can drag a tab out into its own window and merge windows back. AppKit provides both.
- **Subtitle:** set `window.subtitle = "Page \(n) of \(count)"`. Update it on `Notification.Name.PDFViewPageChanged`.

### 7.2 Split view and sidebar

```swift
final class DocumentSplitViewController: NSSplitViewController {
    init(document: WaddleDocument) {
        super.init(nibName: nil, bundle: nil)
        let reader = ReaderViewController(document: document)
        let sidebar = SidebarViewController(pdfView: reader.pdfView)
        let sidebarItem = NSSplitViewItem(sidebarWithViewController: sidebar)
        sidebarItem.minimumThickness = 160
        sidebarItem.maximumThickness = 320
        sidebarItem.canCollapse = true
        addSplitViewItem(sidebarItem)
        addSplitViewItem(NSSplitViewItem(viewController: reader))
        splitView.autosaveName = "WaddleSplit"
    }
    required init?(coder: NSCoder) { fatalError() }
}
```
`toggleSidebar:` works automatically on `NSSplitViewController`.

**Sidebar:** a segmented control at the top (Thumbnails | Outline) switches between:
- `PDFThumbnailView` with `pdfView = reader.pdfView`, `thumbnailSize = NSSize(width: 120, height: 160)`, `backgroundColor = .clear`. Selection syncing with the main view is built in.
- `OutlineViewController`: an `NSOutlineView` whose data source walks `pdf.outlineRoot` (`numberOfChildren`, `child(at:)`, `label`). Clicking a row calls `pdfView.go(to: outline.destination!)` (or `outline.action` if there is no destination). If `outlineRoot` is nil, show "No table of contents" and default to Thumbnails.

### 7.3 Reader and PDF view setup

```swift
pdfView.document = document.pdf
pdfView.displayMode = .singlePageContinuous
pdfView.displayDirection = .vertical
pdfView.displaysPageBreaks = true
pdfView.pageShadowsEnabled = true
pdfView.autoScales = true                    // = fit width in continuous mode
pdfView.backgroundColor = .underPageBackgroundColor
```

### 7.4 Zoom

| Action | Implementation |
|---|---|
| Zoom in / out | `pdfView.zoomIn(_:)` / `zoomOut(_:)`, then `autoScales = false` |
| Actual size | `autoScales = false; scaleFactor = 1.0` |
| Fit width | `autoScales = true` |
| Fit page | `autoScales = false`; for the current page `r = page.bounds(for: pdfView.displayBox)` and view size `s`: `scaleFactor = min(s.width / r.width, s.height / r.height) * 0.97` |
| Pinch / ⌘-scroll | Built in |

Clamp with `pdfView.minScaleFactor` / `maxScaleFactor` (0.1 to 8.0). Remember the zoom mode per window and recompute Fit Page on resize.

### 7.5 Toolbar (`ToolbarController`)

Items from left to right:
1. `.toggleSidebar` (system item)
2. Zoom out / in (`NSToolbarItemGroup`, SF Symbols `minus.magnifyingglass`, `plus.magnifyingglass`)
3. Flexible space
4. **Tool picker:** an `NSToolbarItemGroup` with `selectionMode = .selectOne`, one subitem per `ToolMode`:

   | Tool | SF Symbol | Key |
   |---|---|---|
   | Select | `cursorarrow` | S |
   | Highlight | `highlighter` | H |
   | Underline | `underline` | U |
   | Strike-out | `strikethrough` | K |
   | Note | `note.text` | N |
   | Text box | `textformat` | T |
   | Pen | `pencil.tip` | P |
   | Eraser | `eraser` | E |

5. Colour: `NSColorWell` with `colorWellStyle = .minimal` (default colour per tool from Preferences)
6. Flexible space
7. Present: `play.rectangle`, runs `presentFromCurrentPage:`
8. `NSSearchToolbarItem` (section 8.2)

Grey out all annotation tools if `pdf.allowsCommenting == false`.

---

## 8. Reading features

### 8.1 Selection, copy, links

These are built into `PDFView`: text selection, ⌘C (`copy:`), ⌘A, and clicking internal and external links. Don't reimplement them. Only route mouse events away from `super` in the tools that need it (section 9).

### 8.2 Search (`SearchController`)

- ⌘F (`showFind:`) calls `searchItem.beginSearchInteraction()`.
- Typing starts a new search after 250 ms of no typing. Pressing Return, or ⌘G, moves to the next match; ⇧Return or ⇧⌘G moves to the previous one. Esc clears the search.
- Implementation:
  ```swift
  func search(_ text: String) {
      pdf.cancelFindString()
      matches.removeAll(); current = -1
      pdfView.highlightedSelections = nil
      guard !text.isEmpty else { updateSubtitle(); return }
      pdf.delegate = self
      pdf.beginFindString(text, withOptions: [.caseInsensitive, .diacriticInsensitive])
  }

  // PDFDocumentDelegate
  nonisolated func didMatchString(_ instance: PDFSelection) {
      MainActor.assumeIsolated {
          instance.color = NSColor.systemYellow.withAlphaComponent(0.45)
          matches.append(instance)
          pdfView.highlightedSelections = matches     // throttle to ~10×/s on large documents
          if current < 0 { select(0) }                // jump to the first match immediately
          updateSubtitle()
      }
  }

  func select(_ i: Int) {
      guard !matches.isEmpty else { return }
      current = (i + matches.count) % matches.count
      let m = matches[current]
      pdfView.setCurrentSelection(m, animate: true)
      pdfView.go(to: m)
      updateSubtitle()                                // "Match 3 of 47"
  }
  ```
  Observe `Notification.Name.PDFDocumentDidEndFind` to show "No matches" in the subtitle when there are none.
- > **⚠ Verify the thread:** add `dispatchPrecondition(condition: .onQueue(.main))` inside `didMatchString` in a Debug build once. If it fails, PDFKit is calling back on a background thread. In that case, replace `MainActor.assumeIsolated` with `nonisolated(unsafe) let sel = instance; DispatchQueue.main.async { self.add(sel) }`.
- On large documents, throttle the `highlightedSelections` updates so the view isn't redrawn for every match.

### 8.3 Go to page

`goToPagePrompt:` opens an `NSAlert` sheet with an `NSTextField`. The number the user types is 1-based. Look up the page with `pdf.page(at: n - 1)` and call `pdfView.go(to:)`. Reject numbers outside the page range.

### 8.4 Optional: dark reading mode

Use `pdfView.wantsLayer = true; pdfView.contentFilters = [CIFilter(name: "CIColorInvert")!, hue rotate 180° via "CIHueAdjust"]`. This also inverts the gray background; accept that or set a light background while dark mode is on. **⚠ Verify** that scrolling stays smooth.

---

## 9. Annotations

### 9.1 Ground rules

- Everything is created with `PDFAnnotation(bounds:forType:withProperties: nil)`, with **bounds in page space**.
- Only these subtypes can be created, erased or moved: **Highlight, Underline, StrikeOut, Text (note), FreeText, Ink**. **Never** erase or move `Link`, `Widget` (form fields), or `Popup` annotations.
- To compare subtypes, write a helper that strips a leading `/` on both sides, because `annotation.type` and `PDFAnnotationSubtype.rawValue` can differ by that slash. **⚠ Verify:**
  ```swift
  func isEditable(_ a: PDFAnnotation) -> Bool {
      let t = (a.type ?? "").trimmingCharacters(in: CharacterSet(charactersIn: "/"))
      return ["Highlight", "Underline", "StrikeOut", "Text", "FreeText", "Ink"].contains(t)
  }
  ```
- All changes go through `AnnotationEditor`, which updates the view and registers undo:
  ```swift
  final class AnnotationEditor {
      unowned let pdfView: PDFView
      let undoManager: UndoManager?

      func add(_ a: PDFAnnotation, to page: PDFPage, name: String) {
          page.addAnnotation(a)
          pdfView.annotationsChanged(on: page)
          undoManager?.registerUndo(withTarget: self) { $0.remove(a, from: page, name: name) }
          undoManager?.setActionName(name)
      }
      func remove(_ a: PDFAnnotation, from page: PDFPage, name: String) {
          page.removeAnnotation(a)
          pdfView.annotationsChanged(on: page)
          undoManager?.registerUndo(withTarget: self) { $0.add(a, to: page, name: name) }
          undoManager?.setActionName(name)
      }
      func setBounds(_ a: PDFAnnotation, _ new: NSRect, on page: PDFPage) {
          let old = a.bounds
          a.bounds = new
          pdfView.annotationsChanged(on: page)
          undoManager?.registerUndo(withTarget: self) { $0.setBounds(a, old, on: page) }
          undoManager?.setActionName("Move")
      }
      func setContents(_ a: PDFAnnotation, _ text: String, on page: PDFPage) {
          let old = a.contents ?? ""
          a.contents = text
          pdfView.annotationsChanged(on: page)
          undoManager?.registerUndo(withTarget: self) { $0.setContents(a, old, on: page) }
          undoManager?.setActionName("Edit Note")
      }
  }
  ```
  `UndoManager.groupsByEvent` is on by default, so all the annotations created in one mouse-up (for example, one highlight per line) undo as **one** step.
- Put the code that builds annotations in **`AnnotationFactory`** as pure static functions (no view access), so it can be unit-tested (section 13).

### 9.2 Tool input routing (`WaddlePDFView`)

```swift
final class WaddlePDFView: PDFView {
    var tool: ToolMode = .select { didSet { overlay.reset(); window?.invalidateCursorRects(for: self) } }

    override func mouseDown(with e: NSEvent) {
        switch tool {
        case .select:                      if !beginAnnotationDrag(e) { super.mouseDown(with: e) }
        case .highlight, .underline, .strikeOut: super.mouseDown(with: e)   // normal text selection
        case .note:                        placeNote(e)
        case .textBox:                     beginRubberBand(e)
        case .pen:                         beginStroke(e)
        case .eraser:                      erase(at: e)
        }
    }
    override func mouseDragged(with e: NSEvent) { /* same switch: continue drag / band / stroke / erase */ }
    override func mouseUp(with e: NSEvent) {
        super.mouseUp(with: e)             // only for the text-selection tools and .select
        if [.highlight, .underline, .strikeOut].contains(tool) { commitMarkup() }
        // others: finish drag / band / stroke
    }
    override func keyDown(with e: NSEvent) {
        // Tool letters (S H U K N T P E), Delete/Backspace for the selected annotation, Esc → .select.
        // Anything else → super.keyDown(with: e)
    }
}
```
Set the cursor in `mouseMoved` (and override `resetCursorRects`): I-beam for the text-markup tools, crosshair for pen and text box, arrow for the rest. **⚠ Verify** that `PDFView` doesn't reset the cursor straight away. If it does, set it again in `mouseMoved` after calling `super`.

**`OverlayView`** is a transparent subview that fills the PDF view (`autoresizingMask = [.width, .height]`), with `override func hitTest(_:) -> NSView? { nil }` so it never steals clicks. It draws, in view coordinates:
- the live pen stroke (an `NSBezierPath` in the tool colour, line width × `pdfView.scaleFactor`)
- the text-box rubber band (dashed rectangle)
- the selected annotation's outline (dashed, accent colour)

Redraw the overlay when the view scrolls. Observe `NSView.boundsDidChangeNotification` on the PDF view's scroll view's `contentView`.

### 9.3 Highlight, underline, strike-out

On mouse-up in these modes, if `currentSelection` isn't empty:
```swift
static func markup(for selection: PDFSelection, type: PDFAnnotationSubtype, color: NSColor) -> [(PDFPage, PDFAnnotation)] {
    var result: [(PDFPage, PDFAnnotation)] = []
    for line in selection.selectionsByLine() {
        for page in line.pages {
            let b = line.bounds(for: page)
            guard b.width > 0.5, b.height > 0.5 else { continue }
            let a = PDFAnnotation(bounds: b, forType: type, withProperties: nil)
            a.color = (type == .highlight) ? color.withAlphaComponent(0.5) : color
            // QuadPoints are REQUIRED for other readers (MuPDF/Linux Waddle, Acrobat, Firefox).
            // Annotation-relative, order: top-left, top-right, bottom-left, bottom-right.
            a.quadrilateralPoints = [
                NSValue(point: NSPoint(x: 0,       y: b.height)),
                NSValue(point: NSPoint(x: b.width, y: b.height)),
                NSValue(point: NSPoint(x: 0,       y: 0)),
                NSValue(point: NSPoint(x: b.width, y: 0)),
            ]
            result.append((page, a))
        }
    }
    return result
}
```
Add each result through `AnnotationEditor.add` (name "Highlight", "Underline" or "Strike-out"), then call `pdfView.clearSelection()`.

> **⚠ Verify (critical for cross-platform):** save a highlighted file and open it in Firefox and in the Linux Waddle. The highlight must cover exactly the text. If it's offset, the QuadPoints need page-space coordinates instead: add `b.origin` to each point.

Default colours: highlight yellow `#FFD84D`, underline and strike-out red `#E5484D`. The user can change them with the colour well; remember the last colour per tool.

### 9.4 Sticky notes

- Note tool, clicking empty space: create a `.text` annotation of 20×20 pt centred on the click (`a.color = .systemYellow`, `a.iconType = .note`). Add it with `AnnotationEditor.add`, then open the editor.
- Clicking an existing note (any tool, or the Select tool) opens the editor.
- **`NoteEditor`:** an `NSPopover` (`behavior = .transient`) holding an `NSScrollView` + `NSTextView` (240×160), shown relative to `pdfView.convert(a.bounds, from: page)`. When it closes, if the text changed, call `AnnotationEditor.setContents`. If a brand-new note was left empty, remove it without a separate undo step: `undoManager.undo()` the add, or remove it while `undoManager.disableUndoRegistration()` is active.

### 9.5 Text boxes

- In the Text box tool, drag a rectangle. The rubber band is drawn in the overlay. A plain click without dragging makes a 200×40 pt box.
- **`TextBoxEditor`:** put a borderless `NSTextView` at `pdfView.convert(rectInPage, from: page)`, font Helvetica 12 × `scaleFactor`, and make it first responder.
- Commit on ⌘Return or when the editor loses focus (`NSTextDelegate.textDidEndEditing`). Cancel on Esc. Also commit if the view scrolls or zooms while editing.
- On commit, if the text isn't empty:
  ```swift
  let a = PDFAnnotation(bounds: rect, forType: .freeText, withProperties: nil)
  a.contents = text
  a.font = NSFont(name: "Helvetica", size: 12)   // standard PDF font → looks the same in every reader
  a.fontColor = color
  a.color = .clear                                // no fill
  a.alignment = .left
  ```
- Double-click an existing text box in the Select tool to edit it: reopen the editor with its contents, and on commit call `setContents`.

### 9.6 Pen (ink)

- `beginStroke`: start a point list in **view** coordinates, remember `page = pdfView.page(for: p, nearest: true)`, and start the overlay path.
- `mouseDragged`: append points. Skip a point if it's less than 1.5 view pixels from the previous one. Redraw only the overlay; **never touch PDFKit per point.** Also record `e.pressure`, which is 0–1 on tablets and Force Touch trackpads and 1.0 for a mouse.
- On mouse-up, convert every point with `pdfView.convert(p, to: page)` and commit:
  ```swift
  static func ink(points: [NSPoint], width: CGFloat, color: NSColor) -> PDFAnnotation? {
      guard points.count >= 2 else { return nil }
      let path = NSBezierPath()
      path.move(to: points[0])
      for p in points.dropFirst() { path.line(to: p) }
      let bounds = path.bounds.insetBy(dx: -width * 2, dy: -width * 2)
      // Ink paths are RELATIVE to the annotation's bounds origin.
      let t = AffineTransform(translationByX: -bounds.minX, byY: -bounds.minY)
      path.transform(using: t)
      path.lineWidth = width
      path.lineCapStyle = .round
      path.lineJoinStyle = .round
      let a = PDFAnnotation(bounds: bounds, forType: .ink, withProperties: nil)
      a.add(path)
      a.color = color
      let border = PDFBorder()
      border.lineWidth = width
      a.border = border
      return a
  }
  ```
  Width = base width × average pressure (clamped 0.5×–1.5×). The base width comes from Preferences (default 2 pt).
- Optionally smooth the stroke before committing: average each point with its neighbours (window of 3).
- > **⚠ Verify:** reopen the saved file in Firefox or the Linux Waddle and check the stroke sits exactly where it was drawn. If it's offset by the bounds origin, add the points without the translation.

### 9.7 Eraser

On mouse-down and drag: `p = pdfView.convert(event point, to: page)`, then `page.annotation(at: p)`. If it's editable:
- For **Ink**, delete only if `p` is within `max(6 / scaleFactor, lineWidth)` pt of any segment of `a.paths`. Remember that path points are relative to `a.bounds.origin`.
- For any other editable type, delete it.

Delete through `AnnotationEditor.remove(name: "Erase")`. One drag that erases several annotations undoes as one step, as long as you group it with `undoManager.beginUndoGrouping()` on mouse-down and `endUndoGrouping()` on mouse-up.

### 9.8 Select tool: select, move, delete annotations

- Mouse-down on an editable annotation (`page.annotation(at:)`) selects it, and the overlay draws its outline. Dragging moves it: compute the delta in page space and call `setBounds` **once** on mouse-up, with a live preview by setting `a.bounds` during the drag without registering undo. Because ink paths and QuadPoints are relative to the bounds, moving the bounds moves the whole annotation.
- Mouse-down anywhere else: `super.mouseDown`, which does normal text selection.
- Delete/Backspace with an annotation selected calls `AnnotationEditor.remove(name: "Delete")`.
- Clicking on highlighted text grabs the highlight. Hold **⌥ Option** to force text selection instead.

### 9.9 Saving

Saving is entirely `NSDocument`'s job: ⌘S, ⇧⌘S, Revert, the prompt on close and quit, and the dot in the tab. PDFKit rewrites the whole file rather than appending changes, which pitfall 4 covers.

---

## 10. Presentation mode

### 10.1 `PresentationController`

```swift
final class PresentationController {
    private let view = PresentationPDFView()
    private var activity: NSObjectProtocol?
    var onExit: ((PDFPage?) -> Void)?

    func start(document: PDFDocument, at page: PDFPage, on screen: NSScreen) {
        view.document = document                  // the same PDFDocument the tab uses
        view.displayMode = .singlePage
        view.displaysPageBreaks = false
        view.autoScales = true                    // fit the whole page on screen
        view.backgroundColor = .black
        view.go(to: page)
        view.enterFullScreenMode(screen, withOptions: [
            .fullScreenModeAllScreens: false,
            .fullScreenModeApplicationPresentationOptions:
                NSApplication.PresentationOptions([.hideDock, .hideMenuBar]).rawValue,
        ])
        view.window?.makeFirstResponder(view)
        NSCursor.setHiddenUntilMouseMoves(true)
        activity = ProcessInfo.processInfo.beginActivity(
            options: [.idleDisplaySleepDisabled, .userInitiated], reason: "Presenting")
        view.onExit = { [weak self] in self?.stop() }
    }

    func stop() {
        let page = view.currentPage
        view.exitFullScreenMode(options: nil)
        if let activity { ProcessInfo.processInfo.endActivity(activity) }
        onExit?(page)                             // the tab jumps to the page you ended on
    }
}
```

- **Which screen:** by default, the screen the document window is on. Settings has a "Present on" picker: "Same screen as window" plus every `NSScreen.screens` entry by `localizedName`. If the chosen screen is no longer connected, fall back to the window's screen.
- Close the presentation automatically if its document window closes.
- > **⚠ Verify:** in single-page mode with `autoScales`, the page must be centred with no scroll bars and no gray margins other than black. If scroll bars appear, set `view.documentView?.enclosingScrollView?.hasVerticalScroller = false` (and horizontal).

### 10.2 `PresentationPDFView` input

Override `keyDown` completely (don't call `super`), plus `mouseDown`, `rightMouseDown`, `scrollWheel`, and `menu(for:)` (which returns `nil`).

| Input | Action |
|---|---|
| → ↓ Space Page Down Return, left click | `goToNextPage(nil)` |
| ← ↑ Page Up Delete (Backspace), right click | `goToPreviousPage(nil)` |
| Home / End | first / last page |
| Digits then Return | go to that page number |
| B or . | toggle a black screen (a full-size black subview) |
| W or , | toggle a white screen |
| Esc | `onExit()` |
| Scroll wheel | collect `scrollingDeltaY`; flip a page each time it passes ±40 |

Use `event.specialKey` for the arrow, page and home/end keys, `keyCode == 53` for Esc, and `charactersIgnoringModifiers` for letters and digits. Presentation clickers send Page Up/Down or the arrow keys, so they work automatically.

Optional extras:
- A page counter ("5 / 32") in the bottom-right that fades in when the mouse moves and fades out after 2 s.
- A crossfade between pages: a `CATransition` of type `.fade` on the view's layer, 0.2 s.

---

## 11. Settings (`Preferences` + `SettingsWindowController`)

| Key | Type | Default | Used by |
|---|---|---|---|
| `openInTabs` | Bool | true | window `tabbingMode` |
| `presentationScreen` | String (screen name, or "" for same as window) | "" | presentation |
| `highlightColor`, `underlineColor`, `strikeColor`, `penColor`, `textColor` | hex String | see 9.3 | tools |
| `penWidth` | Double | 2.0 | pen |
| `rememberLastPage` | Bool | true | 6.4 |
| `lastPages` | [String: Int] | [:] | 6.4 |

`SettingsWindowController` is an `NSWindowController` whose content is `NSHostingView(rootView: SettingsView())`. `SettingsView` is a SwiftUI `Form` that uses `@AppStorage` for each key and has General, Annotations and Presentation sections.

---

## 12. Logo and app icon

Use the same master logo as Linux (`shared/icons/waddle.svg`). macOS icons need a little more empty margin than Linux icons, so the script shrinks the artwork to 92%, which matches Apple's icon grid of a 824/1024 body.

`scripts/make-icons.sh`:
```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
SRC="${1:-../shared/icons/waddle.svg}"
OUT=Waddle/Resources/Assets.xcassets/AppIcon.appiconset
mkdir -p "$OUT"
TMP=$(mktemp -d)

# Add Apple's margin: wrap the artwork in a 92% scale around the centre (128×128 viewBox).
sed 's|<svg \([^>]*\)>|<svg \1><g transform="translate(64 64) scale(0.92) translate(-64 -64)">|; s|</svg>|</g></svg>|' \
  "$SRC" > "$TMP/mac.svg"

for spec in "16 1" "16 2" "32 1" "32 2" "128 1" "128 2" "256 1" "256 2" "512 1" "512 2"; do
  set -- $spec
  px=$(( $1 * $2 ))
  suffix=""; [ "$2" = 2 ] && suffix="@2x"
  rsvg-convert -w "$px" -h "$px" "$TMP/mac.svg" -o "$OUT/icon_$1x$1$suffix.png"
done

cat > "$OUT/Contents.json" <<'JSON'
{
  "images" : [
    { "idiom" : "mac", "size" : "16x16",   "scale" : "1x", "filename" : "icon_16x16.png" },
    { "idiom" : "mac", "size" : "16x16",   "scale" : "2x", "filename" : "icon_16x16@2x.png" },
    { "idiom" : "mac", "size" : "32x32",   "scale" : "1x", "filename" : "icon_32x32.png" },
    { "idiom" : "mac", "size" : "32x32",   "scale" : "2x", "filename" : "icon_32x32@2x.png" },
    { "idiom" : "mac", "size" : "128x128", "scale" : "1x", "filename" : "icon_128x128.png" },
    { "idiom" : "mac", "size" : "128x128", "scale" : "2x", "filename" : "icon_128x128@2x.png" },
    { "idiom" : "mac", "size" : "256x256", "scale" : "1x", "filename" : "icon_256x256.png" },
    { "idiom" : "mac", "size" : "256x256", "scale" : "2x", "filename" : "icon_256x256@2x.png" },
    { "idiom" : "mac", "size" : "512x512", "scale" : "1x", "filename" : "icon_512x512.png" },
    { "idiom" : "mac", "size" : "512x512", "scale" : "2x", "filename" : "icon_512x512@2x.png" }
  ],
  "info" : { "version" : 1, "author" : "xcode" }
}
JSON

cat > Waddle/Resources/Assets.xcassets/Contents.json <<'JSON'
{ "info" : { "version" : 1, "author" : "xcode" } }
JSON
echo "App icon generated in $OUT"
```

- Run it once, and again after any logo change. Commit the generated PNGs.
- After `install.sh`, the icon should show in the Dock, Finder, Launchpad/Applications, the About panel, and Finder's "Open With" menu. If Finder still shows an old icon, run `killall Finder Dock`.
- **Optional:** on macOS 26 and newer, Apple's newer icon format is made in **Icon Composer** (included with Xcode). The asset-catalog icon above still works there, although the system may draw it on a rounded backing. The user can upgrade it later by hand; agents should skip this step.

---

## 13. Testing

### 13.1 Unit tests (`WaddleTests`)

`TestPDF.swift`: a helper that makes a test PDF in code, so the tests need no fixture files. **⚠ Verify** that `PDFPage(image:)` produces a 612×792 page; set the image size to match.
```swift
import AppKit
import PDFKit
import XCTest

enum TestPDF {
    static func blank(pages: Int = 2) -> PDFDocument {
        let doc = PDFDocument()
        for i in 0..<pages {
            let img = NSImage(size: NSSize(width: 612, height: 792), flipped: false) { r in
                NSColor.white.setFill(); r.fill(); return true
            }
            doc.insert(PDFPage(image: img)!, at: i)
        }
        return doc
    }
    static func roundTrip(_ doc: PDFDocument) throws -> PDFDocument {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".pdf")
        XCTAssertTrue(doc.write(to: url))
        return try XCTUnwrap(PDFDocument(url: url))
    }
}
```

`AnnotationRoundTripTests.swift` must cover the following:
- **Ink:** `AnnotationFactory.ink` gives one path. After saving and reopening, page 0 has one annotation of type Ink and its bounds match within 0.5 pt.
- **Highlight:** an annotation built with QuadPoints still has four QuadPoints after a round trip, and its type is Highlight.
- **Free text:** contents and font name ("Helvetica") survive a round trip.
- **Note:** a `.text` annotation keeps its `contents`.
- **Undo:** with an `UndoManager`, adding through `AnnotationEditor` and then calling `undo()` leaves 0 annotations, and `redo()` brings it back to 1. Use a dummy `PDFView` (or make `AnnotationEditor` take an optional view).
- **`isEditable`:** returns true for each supported type and false for a `.link` annotation.

Run `scripts/test.sh`.

### 13.2 Test files to collect (put them in `~/WaddleTestPDFs`, not the repo)

- A 1000+ page document
- A scanned PDF (images only)
- A slide deck exported from Keynote or PowerPoint
- A password-protected PDF
- A PDF with an outline and internal links
- A PDF with annotations made in another app (Preview, Acrobat, or the Linux Waddle)
- A truncated PDF (`head -c 50000 good.pdf > broken.pdf`), which must show an error and not crash
- Arabic and Chinese/Japanese text, for selection and search

### 13.3 Cross-platform check (do this for M4 and M5)

1. Annotate a file on the Mac with every tool → save → open it in the **Linux Waddle** (or Firefox's PDF viewer if Linux isn't ready). Everything must be in the same place, with the same colours and text.
2. Annotate a file in the Linux Waddle → open it on the Mac. It must show correctly; erasing and moving must work on those annotations too.

---

## 14. Milestones

Each one ends with a working app. Hand the **manual checks** to the user.

| # | Milestone | Done when… | Est. |
|---|---|---|---|
| **M0** | Skeleton | `scripts/install.sh` installs Waddle.app. Double-clicking a PDF in Finder (via Open With ▸ Waddle) shows it. The icon appears in the Dock. The About panel shows the version. | 1 day |
| **M1** | Reader + tabs | Continuous view, zoom actions, Fit Width/Page, "Page X of Y" subtitle, sidebar with thumbnails and outline, go to page, last page remembered. Opening a second PDF adds a **tab**. Tabs can be dragged out and merged. | 3–5 days |
| **M2** | Search | ⌘F, all matches highlighted, Return/⌘G next, ⇧⌘G previous, "Match n of m", Esc clears. Large documents stay responsive. | 2–3 days |
| **M3** | Presentation | ⌥⌘P presents on the chosen screen; every key in 10.2 works; a clicker works; the display doesn't sleep; Esc returns to the tab at the current page. | 2–3 days |
| **M4** | Annotations I | Highlight/underline/strike-out with colours, sticky notes, text boxes, undo/redo, the dot in the tab, save prompts. Unit tests pass. The cross-platform check passes. | 1–2 weeks |
| **M5** | Annotations II | Pen with pressure, eraser, select/move/delete annotations, ⌥ to force text selection. The cross-platform check passes again. | 1 week |
| **M6** | Polish | Settings window, encrypted-PDF handling, optional dark reading mode, optional DMG (section 15.2), and a pass through every item in section 16. | 3–5 days |

**Total: about 3–5 weeks part-time.**

**Manual checks for every milestone:**
- [ ] Open 15 PDFs as tabs; switching is instant and memory stays reasonable (Activity Monitor)
- [ ] Drag the window between a Retina display and an external monitor: sharp on both
- [ ] Quit with unsaved changes → a prompt for each edited document; Cancel keeps it open
- [ ] Reopen an edited file → annotations are still there

---

## 15. Signing, installing and sharing

### 15.1 On the user's own Mac (the default)

- `CODE_SIGN_IDENTITY: "-"` makes Xcode **ad-hoc sign on every build** automatically. That's required on Apple Silicon, free, and needs no Apple account.
- An app built and installed on the same Mac is not "downloaded", so Gatekeeper doesn't block it. Nothing else is needed: just run `scripts/install.sh` again after each change.
- To make Waddle the default PDF app: in Finder, choose any PDF → Get Info → Open with: Waddle → **Change All…**

### 15.2 Optional: a DMG to give to others

`scripts/make-dmg.sh`:
```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
./scripts/build.sh
VERSION=$(/usr/libexec/PlistBuddy -c "Print CFBundleShortVersionString" build/Build/Products/Release/Waddle.app/Contents/Info.plist)
STAGE=$(mktemp -d)
ditto build/Build/Products/Release/Waddle.app "$STAGE/Waddle.app"
ln -s /Applications "$STAGE/Applications"
mkdir -p dist
hdiutil create -volname "Waddle $VERSION" -srcfolder "$STAGE" -ov -format UDZO "dist/Waddle-$VERSION.dmg"
echo "Created dist/Waddle-$VERSION.dmg"
```

- Without a paid Apple Developer account, another person's Mac blocks the app the first time. They allow it once in **System Settings → Privacy & Security → Open Anyway**. That's fine for friends.
- For smooth installs by strangers, the app needs a **Developer ID** certificate (Apple Developer Program, paid yearly) plus **notarization** (`xcrun notarytool submit … --wait`, then `xcrun stapler staple`). That's out of scope for v1. Don't set it up unless the user asks.

---

## 16. Pitfalls checklist

1. **Loading with `PDFDocument(url:)`, then saving over the same file.** PDFKit reads the file lazily, and NSDocument's safe-save replaces the file under it, which can cause garbage or crashes after saving. This guide loads with `PDFDocument(data:)` for that reason. Keep it that way.
2. **Highlights without QuadPoints** show in Preview but not in MuPDF, Firefox or Acrobat. Always set `quadrilateralPoints` (9.3).
3. **Ink paths in page coordinates instead of relative to the bounds** → strokes drawn in the wrong place, or invisible after reopening (9.6). Verify with a round trip.
4. **PDFKit rewrites the whole file on save.** This invalidates digital signatures and can change file size. If `pdf.documentAttributes` or the file contains signature fields, warn the user before saving.
5. **Implementing `application(_:open:)`** breaks opening from Finder and Open Recent. Leave it to `NSDocumentController`.
6. **Calling `updateChangeCount` as well as registering undo** → the edited state gets out of sync. Use undo registration only.
7. **Erasing links or form fields.** Always check `isEditable` (9.1).
8. **Tool letters firing while typing** in the search field, a note or a text box. Handle them only in `WaddlePDFView.keyDown`.
9. **Calling PDFKit for every pen point** → laggy drawing. Draw in the overlay; commit once.
10. **`page.annotation(at:)` with view coordinates.** It needs page-space coordinates (`pdfView.convert(_:to:)`).
11. **Forgetting `pdfView.annotationsChanged(on:)`** after a change → the annotation doesn't appear until the next scroll.
12. **The presentation outlives its document** → a crash when the tab closes. Stop the presentation in the window's `windowWillClose`.
13. **Sandbox and file paths.** Recent files and reopening are handled by `NSDocumentController` with security-scoped bookmarks. Don't store raw paths to reopen files yourself; paths in `lastPages` are only keys.
14. **Version bump.** Increase `MARKETING_VERSION` and `CURRENT_PROJECT_VERSION` in `project.yml` for every release, or Finder may keep showing an old version or icon.

---

## 17. References

- PDFKit: https://developer.apple.com/documentation/pdfkit
- `PDFAnnotation`: https://developer.apple.com/documentation/pdfkit/pdfannotation
- Document-based apps (`NSDocument`): https://developer.apple.com/documentation/appkit/documents_data_and_pasteboard/developing_a_document-based_app
- Window tabbing: https://developer.apple.com/documentation/appkit/nswindow/tabbingmode
- App icons (Human Interface Guidelines): https://developer.apple.com/design/human-interface-guidelines/app-icons
- XcodeGen: https://github.com/yonaskolb/XcodeGen
- PDF annotation types (ISO 32000, section 12.5): https://opensource.adobe.com/dc-acrobat-sdk-docs/pdfstandards/PDF32000_2008.pdf
