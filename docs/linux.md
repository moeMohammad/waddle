# Waddle for Linux

Read this before changing the Linux app. It lives at the repository root (`src/`, `tests/`, `data/`, `packaging/`, `CMakeLists.txt`). It is a Wayland-native PDF reader written in **C++20 + Qt 6 Widgets + MuPDF 1.26 (C API)**, with tabs, HiDPI rendering, search, text selection, PDF annotations with undo/redo, and a presentation mode.

The owner uses the installed build every day as their PDF viewer. **Any change you make is only "done" once it's rebuilt, tested, and reinstalled on this machine** (see [Rebuild & install](#rebuild--install-do-this-after-every-change)).

Behaviour shared with the other apps is in [shared-spec.md](shared-spec.md).

---

## Machine facts (read first)

- **OS:** Fedora 45, KDE Plasma on **Wayland**, with multiple monitors at different scales.
- **No passwordless `sudo`.** You can't `dnf install` anything. If a system package is truly needed, ask the user to run the command. Otherwise use rootless workarounds.
- **Qt headers:** `qt6-qtbase-devel` is **not** installed. `packaging/qt-sysroot.sh` unpacked it into `third_party/qt-sysroot/`, symlinked to the system Qt 6.12 runtime. `CMakeLists.txt` uses this sysroot automatically when the system headers are missing. If a dnf update changes the system Qt version, rerun `./packaging/qt-sysroot.sh` (no sudo needed). You'll know it's needed when configuring fails with `The imported target "Qt6::Core" references the file …/libQt6Core.so.<old version> but this file does not exist`.
- **MuPDF:** 1.26.11 is built as **static** libraries in `third_party/mupdf/` (see `packaging/build-mupdf.sh`). CMake picks it up automatically, and the binary has no runtime MuPDF dependency.
- **`third_party/` is gitignored.** Never delete it. Rebuilding it costs minutes and needs network access.
- **Install location:** `~/.local/bin/waddle`, plus the `.desktop` file, icons and metainfo under `~/.local/share`. The `.desktop` `Exec=` uses an absolute path, generated from `data/*.desktop.in` at configure time.
- **App ID:** `io.github.moeMohammad.Waddle`. It must match across the `.desktop` file name, the icon names, `setDesktopFileName()` (via the `WADDLE_APP_ID` compile definition) and the metainfo.
- **Logging is hidden by default:** Fedora's Qt sends `qDebug`/`qInfo` to the journal when stderr isn't a TTY. Run with `QT_FORCE_STDERR_LOGGING=1` to see output. A healthy start prints `Platform: "wayland"`.

---

## Rebuild & install (do this after every change)

```bash
# Run from the repository root

# 1. Build and run the tests (headless, offscreen)
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j"$(nproc)"
(cd build && ctest --output-on-failure)

# 2. Release build + install to ~/.local + refresh desktop/icon/KDE caches
./packaging/install-local.sh
```

`install-local.sh` builds `build-release/` (Release, prefix `~/.local`, tests off). It installs, then runs `update-desktop-database`, `gtk-update-icon-cache` and `kbuildsycoca6`.

The first MuPDF build takes a few minutes and normal rebuilds take seconds, so allow at least 10 minutes for a full rebuild.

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
  This puts a window on the user's screen, so use it only for a brief, isolated smoke test. To see what the UI looks like, don't launch a window: the test suite renders the main window offscreen, with no display needed:
  ```bash
  cd build && QT_QPA_PLATFORM=offscreen WADDLE_SCREENSHOT_DIR=/tmp/shots \
    WADDLE_SAMPLE_PDF=/usr/share/doc/VirtualBox-7.2/UserManual.pdf ./waddle_tests mainWindowScreenshot
  ```
  Offscreen has no icon theme, so toolbar buttons show text instead of icons. That's expected.

Packages: `./packaging/build-packages.sh` puts an `.rpm` in `dist/`. It builds the `.deb` only if an `ubuntu-build` distrobox exists, and none does right now. Installing the RPM needs the user's sudo. If they switch to it, the `~/.local` copy should be removed, or there will be two menu entries.

