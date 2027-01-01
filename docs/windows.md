# Waddle for Windows

Read this before changing anything in `windows/`. It is a separate native app: a **C# and WinUI 3** interface over a small **C++20** DLL that wraps **MuPDF 1.26**, the same engine as the Linux app. It shares no code with the other apps, only the features and file format in [shared-spec.md](shared-spec.md).

**Status:** it has every feature in the shared spec. See [TODO.md](../TODO.md) for what's left.

---

## Build, test & install

Run these from the repository root, in PowerShell:

```powershell
windows\scripts\test.ps1      # builds the core, then runs the tests headless
windows\scripts\build.ps1     # builds everything into windows\build\app
windows\scripts\install.ps1   # builds, then installs for this user
```

- The first build downloads and builds MuPDF into `third_party\mupdf-win`. It takes a few minutes, so allow at least 10. After that, builds take seconds. Leave `WADDLE_MUPDF_NO_LTCG` unset: it's for CI, where it makes linking faster but rendering about 25% slower. `third_party\mupdf-win\waddle-build-kind.txt` records which kind was built, and `build-mupdf.ps1` rebuilds MuPDF if it's the other kind or the file is missing. So a MuPDF built before that file was introduced is rebuilt once.
- `windows\scripts\package.ps1` builds the release downloads into `dist\`: a portable zip and a per-user installer. It needs Inno Setup 6 (`winget install JRSoftware.InnoSetup`). The release workflow runs it. See [releasing.md](releasing.md).
- `make-icons.ps1` packs the PNGs from `data/icons` into `windows\app\Assets\waddle.ico`. Rerun it if the logo changes.
- To try a build without installing or disturbing a running copy:
  ```powershell
  $env:WADDLE_CONFIG_DIR = "$env:TEMP\waddle-cfg"
  windows\build\app\Waddle.exe --new-window some.pdf
  ```
  `WADDLE_CONFIG_DIR` keeps the run away from the user's real settings. `--new-window` skips the hand-over to a running copy, and it doesn't save the session or check for updates on its own. Without `WADDLE_CONFIG_DIR` it saves no settings at all, because it would undo what the main copy has saved since.

**Tools:** the .NET 10 SDK, Visual Studio or its Build Tools 2026 with the C++ x64 tools (toolset v145), and Windows SDK 10.0.26100. NuGet packages restore on their own.

**Install location:** `%LOCALAPPDATA%\Programs\Waddle`, plus `Waddle.lnk` in the user's Start menu. It needs no admin rights. It also registers Waddle under Explorer's "Open with" in `HKCU\Software\Classes` for the five file types. **Don't change the default PDF app** unless the user asks: the installer only adds `OpenWithProgids` entries, never a type's default. That key also holds other apps' entries, so only ever add or remove Waddle's own value.

**Settings:** `%LOCALAPPDATA%\Waddle\settings.json` holds the user's real recent files, session, bookmarks, tool colours and update-check state. Don't touch it. Tests use their own folder. A file that isn't valid JSON is renamed to `settings.json.damaged`, and Waddle starts with the defaults. A null where a value belongs counts as damaged too. If another program keeps the file from being read for a second, Waddle starts with the defaults and saves nothing in that run, so the file isn't lost.

**Windows can't replace a running `.exe`,** unlike Linux. So `install.ps1` stops with a message if the installed Waddle is running, before the build and again after it. Don't kill it, because it may hold unsaved annotations. Tell the user to quit (Ctrl+Q) and run it again. The setup program and its uninstaller ask the user to quit it. They find a running Waddle by trying to open `Waddle.exe` for writing, which also works for old versions. A silent run waits up to 5 seconds, then ends with an exit code other than 0 and changes nothing.

`install.ps1` uses the setup program's folder. If that copy is installed, the script uninstalls it first, so Settings > Apps doesn't keep an entry that no longer works.

---

## Fixed decisions

Ask the user before changing any of these.

| Decision | Choice | Reason |
|---|---|---|
| UI | C#, WinUI 3 (Windows App SDK 2.6), .NET 10 | The main supported path for native Windows UI |
| PDF engine | MuPDF 1.26.11, static inside `waddle_core.dll` | Windows has no PDFKit equivalent: `Windows.Data.Pdf` can't annotate, select text or save |
| Native boundary | A flat C API, called with `LibraryImport` | MuPDF errors use `setjmp`/`longjmp`, which must never cross managed frames |
| Document loading | The whole file in memory | Windows can't replace an open file. See [Saving](#saving-non-obvious-dont-simplify) |
| Drawing | Win2D `CanvasControl`, viewport-sized, with our own scrolling | A surface as big as the document wouldn't fit on the GPU at high zoom |
| Packaging | Unpackaged and self-contained, not MSIX | A plain folder that needs no admin rights or installed runtime |

The install is about 270 MB, because it carries .NET and the Windows App SDK.

---

## Repository layout

```
windows/
  Directory.Build.props        version number and shared C# settings, warnings are errors
  core/                        waddle_core.dll (C++20)
    include/waddle_core.h      THE boundary: the only API the C# side sees
    src/Api.cpp                C API: argument checks, turns exceptions into a status
    src/Document.*             wraps fz_document: open, render, text, links, annotations, undo, save
    src/FileOps.*              Win32 file work with UTF-8 paths: atomic replace, final path
    src/PageText.*             the lines of a page by position: what a drag selects, words, quotes; finds lines in scans
    src/MuContext.*            per-thread fz_context, MU_TRY, MuError
    src/TextBox.*              an open text box drawn by MuPDF on a page of its own, and measuring its text
    src/Print.*                fallback GDI print dialog and headless printer output for tests
  engine/                      Waddle.Engine: everything that needs no window
    NativeMethods.cs           LibraryImport bindings, DocumentHandle (SafeHandle)
    Models.cs                  PageBounds, Quad, RgbColor, LinkInfo, AnnotationInfo and so on
    PdfDocument.cs             the managed document, RenderRequest (also the cache key)
    PageLayout.cs              page positions, zoom maths, keeping the scroll position
    PageTransform.cs           page space to view and back, page label lookup
    RenderQueue.cs             worker threads, priorities, stale-job skipping
    LruCache.cs                cost-limited LRU
    DocumentSearch.cs          background search that streams results
    TextSelection.cs           a drag across pages, its quads and the text to copy
    TextSearch.cs              match-case and whole-word search over page characters
    AnnotationExport.cs        the Markdown export
    AppSettings.cs             settings.json: per-file state, recent files, session, tool options, update check
    Updates.cs                 update feed, version compare, notes, SHA256SUMS, download and checks, install helper
    NavigationHistory.cs       back and forward
    InkSmoothing.cs            the smooth line of a pen stroke, the points it needs, and pressure
    ImageVersions.cs           the newest image of each page, which stays on screen after an edit
    RichText.cs                a text box's text with its formatting: to and from /RC, and how much room it needs
    TextBoxEditor.cs           that text while it's edited: typing, formats, lists, undo
    TextBoxLayout.cs           where the caret can be, from the places where MuPDF drew the characters
    TextBoxPreview.cs          the managed side of TextBox in the core
    SmoothScroller.cs          the easing behind smooth scrolling
    Spooler.cs                 takes a cancelled print out of the printer's queue
    WindowPlacement.cs         where the window was, and fitting it onto the displays there are now
    PrintJob.cs                a GDI printer job (fallback and headless print tests)
    PrintLayout.cs             page fitting and custom page-range expansion for printing
  app/                         Waddle.exe (WinUI 3)
    Program.cs                 Main: single-instance hand-over, --new-window
    App.xaml*                  startup, the settings object, the window list
    MainWindow.xaml*           menus, shortcuts, tool strip, tabs, opening and closing, preferences
    DocumentTab.xaml*          one tab: save, Save As, prompts, reload on change, export, bookmarks
    DocumentView.xaml.cs       layout, scrolling, zoom, navigation
    DocumentView.Drawing.cs    rendering, tiles, overlays
    DocumentView.Marks.cs      pen strokes and text markup drawn by Waddle until the page's image has them
    DocumentView.Input.cs      pointer and keyboard input, selection, links, cursors
    DocumentView.Annotations.cs  markup, notes, pen, eraser, move, delete
    DocumentView.TextBoxes.cs  editing text boxes on the page: keys, caret, frame and handles
    Sidebar.xaml*              thumbnails, outline, bookmarks, annotation list
    SearchBar.xaml*            the find bar
    MarkupBar.xaml*            the bar at a clicked highlight, underline or strike-out: colours and Remove
    SidebarSplitter.cs         the sidebar's edge, to resize it
    BlankCursor.cs             no cursor, for presentations
    PresentationWindow.cs      full-screen presentation
    DocumentPrinter.cs         modern Windows print dialog with live print preview via Win2D
    Dialogs.cs                 every dialog; queues them, because WinUI can only show one
    Updater.cs                 when to check for updates, the update dialogs, quitting for the installer
    BitmapCache.cs             GPU bitmaps shared by all tabs
    ToolMode.cs                the tools: names, icons, keys and colours
    TestDriver.cs              Debug builds only: pointer input over a named pipe
    Assets/waddle.ico          generated by make-icons.ps1
  tests/                       xUnit tests of the engine and core, no window needed
    TestPdf.cs                 writes PDFs by hand, including encrypted and linked ones
    PageTextTests.cs           selecting and marking text in scrambled files, columns and scans
    TextBoxTests.cs            formatted text, the editor, and that an open box looks like the page
    UpdateTests.cs             update feed, checksums, downloads through a stub HTTP handler, helper script
  scripts/                     build-mupdf, build, test, install, make-icons, common,
                               package (release zip + installer, see docs/releasing.md)
  installer/waddle.iss         Inno Setup per-user installer, mirrors install.ps1
