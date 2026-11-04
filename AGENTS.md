# AGENTS.md — working on Waddle

Waddle is a Wayland-native PDF reader for Linux, written in **C++20 + Qt 6 Widgets + MuPDF 1.26 (C API)**. It has tabs, HiDPI rendering, search, text selection, PDF annotations with undo/redo, and a presentation mode.

The owner uses the installed build every day as their PDF viewer. **Any change you make is only "done" once it's rebuilt, tested, and reinstalled on this machine** (see [Rebuild & install](#rebuild--install-do-this-after-every-change)).

`waddle-implementation-guide.md` is the original design spec: features, threading model, MuPDF API usage, milestones and pitfalls. Read the relevant section before changing a subsystem.

**macOS app.** `macos/` is a separate Swift/AppKit/PDFKit app that shares no code with the Linux app, only the features and file format. It follows `waddle-macos-implementation-guide.md`. Everything below this section is about the Linux app. On a Mac, do this instead:
- Build with `macos/scripts/build.sh`, test with `macos/scripts/test.sh`, and install into `/Applications` with `macos/scripts/install.sh`. `Waddle.xcodeproj` is generated from `macos/project.yml` by XcodeGen, so edit the YAML, not the project.
- After installing, `pgrep -x Waddle` shows whether an old copy is running. Don't kill it, because it may have unsaved annotations. Tell the user to quit it (⌘Q) and reopen it.
- **Never override a `PDFView` property** (such as `document`) in a subclass. The app uses Swift 6 default `MainActor` isolation, and PDFKit reads some properties on background queues (form-field detection on scanned or flat PDFs). A main-actor override traps there. `ViewThreadingTests` covers `document`.
- View rotation is not saved: `WaddleDocument` adds it to every page and takes it off again while writing (`write(to:ofType:)`), because PDFView can't rotate on its own.
- File changes come from `FileWatcher` (a dispatch source plus polling while the file is gone). Keep `NSDocument`'s `revert` as the only reload path: it also backs Revert to Saved.
- A text box being typed must be committed before saving or closing (`WaddleDocument.commitEditing`). Undo registration marks the document edited only when the event ends, so `commitEditing` marks it itself.
- PDFKit quirks that the code works around: highlight QuadPoints and ink paths are relative to the bounds. A FreeText `/DA` that starts with `/` is written as a name, so it starts with the colour. Moving an ink annotation read from a file needs its paths and colour set again (`AnnotationEditor.refreshAfterMove`). A note's popup must be removed before the note. `PDFThumbnailView` ignores `/Rotate`, so the sidebar draws its own thumbnails (`ThumbnailViewController`). `AnnotationRoundTripTests` covers each of these; `mutool` (`brew install mupdf-tools`) is handy for checking saved files the way the Linux app sees them.

---

## Machine facts (read first)

- **OS:** Fedora 44, KDE Plasma on **Wayland**, with multiple monitors at different scales.
- **No passwordless `sudo`.** You can't `dnf install` anything. If a system package is truly needed, ask the user to run the command. Otherwise use rootless workarounds.
- **Qt headers:** `qt6-qtbase-devel` is **not** installed. `packaging/qt-sysroot.sh` unpacked it into `third_party/qt-sysroot/`, symlinked to the system Qt 6.11 runtime. `CMakeLists.txt` uses this sysroot automatically when the system headers are missing. If a dnf update changes the system Qt version, rerun `./packaging/qt-sysroot.sh`.
- **MuPDF:** 1.26.11 is built as **static** libraries in `third_party/mupdf/` (see `packaging/build-mupdf.sh`). CMake picks it up automatically, and the binary has no runtime MuPDF dependency.
- **`third_party/` is gitignored.** Never delete it. Rebuilding it costs minutes and needs network access.
- **Install location:** `~/.local/bin/waddle`, plus the `.desktop` file, icons and metainfo under `~/.local/share`. The `.desktop` `Exec=` uses an absolute path, generated from `data/*.desktop.in` at configure time.
- **App ID:** `io.github.moeMohammad.Waddle`. It must match across the `.desktop` file name, the icon names, `setDesktopFileName()` (via the `WADDLE_APP_ID` compile definition) and the metainfo.
- **Logging is hidden by default:** Fedora's Qt sends `qDebug`/`qInfo` to the journal when stderr isn't a TTY. Run with `QT_FORCE_STDERR_LOGGING=1` to see output. A healthy start prints `Platform: "wayland"`.

