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
    Document/
      WaddleDocument.swift            NSDocument: load, save, revert, passwords, signature warning
      FileWatcher.swift               reports when the file changes on disk
    PDF/
      WaddlePDFView.swift             PDFView subclass: routes mouse input to PDFKit or the current tool
      WaddlePDFView+Tools.swift       tool handlers: markup, notes, text boxes, pen, eraser, moving
      AnnotationFactory.swift         pure functions that build annotations
      AnnotationEditor.swift          every annotation change: refreshes the view and registers undo
      AnnotationIndex.swift           lists annotations for the sidebar and Markdown export
      NoteEditor.swift                popover for sticky notes
      TextBoxEditor.swift             text view over the page for free text
      OverlayView.swift               live pen stroke, rubber band, selected annotation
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
    SavingTests.swift                 saves through a document window: notes still open, signature warning
    UpdateTests.swift                 update logic, verification, swap script, settings migration
    TestPDF.swift                     makes the test PDFs
    LocalServer.swift                 a loopback HTTP server for the download tests
    Fixtures/                         mupdf-annots.pdf, annotated by MuPDF, and the mutool script that made it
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
           └── DocumentSplitViewController
                ├── SidebarViewController
                └── ReaderViewController
                     └── WaddlePDFView
                          ├── OverlayView
                          ├── AnnotationEditor
                          ├── NoteEditor, TextBoxEditor
                          └── SearchController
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
- A text box or note being typed must be committed before saving or closing (`WaddleDocument.commitEditing`). Undo registration marks the document edited only when the event ends, so `commitEditing` marks it itself. `NoteEditor` can't leave this to `popoverDidClose`, which arrives only after the closing animation.
- PDFKit rewrites the whole file on save, which invalidates digital signatures, so `WaddleDocument` warns first. The warning is in `save(to:ofType:for:completionHandler:)`, which every save goes through: Save, Save As (after its panel) and the Save button of a close, quit or update prompt.

### PDFKit quirks the code works around
`AnnotationRoundTripTests` covers each of these.
- Highlight QuadPoints and ink paths are relative to the bounds.
- A FreeText `/DA` that starts with `/` is written as a name, so it starts with the colour. macOS 26 ignores that value and writes its own string (`/Helvetica 12 Tf 0 0 1 rg`, sometimes after a line break), while macOS 27 writes it unchanged (`0.000 0.000 1.000 rg /Helv 12 Tf`). MuPDF parses both the same way. So tests check a `/DA`'s font, size and colour numbers (`TestPDF.hasDefaultAppearance`), not its exact bytes.
- Moving an ink annotation read from a file needs its paths and colour set again (`AnnotationEditor.refreshAfterMove`).
- A note's popup must be removed before the note.
- `PDFView.highlightedSelections` takes time in proportion to the square of the number of selections on screen, so `SearchController` merges each page's matches into one.
- `PDFThumbnailView` ignores `/Rotate`, so the sidebar draws its own thumbnails (`ThumbnailViewController`). An edit redraws only its page's thumbnail: `AnnotationEditor.onChange` passes the page, so every change must go through the editor.

### No sandbox, and the settings migration
- The app has no entitlements file. Don't add `com.apple.security.app-sandbox` back: a sandboxed app can't replace its own bundle, and everything it downloads is quarantined, so every update would hit Gatekeeper's Open Anyway block. Don't set `LSFileQuarantineEnabled` in the Info.plist properties (`project.yml`) for the same reason.
- Up to 0.2.0 the settings lived in `~/Library/Containers/io.github.moeMohammad.Waddle/Data/Library/Preferences/io.github.moeMohammad.Waddle.plist`. `SettingsMigration` runs in `applicationWillFinishLaunching` (before Finder opens or restored windows read any setting): if `didMigrateSandboxSettings` isn't set and that plist exists, it copies every key the normal domain doesn't have yet into `UserDefaults.standard`, then sets the flag. The app keeps nothing else in its container (no Application Support or Caches files of its own). Saved window state in the container isn't migrated, so the first launch without the sandbox opens no windows.
- macOS may ask "Waddle would like to access data from other apps" the first time, because the ad-hoc signature changes with every build. Allowing it lets the settings migrate; refusing leaves the defaults. The flag is set either way.
- Reopen Closed Tab opens the plain file URL; it no longer goes through the recent list for sandbox access. Open Recent uses NSDocumentController's list, whose bookmarks from the sandboxed versions should still resolve without the sandbox (not yet checked on a real upgrade).

