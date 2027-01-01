# Waddle for macOS

Read this before changing anything in `macos/`. It is a separate Swift, AppKit and PDFKit app that shares no code with the Linux app, only the features and file format in [shared-spec.md](shared-spec.md). It needs a Mac with macOS 14 or newer and Xcode, so it can't be built on Linux or Windows.

---

## Build, test & install

Run these on a Mac, from the repository root:

```bash
macos/scripts/build.sh     # Release build
macos/scripts/test.sh      # unit tests
macos/scripts/install.sh   # builds, then installs into /Applications
```

`macos/scripts/make-dmg.sh` builds a disk image in `macos/dist/`. Builds are universal unless `WADDLE_ARCHS` is set. `install.sh` builds only for this Mac's processor, and CI and the release workflow use `WADDLE_ARCHS=arm64` (see [releasing.md](releasing.md)), so run `build.sh` on its own to check that the Intel half still compiles. `macos/scripts/make-icons.sh` regenerates the app icon from `logo.svg`.

Tools: Xcode, plus `brew install xcodegen librsvg`. `mutool` (`brew install mupdf-tools`) is handy for checking saved files the way the Linux app sees them.

`Waddle.xcodeproj` is generated from `macos/project.yml` by XcodeGen, and so is `Waddle/Resources/Info.plist`, so edit the YAML, not the project or the plist. Work from the command line. Don't depend on clicking in Xcode.

After installing, `pgrep -x Waddle` shows whether an old copy is running. Don't kill it, because it may have unsaved annotations. Tell the user to quit it (⌘Q) and reopen it.

---

## Fixed decisions

Ask the user before changing any of these.

| Decision | Choice |
|---|---|
| Language | Swift 6 language mode, with default `MainActor` isolation |
| UI | AppKit, built in code. No storyboards or XIBs. SwiftUI only for the Settings window |
| PDF engine | PDFKit |
| App type | Document-based (`NSDocument`), which provides tabs, Finder integration and save prompts |
| Saving | Explicit: `autosavesInPlace` is false, so the file never changes without a save |
| Loading | `PDFDocument(data:)`, with the whole file in memory |
| Dependencies | Apple frameworks only, no third-party Swift packages |
| Sandbox | Off: no entitlements at all, hardened runtime on. 0.2.0 and earlier were sandboxed; the sandbox was removed so the app can replace itself when updating and its downloads aren't quarantined |
| Minimum macOS | 14.0 |
| Signing | Ad-hoc, automatic on every build |

Style: one main type per file, and keep files under roughly 400 lines.

---

## Repository layout

