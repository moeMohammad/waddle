# Waddle — PDF Reader for Linux (C++ / Qt 6 / MuPDF)

Implementation guide. Everything needed to build Waddle from an empty folder: stack, setup, architecture, the MuPDF and Qt APIs to use for each feature, a milestone plan, packaging, and the pitfalls that usually cost days.

---

## 1. Goals

| Feature | Requirement |
|---|---|
| Wayland-native | Runs as a real Wayland client (not XWayland). Pages stay sharp when the window moves between monitors with different scale factors (e.g. 100% and 150%). |
| Tabs | Many PDFs in one window. Opening a file from the file manager adds a tab to the running window instead of opening a new window. |
| Viewing | Continuous scroll, zoom (fit width / fit page / custom), rotation, outline (table of contents), thumbnails, clickable links. |
| Text | Select text, copy, search with highlighted results and next/previous. |
| Annotate | Highlight, underline, strike-out, sticky notes, typed text boxes, freehand pen (with stylus pressure), eraser. Saved as standard PDF annotations, so they appear in other readers. Undo / redo. |
| Presentation mode | Full-screen, one page at a time, keyboard/clicker navigation, choose which monitor. |

Non-goals for v1: editing existing PDF text/images, form filling, digital signatures, printing (add later via `QPrinter`).

---

## 2. Stack

| Layer | Choice | Why |
|---|---|---|
| Language | C++20 | |
| GUI | **Qt 6.5+** (Widgets) | Native Wayland backend, per-monitor fractional scaling, tabs, full-screen, tablet/stylus events. |
| PDF engine | **MuPDF 1.23+** (C API) | Fast rendering, text extraction, search, and full annotation create/edit/save with undo journal. |
| Build | CMake 3.21+ | |
| Single instance | `QLocalServer` / `QLocalSocket` (QtNetwork) | Works inside and outside Flatpak. |

### Licensing (read before publishing)
- **MuPDF is AGPL-3.0.** If you distribute Waddle, Waddle must be released under AGPL-3.0 (or a compatible license) with source available. Personal use: no obligation. Closed-source distribution needs a commercial MuPDF license from Artifex.
- **Qt** is LGPL-3.0 when dynamically linked. Fine for an AGPL app.
- Easiest: license Waddle as AGPL-3.0 from day one.

---

## 3. Environment setup

### Install dependencies

**Arch / Manjaro / EndeavourOS**
```bash
sudo pacman -S --needed base-devel cmake qt6-base qt6-wayland libmupdf
```

**Fedora**
```bash
sudo dnf install gcc-c++ cmake qt6-qtbase-devel qt6-qtwayland mupdf-devel
```

**Ubuntu 24.04+ / Debian 13+**
```bash
sudo apt install build-essential cmake qt6-base-dev qt6-wayland libmupdf-dev \
  libharfbuzz-dev libfreetype-dev libjbig2dec0-dev libopenjp2-7-dev \
  libjpeg-dev zlib1g-dev libgumbo-dev libmujs-dev
```

> **`qt6-wayland` is mandatory.** Without the Wayland platform plugin, Qt silently falls back to XWayland and you get exactly the blurry/garbled-on-second-monitor problem.

Check your MuPDF version (need ≥ 1.23):
```bash
grep FZ_VERSION /usr/include/mupdf/fitz/version.h
```
If the distro version is too old, build MuPDF from source (section 3.3).

### Verify you're on Wayland
```bash
echo $XDG_SESSION_TYPE        # must print: wayland
```
At runtime, Waddle should log `QGuiApplication::platformName()` — it must be `wayland`.

### Optional: MuPDF from source (newest API, shared library)
```bash
git clone --recursive https://github.com/ArtifexSoftware/mupdf.git third_party/mupdf
cd third_party/mupdf
git checkout 1.26.x   # or latest stable tag
make -j$(nproc) HAVE_X11=no HAVE_GLUT=no shared=yes build=release prefix=/usr/local install
```
MuPDF also offers official **C++ bindings** (`make c++`) with RAII and exceptions. This guide uses the plain C API because it's what distro packages ship, but the bindings are a fine alternative.

---

## 4. Project layout

```
waddle/
├── CMakeLists.txt
├── LICENSE                         # AGPL-3.0
├── data/                           # desktop file, metainfo, logo + icons (section 15.4)
│   ├── io.github.YOURNAME.Waddle.desktop
│   ├── io.github.YOURNAME.Waddle.metainfo.xml
│   ├── icons/hicolor/…             # SVG master logo + generated PNG sizes
│   └── screenshots/
├── packaging/
│   ├── make-icons.sh               # SVG → PNG sizes
│   └── build-packages.sh           # builds .rpm (host) + .deb (Ubuntu container)
├── src/
│   ├── main.cpp
│   ├── app/
│   │   ├── MainWindow.{h,cpp}        # window, QTabWidget, menus, toolbar, shortcuts
│   │   ├── SingleInstance.{h,cpp}    # QLocalServer: forward files to running instance
│   │   └── Settings.{h,cpp}          # QSettings wrapper, per-file state, session restore
│   ├── mupdf/
│   │   ├── MuContext.{h,cpp}         # base fz_context, locks, per-thread clones
│   │   ├── MuError.h                 # fz_try → C++ exception bridge
│   │   └── Document.{h,cpp}          # fz_document wrapper, page cache, stext, save, undo
│   ├── render/
│   │   ├── RenderQueue.{h,cpp}       # QThreadPool jobs, priorities, cancellation
│   │   └── PageCache.{h,cpp}         # LRU of rendered QImages
│   ├── view/
│   │   ├── DocumentTab.{h,cpp}       # one tab = Document + DocumentView + Sidebar
│   │   ├── DocumentView.{h,cpp}      # QAbstractScrollArea: layout, paint, zoom, input
│   │   ├── Sidebar.{h,cpp}           # thumbnails + outline
│   │   └── SearchBar.{h,cpp}
│   ├── tools/
│   │   ├── ToolMode.h                # Browse, Select, Highlight, Underline, Strike,
│   │   │                             # Note, FreeText, Pen, Eraser
│   │   ├── AnnotationController.{h,cpp}
│   │   ├── SelectionController.{h,cpp}
│   │   └── SearchController.{h,cpp}
│   └── present/
│       └── PresentationWindow.{h,cpp}
└── tests/
    └── pdfs/                       # test corpus (see section 13)
```

---

## 5. CMakeLists.txt

