# Waddle for macOS

Read this before changing anything in `macos/`. It is a separate Swift, AppKit and PDFKit app that shares no code with the Linux app, only the features and file format in [shared-spec.md](shared-spec.md). It needs a Mac with macOS 14 or newer and Xcode, so it can't be built on Linux or Windows.

[`waddle-macos-implementation-guide.md`](../waddle-macos-implementation-guide.md) is the original design spec: API choices, feature-by-feature notes, milestones and pitfalls. Read the relevant section before changing a subsystem. This file describes the code as it is now, so if the two disagree, trust this file and the code.

---

## Build, test & install

Run these on a Mac, from the repository root:

```bash
macos/scripts/build.sh     # Release build
macos/scripts/test.sh      # unit tests
macos/scripts/install.sh   # builds, then installs into /Applications
```

`macos/scripts/make-dmg.sh` builds a disk image in `macos/dist/`. Builds are universal unless `WADDLE_ARCHS` is set (the release workflow uses `WADDLE_ARCHS=arm64`, see [releasing.md](releasing.md)). `macos/scripts/make-icons.sh` regenerates the app icon from `macos/shared/waddle.svg`.

Tools: Xcode, plus `brew install xcodegen librsvg`. `mutool` (`brew install mupdf-tools`) is handy for checking saved files the way the Linux app sees them.

`Waddle.xcodeproj` is generated from `macos/project.yml` by XcodeGen, so edit the YAML, not the project. Work from the command line. Don't depend on clicking in Xcode.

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
| Sandbox | App Sandbox on, with read/write access to user-selected files and printing |
| Minimum macOS | 14.0 |
| Signing | Ad-hoc, automatic on every build |

Style: one main type per file, and keep files under roughly 400 lines.

---

## Repository layout

```
macos/
  project.yml             XcodeGen project definition, including the version numbers
  scripts/                build, test, install, make-dmg, make-icons
  shared/waddle.svg       copy of the master logo
  Waddle/
    App/
      main.swift, AppDelegate.swift   launch, Settings, reopen closed tab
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
      SettingsWindowController.swift  SwiftUI form
    Window/
      DocumentWindowController.swift  window, native tabs, most menu actions
      DocumentSplitViewController.swift, ReaderViewController.swift
      ToolbarController.swift         toolbar, tool picker, colour well
      SidebarViewController.swift     switches thumbnails, outline, bookmarks and annotations
      ThumbnailViewController.swift, OutlineViewController.swift
      ListPaneViewController.swift    simple list, used for bookmarks and annotations
    Resources/                        icons, Info.plist, entitlements
  WaddleTests/
    AnnotationRoundTripTests.swift, FeatureTests.swift, ViewThreadingTests.swift
    TestPDF.swift                     makes the test PDF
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
- A text box being typed must be committed before saving or closing (`WaddleDocument.commitEditing`). Undo registration marks the document edited only when the event ends, so `commitEditing` marks it itself.
- PDFKit rewrites the whole file on save, which invalidates digital signatures, so `WaddleDocument` warns first.

### PDFKit quirks the code works around
`AnnotationRoundTripTests` covers each of these.
- Highlight QuadPoints and ink paths are relative to the bounds.
- A FreeText `/DA` that starts with `/` is written as a name, so it starts with the colour. macOS 26 ignores that value and writes its own string (`/Helvetica 12 Tf 0 0 1 rg`, sometimes after a line break), which MuPDF parses the same way. So tests check a `/DA`'s font, size and colour (`TestPDF.hasDefaultAppearance`), not its exact bytes.
- Moving an ink annotation read from a file needs its paths and colour set again (`AnnotationEditor.refreshAfterMove`).
- A note's popup must be removed before the note.
- `PDFThumbnailView` ignores `/Rotate`, so the sidebar draws its own thumbnails (`ThumbnailViewController`).

---

## Testing

- CI (`.github/workflows/ci.yml`) runs `test.sh` and `build.sh` on a GitHub macOS runner on every push and pull request, so the Mac app gets checked even when you change it from another OS. A green run doesn't replace the install step of the definition of done.
- `macos/scripts/test.sh` runs the `WaddleTests` target.
- **Add a test** when you change annotations, saving or anything PDFKit reads off the main thread. Make PDFs with `TestPDF.swift`, and never write to the user's documents.
- Things the tests can't cover (tell the user to check by hand when relevant): presentation on a second display, opening from Finder, stylus pressure.

## Definition of done for a change

1. `macos/scripts/build.sh` succeeds and `macos/scripts/test.sh` passes.
2. `macos/scripts/install.sh` succeeded.
3. If the change affects released builds, bump the version with `packaging/set-version.sh X.Y.Z` (it needs GNU sed, so run it on Linux). It sets `MARKETING_VERSION`, bumps `CURRENT_PROJECT_VERSION` in `macos/project.yml`, and keeps the other apps on the same version ([releasing.md](releasing.md)).
4. Tell the user to quit and reopen Waddle if `pgrep -x Waddle` shows a copy from before the install.