```
macos/
  project.yml             XcodeGen project definition, including the version numbers
  scripts/                build, test, install, make-dmg, make-icons
  Waddle/
    App/
      main.swift, AppDelegate.swift   launch, Settings, reopen closed tab, settings migration and update hooks
      MainMenu.swift                  the whole menu bar, built in code
      SessionRestore.swift            captures and restores open tabs and active tab on launch
    Document/
      WaddleDocument.swift            NSDocument: load, save, revert, passwords, warnings before saving
      FileWatcher.swift               reports when the file changes on disk
      PDFAES256Crypto.swift           AES-256 (V=5, R=5/6) /Encrypt parsing, FEK unwrap and AES-256-CBC encryption
      PDFBinaryScanner.swift          zero-copy PDF binary tokenizer and classic xref parser
      PDFClassicReencryptor.swift     rewrites PDFKit's saved output under the original AES-256 /Encrypt dictionary
      PDFFreeTextPatcher.swift        preserves exact FreeText /DA, /DS and /RC across macOS PDFKit versions
      PDFStandardDecryptor.swift      strips PDFKit's temporary V=1..4 encryption layer for owner-unlocked AES-256 saves
    PDF/
      WaddlePDFView.swift             PDFView subclass: routes mouse input to PDFKit or the current tool
      WaddlePDFView+Tools.swift       tool handlers: markup, notes, text boxes, pen, eraser, moving
      WaddlePDFView+Links.swift       link click and context-menu confirmation for non-web/mail links
      WaddlePDFView+Markup.swift      spatial text selection, live markup preview, context-menu markup and MarkupBar
      WaddlePDFView+TextBox.swift     text box creation, handle/frame/closed-box dragging and live toolbar formatting
      PageQuad.swift                  oriented quad geometry for text and markup
      PageText.swift, PageText+Extract.swift, PageText+Layout.swift  spatial text extraction, column and reading order, bad font height normalization
      ScannedPageText.swift           pixel-based line detection for scanned and 90°-rotated pages
      TextSelectionController.swift   single- and cross-page text selection state
      MarkupBar.swift                 floating colour and remove bar for highlights, underlines and strike-outs
      AnnotationFactory.swift         pure functions that build annotations
      AnnotationEditor.swift          every annotation change: refreshes the view and registers undo
      AnnotationIndex.swift           lists annotations for the sidebar and Markdown export
      FreeTextAnnotation.swift        custom FreeText subclass with CGPDF /RC /DS /DA hydration and CoreText rendering
      RichText.swift, RichText+Layout.swift  PDF /RC XHTML rich-text model, metrics and per-paragraph CoreText drawing
      TextBoxStyle.swift              Helvetica/Times/Courier font mapping, /DA and /DS parsing and formatting
      TextBoxFrame.swift              eight resize handles, move tab, hit-testing and page-clamped sizing
      TextBoxTextView.swift, TextBoxTextView+Formatting.swift  in-place NSTextView with B/I/U, lists and shortcuts
      NoteEditor.swift                popover for sticky notes
      TextBoxEditor.swift             in-place text box editing session with private undo and zoom/focus persistence
      OverlayView.swift               live smoothed pen stroke, pending stroke/markup handoff, rubber band, selected annotation
      StrokeSmoother.swift            screen-pixel Catmull-Rom + Gaussian smoothing and Douglas-Peucker simplification for pen strokes
      SearchController.swift          toolbar search with all matches highlighted
      PageLabels.swift                printed page numbers
      PrintView.swift                 vector PDF print view, auto-rotate, scaling, copies per page
      PrintAccessoryViewController.swift  print panel options (Auto Rotate, Scale/Fit, Annotations, Copies)
      ToolMode.swift                  the tools and their letter shortcuts
    Present/
      PresentationController.swift    full screen on a chosen display, using the tab's PDFDocument
      PresentationPDFView.swift       presentation keys, clicker, clicks and scroll wheel
    Settings/
      Preferences.swift               UserDefaults keys and typed accessors
      SettingsMigration.swift         copies the settings out of the old sandbox container, once
      SettingsWindowController.swift  SwiftUI form
    Update/
      UpdateFeed.swift                pure logic: feed, versions, notes, SHA256SUMS, can-self-update decision
      UpdateController.swift          scheduling, prompts, download → stage → quit → swap
      UpdateDownload.swift            URLSession download with progress, size and SHA-256 checks
      UpdateInstaller.swift           hdiutil/ditto staging and the swap script run after quitting
      UpdateProgressWindow.swift      progress bar with Cancel
    Window/
      DocumentWindowController.swift  window, native tabs, most menu actions
      DocumentSplitViewController.swift, ReaderViewController.swift
      ToolbarController.swift         toolbar, tool picker, colour well
      SidebarViewController.swift     switches thumbnails, outline, bookmarks and annotations
      ThumbnailViewController.swift, OutlineViewController.swift
      ListPaneViewController.swift    simple list, used for bookmarks and annotations
      NSTableView+SourceList.swift    the list look the sidebar panes share
    Resources/                        icons (no entitlements file: the app isn't sandboxed)
  WaddleTests/
    AnnotationRoundTripTests.swift, FeatureTests.swift, ViewThreadingTests.swift
    SavingTests.swift                 documents in a window: notes still open, changes on disk, bookmarks, encryption, signature warning
    EditingTests.swift                annotation changes made with the mouse, keys and menus; text boxes; toolbar
    MarkupTests.swift                 spatial selection, bad font heights, cross-page & scanned markup, context menu, MarkupBar
    PenDrawingTests.swift             pen smoothing, live overlay, dirty rects, pending handoff, thumbnails
    TextBoxTests.swift                rich text /RC /DS /DA round-trip, handles, lists, live toolbar, single undo, zoom/focus
    PresentationTests.swift           typing a page number
    SessionRestoreTests.swift         session persistence, launch decision, missing-file filtering and tab ordering
    UpdateTests.swift                 update logic, verification, swap script, settings migration
    TestPDF.swift                     makes the test PDFs
    LocalServer.swift                 a loopback HTTP server for the download tests
    Fixtures/                         mupdf-annots.pdf, annotated by MuPDF, and the mutool script that made it; aes256.pdf, the same with passwords
```