---

## Rebuild & install (do this after every change)

```bash
cd /home/mohammad/coding/waddle

# 1. Build and run the tests (headless, offscreen)
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j"$(nproc)"
(cd build && ctest --output-on-failure)

# 2. Release build + install to ~/.local + refresh desktop/icon/KDE caches
./packaging/install-local.sh
```

`install-local.sh` builds `build-release/` (Release, prefix `~/.local`, tests off). It installs, then runs `update-desktop-database`, `gtk-update-icon-cache` and `kbuildsycoca6`.

**Then make sure the user actually gets the new binary.** Waddle is single-instance: a new launch hands its files to the *running* process over a local socket and exits. If an old Waddle is still running, launching it again (including double-clicking a PDF) keeps using the **old code**.

- Check with `pgrep -a waddle`.
- **Don't kill it yourself.** It may hold unsaved annotations. Tell the user to quit Waddle (Ctrl+Q) and reopen it, or ask before closing it.
- Installing over the running binary is safe. The running process keeps the old file.

Other rules for installing:
- **Don't change the default PDF app** (`xdg-mime default …`) unless the user asks.
- **Don't touch `~/.config/Waddle/Waddle.conf`.** It's the user's real settings: recent files, session, tool colors. Tests use `QStandardPaths::setTestModeEnabled(true)`, which writes to `~/.qttest/`. Delete `~/.qttest/config/WaddleTests` afterwards if you ran tests.
- To try the GUI without touching the user's settings or their running instance:
  ```bash
  XDG_CONFIG_HOME=/tmp/waddle-cfg QT_FORCE_STDERR_LOGGING=1 timeout 8 ./build/waddle --new-window some.pdf
  ```
  This puts a window on the user's screen, so keep it short. For screenshots without a display, the test suite can render the main window offscreen:
  ```bash
  cd build && QT_QPA_PLATFORM=offscreen WADDLE_SCREENSHOT_DIR=/tmp/shots \
    WADDLE_SAMPLE_PDF=/usr/share/doc/VirtualBox-7.2/UserManual.pdf ./waddle_tests mainWindowScreenshot
  ```
  Offscreen has no icon theme, so toolbar buttons show text instead of icons. That's expected.

Packages: `./packaging/build-packages.sh` puts an `.rpm` in `dist/`. It builds the `.deb` only if an `ubuntu-build` distrobox exists, and none does right now. Installing the RPM needs the user's sudo. If they switch to it, the `~/.local` copy should be removed, or there will be two menu entries.

---

## Repository layout