```cmake
cmake_minimum_required(VERSION 3.21)
project(waddle VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network)

# --- MuPDF -------------------------------------------------------------
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(MUPDF IMPORTED_TARGET mupdf)
endif()

add_executable(waddle
  src/main.cpp
  src/app/MainWindow.cpp src/app/SingleInstance.cpp src/app/Settings.cpp
  src/mupdf/MuContext.cpp src/mupdf/Document.cpp
  src/render/RenderQueue.cpp src/render/PageCache.cpp
  src/view/DocumentTab.cpp src/view/DocumentView.cpp src/view/Sidebar.cpp src/view/SearchBar.cpp
  src/tools/AnnotationController.cpp src/tools/SelectionController.cpp src/tools/SearchController.cpp
  src/present/PresentationWindow.cpp
)
target_include_directories(waddle PRIVATE src)
target_link_libraries(waddle PRIVATE Qt6::Widgets Qt6::Network)

if(MUPDF_FOUND)
  target_link_libraries(waddle PRIVATE PkgConfig::MUPDF)
else()
  find_path(MUPDF_INCLUDE_DIR mupdf/fitz.h REQUIRED)
  find_library(MUPDF_LIB mupdf REQUIRED)
  find_library(MUPDF_THIRD_LIB mupdf-third)        # only some distros ship it
  target_include_directories(waddle PRIVATE ${MUPDF_INCLUDE_DIR})
  target_link_libraries(waddle PRIVATE ${MUPDF_LIB})
  if(MUPDF_THIRD_LIB)
    target_link_libraries(waddle PRIVATE ${MUPDF_THIRD_LIB})
  endif()
  # Static distro builds (Debian/Ubuntu) need MuPDF's dependencies explicitly.
  # If you get "undefined reference" errors, add the library the symbol comes from.
  target_link_libraries(waddle PRIVATE
    harfbuzz freetype jbig2dec openjp2 jpeg z gumbo mujs m)
endif()

install(TARGETS waddle RUNTIME DESTINATION bin)
install(FILES data/io.github.YOURNAME.Waddle.desktop DESTINATION share/applications)
install(FILES data/io.github.YOURNAME.Waddle.metainfo.xml DESTINATION share/metainfo)
install(FILES data/icons/hicolor/scalable/apps/io.github.YOURNAME.Waddle.svg
        DESTINATION share/icons/hicolor/scalable/apps)
```

Build:
```bash
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
./build/waddle file.pdf
```

Debug build with sanitizers (use often — MuPDF is C, leaks and use-after-free are easy):
```bash
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
```

---

## 6. Architecture

```
MainWindow
 └── QTabWidget
      └── DocumentTab  (one per open PDF)
           ├── Document ──────────── owns fz_document*, docMutex, caches, journal
           ├── DocumentView ──────── QAbstractScrollArea; asks RenderQueue for pages
           │     ├── SelectionController
           │     ├── AnnotationController
           │     └── SearchController
           └── Sidebar (thumbnails / outline)

RenderQueue (global QThreadPool) ──► PageCache (global LRU, memory budget)
SingleInstance ──► MainWindow::openFiles()
PresentationWindow (shares the tab's Document)
```

### Threading model — the most important design decision

MuPDF rules:
1. Each thread needs **its own `fz_context`**, cloned from a base context that was created with locking callbacks.
2. A **`fz_document` (and its pages/annotations) may only be used by one thread at a time.**
3. A **`fz_display_list` can be rendered by many threads in parallel.**

So:
- Every access to `fz_document`, `fz_page`, `pdf_annot`, `fz_stext_page` creation, search, and saving happens **while holding `Document::docMutex`**. These are short operations.
- For rendering, under the mutex we create (or fetch cached) a **display list** for the page. Then, **outside the mutex**, worker threads rasterize the display list. Rasterizing is the slow part, so this gives real parallelism.
- The UI thread never blocks on rendering. It paints what's in `PageCache`, shows a placeholder (or a scaled lower-resolution version) for missing pages, and repaints when a render job finishes.

---

## 7. MuPDF foundation

### 7.1 Context and locks (`MuContext`)

```cpp
// MuContext.cpp
#include <mupdf/fitz.h>
#include <mutex>

namespace {
std::mutex g_locks[FZ_LOCK_MAX];
void lockFn(void*, int lock)   { g_locks[lock].lock(); }
void unlockFn(void*, int lock) { g_locks[lock].unlock(); }
fz_locks_context g_lockCtx{nullptr, lockFn, unlockFn};
fz_context* g_base = nullptr;

struct ThreadCtx {
    fz_context* ctx = nullptr;
    ~ThreadCtx() { if (ctx) fz_drop_context(ctx); }
};
thread_local ThreadCtx t_ctx;
}

void MuContext::init() {                        // call once from main(), UI thread
    g_base = fz_new_context(nullptr, &g_lockCtx, 256u << 20);  // 256 MB resource store
    fz_register_document_handlers(g_base);
}

fz_context* MuContext::get() {                  // call from any thread
    if (!t_ctx.ctx) t_ctx.ctx = fz_clone_context(g_base);
    return t_ctx.ctx;
}

void MuContext::shutdown() { /* drop g_base after all workers have finished */ }
```

### 7.2 Error handling (`MuError.h`)

MuPDF uses `setjmp/longjmp` (`fz_try / fz_always / fz_catch`). Rules:
- **Never `return`, `break`, or `goto` out of an `fz_try` block.**
- **Don't construct C++ objects with destructors inside `fz_try`** (longjmp skips destructors).
- Variables modified inside `fz_try` and read in `fz_catch/fz_always` must be `volatile` or declared before and not cached in registers.
- Convert to C++ exceptions in `fz_catch`, and catch those at the Qt boundary.

```cpp
#pragma once
#include <mupdf/fitz.h>
#include <stdexcept>

struct MuError : std::runtime_error { using std::runtime_error::runtime_error; };

// Usage: MU_TRY(ctx, page = fz_load_page(ctx, doc, n));
#define MU_TRY(ctx, ...)                                         \
    do {                                                         \
        fz_try(ctx) { __VA_ARGS__; }                             \
        fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); } \
    } while (0)
```

Wrap every raw MuPDF pointer in a small RAII handle (`std::unique_ptr` with a custom deleter calling `fz_drop_*` with `MuContext::get()`).

### 7.3 `Document`

```cpp
class Document : public QObject {
    Q_OBJECT
public:
    static std::shared_ptr<Document> open(const QString& path);   // throws MuError
    bool needsPassword() const;
    bool authenticate(const QString& password);

    int pageCount() const;
    QSizeF pageSizePt(int page) const;      // in PDF points (1/72 inch), cached at open
    std::mutex& mutex() { return m_docMutex; }

    fz_display_list* displayList(int page); // under mutex; cached; returns kept ref
    fz_stext_page* textPage(int page);      // under mutex; lazily built, cached
    quint64 pageVersion(int page) const;    // bumped after annotation edits

    bool isPdf() const;                     // pdf_specifics() != nullptr
    bool isModified() const;
    void save();                            // section 10.6
    void saveAs(const QString& path);
    bool canUndo() const; bool canRedo() const;
    void undo(); void redo();

signals:
    void pageChanged(int page);             // after annotation edit / undo → rerender
    void modifiedChanged(bool);
private:
    fz_document* m_doc = nullptr;
    pdf_document* m_pdf = nullptr;          // = pdf_specifics(ctx, m_doc)
    std::mutex m_docMutex;
    // caches: QVector<fz_display_list*>, QVector<fz_stext_page*>, QVector<quint64> versions
};
```

**Opening:**
```cpp
fz_context* ctx = MuContext::get();
std::lock_guard lk(m_docMutex);
MU_TRY(ctx, m_doc = fz_open_document(ctx, path.toUtf8().constData()));
if (fz_needs_password(ctx, m_doc)) { /* ask with QInputDialog, then fz_authenticate_password */ }
m_pdf = pdf_specifics(ctx, m_doc);          // nullptr for non-PDF (EPUB, XPS, CBZ also open!)
if (m_pdf) pdf_enable_journal(ctx, m_pdf);  // enables undo/redo
int n = fz_count_pages(ctx, m_doc);
// Cache page sizes: for each page, fz_load_page → fz_bound_page → fz_drop_page.
// For 1000+ page docs do this lazily or in the background and assume page 0's size meanwhile.
```