### Updates
The shared behaviour is in [shared-spec.md](shared-spec.md) (Updates). On the Mac:
- **Menu and setting:** Waddle ▸ Check for Updates… (under About). Settings ▸ General ▸ "Check for updates automatically" (`checkForUpdatesAutomatically`, default on). `lastUpdateCheck` holds the time of the last *successful* check and `skippedUpdateVersion` the skipped version.
- **When:** `UpdateController.start()` runs an automatic check 5 seconds after launch and then every hour. A run reaches the network only when the setting is on and the last successful check was 24 hours ago or more. Errors are silent and don't count as a check. If there's an update to offer while a presentation, a full-screen window, a modal window or a sheet is up, the run doesn't record the check, so the next hourly run asks again. Manual checks always show their result, including "You're using the latest version (X)." and errors.
- **Feed:** `GET https://api.github.com/repos/moeMohammad/waddle/releases/latest` with an ephemeral URLSession (no cookies or cache), `Accept: application/vnd.github+json` and `User-Agent: Waddle/<version>`. Set `WADDLE_UPDATE_FEED` to a URL or file path to use another feed; with a local file feed the downloads don't have to be HTTPS.
- **Prompt:** "Update Available", "Waddle <new> is available. You have <current>.", the release notes up to `## Downloads` (headings bold, bullets, inline Markdown reduced to text), and **Install and Restart** / **Skip This Version** / **Later** (Esc). When this copy can't update itself the first button is **Open Download Page** and the reason is shown: the app runs from `/AppTranslocation/` ("Move Waddle to the Applications folder to enable updates."), its folder isn't writable, the Mac isn't Apple silicon (checked with `hw.optional.arm64`, so a universal build under Rosetta still updates), or the release has no `Waddle-<v>-macos-arm64.dmg` or no `SHA256SUMS`.
- **Install:** download `SHA256SUMS`, then the dmg (`FileDownload`, progress window with Cancel) into a temporary folder, check the size and SHA-256, mount it with `hdiutil attach -nobrowse -readonly -noautoopen -mountpoint`, `ditto` its `Waddle.app` to a hidden `.Waddle-update-<uuid>.app` next to the running app (same volume, so the swap is a rename), detach, check the copy's bundle identifier and version, and run `xattr -dr com.apple.quarantine` on it.
- **Quit and swap:** each edited document gets the normal Save / Don't Save / Cancel sheet (`canClose`). Cancel aborts the update and deletes the staged copy. Don't Save marks the document clean so quitting doesn't ask again; its window stays open and is restored from the file on disk. Then `NSApp.terminate`. In `applicationWillTerminate` the app starts `/bin/sh -c UpdateInstaller.swapScript` with its PID and the paths as arguments (nothing is pasted into the script). The script waits up to 60 seconds for the PID to exit, moves the old app to `.Waddle-old-<uuid>.app`, moves the staged copy into place (putting the old app back if that fails), deletes the old app and runs `open` on the app. If it couldn't swap, it writes `updateFailedVersion` with `defaults write` (the app sets it itself if the script can't start), and the next launch says so and offers the download page.
- **Privacy:** Waddle contacts api.github.com about once a day to check for updates (after a failed check it tries again the next hour), sends only its version in the User-Agent, and the Settings checkbox turns it off. Downloads only happen after the user clicks Install and Restart.
- Blocking work (`hdiutil`, `ditto`, hashing) runs in `Task.detached` and the helpers in `UpdateFeed`, `UpdateInstaller`, `UpdateVerification` and `FileDownload` are `nonisolated`. With approachable concurrency a plain `nonisolated async` function runs on the caller's actor, so it would block the main thread.
- macOS's App Management protection may stop the swap for an app with no Team ID. The script then restores the old app and the next launch reports it. Not verified on a real install yet.

---

## Testing

- CI (`.github/workflows/ci.yml`) runs `test.sh` and `build.sh` on a GitHub macOS runner on every push that affects it, so the Mac app gets checked even when you change it from another OS. A green run doesn't replace the install step of the definition of done.
- `macos/scripts/test.sh` runs the `WaddleTests` target. The tests run inside the Debug app, which has its own bundle ID (`io.github.moeMohammad.Waddle.debug`), so windows opened by a test never touch the installed app's settings.
- **Add a test** when you change annotations, saving or anything PDFKit reads off the main thread. Make PDFs with `TestPDF.swift`, and never write to the user's documents.
- `UpdateTests` covers the update logic with JSON strings and temporary files: feed parsing, version order, notes, SHA256SUMS, the can-self-update decision, the automatic-check timing and outcome, the download (from `LocalServer`, on 127.0.0.1), size and hash checks, the bundle check, the swap script itself (in a temporary folder, without relaunching) and the settings migration. They never reach beyond this Mac or use the app's real settings: the migration test uses a `UserDefaults(suiteName:)` in its own temporary folder. The app skips the migration and update checks when it runs as the test host.
- To try an update by hand, serve a release JSON (with a higher `tag_name`) from a file and start the binary with `WADDLE_UPDATE_FEED=/path/to/feed.json /Applications/Waddle.app/Contents/MacOS/Waddle`. Its asset URLs can be `file://` URLs to a dmg from `make-dmg.sh` (renamed to `Waddle-<v>-macos-arm64.dmg`, with its built version set to `<v>`) and a matching `SHA256SUMS`.
- Things the tests can't cover (tell the user to check by hand when relevant): presentation on a second display, opening from Finder, stylus pressure, a real update (download, mount, quit, swap, relaunch) and the one-time settings migration from the sandbox container.

## Definition of done for a change

1. `macos/scripts/build.sh` succeeds and `macos/scripts/test.sh` passes.
2. `macos/scripts/install.sh` succeeded.
3. If users will notice the change, add an entry under [Unreleased] in `CHANGELOG.md`. Don't bump the version: that happens only at release time ([releasing.md](releasing.md)).
4. Tell the user to quit and reopen Waddle if `pgrep -x Waddle` shows a copy from before the install.