`./packaging/build-appimage.sh` makes the portable `dist/Waddle-<version>-x86_64.AppImage` with Qt bundled. It downloads `linuxdeploy` into `third_party/appimage-tools` the first time. Here it bundles the system Qt (through the sysroot's `qmake`), so that AppImage needs Fedora's glibc. The release workflow builds the one people download on Ubuntu 22.04. See [releasing.md](releasing.md).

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
  build-appimage.sh       portable AppImage into dist/ (linuxdeploy + Qt plugin; used by the release workflow)
  set-version.sh          one version for all three apps; check-version.sh verifies it (see docs/releasing.md)
  write-notices.sh        LICENSE.txt, THIRD_PARTY_NOTICES.md, SOURCE.txt and license texts for a download (see docs/licensing.md)
src/
  main.cpp                app id, CLI (--new-window, --version), single-instance, icon
  app/
    MainWindow.*          QTabWidget, all QActions/shortcuts, menus, toolbar, session, presentation launch,
                          drag&drop, XDG activation; static list of windows
    SingleInstance.*      QLocalServer at $XDG_RUNTIME_DIR/waddle-$USER.sock; protocol: token\nfile\nfile…
    Settings.*            QSettings wrapper: per-file state (sha1 of canonical path), recent, session, prefs, tool options
    AboutDialog.*, PreferencesDialog.*
    Updater.*             update logic without UI: feed parsing, version compare, SHA256SUMS, UpdateChecker,
                          UpdateDownloader (verifies size + SHA-256), replaceFile (atomic rename over the AppImage)
    UpdateManager.*       update UI: hourly automatic checks, Help → Check for Updates…, the prompt, progress,
                          quit + relaunch (main() starts the new AppImage after the event loop ends)
  mupdf/
    MuContext.*           base fz_context with lock callbacks; thread_local clones (UI thread uses the base)
    MuError.h             MuError exception + MU_TRY macro
    Document.*            THE MuPDF wrapper: open/auth, page bounds, caches of page contents, annotations, text and links,
                          selection, search, outline, links, annotations, undo/redo, save/saveAs/reload
    PageText.*            the lines of a page by position: what a drag selects, words, quotes; finds lines in scans
    RichText.*            a text box's text with its formatting: to and from /RC, and how much room it needs
    ReplacementFile.*     temp file next to the target, renamed over it once complete
  render/
    RenderQueue.*         QThreadPool render jobs, priorities, generation-based cancellation, render() helper,
                          newest() image of a page while a newer one renders
    PageCache.*           global LRU (300 MB) of QImages + per-page "fallback" (last image at any scale, own 128 MB LRU)
  view/
    DocumentTab.*         one tab = Document + Sidebar + SearchBar + DocumentView; password prompt, save prompts,
                          file watcher reload, per-file state
    DocumentView.*        QAbstractScrollArea: layout, zoom/rotation, painting, tiles, all mouse/tablet/key input
    SmoothScroller.h      cubic Bézier easing for wheel and key scrolling
    Sidebar.*             thumbnails (ThumbnailModel), outline tree, bookmarks
    AnnotationPane.*      sidebar list of all annotations, filled on a worker thread while visible; an edit re-reads only its page
    SearchBar.*
  tools/
    ToolMode.h            ToolMode enum + ToolOptions singleton (colors, pen width, text font and size) + TextStyle
    SelectionController.* text selection, over one or several pages
    SearchController.*    background search, streamed results, current match
    AnnotationController.* create/select/move/edit/delete annotations, live and just finished pen strokes, opening and
                          closing text boxes
                          with their move/resize frame, note dialog
    StrokeSmoother.*      turns the pen's points into a smooth line, and drops the points it doesn't need
    MarkupBar.*           the bar at a clicked highlight, underline or strike-out: colors and Remove
    TextBoxEditor.*       the overlay editor of an open text box: same look as on the page, formatting, lists, its keys
    AnnotationExport.*    Markdown export, in the same format as the Mac app
  present/
    PresentationWindow.*  full-screen one-page view, keys/clicker, black/white screen, screensaver inhibit (DBus)
  print/
    DocumentPrinter.*     Print layout math, page-range parsing, async CUPS discovery, QPrinter rendering (capped at 300 DPI)
    PrintDialog.*         Unified print dialog with async single-page live preview, Save as PDF, margins/scale/grayscale, and CUPS fallback
tests/waddle_tests.cpp    Qt Test suite (makes its own PDFs with QPdfWriter)
```

To add a source file, list it in `add_library(waddle_core …)` in `CMakeLists.txt`.

---

## Architecture essentials

### Threading (the most important rules)
- Each thread needs its **own `fz_context`**. Always call `MuContext::get()` and never pass a context between threads.
- `fz_document`, `fz_page`, `pdf_annot` and stext creation may only be touched **while holding `Document::m_mutex`**. Every public `Document` method locks internally, so outside code never touches MuPDF document objects directly.
- **Display lists can be rasterized in parallel without the lock.** `Document::displayList()` (the page's contents) and `Document::annotationList()` (annotations and form fields, drawn over them) return *kept* references (the caller drops them). `RenderQueue::render()` rasterizes outside the mutex.
- Page geometry (`m_bounds`), versions and the modified flag are **UI-thread only**. Render requests carry everything a worker needs: bounds, scale, rotation, version.
- Results go back to the UI thread through a **long-lived context object** (`RenderQueue::instance()` or `qApp`), and the `QPointer` receiver is checked there. Don't call `invokeMethod(receiver, …)` from a worker on an object that might be deleted.
- During application shutdown a Qt post routine cancels queued page renders and waits for active workers before static destruction of `PageCache`.
- `std::shared_ptr<Document>` uses a `deleteLater` deleter, because the last reference may drop on a worker thread.

### MuPDF error handling (`fz_try`)
- Never `return`/`break` out of `fz_try` (returning from `fz_catch` is fine).
- `fz_try` can't catch a stack overflow. MuPDF follows the page label tree without a limit, so `canReadLabels` checks it first.
- Don't construct objects with destructors inside `fz_try`. Declare them before it.
- Locals assigned in `fz_try` and read in `fz_always`/`fz_catch` must be `volatile` (e.g. `fz_page* volatile p`).
- Convert errors to `MuError` and catch them at the Qt boundary (`DocumentTab`). Edits go through `Document::edit()`, which wraps `pdf_begin_operation`/`pdf_end_operation`/`pdf_abandon_operation` (one undo step), drops that page's annotation list, and bumps `pageVersion`. The page's contents, text and links stay cached through edits and undo, because Waddle only changes annotations (`editsKeepThePageContent`). An edit that changes the contents must drop them too.

### Rendering & HiDPI
- `logicalScale = zoom * 96/72`. Render at `physicalScale = logicalScale * devicePixelRatioF()`. For sharp pages and tiles, draw into a destination rectangle of size `QSizeF(img.size()) / dpr`. Changing the cached image's DPR detaches the shared image and copies its pixels on each frame. `pageViewRect()` snaps page origins to physical pixels so text stays sharp at 125%/150%.
- Cache key = `uid:page:scale:rotation:dark:version:tile`. Use `Document::uid()`, **never pointer addresses**, because addresses get reused after a tab closes. Page versions must never repeat for different content in a document, including across `reload()`, or old images get drawn. Saving doesn't change how a page looks, so it keeps the versions and the images (`saveKeepsRenderedPages` checks both). `PageCache::fallback()` is drawn scaled while the sharp image renders. A thumbnail becomes the fallback only if the page has none.
- **An edit must not make the page flicker.** It gives the page a new version, which has no image yet. Until it has, `paintPage` and the thumbnails draw `RenderQueue::newest()`, the last sharp image of an older version, and not the blurred fallback. `AnnotationController::paintRecent` draws the strokes and text markup that image doesn't have yet on top, and `forgetRecent` drops them once the image on screen has them. `markupPath` copies the shapes MuPDF gives text markup, so nothing moves when the image arrives (`strokeStaysOnScreen`, `markupStaysOnScreen`).
- A failed render is cached as a null image, or the page would be requested again on every repaint. So `PageCache::contains()` means "don't render", not "there is an image".
- `RenderQueue` skips a request that is already in flight, but only for the same owner (`Request::generation`), because each owner cancels its own requests.
- Images are `Format_RGB32`: MuPDF draws its BGRA pixels straight into the `QImage`'s memory, so a page is never copied or converted. The pixmap wrapping that memory must be dropped before the image is handed on.
- Pages larger than 4096 physical px render as 1024 px tiles over a low-resolution base image.
- `++generation` (zoom, including a fit mode following a resize, rotation, dark mode, DPR change, scrolling far) makes queued jobs exit early. Change `m_zoom` only through `applyZoom()`, which does this. DPR changes arrive through `QEvent::DevicePixelRatioChange`, with a paint-time fallback check.

### Coordinates
`DocumentView::pageTransform(page)` maps PDF page space (points; its origin is 0,0 except in malformed files, so never assume it) to viewport pixels. It accounts for zoom, rotation, centering, scrolling and DPR snapping. Use `pageToView`, `viewToPageOn`, `viewToPage` and `pageRectToView`. Never hand-roll this math, because the tests check the round trips.

### Saving (non-obvious, don't "simplify")
MuPDF reads pages when they're needed, so `Document` reads the whole file into memory and opens that copy (`m_file`, freed with the document). Another program can then rewrite the file in place without breaking the open document, and an incremental save starts from the bytes that were opened, not from whatever is on disk now. The cost is one file's size of memory per tab.

`Document::save()` always writes `<file>.waddle-tmp`, renames it over the original, and **reopens** the document. Two MuPDF 1.26 bugs, both reproduced, force this:
1. A second incremental save from the same open document corrupts the xref, even if the first one failed (`annotateSaveReopen`, `failedSaveForcesFullRewrite`).
2. Incremental saves after undo/redo drop the redone objects.

So `m_needsFullSave` forces a full rewrite after any undo, redo or failed save.

Side effect: undo history resets after every save. `saveAs` does a full save, then reopens from the new path. Passwords are remembered so reopening can re-authenticate.

`Document::openLocked` opens the new file completely before it drops the old one, for saves and reloads alike. If it throws, the open document stays as it was, so `m_doc` is never null.

`DocumentTab::save()` warns first when saving would invalidate signatures, which only a full rewrite does (`Document::saveBreaksSignatures`). Save As always rewrites, so it warns whenever the file has signatures.

Rename **before** closing the document: if the rename fails, the open document is the only copy of the user's edits. `ReplacementFile` does the temp file and the rename. It writes through symlinks, keeps the old file's permissions, and refuses read-only files, because a rename over them would succeed.

`DocumentTab::save()` asks first (Overwrite, Save As, Cancel) when `Document::changedOnDisk()` says the file isn't the one that was opened or last saved. That compares device, inode, size and modification time, and then the contents, because sync tools and network mounts change the first four on their own. A file that is gone is written again without asking.

Save as PDF and print-to-file use `ReplacementFile` too, so a cancelled or failed job leaves an existing file alone. Save as PDF paints on a `QPdfWriter`, because every `QPrinter` first asks CUPS for the default printer.

Ending the painter always submits the CUPS job, and `QPrinter::abort()` does nothing. `DocumentPrinter::printPages` drops a cancelled or failed job by setting an option that CUPS refuses. Neither that nor the "Pages" field of the system dialog (`collectPages`) can be tested without a CUPS server, so check them against a test printer after changing them.

### Reloading
When the watcher reports a change, `DocumentTab::onFileChanged` goes through these steps in order. Add to them rather than working around them elsewhere:
1. While a drag, text box, menu or dialog is open, try again later. A reload would pull the page or annotation out from under it.
2. If the file is gone, poll until it's back.
3. If `Document::changedOnDisk()` says it's the file that is open (our own save), stop.
4. With unsaved annotations, only say that the file changed.
5. `Document::reload()`. The rest follows its signals: `pageSizesChanged` (the view keeps its place, the sidebar lists again), then `reloaded` (images are rendered again, the search is repeated without moving the view, the outline is read again, with the same entries expanded).

### Updates
Behaviour shared with the other apps is in [shared-spec.md](shared-spec.md#updates). On Linux:
- Only the **AppImage** updates itself. The runtime sets `$APPIMAGE` to the file it runs from, and `Update::cannotSelfUpdateReason` also needs that file and its folder writable. Every other build (`~/.local` from `install-local.sh`, RPM, DEB) gets **Open Download Page**.
- The new AppImage downloads to `.<asset>.part` in the AppImage's own folder, so the final `rename(2)` is atomic. It replaces the file in place, keeping its name, so menu entries and launchers that point at it keep working. The running process keeps the old file open and is unaffected.
- The file is replaced **before** quitting. If the user cancels the Save/Discard/Cancel prompt, the update is already installed and starts next time, and Waddle says so.
- Restart: `MainWindow::quitAll()` (the same code as File → Quit) saves the session and closes every window. After `app.exec()` returns, `main()` calls `SingleInstance::stop()`, so the new process doesn't hand its files back to the dying one, then starts the AppImage with the hidden `--restore-session` flag, or with `--new-window` and its files if this is an independent instance (`MainWindow::restartArguments`).
- `AppRun` is the Waddle binary itself (no wrapper script), and the AppImage bundles Qt's OpenSSL TLS backend (`plugins/tls`), which HTTPS needs.
- Settings: `updates/checkAutomatically`, `updates/lastCheck`, `updates/skippedVersion`. Independent `--new-window` instances never check.

### UI conventions
- Every command is a `QAction` added to the main window itself, not only to a menu or the toolbar. Tool letter shortcuts (S H U K N T P E) are safe because text fields swallow printable keys through ShortcutOverride.
- Tab title prefix `• ` means unsaved changes. Closing a tab or window prompts Save/Discard/Cancel (`DocumentTab::maybeSave`), which commits a text box still being typed first.
- The session is one flat list of tabs. Quit saves the tabs of every window; otherwise the last window to close saves its own. All of them come back as tabs of one window. Independent `--new-window` instances never save it.
- Child controllers of `DocumentView` are disconnected in its destructor. Keep it that way: signals emitted during child destruction used to crash.
- **The text box editor** (`TextBoxEditor`, opened by `AnnotationController`, behaviour in [shared-spec.md](shared-spec.md#text-boxes)) is one see-through `QTextEdit` for new and existing boxes. It has to look exactly like MuPDF's result, or the text jumps when it closes (`textBoxEditorMatchesThePage`), so it copies the line height, baseline and widths from MuPDF's `pdf-appearance.c`. `BoxLayout` in `TextBoxEditor.cpp` places the lines in place of Qt's own document layout, which also breaks unformatted text after hyphens and slashes. MuPDF breaks it only at spaces, and `RichText::lineStarts` says where (`textBoxLinesBreakAsOnThePage`). It types with the fonts built into MuPDF (`TextBoxEditor::pageFont`), never the system's Helvetica, Times or Courier: many systems have none and use a font with other widths. `RichText::size` follows the same file to make the box big enough, because MuPDF cuts off what doesn't fit. Check both when updating MuPDF.
- MuPDF draws a text box in two ways: from `/DA` and `/Contents`, or with its HTML engine if there is an `/RC`. The first baseline is 0.1 font sizes lower in the second, and lines also break after hyphens. `/RC` is only written for formatted text, and MuPDF's setters for `/DA` and `/Contents` delete it, so change text boxes through `setFreeText` in `Document.cpp`.
- MuPDF embeds the fonts of formatted boxes, and reuses them by object number even after an undo removed them. `forgetEmbeddedFonts` clears that cache after every undo and redo (`formattedTextAfterUndo`).
- The editor's lists are `QTextList`s without a style of their own, so Qt draws no markers. `TextBoxEditor::paintEvent` draws them where the page will have them.
- While an existing box is open, `Document::hideAnnot` leaves it out of the rendered page. The next edit, undo or reload shows it again. Its index must stay valid, so commit the box before anything else changes annotations (undo, the stylus, saving).
- The open box closes when the focus goes to another widget of the window, except those with the `keepsTextBoxOpen` property (the toolbar's font, size and color). Another window or a dialog leaves it open. Presses on its frame must not reach Qt's click-to-focus, so the view's focus policy is `TabFocus` meanwhile.
- The toolbar's color, font and size belong to the open or selected text box, if there is one, and otherwise to the tool (`MainWindow::updateColorButton`). The buttons for bold, lists and so on are only visible for a text box. If they don't fit, `MainWindow::makeRoomInToolBar` takes out what is in the menus too, the least needed first. What can't go needs about 400 px.
- **Selecting text** goes through `PageText`, never MuPDF's `fz_highlight_selection`, `fz_copy_selection` or `fz_snap_selection`. Those take everything between two points in the order the file draws it, which in many files is not the order on the page, skip letters narrower than 1 pt, and trust fonts that claim to be 8 em high. `PageText` joins the pieces of a line, sorts the lines so that none comes before the one above it, and otherwise keeps the file's order, which is usually right about columns and tables (`selectionFollowsThePage`). It is built from the cached text of a page when first needed.
- MuPDF 1.26 crashes on some `/ActualText` before the first text of a page. `guardActualText` in `Document.cpp` keeps those from its text device, and says why (`replacementTextAtTheStartOfAPage`). MuPDF 1.29 has this fixed, so check if it's still needed when updating.
- A selection across pages is one call per page to `Document::highlightSelection`, without the second point on the first page and without the first one on the last (`selectionAcrossPages`). `SelectionController` keeps the quads of the pages between during a drag. `Document::edit` takes several pages for one undo step.
- If a drag starts away from any text, `Document::pictureLocked` draws the page in gray and `PageText` looks for lines of writing in it (`selectionInScans`). That takes about 30 ms for a scanned A4 page, once per page, on the UI thread, so it gives up after a second. Scans turned by 90° are noticed because letters are closer to the next one in their line than to the line above (`linesAreTurned`). Whether their lines run up or down is a guess from full stops, the shapes of letters and where lines begin (`isUpsideDown`). If it's wrong, which is most likely with very little text, underlines are on the wrong side and a drag over several lines marks the wrong ends. Scans that are upside down are read as if they were upright.
- While text is being marked, `AnnotationController::paintMarkup` draws it with the same code as a mark that isn't rendered yet (`highlightShowsWhileDragging`). A click on a mark goes to `openMarkup`, which shows the `MarkupBar`. Its buttons take no focus, so Delete and Esc still reach the page.
- **The pen.** `AnnotationController::updateLine` smooths the whole stroke again for each new point, and repaints only the part that changed (`strokeRepaintsOnlyAroundThePen`). `paintLive` draws only what is inside the repainted area. The same line is stored when the pen is lifted, so don't smooth it again there. How it is smoothed is in [shared-spec.md](shared-spec.md#pen).
- Annotation tools are disabled for non-PDF formats (EPUB/XPS/CBZ open read-only).
- `DocumentView::jumpToPage`/`jumpToLocation` are for jumps the user may want to come back from (Alt+Left). `goToPage`/`goToLocation` don't touch the history.
- Annotation indexes shift when an earlier annotation on the page is deleted. `AnnotationPane` keeps the page version with each row and ignores clicks on outdated ones.
- Thumbnail cells all have one size (`setUniformItemSizes`), so `ThumbnailDelegate` makes it fit the tallest page.
- Mouse moves use `Document::tryLinks`: the UI thread must not wait for the document mutex on every move.
- **Scrolling.** Wheel notches and the arrow, Page Up/Down and Space keys use `DocumentView::glideBy`. On Wayland the view listens for `QWindow::requestUpdate()` callbacks during the glide. A precise timer drives the first frame and other platforms, and takes over if callbacks stall or rounding leaves no pixels to repaint.
- `SmoothScroller` starts with a cubic Bézier ease-in-out curve. Each new notch moves the target and adjusts the curve’s starting slope to preserve velocity. A wheel glide lasts 150–200 ms depending on the remaining distance, with shorter durations for larger moves. Keys take 125 ms. Reversing direction discards pending travel on that axis. Jumps, relayouts, mouse presses and external scroll bar changes interrupt the glide.
- A notch moves 160 logical px with KDE’s default of 3 lines, scaled by `wheelScrollLines() / 3.0`. The distance per notch stays constant at every wheel speed. Edit → Preferences → Mouse wheel speed scales that distance from 25% to 300% (default 100%, stored as `wheelSpeedPercent`). The setting applies to open tabs when accepted and leaves touchpad pixels, keys and zoom alone.
- Qt Wayland can label its default pointer as a touchpad. An unphased whole notch still glides. Phased touchpad gestures and fine touchpad pixel deltas move the view directly. Empty phase markers leave the last notch intact.
- Painting runs every frame while scrolling, so keep `paintPage` cheap: it skips the white page fill under a sharp image and draws the shadow as two thin strips, not a translucent full-page rectangle. Rendering prefetches 3 pages ahead in the scroll direction and 1 behind, but only once the zoom has rested for 120 ms (`m_zoomSettle`). Completed offscreen renders skip the viewport repaint. During a glide, `contentOffset()` preserves fractional positions until `pageViewRect()` snaps them to physical pixels.
- `m_rowBottoms` is what the layout's binary searches use, because page bottoms aren't sorted in two-page view.

---

## Testing

- CI (`.github/workflows/ci.yml`) builds and runs `ctest` on Ubuntu 24.04 with Qt 6.8 on every push that affects it. It keeps compiled objects in a ccache between runs. It's a second check for portability, not a replacement for the local definition of done.
- `build/waddle_tests` (via `ctest`, offscreen) covers: open/measure, the other formats, render (all rotations, tiles, dark), selection/snap/copy (also across pages, and in files with scrambled text, columns, tiny pages and scans), search plus the controller, every annotation type, marking text by dragging or from the context menu, removing marks by clicking, editing, moving, resizing and styling text boxes with the mouse, formatted text and lists in them, smoothed pen strokes, no flicker after an edit, save→reopen, repeated saves with undo/redo, save-as, failed saves, files changed by another program, reloads, encrypted PDFs, broken files, coordinate round-trips, wheel phases and reversals, pixel alignment after scrolling (once more at 125% scale, as the ctest `fractional_scale`), printing to PDF, print preview, and a MainWindow smoke test.
- **Add a test** when you change `Document`, rendering, coordinates or saving. Generate PDFs with `QPdfWriter` (see `makePdf`). Never write to the user's documents. System PDFs under `/usr/share/doc` are fine to *read*.
- The update tests use `file://` URLs and a server on localhost for the feed and downloads, and never touch the network. `updateInstallAndRestart` runs Help → Check for Updates… through Install and Restart with a fake `$APPIMAGE`. It quits every window, so it stays the last test.
- To try the update prompt by hand, point `WADDLE_UPDATE_FEED` at a local JSON file shaped like GitHub's release API (see `updateInstallAndRestart`). Run the AppImage with an isolated `XDG_CONFIG_HOME`.
- Things the tests can't cover (tell the user to check by hand when relevant): moving the window between monitors with different scales, stylus pressure, presentation on the second monitor, XDG activation focus when opening from Dolphin.

## Definition of done for a change
1. `cmake --build build` with no new warnings, and `ctest` all green.
2. `./packaging/install-local.sh` succeeded.
3. If you added files to `data/` or changed the `.desktop`/metainfo, run `desktop-file-validate build-release/io.github.moeMohammad.Waddle.desktop` and `appstreamcli validate --no-net data/io.github.moeMohammad.Waddle.metainfo.xml`.
4. If you changed the icon, rerun `./packaging/make-icons.sh` before building (the PNGs are embedded in the binary).
5. If users will notice the change, add an entry under [Unreleased] in `CHANGELOG.md`. Don't bump the version: that happens only at release time ([releasing.md](releasing.md)).
6. Tell the user to restart Waddle if `pgrep -a waddle` shows an instance from before the install.
7. Don't commit or push unless the user asks.