**Page bounds:** `fz_bound_page` returns a rect whose origin may be non-zero (CropBox). Always translate by `-bounds.x0, -bounds.y0` when building transforms.

**Display list (under mutex):**
```cpp
fz_page* page = fz_load_page(ctx, m_doc, n);
fz_display_list* list = fz_new_display_list_from_page(ctx, page);  // includes annotations
fz_drop_page(ctx, page);
```
After any annotation change on page `n`: drop the cached list and stext, bump `pageVersion(n)`, emit `pageChanged(n)`.

---

## 8. Rendering

### 8.1 Units and the scale formula

- PDF space: points, 72 per inch.
- Logical pixels (Qt): 96 per inch at 100% zoom.
- Physical pixels: logical × `devicePixelRatioF()` (e.g. 1.0, 1.25, 1.5, 2.0 — fractional on Wayland).

```
logicalScale  = zoom * 96.0 / 72.0         // PDF points → logical px
physicalScale = logicalScale * dpr         // PDF points → physical px (render at this)
```

### 8.2 Render job (worker thread)

```cpp
QImage renderPage(fz_display_list* list, QRectF boundsPt, double physicalScale, int rotation) {
    fz_context* ctx = MuContext::get();
    fz_matrix ctm = fz_translate(-boundsPt.x(), -boundsPt.y());
    ctm = fz_concat(ctm, fz_scale(physicalScale, physicalScale));
    ctm = fz_concat(ctm, fz_rotate(rotation));            // 0/90/180/270
    fz_pixmap* pix = nullptr;
    QImage img;
    MU_TRY(ctx, pix = fz_new_pixmap_from_display_list(ctx, list, ctm, fz_device_rgb(ctx), 0));
    // (for rotation != 0, also translate so the rotated rect starts at 0,0 — use fz_transform_rect)
    img = QImage(fz_pixmap_samples(ctx, pix), fz_pixmap_width(ctx, pix),
                 fz_pixmap_height(ctx, pix), fz_pixmap_stride(ctx, pix),
                 QImage::Format_RGB888).copy();           // copy BEFORE dropping the pixmap
    fz_drop_pixmap(ctx, pix);
    return img;
}
```

### 8.3 `RenderQueue`

- One global `QThreadPool`, `maxThreadCount = max(2, idealThreadCount() - 1)`.
- Job key: `{Document*, page, physicalScale (rounded to 3 decimals), rotation, pageVersion}`.
- Priorities: visible pages > ±2 pages around viewport > thumbnails.
- **Cancellation:** each job holds a generation counter; when the user zooms or scrolls far, increment the view's generation and jobs with an old generation exit early. You can also pass an `fz_cookie` to `fz_run_display_list` and set `cookie.abort = 1` to stop a render midway (requires the draw-device variant in 8.5).
- Deliver results to the UI thread with `QMetaObject::invokeMethod(view, ..., Qt::QueuedConnection)`.

### 8.4 `PageCache`

- LRU keyed by the job key above. Budget ~300 MB (`width * height * 3` bytes per entry).
- Keep the last good image for a page at a different scale; while the sharp one renders, draw the old one scaled (blurry for a moment, never blank). This is what makes zooming feel smooth.

### 8.5 Tiles (for high zoom)

At 400% a page can exceed 10,000 px. Above ~4096 px in either dimension, render only visible 512×512 tiles:
```cpp
fz_pixmap* pix = fz_new_pixmap_with_bbox(ctx, fz_device_rgb(ctx), tileIrect, nullptr, 0);
fz_clear_pixmap_with_value(ctx, pix, 0xff);
fz_device* dev = fz_new_draw_device(ctx, fz_identity, pix);
fz_run_display_list(ctx, list, dev, ctm, fz_rect_from_irect(tileIrect), &cookie);
fz_close_device(ctx, dev);
fz_drop_device(ctx, dev);
```
Do this in Milestone 6; whole-page rendering is fine until then.

---

## 9. Wayland and mixed-DPI monitors

### 9.1 `main.cpp`

```cpp
int main(int argc, char** argv) {
    // Qt 6 defaults to PassThrough (true fractional scaling). Set explicitly anyway.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    QApplication app(argc, argv);
    QApplication::setApplicationName("Waddle");
    QApplication::setOrganizationName("Waddle");
    // MUST match the .desktop file name (without .desktop). On Wayland this is the
    // app_id: it controls the taskbar icon and window grouping.
    QGuiApplication::setDesktopFileName("io.github.YOURNAME.Waddle");

    qInfo() << "Platform:" << QGuiApplication::platformName();   // expect "wayland"

    if (SingleInstance::forwardToRunningInstance(app.arguments())) return 0;  // section 11
    MuContext::init();
    MainWindow w; w.show();
    w.openFiles(app.arguments().mid(1));
    return app.exec();
}
```
Never set `QT_QPA_PLATFORM=xcb` or `QT_SCALE_FACTOR` in your launcher.

### 9.2 Reacting to scale changes

When the window moves to another monitor, its `devicePixelRatioF()` changes. Handle it two ways (belt and braces):

```cpp
bool DocumentView::event(QEvent* e) {
    if (e->type() == QEvent::DevicePixelRatioChange)   // Qt 6.6+
        onDprChanged();
    return QAbstractScrollArea::event(e);
}

void DocumentView::paintEvent(QPaintEvent*) {
    const qreal dpr = viewport()->devicePixelRatioF();
    if (!qFuzzyCompare(dpr, m_lastDpr)) { m_lastDpr = dpr; onDprChanged(); }  // fallback
    // ...
}

void DocumentView::onDprChanged() {
    ++m_generation;              // cancel renders for the old scale
    requestVisiblePages();       // re-render at new physicalScale; old images shown scaled meanwhile
}
```

When drawing, tell Qt the image's pixel density so it's drawn at the right logical size:
```cpp
QImage img = cache.get(key);
img.setDevicePixelRatio(dpr);
painter.drawImage(pageRectLogical.topLeft(), img);    // 1 physical px = 1 screen px → sharp
```

**Test:** two monitors at different scales (e.g. 100% and 150%). Drag the window across, slowly and quickly, and leave it straddling both. Text must be sharp on the monitor that "owns" the window within ~200 ms.

---

## 10. Features

### 10.1 Continuous view and layout (`DocumentView`)

Subclass `QAbstractScrollArea` (not `QGraphicsView` — you need full control of what gets rendered).

- Keep `QVector<QRectF> m_pageRects` in logical px: pages stacked vertically, centered horizontally, 12 px gap. Recompute on zoom, rotation, or resize.
- Find visible pages with binary search on `m_pageRects[i].bottom()` vs. the viewport's scroll range.
- Scrollbars: `verticalScrollBar()->setRange(0, totalHeight - viewport()->height())`.
- **Zoom modes:** `FitWidth`, `FitPage`, `Custom(zoom)`. Fit width: `zoom = (viewportWidth - 2*margin) / (maxPageWidthPt * 96/72)`. Recompute on resize in fit modes.
- **Ctrl + wheel / pinch zoom:** keep the point under the cursor fixed — convert the cursor position to (page, point-in-page) before zooming and scroll so it lands at the same screen position afterwards. Pinch on touchpads arrives as `QNativeGestureEvent` with `Qt::ZoomNativeGesture`.
- **Smooth scrolling:** use `QWheelEvent::pixelDelta()` when non-null (touchpads on Wayland), else `angleDelta()`.
- **Coordinate helpers** (used by every tool):
  ```cpp
  QPointF viewToPage(QPoint viewPos, int* pageOut);   // → PDF points in page space
  QPointF pageToView(int page, QPointF pt);
  ```
  These must account for scroll offset, centering, zoom, rotation, and the page bounds origin.