```
CMakeLists.txt            waddle_core (static lib) + waddle (main.cpp) + waddle_tests; CPack RPM/DEB
data/
  io.github.moeMohammad.Waddle.desktop.in   configured: @CMAKE_INSTALL_FULL_BINDIR@, @WADDLE_APP_ID@
  io.github.moeMohammad.Waddle.metainfo.xml
  icons/hicolor/scalable/apps/<id>.svg      master icon (copy of the user's logo.svg)
  icons/hicolor/<N>x<N>/apps/<id>.png       generated by packaging/make-icons.sh; also embedded via qrc
packaging/
  install-local.sh        build + install to ~/.local (the normal path)
  build-mupdf.sh          download + build static MuPDF into third_party/mupdf
  qt-sysroot.sh           rootless Qt dev files into third_party/qt-sysroot
  make-icons.sh           SVG -> PNGs (rsvg-convert, else ImageMagick `magick`)
  build-packages.sh       .rpm (+ .deb via distrobox) into dist/
src/
  main.cpp                HiDPI policy, app id, CLI (--new-window, --version), single-instance, icon
  app/
    MainWindow.*          QTabWidget, all QActions/shortcuts, menus, toolbar, session, presentation launch,
                          drag&drop, XDG activation; static list of windows
    SingleInstance.*      QLocalServer at $XDG_RUNTIME_DIR/waddle-$USER.sock; protocol: token\nfile\nfile…
    Settings.*            QSettings wrapper: per-file state (sha1 of canonical path), recent, session, prefs, tool options
    AboutDialog.*, PreferencesDialog.*
  mupdf/
    MuContext.*           base fz_context with lock callbacks; thread_local clones (UI thread uses the base)
    MuError.h             MuError exception + MU_TRY macro
    Document.*            THE MuPDF wrapper: open/auth, page bounds, display-list/stext/link caches,
                          selection, search, outline, links, annotations, undo/redo, save/saveAs/reload
  render/
    RenderQueue.*         QThreadPool render jobs, priorities, generation-based cancellation, render() helper
    PageCache.*           global LRU (300 MB) of QImages + per-page "fallback" (last image at any scale, own 128 MB LRU)
  view/
    DocumentTab.*         one tab = Document + Sidebar + SearchBar + DocumentView; password prompt, save prompts,
                          file watcher reload, per-file state
    DocumentView.*        QAbstractScrollArea: layout, zoom/rotation, painting, tiles, all mouse/tablet/key input
    Sidebar.*             thumbnails (ThumbnailModel), outline tree, bookmarks
    AnnotationPane.*      sidebar list of all annotations, filled on a worker thread while visible
    SearchBar.*
  tools/
    ToolMode.h            ToolMode enum + ToolOptions singleton (colors, pen width, font size)
    SelectionController.* single-page text selection
    SearchController.*    background search, streamed results, current match
    AnnotationController.* create/select/move/edit/delete annotations, pen stroke preview, text-box overlay editor, note dialog
    AnnotationExport.*    Markdown export, in the same format as the Mac app
  present/
    PresentationWindow.*  full-screen one-page view, keys/clicker, black/white screen, screensaver inhibit (DBus)
    PresenterWindow.*     current + next slide, timer, speaker notes (sticky notes); alone it is the rehearsal mode
tests/waddle_tests.cpp    Qt Test suite (makes its own PDFs with QPdfWriter)
```

To add a source file, list it in `add_library(waddle_core …)` in `CMakeLists.txt`.

---

## Architecture essentials

### Threading (the most important rules)
- Each thread needs its **own `fz_context`**. Always call `MuContext::get()` and never pass a context between threads.
- `fz_document`, `fz_page`, `pdf_annot` and stext creation may only be touched **while holding `Document::m_mutex`**. Every public `Document` method locks internally, so outside code never touches MuPDF document objects directly.
- **Display lists can be rasterized in parallel without the lock.** `Document::displayList()` returns a *kept* reference (the caller drops it). `RenderQueue::render()` rasterizes outside the mutex.
- Page geometry (`m_bounds`), versions and the modified flag are **UI-thread only**. Render requests carry everything a worker needs: bounds, scale, rotation, version.
- Results go back to the UI thread through a **long-lived context object** (`RenderQueue::instance()` or `qApp`), and the `QPointer` receiver is checked there. Don't call `invokeMethod(receiver, …)` from a worker on an object that might be deleted.
- `std::shared_ptr<Document>` uses a `deleteLater` deleter, because the last reference may drop on a worker thread.

### MuPDF error handling (`fz_try`)
- Never `return`/`break` out of `fz_try` (returning from `fz_catch` is fine).
- Don't construct objects with destructors inside `fz_try`. Declare them before it.
- Locals assigned in `fz_try` and read in `fz_always`/`fz_catch` must be `volatile` (e.g. `fz_page* volatile p`).
- Convert errors to `MuError` and catch them at the Qt boundary (`DocumentTab`). Edits go through `Document::edit()`, which wraps `pdf_begin_operation`/`pdf_end_operation`/`pdf_abandon_operation` (one undo step), invalidates that page's caches, and bumps `pageVersion`.

### Rendering & HiDPI
- `logicalScale = zoom * 96/72`. Render at `physicalScale = logicalScale * devicePixelRatioF()`. Call `img.setDevicePixelRatio(dpr)` before drawing. `pageViewRect()` snaps page origins to physical pixels so text stays sharp at 125%/150%.
- Cache key = `uid:page:scale:rotation:dark:version:tile`. Use `Document::uid()`, **never pointer addresses**, because addresses get reused after a tab closes. Page versions must never repeat for a document, including across `reload()`, or old images get drawn. `PageCache::fallback()` is drawn scaled while the sharp image renders.
- Images are `Format_RGB32`: the MuPDF BGRA pixmap is used directly, so Qt draws it without converting.
- Pages larger than 4096 physical px render as 1024 px tiles over a low-resolution base image.
- `++generation` (zoom, rotation, dark mode, DPR change, scrolling far) makes queued jobs exit early. DPR changes arrive through `QEvent::DevicePixelRatioChange`, with a paint-time fallback check.