---

## Architecture essentials

```
NSApplication
 ├── AppDelegate
 ├── NSDocumentController ───── open panel, Finder opens, recent files
 └── WaddleDocument (NSDocument), one per open PDF
      ├── PDFDocument
      ├── undoManager ───────── annotation undo/redo
      ├── FileWatcher
      └── DocumentWindowController (native window tabs)
           ├── ToolbarController
           ├── SearchController
           └── DocumentSplitViewController
                ├── SidebarViewController
                └── ReaderViewController
                     └── WaddlePDFView
                          ├── OverlayView
                          ├── AnnotationEditor
                          └── NoteEditor, TextBoxEditor
PresentationController ── PresentationPDFView, sharing the tab's PDFDocument
```

### Threading
- The app uses Swift 6 default `MainActor` isolation, and UI code runs on the main thread.
- **Never override a `PDFView` property** (such as `document`) in a subclass. PDFKit reads some properties on background queues (form-field detection on scanned or flat PDFs), and a main-actor override traps there. `ViewThreadingTests` covers `document`.

### Coordinates
PDF page space is in points with the origin at the **bottom left** of the page. Convert with `pdfView.convert(_:to:)` and `pdfView.convert(_:from:)`, never by hand. Store all annotation geometry in page space.

### Documents and saving
- View rotation is not saved: `WaddleDocument` adds it to every page and takes it off again while writing (`write(to:ofType:)`), because PDFView can't rotate on its own.
- File changes come from `FileWatcher` (a dispatch source plus polling while the file is gone). Keep `NSDocument`'s `revert` as the only reload path: it also backs Revert to Saved.
- A reload passes the reader's state on (`ReaderViewController.state`), so it doesn't depend on "Reopen files where you left off". It doesn't happen while there are unsaved changes or text is being typed.
- A text box or note being typed must be committed before saving or closing (`WaddleDocument.commitEditing`). Undo registration marks the document edited only when the event ends, so `commitEditing` marks it itself. `NoteEditor` can't leave this to `popoverDidClose`, which arrives only after the closing animation.
- Saving an encrypted PDF passes no password options, because PDFKit then writes the file's own encryption again: both passwords, the restrictions and the cipher (checked on macOS 27.2 with 40 and 128-bit RC4 and AES-128, whichever password opened it). With the password options it would write 128-bit RC4 and forget the other password.
- PDFKit can't do that for an AES-256 file that needed a password: opened with the user password it is written **unencrypted**, opened with the owner password the user password stops working. `WaddleDocument` therefore parses the original Standard V=5 (R=5/6, `/AESV3`) `/Encrypt` dictionary on load (`PDFAES256Crypto`) and re-encrypts PDFKit's saved output with the unwrapped file key (`PDFClassicReencryptor`), preserving 256-bit encryption, both passwords and all permissions without warning. `savingKeepsProtection` verifies the written result and falls back to the warning + 128-bit `replacementProtection` path only for unsupported exotic V=5 variants.
- PDFKit rewrites the whole file on save, which invalidates digital signatures, so `WaddleDocument` warns first. Both warnings are in `save(to:ofType:for:completionHandler:)`, which every save goes through: Save, Save As (after its panel) and the Save button of a close, quit or update prompt.