```

To add a native call, change `waddle_core.h`, `Api.cpp` and `NativeMethods.cs` together. To add a source file to the core, list it in `waddle_core.vcxproj`.

---

## Architecture essentials

Much of this follows the Linux app, so `docs/linux.md` is useful background.

### The native boundary
- Only plain C types and opaque handles cross it, and strings are UTF-8.
- No exception or MuPDF error crosses it. Every call returns a `wdl_status`, and `wdl_last_error()` holds the message for that thread.
- Hot paths use structs (selection quads, search, page characters). Everything else returns JSON, parsed in `PdfDocument`, which keeps the boundary small.
- `DocumentHandle` is a `SafeHandle`, so a running call keeps the document alive even if its tab closes. New calls after that throw `ObjectDisposedException`. Workers must expect it.

### Threading
- Each thread needs its **own `fz_context`**. Always call `muContext()`, and never pass a context between threads. Unlike on Linux, every thread clones, so no thread uses the base context.
- `fz_document`, `fz_page` and text pages may only be touched **while holding `Document::m_mutex`**. Every public `Document` method takes it.
- **Display lists rasterize in parallel without the lock.** `render()` gets a kept reference and draws outside the mutex.
- `RenderQueue` uses its own long-lived threads rather than the .NET thread pool, because each one keeps a MuPDF context.
- Results return to the UI thread through `DispatcherQueue.TryEnqueue`. `BitmapCache`, `LruCache`, `AppSettings` and `DocumentSearch`'s public members are UI-thread only.
- A worker can't read UI properties, except `DispatcherQueue`.
- Mouse moves only read the `_links` cache. The UI thread must not wait for the document lock on every move.

### MuPDF error handling
The rules are in `core/src/MuContext.h`: never `return` out of `fz_try`, don't keep an object with a destructor made inside it across a MuPDF call, and make locals read afterwards `volatile`.

### Rendering & HiDPI
- `logical scale = zoom * 96/72`, and `physical scale = logical scale * Dpi/96`. A bitmap is created at the window's DPI, then drawn pixel for pixel at a position snapped to physical pixels, so text stays sharp at 125% and 150%.
- `RenderRequest` is the cache key. It includes the document's `Uid`, which is never reused, and the page's `Version`, which must **never repeat for a document**, or old images get drawn. `PageChanged` and `AllPagesChanged` in `DocumentView` are what change it.
- **An edit must not make the page flicker.** It gives the page a new version, which has no image yet. Until it has, `NewestImage` finds the last sharp image of an older version (`ImageVersions`), and `DrawMarks` draws the strokes and text markup on top that it doesn't have yet. `ForgetMarks` drops those once the image on screen has them. Their shapes are copied from MuPDF's `pdf-appearance.c`, and highlights are multiplied with the image, so nothing moves when the new one arrives. Text that is being marked is drawn by the same code.
- If there is no sharp image at this size, as after a zoom, `BitmapCache.Fallback` draws the page's last image scaled.
- **Draw over a page only through `Transform(page)`.** It follows the image to a part of a pixel, as `PageTransform.OfImage` explains.
- Pages larger than 4096 physical pixels render as 1024-pixel tiles over a blurry base image.
- `RenderGeneration.Advance()` (zoom, rotation, dark mode, DPI change, scrolling far) makes queued jobs drop out. A job dropped as stale still reports back, so the view can ask again if the page is still on screen.
- Every bitmap belongs to the GPU device, so a lost device clears `BitmapCache`. Closing a tab removes its document's bitmaps (`BitmapCache.Forget`).

### Text and annotations in the core
- **Selecting text** goes through `PageText`, never MuPDF's `fz_highlight_selection`, `fz_copy_selection` or `fz_snap_selection`. `docs/linux.md` says why, under "Selecting text". It is a port of the Linux file without Qt, so fix a problem in both. It's built from the cached text of a page when first needed.
- `TextSelection` keeps the anchor and caches the quads for unchanged page ranges during a drag. `PageLayout.NearestPage` splits the gap between pages, including in two-page view. A null endpoint in `wdl_highlight_selection` or `wdl_copy_selection` means the start or end of the page. Both are null for pages in between. Copy joins nonempty text in page order.
- `wdl_add_markup` takes page numbers, quad counts and the quads in that order. `Document::edit` holds one MuPDF operation across those pages, so an undo or a failure rolls them all back. `MarkSelection` updates each page's version and preview, then notifies the tab once.
- If a drag starts away from any text, `Document::pictureLocked` draws the page in gray and `PageText` looks for lines of writing in it. That happens once per page, on the UI thread, so it gives up after a second. On sideways scans, `linesAreTurned` detects vertical lines from the spacing of letters. `isUpsideDown` uses punctuation, letter heights and line alignment to choose which way they run, so underlines follow the baseline.
- `Document` keeps a page's contents (`displayList`) apart from its annotations and form fields (`annotationList`), and `render` draws one over the other. An edit or an undo only drops the second, so it never reads a big page again.
- MuPDF 1.26 crashes on some `/ActualText` before the first text of a page. `guardActualText` keeps those from its text device, and says why. Check if it's still needed when updating MuPDF.
- MuPDF embeds the fonts of formatted text boxes and reuses them by object number, even after an undo removed them. `forgetEmbeddedFonts` clears that cache after every undo, redo and failed edit.

### Scrolling
- `GlideBy` is for wheel and key scrolling: it eases towards a target, frame by frame, on `CompositionTarget.Rendering`. `ScrollTo` jumps, and cancels any glide. Scrollbars, panning and page jumps use it.
- The **Mouse wheel speed** preference scales a notch of the wheel (`ScrollByWheel`), but not a touchpad, where the pages follow the fingers.
- `SetScroll` runs every frame while gliding, so it only sets the bars' values. Setting a bar's range or visibility would trigger a layout pass each time.
- Anything that runs on a page change runs during scrolling, so it must not wait for the document lock. `DocumentTab.CanUndo` and `CanRedo` are cached for that reason.
- `PagesAhead` renders beyond the visible pages, so a glide reaches sharp pages. It waits until the visible pages are sharp, so zooming and resizing don't render neighbours at sizes that are only passed through. It also stops at what fits in `BitmapCache` beside the visible pages, or the images would push each other out and rendering would never end.
- The current page is the one in the middle of the view, except after `GoToPage`: then it's the page asked for, until the user scrolls. Otherwise a short page would never be the current one, and reopening a file would move ahead each time.

### Clicks on a page
- `Press`, `Move` and `Release` in `DocumentView.Input.cs` hold the pointer logic, without pointer events, so the test driver can call them.
- Pressing a highlight, underline or strike-out doesn't grab it, because the text under it must stay selectable. A click opens the `MarkupBar` (`OpenMarkup`), and after that it can be dragged. Other annotations can be dragged at once.
- The bar's buttons take no focus, so Delete and Esc still reach the page.
- With a marking tool, a double click marks the word and a triple click replaces that with the line, in one undo step each.

### Text boxes
The behaviour is in [shared-spec.md](shared-spec.md#text-boxes).

- **MuPDF draws the open box too.** `TextBox` in the core puts it on a page of its own, in a scratch document, with the same code that later writes the annotation (`setFreeText`). So the text can't look different or wrap elsewhere once the box closes (`AnOpenBoxLooksExactlyLikeThePage` compares the pixels). Don't draw the text with Win2D or a `RichEditBox`: their fonts and line breaks differ.
- The scratch page also says where each character went. `TextBoxLayout` turns that into places for the caret, and only fills in what isn't drawn, such as spaces at the end of a line.
- **Typing goes into a `TextBox` control with an opacity of 0,** which brings input methods, dead keys and the clipboard. `TextBoxEditor` finds out what changed in its text and keeps the formatting, the lists and its own undo. Keys that depend on the lines of the page (arrows, Home, End) or on lists are handled in `OnInputKeyDown`. Call `TakeInput` before using the text.
- `RichText` measures like MuPDF's `pdf-appearance.c`, because MuPDF cuts off what doesn't fit. Check it, and the baselines in `TextBoxLayout`, when updating MuPDF. MuPDF draws formatted text with its HTML engine, where the first baseline is 0.1 font sizes lower.
- `/RC` is only written for formatted text, and MuPDF's setters for `/DA` and `/Contents` delete it. Change text boxes only through `PdfDocument.EditFreeText`, which writes nothing that stays the same.
- While a box is open, `HideAnnotation` leaves it out of the page's image. When it closes, its last picture stays on the page as a `Mark` until the image has the text.
- Losing the focus closes the box, except to another window, a dialog, or the text controls in the toolbar (`MainWindow.KeepsTextBoxOpen`).
- In a narrow window, `MainWindow.MakeRoomInToolbar` hides buttons that are in the menus too while a box is open or selected.

### The pen
- `UpdateInk` smooths the whole stroke again for each new point, in screen pixels. The same line is stored when the pen is lifted, so don't smooth it again there. How it is smoothed is in [shared-spec.md](shared-spec.md#pen).
- The line is drawn on `InkCanvas`, a `CanvasVirtualControl` above the pages, because that can redraw only the part around the pen. `PageCanvas` isn't drawn at all during a stroke. Afterwards the line stays there until `PageCanvas` has drawn it too, or it would blink.

### Printing
`DocumentPrinter.cs` uses `PrintManagerInterop` (`GetForWindow` and `ShowPrintUIForWindowAsync`) with Win2D's `CanvasPrintDocument`, which gives the native Windows print dialog with live print preview, orientation and custom page ranges in an unpackaged app. Each page is rendered by MuPDF on a worker thread (capped at 150 DPI for preview and 300 DPI for printing), fitted and centred upright inside the printer's printable area by `PrintLayout.FitPage`. Annotations print, and dark pages don't. `Print.cpp` (GDI via `PrintDlgEx`) stays as a fallback if `PrintManager.IsSupported()` is false, and for the headless `PrintingTests`.

- Windows reports a job as submitted even if it stopped partway, so `PrintSession.Error` decides what the user is told. A page that can't be rendered is left out and the rest still print.
- The worker asks the document for each page's size, because `DocumentView.Pages` holds guesses until a long document has been measured.
- While a print runs, the status bar says which page it is at and has a **Cancel** button. The print dialog's job can't be cancelled from the app, so `PrintSession` stops after the page it is at and `Spooler.Delete` takes the job out of the printer's queue, by its name, user and time. That has to happen before the last deferral completes. The GDI fallback uses `AbortDoc`.
- After a print, Win2D has closed the `CanvasPrintDocument` by itself, and even removing an event handler from it throws. Nobody sees an exception there: the user just isn't told how the print went, and can't print again.
- Win2D draws a page after its deferral completes and crashes if the `CanvasPrintDocument` has been disposed by then. So a cancelled session disposes it only when no handler is running, at low priority.

### Starting and handing over
- One Waddle runs at a time. `Program` finds it with `AppInstance` and redirects the activation, which only carries the command line, not the folder it was typed in. A launch with a relative path therefore starts itself again with full paths.
- Files that arrive before the first window has loaded wait for `Program.Ready`.

### Presentation
`PresentationWindow` belongs to one `DocumentView`. It follows that view's `PagesChanged` (measuring and reloads), and `CloseTabAsync` closes it with the tab. End it with `End()`, not `Close()`: the garbage collector can't see references that go through native objects, so `End()` breaks each cycle. A native window holds its event handlers, and a `CanvasControl` goes on holding the last parent it had, even after `RemoveFromVisualTree`. The cursor hides after 2 seconds without a move. WinUI has no such cursor, a disposed one doesn't do it, and Win32's `ShowCursor` has no effect on WinUI, hence `BlankCursor`. To test that, the mouse must have moved over the window before, or Windows leaves the cursor of the program it was in. Wheel steps add up to a notch of 120 before the page changes, because a touchpad sends many small ones.

### Coordinates and layout
`PageLayout` positions pages in DIPs, with the same margins, gaps and zoom limits as Linux. `PageTransform` maps page space to the view and back, including rotation and the CropBox origin. Never hand-roll this maths, because the tests check the round trips.

`KeepPosition` holds a spot steady across a zoom or resize. It measures the anchor in the old viewport and places it in the new one, and mixing those up scrolls a new tab to the wrong page.

### Saving (non-obvious, don't "simplify")
Read "Saving" in `docs/linux.md` first: both MuPDF bugs there apply here, and `Document::save()` has the same answers (write a temp file, swap it in, reopen; force a full rewrite after undo or redo). A failed save forces a full rewrite too, because MuPDF already counts its changes as saved.

Windows adds a problem: it won't rename over a file that's open. So:
- **`openFile` reads the whole file into memory and closes it.** MuPDF never holds a handle, so saves can swap the file, and other programs can replace it while it's open. The cost is memory on huge PDFs. The Mac app does the same.
- `files::replace` uses `ReplaceFileW`, which keeps the target's permissions, and retries briefly because virus scanners often hold a new file for a moment. Another program holding the file open is reported as a failed save. It always passes a backup name (`.waddle-old`, deleted afterwards): without one, `ReplaceFileW` can delete the original and then fail to move the new file in.
- `adopt` opens the new file **before** dropping the old document, and refuses one without pages, which is what MuPDF makes of a half-written PDF. A failed reload or reopen leaves the open document usable.
- If a save fails, the file on disk and the open document are both unchanged, and no `.waddle-tmp` file stays behind. `AFailedSaveLeavesTheFileAndTheEditsAlone` covers this. There are two exceptions: if only the reopening failed, the file is already the new one, and if the swap ended half-way with nothing under the file's own name, the `.waddle-tmp` and `.waddle-old` copies are kept.
- The core remembers the file's size and write time from the last open, reload or save. If they differ, `ChangedOnDisk` is true and `DocumentTab.SaveAsync` asks whether to overwrite, save as a new file or cancel. A deleted file doesn't count as changed, and saving writes it again from the copy in memory.
- The user can keep annotating while a save runs. `DocumentTab` counts edits, so one made meanwhile leaves the tab marked as unsaved.
- Saves keep encrypted files encrypted, with the remembered password reopening them.

### Reloading
`DocumentTab.OnFileChangedAsync` is the one place that replaces an open document's contents.
- It waits, trying again every 400 ms, while a text box, a drag, a dialog or a menu is open, because those point into the pages as they are.
- The tab ignores the pointer while the file is read. An annotation made then would be lost.
- `DocumentView.DocumentReloaded` clears the selections and lays out the new pages around the same spot. Then the search runs again and `SetLabels` rebuilds the sidebar.
- The sidebar's annotation list is read in the background, so a row's index can be out of date. `Sidebar.CurrentIndex` finds the annotation by its contents before anything is done to it.

### Updates
The shared behaviour is in [shared-spec.md](shared-spec.md). Pure logic is in `engine/Updates.cs`, so the tests reach it. `app/Updater.cs` drives it.

- **Feed:** `UpdateClient` sends no cookies. `WADDLE_UPDATE_FEED` points it at another URL for trying it by hand, and a `file://` feed works, with `file://` asset URLs. Plain `http` and `file` are refused unless the feed was overridden. `UpdateFeed` parses the JSON and turns the notes into plain text (WinUI has no Markdown view). `ReleaseVersion` accepts only MAJOR.MINOR.PATCH.
- **When:** `RunAutomaticChecksAsync` starts from `App.OnLaunched` (not in `--new-window` runs). It runs 5 seconds after launch, then every hour. The settings are `CheckForUpdates` (**Edit → Preferences… → Check for updates automatically**), `LastUpdateCheck` and `SkippedVersion`. The prompt also waits while a `Dialogs` dialog is open (`App.CanPromptNow`). Then the check time isn't recorded, so the next hourly run asks again.
- **The prompt:** a copy without `unins000.exe` next to `Waddle.exe` came from the zip or `install.ps1`. It gets **Open Download Page** instead (only an `https` page from the feed, else the releases page), with the line "This copy wasn't installed with the Windows installer, so it can't update itself."
- **Install:** download `Waddle-<v>-windows-x64-setup.exe` to `%TEMP%\waddle-update-*`, with a progress dialog and Cancel. Then check the asset's `size` and the SHA-256 from the release's `SHA256SUMS`. Any failure deletes the download. Next, `App.PrepareToQuitAsync` runs the usual Save/Discard/Cancel prompt in every window. Cancel there deletes the download and keeps Waddle running. Otherwise it saves the session (every window's tabs, the current window's first), and `UpdateInstall.StartHelper` starts the helper. Then every window closes.
- **The helper** is Windows PowerShell from System32, started hidden with the script as `-EncodedCommand`, so paths never pass through command-line quoting. Inside the script they're single-quoted (`QuotePowerShell` doubles `'` and the typographic quotes PowerShell also accepts). It waits for every `Waddle` process with this one's id or this `Waddle.exe` path, then runs the installer with `/SILENT /SUPPRESSMSGBOXES /NORESTART` and waits for it. It deletes the download and starts `Waddle.exe` again with `--restore-session`, which brings the tabs back even if that's off in Preferences. An old version's helper starts the new version, so later versions must keep accepting it. It relaunches even if the install failed. Then it shows a message with the installer's exit code or the reason it couldn't start. That comes last, so an open message can't keep Waddle closed, and only once Waddle's window is up, which would otherwise cover it. Every code but 0 counts, including 5: that's Cancel, but also what Setup ends with when a file is in use and `/SUPPRESSMSGBOXES` answers for the user. `waddle.iss` keeps `CloseApplications=no` and `skipifsilent` on its `[Run]` entry for this, so interactive installs are unchanged.

### UI conventions
- Every command is a menu item in `BuildMenus`, so its shortcut works everywhere. Tool letters (S H U K N T P E) are handled in `DocumentView.OnKeyDown`, not as accelerators, so they can't swallow typing in the find bar. Keys typed into the page's text box bubble up to that handler too, so it does nothing while a box is open. It also leaves every key pressed with Alt, Ctrl or Win alone, because menu shortcuts only run for keys nothing handled.
- The tab title prefix `• ` means unsaved changes. Closing a tab or window and quitting prompt Save/Discard/Cancel (`DocumentTab.MaybeSaveAsync`), which commits a text box still being typed first. It asks one question at a time: closing something else unsaved while the prompt is open does nothing.
- `Window.Close()` skips `AppWindow.Closing`, so it closes without a prompt and without saving the session. File → Quit goes through `App.QuitAsync`, which prompts in every window first, like the updater.
- Show dialogs through `Dialogs`, because WinUI throws on a second `ContentDialog` while one is open.
- `JumpToPage` and `JumpToLocation` are for jumps the user may want to come back from. `GoToPage` and `GoToLocation` don't touch the history.
- The colour button opens a flyout with basic colours and **More colours…** for the picker. The picker opens once the flyout has closed: before that, closing it would give the focus to the text box behind the picker.
- Annotation tools are disabled for non-PDF formats, which open read-only.
- Only the last window to close saves the session, or quitting, with every window's tabs. `--new-window` instances never do.

- The sidebar's width is one setting for every tab. The main window's place is stored on closing, without the size it has while maximized or full screen. `MainWindow.RestorePlacement` moves the window first and resizes it after, because Windows changes the size on the way to a display with another scale.

### WinUI pitfalls
Each of these has already cost time here:
- **`TabView` needs an explicit `VerticalAlignment="Stretch"`,** and a `TabViewItem` needs `HorizontalContentAlignment` and `VerticalContentAlignment` set to `Stretch`, or its content collapses. That stretch also moves a plain string header, so headers are `TextBlock`s with `VerticalAlignment="Center"`. They need `AutomationProperties.SetName`, or screen readers get nothing.
- **Don't use `dotnet publish`.** It drops `Waddle.pri` and the `.xbf` files, so the app dies on launch with `0xC000027B`. `build.ps1` copies the build output instead.
- **`SelectorBarItem.IsSelected` is stale inside `SelectionChanged`.** Compare `SelectorBar.SelectedItem`.
- The XAML compiler generates setters for the public properties of types used in XAML, which fails on `readonly record struct`s such as `PageBounds`. Keep those `internal` on XAML-facing classes.
- Some names clash with WinUI types, such as `ZoomMode` and `Rotation`. Use an alias or another name.
- WinUI ignores mouse messages posted to its window, so tests can't click that way. Key messages do work.
- **Mark pointer presses on the page as handled.** Otherwise a `ScrollViewer` around the view takes the keyboard focus when the button is released, and tool letters stop working.
- **Typed keys bubble out of a `TextBox`,** letters included, to every parent's `KeyDown`. A multi-line `TextBox` also keeps Enter from its own `KeyDown`, so use `PreviewKeyDown` for shortcuts on one.
- **A `TextBox`'s `TextChanged` can come late,** so that the last letter typed stays unseen. `TextChanging` comes at once, but the text mustn't be changed during it.
- **`LostFocus` arrives after the element has gone,** so a handler must check that it still applies to the current box.
- `TextBox` uses `\r` for line breaks. `PdfDocument` converts them to `\n` before storing.

---

## Testing

- CI (`.github/workflows/ci.yml`) runs `test.ps1` and `build.ps1` on the `windows-2025-vs2026` runner on every push that affects it. It tests MuPDF without link-time code generation, which saves about a minute a run; the Release workflow ships the optimised build. A green run doesn't replace checking the UI or the install step.
- `windows\scripts\test.ps1` covers opening PDF, EPUB, CBZ and FB2 files, encrypted files, paths outside the system code page, broken files, rendering, parallel renders, closing during a render, the render queue, selection (also across pages, in files with scrambled text or columns, on tiny pages and on upright or sideways scans), formatted text boxes and editing them, pen smoothing, search, links, outline, every annotation type, undo and redo, save, Save As, failed saves, reload, settings, layout and coordinates.
- **Add a test** when you change the core, the engine or the layout. Generate PDFs with `TestPdf`, and never write to the user's documents.
- **Update tests never use the network.** `UpdateTests.cs` feeds JSON strings or local files, and serves downloads through `StubHandler`. Pass a feed to `UpdateClient` explicitly, so `WADDLE_UPDATE_FEED` on the machine can't change a test.
- **To try the update flow by hand,** write a `latest.json` shaped like GitHub's feed with a higher `tag_name`. Point its assets at local `file://` copies of a setup and a matching `SHA256SUMS`. Then run with `WADDLE_UPDATE_FEED=file:///C:/path/latest.json` and `WADDLE_CONFIG_DIR` set. The real install only happens from an installed copy (with `unins000.exe`). A build folder shows **Open Download Page**.
- The tests don't reach `app/`. To check the UI, run the app against a throwaway copy of a PDF, with `WADDLE_CONFIG_DIR` set and `--new-window`:
  - UI Automation drives menus, buttons and dialogs without taking over the keyboard or mouse.
  - A **Debug** build with `WADDLE_TEST_PIPE` set accepts pointer input over a named pipe, for the newest window. See `TestDriver.cs`. It isn't in Release builds.
  - Windows' synthetic pointer devices (`CreateSyntheticPointerDevice`, `InjectSyntheticPointerInput`) send real pen strokes with pressure to a spot of the screen, without moving the mouse. Keep the app's window on top meanwhile.
  - Capture **the app's window only**, with `PrintWindow` and the `PW_RENDERFULLCONTENT` flag. Never use `CopyFromScreen`: it captures whatever is on the user's screen.