### 10.2 Tabs

- `QTabWidget` with `setTabsClosable(true)`, `setMovable(true)`, `setDocumentMode(true)`, `setElideMode(Qt::ElideMiddle)`.
- Tab text: file name, prefixed with `•` when there are unsaved annotations. Tooltip: full path.
- Shortcuts: `Ctrl+O` open, `Ctrl+W` close tab, `Ctrl+Tab` / `Ctrl+Shift+Tab` next/previous, `Alt+1..9` jump to tab, `Ctrl+Shift+T` reopen closed tab.
- If the file is already open, switch to its tab instead of opening a duplicate (compare `QFileInfo::canonicalFilePath()`).
- Closing a modified tab: `QMessageBox` Save / Discard / Cancel. Same for closing the window (loop over tabs in `closeEvent`).
- Drag-and-drop: `setAcceptDrops(true)` on the main window; open dropped `.pdf` URLs as tabs.
- **Session restore:** on quit save list of open files + current page + zoom per tab (`QSettings`); restore on next launch (make this a setting).
- Optional later: detach a tab into a new window by dragging it out (custom `QTabBar` handling `mouseMoveEvent` beyond the bar). Not needed for v1.

### 10.3 Sidebar

- `QTabWidget` or segmented buttons: **Thumbnails** | **Outline**. Toggle with `F4`.
- **Thumbnails:** `QListView` with a custom model; render at ~150 px wide at low priority through the same `RenderQueue`. Click → scroll to page. Highlight current page.
- **Outline:** `fz_load_outline(ctx, doc)` → walk `fz_outline` (`title`, `page` as `fz_location`, `down`, `next`) into a `QStandardItemModel` shown in a `QTreeView`. Resolve location to page number with `fz_page_number_from_location`.

### 10.4 Links

Per page (under mutex, cache it): `fz_load_links(ctx, page)` → list of `fz_link {rect, uri, next}`.
- Hover over a link rect → `Qt::PointingHandCursor` and show the URI in the status bar.
- Click: if `fz_is_external_link(ctx, uri)` → `QDesktopServices::openUrl`. Otherwise `fz_resolve_link(ctx, doc, uri, &x, &y)` → page location → scroll there.

### 10.5 Text selection and search

**Text page (under mutex, cached per page):**
```cpp
fz_stext_options opts{};   // zero-init
opts.flags = FZ_STEXT_PRESERVE_WHITESPACE;
fz_stext_page* st = fz_new_stext_page_from_page(ctx, page, &opts);
```