### Coordinates
`DocumentView::pageTransform(page)` maps PDF page space (points, *including the CropBox origin*) to viewport pixels. It accounts for zoom, rotation, centering, scrolling and DPR snapping. Use `pageToView`, `viewToPageOn`, `viewToPage` and `pageRectToView`. Never hand-roll this math, because the tests check the round trips.

### Saving (non-obvious, don't "simplify")
`Document::save()` always writes `<file>.waddle-tmp`, renames it over the original, and **reopens** the document. Two MuPDF 1.26 bugs, both reproduced and covered by `annotateSaveReopen`, force this:
1. A second incremental save into the same open file corrupts the xref.
2. Incremental saves after undo/redo drop the redone objects. So `m_usedUndo` forces a full rewrite after any undo/redo.

Side effect: undo history resets after every save. `saveAs` does a full save, then reopens from the new path. Passwords are remembered so reopening can re-authenticate.

`save()` warns first when it would invalidate signatures, which only a full rewrite does.

Rename **before** closing the document: if the rename fails, the open document is the only copy of the user's edits. Both saves also write through symlinks (`writeTarget`) and go through a temp file, and `save()` refuses read-only files, because a rename over them would succeed.

### UI conventions
- Every command is a `QAction` added to the main window, so shortcuts work in full screen. Tool letter shortcuts (S H U K N T P E) are safe because text fields swallow printable keys through ShortcutOverride.
- Tab title prefix `• ` means unsaved changes. Closing a tab or window prompts Save/Discard/Cancel (`DocumentTab::maybeSave`), which commits a text box still being typed first.
- The session is one flat list of tabs. Quit saves the tabs of every window; otherwise the last window to close saves its own. All of them come back as tabs of one window. Independent `--new-window` instances never save it.
- Child controllers of `DocumentView` are disconnected in its destructor. Keep it that way: signals emitted during child destruction used to crash.
- Annotation tools are disabled for non-PDF formats (EPUB/XPS/CBZ open read-only).
- `DocumentView::jumpToPage`/`jumpToLocation` are for jumps the user may want to come back from (Alt+Left). `goToPage`/`goToLocation` don't touch the history.
- Mouse moves use `Document::tryLinks`: the UI thread must not wait for the document mutex on every move.
- `m_rowBottoms` is what the layout's binary searches use, because page bottoms aren't sorted in two-page view.

---

## Testing

- `build/waddle_tests` (via `ctest`, offscreen) covers: open/measure, render (all rotations, tiles, dark), selection/snap/copy, search plus the controller, every annotation type, save→reopen, repeated saves with undo/redo, save-as, encrypted PDFs, broken files, coordinate round-trips, and a MainWindow smoke test.
- **Add a test** when you change `Document`, rendering, coordinates or saving. Generate PDFs with `QPdfWriter` (see `makePdf`). Never write to the user's documents. System PDFs under `/usr/share/doc` are fine to *read*.
- Things the tests can't cover (tell the user to check by hand when relevant): moving the window between monitors with different scales, stylus pressure, presentation on the second monitor, XDG activation focus when opening from Dolphin.

## Definition of done for a change
1. `cmake --build build` with no new warnings, and `ctest` all green.
2. `./packaging/install-local.sh` succeeded.
3. If you added files to `data/` or changed the `.desktop`/metainfo, run `desktop-file-validate build-release/io.github.moeMohammad.Waddle.desktop` and `appstreamcli validate --no-net data/io.github.moeMohammad.Waddle.metainfo.xml`.
4. If you changed the icon, rerun `./packaging/make-icons.sh` before building (the PNGs are embedded in the binary).
5. If the change affects released packages, bump `project(waddle VERSION …)` and add a `<release>` to the metainfo.
6. Tell the user to restart Waddle if `pgrep -a waddle` shows an instance from before the install.
7. Don't commit or push unless the user asks.