- **Tests must only print to `Microsoft Print to PDF`,** with an output path, so nothing reaches a real printer. Without that printer they are skipped. To check the print dialog, close it again, or press Print only after reading back that the printer is `Microsoft Print to PDF` (UI Automation id `printerSelector`; `PrintButton` and `CloseButton` are the buttons). On Windows 11 it runs in its own `ApplicationFrameWindow` titled `<file name> - Print` (hosted by `PrintDialog.exe`), so looking for it inside Waddle finds nothing. Check the print queue is empty afterwards.
- **Don't test the clipboard** on a PC that is in use: it is the user's.
- **To test typing,** post `WM_KEYDOWN` and `WM_KEYUP` to the `InputSiteWindowClass` child window. Windows makes the character, so don't post `WM_CHAR` too. The driver's `ctrl` command holds Ctrl for that thread, and `state` reports the focus, tool, typed text and annotations.
- **To check that an edit doesn't flicker,** the driver's `then` command saves the view right after another command, before anything new has rendered. Compare that with `save` once `idle` says so. `draws` tells how much was redrawn.
- The driver can also measure scrolling: `glide` starts one, and `frames` gives the longest frame. A display refresh is about 7 to 17 ms, so frames should stay near that.
- Check these by hand when relevant, because the driver skips the real pointer events: a real mouse and keyboard, focus after a real click, Ctrl/Win+wheel zoom, touch, drag and drop, the file pickers, opening from Explorer, presentation keys, and moving the window between monitors with different scales.

## Definition of done for a change

1. `windows\scripts\test.ps1` passes, with no new warnings. C# warnings are errors. The two link-time warnings from MuPDF's own code (`C4702`, `C4723`) are known.
2. `windows\scripts\install.ps1` succeeded.
3. A UI change was checked in the running app, against a throwaway file.
4. If users will notice the change, add an entry under [Unreleased] in `CHANGELOG.md`. Don't bump the version: that happens only at release time ([releasing.md](releasing.md)).

---

## Visual C++ runtime

`waddle_core.dll` needs the Visual C++ runtime (`MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`). `package.ps1` copies it into the release zip and installer, but `install.ps1` doesn't, so a local install only works on a PC that already has it. `package.ps1` also copies the Microsoft components' license files into `licenses\microsoft\`, from the package versions listed in `app\obj\project.assets.json` (see [licensing.md](licensing.md)).