### PDFKit quirks the code works around
Tests cover these, except where it says so: the first four in `AnnotationRoundTripTests`, the search merging in `FeatureTests`, the rotated thumbnails in `ViewThreadingTests` and the rest in `EditingTests`.
- Highlight QuadPoints and ink paths are relative to the bounds.
- A FreeText `/DA` that starts with `/` is written as a name, so it starts with the colour. macOS 26 ignores that value and writes its own string (`/Helvetica 12 Tf 0 0 1 rg`, sometimes after a line break), while macOS 27 writes it unchanged (`0.000 0.000 1.000 rg /Helv 12 Tf`). MuPDF parses both the same way. So tests check a `/DA`'s font, size and colour numbers (`TestPDF.hasDefaultAppearance`), not its exact bytes.
- PDFKit hides `/RC` and remaps `/TiRo` to Helvetica on load, and its default FreeText drawing passes newline characters to CoreText (producing a stray glyph at line ends in MuPDF). On macOS 26 it also rewrites `/DA` from `annotation.font` (mapping `Times-Roman` to `/Helvetica`) and drops `/RC`/`/DS` on save. `FreeTextAnnotation` (instantiated via `FreeTextDocumentDelegate`) hydrates `/RC`, `/DS`, `/DA` and `/AP` presence from `CGPDFPage` dictionaries on load, stores per-instance state in a lock-guarded side table (safe when PDFKit instantiates loaded annotations via private Objective-C initializers), and draws rich and plain multi-line text per paragraph via thread-safe CoreText whenever custom rendering is active or no appearance stream is present. On save, `PDFFreeTextPatcher` patches PDFKit's classic-xref output so exact `/DA`, `/DS` and `/RC` survive on every macOS version.
- Moving an ink annotation read from a file needs its paths and colour set again (`AnnotationEditor.refreshAfterMove`).
- A note's popup must be removed before the note, or PDFKit still wrote it to the file. macOS 27.2 no longer does, so no test there notices the wrong order.
- `PDFView.highlightedSelections` takes time in proportion to the square of the number of selections on screen, so `SearchController` merges each page's matches into one.
- `PDFThumbnailView` ignores `/Rotate`, so the sidebar draws its own thumbnails (`ThumbnailViewController`). An edit redraws only its page's thumbnail: `AnnotationEditor.onChange` passes the page, so every change must go through the editor.
- `fontColor` returns the sRGB numbers of a `/DA` labelled as Generic RGB. Read it through `AnnotationFactory.color(of:)`, because converting it shifts the colour a little more with every change.
- An ink annotation is clipped to its bounds, so a wider line needs larger bounds (`AnnotationFactory.inkBounds`).
- PDFView's context menu changes the zoom and layout behind `zoomMode` and `twoUp`, so `WaddlePDFView.enrichPageMenu` points its items at the app's own actions.

### No sandbox, and the settings migration
- The app has no entitlements file. Don't add `com.apple.security.app-sandbox` back: a sandboxed app can't replace its own bundle, and everything it downloads is quarantined, so every update would hit Gatekeeper's Open Anyway block. Don't set `LSFileQuarantineEnabled` in the Info.plist properties (`project.yml`) for the same reason.
- Up to 0.2.0 the settings lived in `~/Library/Containers/io.github.moeMohammad.Waddle/Data/Library/Preferences/io.github.moeMohammad.Waddle.plist`. `SettingsMigration` runs in `applicationWillFinishLaunching` (before a document that opens reads any setting; the default settings are registered there too): if `didMigrateSandboxSettings` isn't set and that plist exists, it copies every key the normal domain doesn't have yet into `UserDefaults.standard`, then sets the flag. The app keeps nothing else in its container (no Application Support or Caches files of its own). Saved window state in the container isn't migrated, so the first launch without the sandbox opens no windows.
- macOS may ask "Waddle would like to access data from other apps" the first time, because the ad-hoc signature changes with every build. Allowing it lets the settings migrate; refusing leaves the defaults. The flag is set either way.
- Open Recent uses NSDocumentController's list, whose bookmarks from the sandboxed versions should still resolve without the sandbox.