**Selection (`SelectionController`):**
- Mouse press stores `a` (page point), drag updates `b`.
- Quads to draw: `int n = fz_highlight_selection(ctx, st, a, b, quads, 1000);` — draw them as translucent blue polygons in `paintEvent` (convert each quad's 4 corners with `pageToView`).
- Double-click selects a word, triple-click a line (`fz_snap_selection` with `FZ_SELECT_WORDS` / `FZ_SELECT_LINES`).
- `Ctrl+C`: `char* s = fz_copy_selection(ctx, st, a, b, 0);` → `QGuiApplication::clipboard()->setText(QString::fromUtf8(s)); fz_free(ctx, s);`
- Selection across multiple pages: v1 can limit selection to one page; v2 iterates pages between start and end.

**Search (`SearchController` + `SearchBar`):**
- `Ctrl+F` shows a bar under the toolbar; `Enter`/`F3` next, `Shift+Enter`/`Shift+F3` previous, `Esc` close. Show "3 of 47".
- Run in a background `QThreadPool` task, page by page, locking `docMutex` per page only (so rendering continues between pages):
  ```cpp
  fz_quad hits[512]; int marks[512];
  int n = fz_search_page(ctx, page, needle, marks, hits, 512);
  // marks[i] != 0 means hits[i] starts a new match (one match can span several quads)
  ```
- Stream results to the UI as they arrive; jump to the first one immediately. Cancel the task when the query changes (atomic flag checked per page).
- Draw all matches in yellow, the current match in orange; scroll so the current match is visible.
- Case-insensitive by default (MuPDF search is case-insensitive).

### 10.6 Annotations (`AnnotationController`)

Only for PDFs (`m_pdf != nullptr`); grey out the tools otherwise.

Toolbar tool modes: **Select** (default), **Highlight**, **Underline**, **Strike-out**, **Note**, **Text box**, **Pen**, **Eraser**, plus a color picker and pen-width picker.

Every edit follows the same skeleton, all under `docMutex`:
```cpp
pdf_begin_operation(ctx, m_pdf, "Highlight");      // undo step name
fz_page* fp   = fz_load_page(ctx, m_doc, pageNo);
pdf_page* pp  = pdf_page_from_fz_page(ctx, fp);
pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_HIGHLIGHT);
// ... set properties ...
pdf_update_annot(ctx, an);                          // regenerates the appearance stream
pdf_drop_annot(ctx, an);
fz_drop_page(ctx, fp);
pdf_end_operation(ctx, m_pdf);
// then: invalidate display list + stext for pageNo, bump version, emit pageChanged, set modified
```
(Wrap in `fz_try` and call `pdf_abandon_operation(ctx, m_pdf)` in `fz_catch`.)

**Highlight / Underline / Strike-out** — in these modes, dragging selects text exactly like 10.5, and on release:
```cpp
pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_HIGHLIGHT);  // or _UNDERLINE / _STRIKE_OUT
pdf_set_annot_quad_points(ctx, an, n, quads);       // quads from fz_highlight_selection
float yellow[3] = {1.0f, 0.92f, 0.23f};
pdf_set_annot_color(ctx, an, 3, yellow);
```

**Sticky note:**
```cpp
pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_TEXT);
pdf_set_annot_rect(ctx, an, fz_make_rect(x, y, x + 20, y + 20));
pdf_set_annot_contents(ctx, an, text.toUtf8().constData());
```
Click an existing note → popup `QTextEdit` to view/edit; save with `pdf_set_annot_contents`.

**Text box (typed text on the page):**
```cpp
pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_FREE_TEXT);
pdf_set_annot_rect(ctx, an, rect);
pdf_set_annot_contents(ctx, an, text.toUtf8().constData());
float black[3] = {0, 0, 0};
pdf_set_annot_default_appearance(ctx, an, "Helv", 12, 3, black);
```
UX: user drags a rectangle → show a frameless `QTextEdit` overlay positioned with `pageToView` → commit on focus-out or `Ctrl+Enter`.

**Pen (ink):**
- Capture in `mousePressEvent/MoveEvent/ReleaseEvent` **and** `tabletEvent` (stylus; `QTabletEvent::pressure()` for width). Accept tablet events so Qt doesn't synthesize duplicate mouse events.
- Store points in page coordinates (`viewToPage`). Drop points closer than ~0.5 pt to the previous one; optionally smooth with a simple moving average.
- While drawing, render the stroke live as a `QPainterPath` overlay (don't touch MuPDF until release — it's too slow per-point).
- On release, commit:
  ```cpp
  pdf_annot* an = pdf_create_annot(ctx, pp, PDF_ANNOT_INK);
  std::vector<fz_point> pts = /* stroke */;
  int count = (int)pts.size();
  pdf_set_annot_ink_list(ctx, an, 1, &count, pts.data());
  pdf_set_annot_border_width(ctx, an, penWidthPt);
  pdf_set_annot_color(ctx, an, 3, rgb);
  ```
- Pressure-varying width isn't supported by PDF ink annotations (one width per annotation). Use average pressure for the width, or accept a constant width.

**Eraser:** on click/drag, iterate annotations on the page:
```cpp
for (pdf_annot* a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a))
    if (fz_is_point_inside_rect(pt, pdf_bound_annot(ctx, a))) { pdf_delete_annot(ctx, pp, a); break; }
```
For ink, refine: check distance from `pt` to each segment of the ink list (`pdf_annot_ink_list_count`, `pdf_annot_ink_list_stroke_count`, `pdf_annot_ink_list_stroke_vertex`) so you don't delete a stroke just by touching its bounding box.

**Select/move/delete existing annotations:** in Select mode, clicking an annotation's bounds selects it (draw a dashed outline); `Delete` removes it; dragging moves it with `pdf_set_annot_rect` (for highlights, move quad points too). This can wait until after v1.

**Undo / redo:** `Ctrl+Z` → `pdf_undo(ctx, m_pdf)`, `Ctrl+Shift+Z` / `Ctrl+Y` → `pdf_redo(ctx, m_pdf)`. Check `pdf_can_undo / pdf_can_redo` to enable the actions. After undo/redo you don't know which page changed — invalidate all display lists for that document (cheap; they rebuild on demand).

**Saving:**
```cpp
pdf_write_options o = pdf_default_write_options;
if (pdf_can_be_saved_incrementally(ctx, m_pdf)) {
    o.do_incremental = 1;                      // appends changes; fast; keeps signatures valid
    pdf_save_document(ctx, m_pdf, path, &o);   // same file that's open
} else {
    o.do_garbage = 1; o.do_compress = 1;
    pdf_save_document(ctx, m_pdf, tmpPathInSameDir, &o);
    // close the document, std::filesystem::rename(tmp, path) (atomic), reopen, restore page/zoom
}
```
- `Ctrl+S` save, `Ctrl+Shift+S` save as (for save-as: copy the original file to the new path first, then save incrementally to it — or do a full save).
- Clear the `•` modified marker and reset `isModified` after a successful save.
- Never write to the user's file without an explicit save action. Optional: autosave a recovery copy to `~/.local/state/waddle/`.

### 10.7 Presentation mode (`PresentationWindow`)

- Open with `F5` (from page 1) or `Shift+F5` (from current page).
- A separate top-level `QWidget` with black background:
  ```cpp
  auto* w = new PresentationWindow(doc, startPage);
  w->setScreen(targetScreen);     // QGuiApplication::screens(); default = screen the main window is on
  w->showFullScreen();
  ```
  On Wayland, the screen passed via `setScreen` before `showFullScreen()` is used as the full-screen output. A settings dropdown lets the user pick the monitor (show `screen->name()` + `screen->model()`).
- Renders one page, fit-to-screen and centered, at `physicalScale` computed from the screen size and that screen's DPR (handle `DevicePixelRatioChange` here too).
- **Pre-render** the previous and next page so flipping is instant.
- Keys:

  | Key | Action |
  |---|---|
  | `→` `↓` `Space` `PgDn` `Enter`, left click, scroll down | Next page |
  | `←` `↑` `Backspace` `PgUp`, right click, scroll up | Previous page |
  | `Home` / `End` | First / last page |
  | digits + `Enter` | Go to page number |
  | `B` / `.` | Toggle black screen |
  | `W` / `,` | Toggle white screen |
  | `Esc` | Exit back to the tab at the current page |

  Most presentation clickers send `PgUp/PgDn` or arrow keys, so they work automatically.
- Optional: page transitions (crossfade with `QPropertyAnimation` on an opacity effect), a laser-pointer mode that draws a red dot at the cursor, and a page counter that fades in on mouse move.
- Optional: inhibit screen sleep while presenting via the `org.freedesktop.ScreenSaver.Inhibit` D-Bus call (add `Qt6::DBus`).

### 10.8 Other polish

- **Remember per-file state:** last page, zoom, rotation, sidebar visibility — `QSettings` keyed by a hash of the canonical path.
- **File changed on disk:** `QFileSystemWatcher`; if there are no unsaved annotations, reload and keep the position.
- **Dark reading mode:** `fz_invert_pixmap_luminance(ctx, pix)` before converting to `QImage` (keeps images readable better than a plain invert). Add `darkMode` to the render job key.
- **Rotate view:** `Ctrl+R` / `Ctrl+Shift+R` (view-only rotation; doesn't modify the file).
- **Go to page:** `Ctrl+G`, plus an editable page-number box in the toolbar.
- **Recent files:** `File → Open Recent`, stored in `QSettings`.
- **Other formats for free:** MuPDF also opens EPUB, XPS, CBZ, FB2, and images. Annotations are PDF-only.

---

## 11. Single instance (open files as tabs in the running window)

This is what makes double-clicking a PDF in the file manager add a tab instead of a new window.

```cpp
// SingleInstance.cpp
static QString serverName() {
    // Per-user, per-session; inside Flatpak this lives in the app's private runtime dir,
    // so instances of the same Flatpak can still find each other.
    return QStringLiteral("waddle-%1").arg(qEnvironmentVariable("USER"));
}

bool SingleInstance::forwardToRunningInstance(const QStringList& args) {
    QLocalSocket sock;
    sock.connectToServer(serverName());
    if (!sock.waitForConnected(300)) return false;           // no running instance → we start
    QStringList files;
    for (const QString& a : args.mid(1)) files << QFileInfo(a).absoluteFilePath();
    QByteArray msg = files.join('\n').toUtf8();
    msg.prepend(qgetenv("XDG_ACTIVATION_TOKEN") + '\n');     // see note below
    sock.write(msg); sock.waitForBytesWritten(1000);
    return true;                                             // caller exits
}

void SingleInstance::listen(MainWindow* w) {                 // called by the first instance
    QLocalServer::removeServer(serverName());                // clean up stale socket after a crash
    m_server.listen(serverName());
    connect(&m_server, &QLocalServer::newConnection, ...);   // read lines → w->openFiles(paths)
}
```

**Raising the window on Wayland:** Wayland blocks apps from stealing focus. The launcher passes an **XDG activation token** in the `XDG_ACTIVATION_TOKEN` environment variable; forward it (as above) and, in the running instance, use it to activate the window. On Qt 6, set the token with `qputenv("XDG_ACTIVATION_TOKEN", token)` and then call `window->requestActivate()` — or, if you use KDE Frameworks, `KWindowSystem::setCurrentXdgActivationToken(token)` + `KWindowSystem::activateWindow(windowHandle())`. If activation isn't granted, fall back to `QApplication::alert(window)` (taskbar attention). Test on both KDE and GNOME.

Add a setting "Open new files in new window instead of tab" for users who want it, and a `--new-window` command-line flag.

---

## 12. Keyboard shortcuts (summary)

| Action | Shortcut |
|---|---|
| Open | `Ctrl+O` |
| Save / Save as | `Ctrl+S` / `Ctrl+Shift+S` |
| Close tab / Reopen closed tab | `Ctrl+W` / `Ctrl+Shift+T` |
| Next / previous tab | `Ctrl+Tab` / `Ctrl+Shift+Tab` |
| Find / next / previous | `Ctrl+F` / `F3` / `Shift+F3` |
| Copy selection | `Ctrl+C` |
| Undo / redo | `Ctrl+Z` / `Ctrl+Shift+Z` |
| Zoom in / out / reset | `Ctrl+=` / `Ctrl+-` / `Ctrl+0` |
| Fit width / fit page | `Ctrl+1` / `Ctrl+2` |
| Go to page | `Ctrl+G` |
| Sidebar | `F4` |
| Presentation from start / current | `F5` / `Shift+F5` |
| Full screen window | `F11` |
| Tools: select / highlight / pen / text / note / eraser | `S` / `H` / `P` / `T` / `N` / `E` (only when no text field has focus) |

Define all of them with `QAction` + `QKeySequence` so they also appear in menus.

---

## 13. Milestones

Each milestone ends with something you can use. Times assume part-time work by one developer.

| # | Milestone | Done when… | Est. |
|---|---|---|---|
| M0 | **Skeleton** | `waddle file.pdf` opens a window showing page 1. Platform logs `wayland`. | 1–2 days |
| M1 | **Viewer + tabs + HiDPI** | Continuous scroll, zoom modes, Ctrl+wheel zoom at cursor, threaded rendering with cache. Tabs with open/close/switch/drag-drop. Single instance: double-clicking a PDF in the file manager opens a tab. **Window stays sharp when dragged between your two monitors.** | 1–2 weeks |
| M2 | **Navigate + text** | Sidebar thumbnails + outline, links, go-to-page, search with highlighting, text selection + copy, per-file position memory. | 1–2 weeks |
| M3 | **Presentation mode** | F5 full-screen on chosen monitor, all navigation keys, clicker works, black/white screen. | 2–4 days |
| M4 | **Annotations I** | Highlight/underline/strike, sticky notes, text boxes, undo/redo, save (incremental + fallback), unsaved-changes prompts. Annotations visible in Okular/Firefox/Edge. | 2 weeks |
| M5 | **Annotations II** | Pen with stylus pressure, live stroke preview, eraser, select/move/delete annotations. | 1–2 weeks |
| M6 | **Polish + packaging** | Tile rendering for high zoom, dark mode, session restore, file-change reload, icon, `.desktop`, metainfo. `.rpm` and `.deb` built and test-installed (section 15). Optional: Flatpak. | 1–2 weeks |

**Total: roughly 2–3 months part-time** for a solid daily-driver.

---

## 14. Testing

### Test corpus (`tests/pdfs/`)
- A **huge document** (1000+ pages, e.g. a programming language spec) — tests startup time, memory, scrolling.
- A **scanned PDF** (big images per page, no text) — tests rendering speed; search should return nothing gracefully.
- A **slide deck exported from PowerPoint/Impress** — presentation mode.
- A **password-protected PDF**.
- A **PDF with an outline and internal links**.
- A **PDF that already has annotations** made in another app.
- A **broken/truncated PDF** (`head -c 50000 good.pdf > broken.pdf`) — must show an error, not crash.
- Mixed page sizes and rotated pages.
- Non-Latin text (Arabic, CJK) — selection and search.

### Manual checklist (run before each milestone is "done")
- [ ] Drag window between monitors at different scales: sharp on both, no garbage, no crash.
- [ ] Window straddling two monitors: no flicker loop.
- [ ] Open 20 tabs; memory stays under ~1 GB; switching tabs is instant.
- [ ] Fast scroll through 1000 pages: UI never freezes.
- [ ] Annotate → save → reopen in Waddle and in another reader (Okular/Firefox): annotations identical.
- [ ] Undo after save, redo, save again: file is valid.
- [ ] Close with unsaved changes: prompt appears; Cancel keeps the tab.
- [ ] Double-click a PDF in the file manager while Waddle is running: opens as a new tab in the existing window.
- [ ] Presentation on the second monitor while the main window stays on the first.
- [ ] Run the ASan build through all of the above: zero errors.

### Automated
- Use Qt Test (`Qt6::Test`) for pure logic: layout math (`viewToPage`/`pageToView` round-trips at several zoom/DPR/rotation combinations), cache eviction, annotation create → save → reopen → count annotations.

---

## 15. Packaging: native vs AppImage vs Flatpak

| Option | Pros | Cons | Use it for |
|---|---|---|---|
| **Native build** (`cmake --install` or a distro package: PKGBUILD/RPM/DEB) | Simplest; smallest; best integration with your system theme, file manager and fonts; uses distro's Qt + Wayland plugin | Only works on your distro (and needs rebuilding for other distros) | **Development and your own daily use — start here** |
| **Flatpak** (Flathub) | Works on every distro; sandboxed; auto-updates; Flathub is where Linux users look for apps; good Wayland support via KDE runtime | Larger download; sandbox needs care: file access (use the file-chooser portal, which `QFileDialog` uses automatically in Flatpak) and single-instance socket | **Sharing with others — the recommended way to distribute** |
| **AppImage** | One file, no install, runs anywhere | Must bundle Qt *and* the Wayland platform plugin manually (easy to get wrong → falls back to XWayland → blurry again); no auto-updates or sandbox; desktop integration is manual | Optional extra download on GitHub releases |

**Recommendation:** develop and use it as a native build on your own distro. If you later want to share Waddle, publish a **Flatpak** on Flathub (base it on `org.kde.Platform` 6.x runtime, which includes Qt 6 with Wayland; add MuPDF as a module built from source). Add an AppImage only if people ask for one.

### Desktop file (`data/io.github.YOURNAME.Waddle.desktop`)
```ini
[Desktop Entry]
Type=Application
Name=Waddle
GenericName=PDF Reader
Comment=Read, annotate and present PDF documents
Exec=waddle %F
Icon=io.github.YOURNAME.Waddle
Terminal=false
Categories=Office;Viewer;Graphics;
MimeType=application/pdf;application/epub+zip;application/vnd.ms-xpsdocument;application/vnd.comicbook+zip;
StartupNotify=true
Keywords=pdf;reader;viewer;annotate;
```
Make it the default PDF app:
```bash
xdg-mime default io.github.YOURNAME.Waddle.desktop application/pdf
```

### 15.1 Building `.rpm` and `.deb` packages with CPack

CPack ships with CMake and builds both package types from the same project. Add this to the **end** of `CMakeLists.txt` (after the `install()` lines):

```cmake
# --- Packaging ---------------------------------------------------------
set(CPACK_PACKAGE_NAME "waddle")
set(CPACK_PACKAGE_VENDOR "YOURNAME")
set(CPACK_PACKAGE_CONTACT "you@example.com")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "PDF reader with tabs, annotations and presentation mode")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/YOURNAME/waddle")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
# Version comes from project(waddle VERSION x.y.z)

# RPM (Fedora)
set(CPACK_RPM_PACKAGE_LICENSE "AGPL-3.0-or-later")
set(CPACK_RPM_PACKAGE_GROUP "Applications/Office")
set(CPACK_RPM_PACKAGE_AUTOREQ ON)                 # auto-detect library dependencies
set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtwayland")  # plugin is loaded at runtime, so not auto-detected
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)              # e.g. waddle-0.1.0-1.x86_64.rpm

# DEB (Ubuntu / Debian)
set(CPACK_DEBIAN_PACKAGE_SECTION "graphics")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)            # auto-detect library dependencies
set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-wayland")   # same reason as above
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)           # e.g. waddle_0.1.0_amd64.deb

include(CPack)
```

> **Why the explicit `qt6-wayland` dependency:** the Wayland platform plugin is loaded by Qt at runtime, not linked, so automatic dependency detection misses it. Without it, users who don't already have it installed get the blurry XWayland fallback.

**Build the `.rpm` on Fedora:**
```bash
sudo dnf install rpm-build                       # CPack needs rpmbuild
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j
cd build && cpack -G RPM
sudo dnf install ./waddle-*.rpm                  # test-install it
```

### 15.2 Each package must be built on its target distro

A `.deb` built on Fedora is linked against Fedora's Qt and MuPDF versions and will fail (or install with wrong dependencies) on Ubuntu. Build each package on the distro it's for. Two ways to do that from a Fedora machine:

**Option A — Distrobox (local Ubuntu container on Fedora):**
```bash
sudo dnf install distrobox
distrobox create --name ubuntu-build --image ubuntu:24.04
distrobox enter ubuntu-build

# now inside Ubuntu; your home folder (and the project) is shared
sudo apt update
sudo apt install build-essential cmake dpkg-dev qt6-base-dev libmupdf-dev \
  libharfbuzz-dev libfreetype-dev libjbig2dec0-dev libopenjp2-7-dev \
  libjpeg-dev zlib1g-dev libgumbo-dev libmujs-dev
cmake -B build-deb -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-deb -j
cd build-deb && cpack -G DEB                     # → waddle_0.1.0_amd64.deb
```
Use a separate build folder (`build-deb`) so the Fedora and Ubuntu builds don't mix.

**Option B — one script that builds both on your Fedora machine (recommended):**
After the one-time Distrobox setup in Option A, save this as `packaging/build-packages.sh` and `chmod +x` it. One command produces both files in `dist/`.

```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."                       # project root

VERSION=$(grep -oP 'project\(waddle VERSION \K[0-9.]+' CMakeLists.txt)
echo "Building Waddle $VERSION"

# 1) Regenerate PNG icons from the SVG (section 15.4)
./packaging/make-icons.sh

# 2) .rpm on the Fedora host
cmake -B build-rpm -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-rpm -j"$(nproc)"
(cd build-rpm && cpack -G RPM)

# 3) .deb inside the Ubuntu container (shares your home folder)
distrobox enter ubuntu-build -- bash -c '
  set -e
  cmake -B build-deb -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build build-deb -j"$(nproc)"
  cd build-deb && cpack -G DEB
'

# 4) Collect results
mkdir -p dist
cp build-rpm/*.rpm build-deb/*.deb dist/
ls -lh dist/
```

Release routine: bump `VERSION` in `project()`, run `./packaging/build-packages.sh`, test-install the `.rpm` on your machine and the `.deb` inside the container (`sudo apt install ./dist/waddle_*.deb`), then upload both files to a GitHub release page by hand (Releases → Draft a new release → attach files). Uploading release files doesn't use any Actions minutes.

> GitHub Actions is optional. GitHub-hosted runners are free for **public** repositories; the minute allowance on the Free plan only applies to private ones. If you make the repo public later, you can automate this script there.

**Minimum versions:** MuPDF must be ≥ 1.23 on each target. Fedora's is fine; on Ubuntu target **24.04 or newer** (22.04 ships an older MuPDF).

### 15.3 Distributing and updating

Waddle is distributed as plain `.rpm` and `.deb` files attached to a GitHub release page. No package repository is involved.

- **Install:** users download the file and install it with their package manager, which also pulls in the dependencies:
  ```bash
  sudo dnf install ./waddle-0.1.0-1.x86_64.rpm       # Fedora
  sudo apt install ./waddle_0.1.0_amd64.deb          # Ubuntu
  ```
- **Update:** there are no automatic updates. Users download the newer file and install it the same way; because its version number is higher, it replaces the old one. Always bump `VERSION` in `project()` before building a release, or the package manager will refuse it as "already installed".
- **Optional in-app update check:** on startup (at most once a day, with a setting to turn it off), fetch `https://api.github.com/repos/YOURNAME/waddle/releases/latest` with `QNetworkAccessManager`, compare its `tag_name` to `WADDLE_VERSION`, and if newer, show a small "Waddle X.Y is available — Download" banner linking to the release page. Never download or install anything automatically.
- **Uninstall:** `sudo dnf remove waddle` / `sudo apt remove waddle`.

### 15.4 Logo, app icon and branding

A Linux app "has a logo" in five places: the app menu, the taskbar/dock, the window itself, the About dialog, and software stores (GNOME Software / KDE Discover). Each needs a specific file or line of code.

**App ID.** Everything is keyed by one reverse-DNS ID. Use `io.github.<your GitHub username>.Waddle` and replace `YOURNAME` everywhere in this guide, **including in file names**.

**Files:**
```
data/
├── icons/hicolor/
│   ├── scalable/apps/io.github.YOURNAME.Waddle.svg          # master logo — the only one you edit
│   ├── symbolic/apps/io.github.YOURNAME.Waddle-symbolic.svg # optional: 16px monochrome outline
│   └── {16,24,32,48,64,128,256,512}x…/apps/io.github.YOURNAME.Waddle.png   # generated
├── io.github.YOURNAME.Waddle.desktop
├── io.github.YOURNAME.Waddle.metainfo.xml
└── screenshots/main.png                                      # for the store listing
packaging/
├── make-icons.sh
└── build-packages.sh
```

**Logo design rules:** 128×128 SVG canvas, artwork inside a ~112 px area with a few pixels of margin, readable at 16 px (no thin lines or small text), works on light and dark panels. The provided logo (a yellow duck floating in front of a page, on a blue rounded tile) follows these.

**Generate PNG sizes** — `packaging/make-icons.sh` (needs `sudo dnf install librsvg2-tools`):
```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
ID=io.github.YOURNAME.Waddle
SVG=data/icons/hicolor/scalable/apps/$ID.svg
for s in 16 24 32 48 64 128 256 512; do
  dir=data/icons/hicolor/${s}x${s}/apps
  mkdir -p "$dir"
  rsvg-convert -w "$s" -h "$s" "$SVG" -o "$dir/$ID.png"
done
echo "Icons generated."
```

**Install all icons** — in `CMakeLists.txt`, replace the single `install(FILES …svg …)` line from section 5 with:
```cmake
install(DIRECTORY data/icons/hicolor DESTINATION share/icons)
```

**Window icon and About dialog** — embed the PNGs in the binary so the app never shows a blank icon (PNGs avoid needing the Qt SVG module at runtime):
```cmake
set(WADDLE_ICON_SIZES 16 24 32 48 64 128 256 512)
set(WADDLE_ICON_FILES "")
foreach(s IN LISTS WADDLE_ICON_SIZES)
  list(APPEND WADDLE_ICON_FILES "data/icons/hicolor/${s}x${s}/apps/io.github.YOURNAME.Waddle.png")
endforeach()
qt_add_resources(waddle "app_icons" PREFIX "/icons" BASE "data/icons/hicolor" FILES ${WADDLE_ICON_FILES})

target_compile_definitions(waddle PRIVATE WADDLE_VERSION="${PROJECT_VERSION}")
```
In `main.cpp`, after creating `QApplication`:
```cpp
QApplication::setApplicationVersion(WADDLE_VERSION);

QIcon icon = QIcon::fromTheme("io.github.YOURNAME.Waddle");     // installed theme icon if present
if (icon.isNull()) {
    for (int s : {16, 24, 32, 48, 64, 128, 256, 512})
        icon.addFile(QString(":/icons/%1x%1/apps/io.github.YOURNAME.Waddle.png").arg(s), QSize(s, s));
}
QApplication::setWindowIcon(icon);
```
Add `--version` / `--help` with `QCommandLineParser` (`addVersionOption()`, `addHelpOption()`, positional `files`).

About dialog (`Help → About Waddle`): a small `QDialog` with the 128 px icon (`icon.pixmap(128)`), name, `WADDLE_VERSION`, "Licensed under AGPL-3.0-or-later", a homepage link (`QLabel` with `setOpenExternalLinks(true)`), and a line crediting MuPDF and Qt (MuPDF's license requires attribution in About/credits).

**Taskbar/dock icon on Wayland** comes from the installed `.desktop` file, matched by the app ID set with `setDesktopFileName()` — **not** from `setWindowIcon()`. So when you run straight from the build folder before installing, you may see a generic icon. To test the real thing without building a package:
```bash
cmake --install build --prefix ~/.local
update-desktop-database ~/.local/share/applications
gtk-update-icon-cache -f -t ~/.local/share/icons/hicolor 2>/dev/null || true
kbuildsycoca6 2>/dev/null || true          # KDE only: refresh the menu cache
```
(When installed from the `.rpm`/`.deb`, Fedora and Ubuntu refresh these caches automatically.)

**Store listing** — `data/io.github.YOURNAME.Waddle.metainfo.xml` makes Waddle show up with its logo, description and screenshot in GNOME Software / KDE Discover:
```xml
<?xml version="1.0" encoding="UTF-8"?>
<component type="desktop-application">
  <id>io.github.YOURNAME.Waddle</id>
  <name>Waddle</name>
  <summary>Read, annotate and present PDF documents</summary>
  <metadata_license>CC0-1.0</metadata_license>
  <project_license>AGPL-3.0-or-later</project_license>
  <developer id="io.github.YOURNAME"><name>YOURNAME</name></developer>
  <description>
    <p>Waddle is a fast, Wayland-native PDF reader with tabs.</p>
    <ul>
      <li>Open many documents as tabs in one window</li>
      <li>Search, select and copy text</li>
      <li>Highlight, add notes and text, and draw with a pen or stylus</li>
      <li>Present slides full-screen, one page at a time</li>
    </ul>
  </description>
  <launchable type="desktop-id">io.github.YOURNAME.Waddle.desktop</launchable>
  <url type="homepage">https://github.com/YOURNAME/waddle</url>
  <screenshots>
    <screenshot type="default">
      <image>https://raw.githubusercontent.com/YOURNAME/waddle/main/data/screenshots/main.png</image>
      <caption>Reading with tabs and highlights</caption>
    </screenshot>
  </screenshots>
  <content_rating type="oars-1.1"/>
  <releases>
    <release version="0.1.0" date="2026-10-17"/>
  </releases>
</component>
```
Add a `<release>` line for every new version. Validate before packaging:
```bash
sudo dnf install appstream desktop-file-utils
appstreamcli validate --no-net data/io.github.YOURNAME.Waddle.metainfo.xml
desktop-file-validate data/io.github.YOURNAME.Waddle.desktop
```

**Branding checklist before a release:**
- [ ] `YOURNAME` replaced in all file names, the `.desktop`, metainfo, CMake and `setDesktopFileName()`
- [ ] `make-icons.sh` run after any logo change
- [ ] Icon visible in the app menu, taskbar/dock, window, and About dialog after installing the `.rpm`
- [ ] Both validators pass
- [ ] Screenshot updated if the UI changed

---

## 16. Pitfalls checklist

1. **Missing `qt6-wayland`** → silently runs on XWayland → blurry on the second monitor. Log `platformName()` at startup.
2. **`setDesktopFileName` doesn't match the `.desktop` file** → wrong/missing icon on Wayland and window not grouped in the taskbar.
3. **Using one `fz_context` on several threads** → random crashes. Always `MuContext::get()`.
4. **Touching `fz_document` without the mutex** from a render/search thread → heap corruption that shows up much later. Only display-list rendering is lock-free.
5. **Returning from inside `fz_try`** → corrupts MuPDF's error stack. Use the `MU_TRY` macro.
6. **Creating the `QImage` without `.copy()`** before `fz_drop_pixmap` → use-after-free.
7. **Ignoring the page bounds origin** (CropBox) → highlights and clicks offset by a few millimetres on some PDFs.
8. **Rendering at logical instead of physical scale** → blurry on any scaled monitor. Always multiply by `devicePixelRatioF()` and call `setDevicePixelRatio` on the image.
9. **Forgetting to rebuild the display list after an annotation edit** → annotation doesn't appear until restart.
10. **Calling MuPDF per pen point** → laggy drawing. Draw the stroke in Qt; commit once on release.
11. **Full save over the open file** → can corrupt it while MuPDF is still reading. Save to a temp file in the same directory, then rename, then reopen.
12. **Stale `QLocalServer` socket after a crash** → second instance thinks one is running. Call `QLocalServer::removeServer()` before `listen()`, and treat a connection timeout as "not running".
13. **Tool shortcut letters (`H`, `P`, …) firing while typing** in a text box or search field. Use `Qt::WidgetWithChildrenShortcut` on the view, or check focus.
14. **Building the `.deb` on Fedora (or the `.rpm` on Ubuntu)** → package links against the wrong library versions. Build each package on its own distro (section 15.2).
15. **MuPDF API changes between versions.** This guide targets 1.23–1.26. If a function doesn't compile, check `include/mupdf/fitz/*.h` and `include/mupdf/pdf/*.h` for your version — renames are usually small.

---

## 17. Useful references

- MuPDF documentation and API reference: https://mupdf.readthedocs.io
- MuPDF source (see `source/tools/` and `platform/` for working viewer code to learn from): https://github.com/ArtifexSoftware/mupdf
- Qt High DPI: https://doc.qt.io/qt-6/highdpi.html
- Qt Wayland: https://doc.qt.io/qt-6/wayland-and-qt.html
- XDG activation protocol: https://wayland.app/protocols/xdg-activation-v1
- Flatpak Qt/KDE apps: https://docs.flatpak.org/en/latest/qt.html
- PDF annotation types (ISO 32000, section 12.5): https://opensource.adobe.com/dc-acrobat-sdk-docs/pdfstandards/PDF32000_2008.pdf