### Updates
The shared behaviour is in [shared-spec.md](shared-spec.md) (Updates). On the Mac:
- **Menu and setting:** Waddle ▸ Check for Updates… (under About). Settings ▸ General ▸ "Check for updates automatically" (`checkForUpdatesAutomatically`, default on). `lastUpdateCheck` holds the time of the last *successful* check and `skippedUpdateVersion` the skipped version.
- **When:** `UpdateController.start()` runs an automatic check 5 seconds after launch and then every hour. The spec's "don't interrupt" also covers a modal window or a sheet. A run held back that way doesn't record the check, so the next hourly run asks again.
- **Feed:** an ephemeral URLSession (no cookies or cache). `WADDLE_UPDATE_FEED` can be a URL or a file path; with a local file feed the downloads don't have to be HTTPS.
- **Prompt:** Esc means Later. In the notes, headings are bold and inline Markdown is reduced to text. When this copy can't update itself the first button is **Open Download Page** and the reason is shown: the app runs from `/AppTranslocation/` ("Move Waddle to the Applications folder to enable updates."), its folder isn't writable, the Mac isn't Apple silicon (checked with `hw.optional.arm64`, so a universal build under Rosetta still updates), or the release has no `Waddle-<v>-macos-arm64.dmg` or no `SHA256SUMS`.
- **Install:** download `SHA256SUMS`, then the dmg (`FileDownload`, progress window with Cancel) into a temporary folder, check the size and SHA-256, mount it with `hdiutil attach -nobrowse -readonly -noautoopen -mountpoint`, `ditto` its `Waddle.app` to a hidden `.Waddle-update-<uuid>.app` next to the running app (same volume, so the swap is a rename), detach, check the copy's bundle identifier and version, and run `xattr -dr com.apple.quarantine` on it.
- **Quit and swap:** each edited document gets the normal Save / Don't Save / Cancel sheet (`canClose`). This waits until no sheet, modal window or presentation is open, because AppKit ignores `terminate` then. Cancel aborts the update and deletes the staged copy. Once every document has an answer, those with Don't Save are marked clean so quitting doesn't ask again. Then `NSApp.terminate`. If the app is still running after that, they are marked edited again and the user is told. In `applicationWillTerminate` the app starts `/bin/sh -c UpdateInstaller.swapScript` with its PID and the paths as arguments (nothing is pasted into the script). The script waits up to 60 seconds for the PID to exit, moves the old app to `.Waddle-old-<uuid>.app`, moves the staged copy into place (putting the old app back if that fails), deletes the old app and runs `open` on the app with the files that were open. (Without the files if macOS restores the windows itself, which it does only when "Close windows when quitting an application" is off.) If it couldn't swap, it writes `updateFailedVersion` with `defaults write` (the app sets it itself if the script can't start), and the next launch says so and offers the download page.
- Blocking work (`hdiutil`, `ditto`, hashing) runs in `Task.detached` and the helpers in `UpdateFeed`, `UpdateInstaller`, `UpdateVerification` and `FileDownload` are `nonisolated`. With approachable concurrency a plain `nonisolated async` function runs on the caller's actor, so it would block the main thread.
- macOS's App Management protection may stop the swap for an app with no Team ID. The script then restores the old app and the next launch reports it.

---

## Testing

- CI (`.github/workflows/ci.yml`) runs `test.sh` and `build.sh` on a GitHub macOS runner on every push that affects it, so the Mac app gets checked even when you change it from another OS. A green run doesn't replace the install step of the definition of done.
- `macos/scripts/test.sh` runs the `WaddleTests` target. The tests run inside the Debug app, which has its own bundle ID (`io.github.moeMohammad.Waddle.debug`), so windows opened by a test never touch the installed app's settings.
- **Add a test** when you change annotations, saving or anything PDFKit reads off the main thread. Make PDFs with `TestPDF.swift`, and never write to the user's documents.
- `UpdateTests` covers the update logic with JSON strings and temporary files: feed parsing, version order, notes, SHA256SUMS, the can-self-update decision, the automatic-check timing and outcome, the download (from `LocalServer`, on 127.0.0.1), size and hash checks, the bundle check, the swap script itself (in a temporary folder, with `open` replaced) and the settings migration. They never reach beyond this Mac or use the app's real settings: the migration test uses a `UserDefaults(suiteName:)` in its own temporary folder. The app skips the migration and update checks when it runs as the test host.
- To try an update by hand, serve a release JSON (with a higher `tag_name`) from a file and start the binary with `WADDLE_UPDATE_FEED=/path/to/feed.json /Applications/Waddle.app/Contents/MacOS/Waddle`. Its asset URLs can be `file://` URLs to a dmg from `make-dmg.sh` (renamed to `Waddle-<v>-macos-arm64.dmg`, with its built version set to `<v>`) and a matching `SHA256SUMS`.
- Things the tests can't cover (tell the user to check by hand when relevant): presentation on a second display, opening from Finder, stylus pressure, a real update (download, mount, quit, swap, relaunch) and the one-time settings migration from the sandbox container.

## Definition of done for a change

1. `macos/scripts/build.sh` succeeds and `macos/scripts/test.sh` passes.
2. `macos/scripts/install.sh` succeeded.
3. If users will notice the change, add an entry under [Unreleased] in `CHANGELOG.md`. Don't bump the version: that happens only at release time ([releasing.md](releasing.md)).
4. Tell the user to quit and reopen Waddle if `pgrep -x Waddle` shows a copy from before the install.
