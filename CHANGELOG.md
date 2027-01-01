# Changelog

All notable changes to Waddle are listed here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). All three apps share one version: see [docs/releasing.md](docs/releasing.md) for when each number is bumped.

## [Unreleased]

## [0.3.1] - 2027-01-02

### Fixed

- macOS: widened the toolbar text-box font, size, and formatting controls so font sizes like `12` or `96` aren't clipped.

## [0.3.0] - 2027-01-02

### Added

- Text boxes have handles to resize them and a frame to move them, while you type or when they're selected.
- The toolbar shows the font, colour and size of the text box you're typing in or have selected, and changes it right away. Helvetica, Times and Courier are available, and sizes go up to 96 pt.
- Bold, italic, underlined text, and bulleted and numbered lists in text boxes. Their buttons are in the toolbar while a text box is open or selected, and `Ctrl+B`/`⌘B`, `Ctrl+I`/`⌘I` and `Ctrl+U`/`⌘U` work while you type.
- Click a highlight, underline or strike-out to remove it or change its color, with the tool that made it or in Select mode.
- Select text in Select mode and right-click to highlight, underline or strike it out.
- Windows: the colour button offers black, red, blue, green, yellow and orange in one click. **More colours…** opens the full picker.
- Windows: set how far the mouse wheel scrolls with **Mouse wheel speed** in **Edit → Preferences**, from 25% to 300%.
- Windows: drag the edge of the sidebar to resize it. A double click gives it its usual width.
- Windows: the window comes back where it was, with its size.
- Windows: the status bar shows how far a print is, with a button to cancel it.
- Windows: the mouse cursor hides during a presentation while the mouse isn't moving.
- Select, copy, highlight, underline and strike out text across pages in one drag. Undo removes all the marks from that drag together.
- Scanned pages can be highlighted, underlined and struck out. Waddle finds the lines in the picture. Their text still can't be copied or searched.
- That also works on scans that are turned by 90° on the page.
- macOS: Waddle asks before opening links that aren't web or mail addresses.
- macOS: reopen the previous tabs and active tab when starting without files (can be turned off in Settings ▸ General).
- macOS: a Hand (pan) tool in the toolbar and Tools menu, plus middle-mouse drag panning.
- macOS: set how far the mouse wheel scrolls with **Mouse wheel speed** in **Settings ▸ General**, from 25% to 300% (trackpad scrolling is unchanged).

### Changed

- Windows: text under a highlight, underline or strike-out can be selected by dragging over it. To move the mark itself, click it first.
- Windows: with the highlight, underline and strike-out tools, a double click marks the word and a triple click the line.
- Clicking an existing text box with the text box tool edits it in place instead of making a new one. Double-clicking one in Select mode does too.
- Text looks the same while you type as it does on the page afterwards, and the box grows with it, so no text is cut off.
- An open text box stays open when you switch to another window, and a click beside it finishes it without starting a new one.
- Linux, Windows: in a narrow window, the toolbar hides buttons that are also in the menus while a text box is open, so that the text controls stay in view.
- Drawing is smooth. The page no longer blurs for a moment after each pen stroke, highlight, underline or strike-out.
- Linux, macOS: a page's thumbnail no longer blinks when something is drawn on it.
- Pen lines are rounder and steadier, and a line keeps its shape when you lift the pen.
- While you drag over text to highlight, underline or strike it out, it already looks the way it will when you let go.

### Fixed

- In many PDFs, highlighting or selecting a few words took text from all over the page, because the file stores its text in another order than it shows it. Now you get the text you drag over, in columns and tables too.
- A highlight no longer covers the lines around it, or shrinks to a thin line, in PDFs whose fonts state a wrong height. Very small text is no longer skipped.
- Windows: after printing, Waddle says again whether it worked and which pages failed, and you can print another time without restarting it.
- Linux, Windows: searching or selecting text no longer crashes in some PDFs that store replacement text for what they draw, as LaTeX can.
- Windows: search matches, selections and frames sit exactly on the page at every zoom, instead of up to half a pixel beside it.
- Linux: the outline stays as you opened it when a file changes on disk.
- The sidebar and the Markdown export show the text that is really under a highlight.
- macOS: each document now keeps its own print setup instead of sharing one until Page Setup is used.
- macOS: multi-line text boxes no longer show a stray character at line ends when opened on Linux, Windows or in MuPDF.
- macOS: saving a password-protected 256-bit encrypted PDF now keeps 256-bit encryption, both passwords and its restrictions, without showing a warning.

## [0.2.3] - 2026-12-26

### Fixed

- Windows: pages render at full speed again. 0.2.2 shipped with a slower build of the PDF engine.

## [0.2.2] - 2026-12-26

### Fixed

- macOS: searching for something very common, such as a single letter, no longer freezes the window.
- macOS: when a file changes on disk while you're searching it, Next Match no longer steps through the old version, and the old version's memory is freed.
- Linux: resizing the window or sidebar and pinch-zooming use far less CPU and memory, and the page sharpens sooner afterwards.
- Linux: saving no longer renders the open pages and thumbnails again.
- Windows: closing a tab frees the memory its pages used, up to about 430 MB.
- Linux, Windows: if another program changed a PDF since you opened it, saving asks whether to overwrite it, save as a new file or cancel. Before, the newer version was replaced without a word.
- Linux: saving no longer damages a PDF that another program rewrote while it was open.
- Linux, Windows: saving again after a failed save, for example on a full disk, no longer writes a broken PDF.
- Linux: Save as PDF replaces an existing file only once the new one is complete, so cancelling or running out of space keeps the old file. You can also save over the PDF you have open.
- Linux: saving no longer scrolls the view back to the top of the page.
- Linux: a failed annotation export or deletion now says so.
- Linux: a printer that ignores the chosen orientation no longer cuts off the side of the page.
- macOS: text in a sticky note that is still open is now saved when you save, close or quit.
- macOS: opening a second sticky note right after typing in another no longer loses text.
- macOS: closing or quitting now warns before saving a PDF with signature fields, as Save already did.
- macOS: a page whose printed page number is empty now shows its position in the file instead.
- macOS: if an update can't start installing after Waddle quits, the next launch says so and offers the download page.
- Windows: Ctrl+Q and File → Quit ask about unsaved annotations and remember your open tabs, like closing the window does.
- Windows: annotations made while a save is running are no longer treated as saved.
- Windows: a save that is interrupted while replacing the file can no longer lose the PDF.
- Windows: no more crashes when you press Escape while selecting text, use Find Next after a file reloads with fewer pages, or open a PDF with very tall pages.
- Windows: a PDF that's still being written no longer breaks its open tab.
- Windows: in documents over 300 pages with mixed page sizes, thumbnails, presentations and printing use each page's own size.
- Windows: a page whose annotations can't be read no longer hides those on later pages.
- Windows: Waddle says so when it can't save its settings, open a link or install an update. A damaged settings file is kept as `settings.json.damaged`.
- Linux, Windows: when a file changes on disk, the reload waits until you finish typing, drawing or using a menu, and keeps your place.
- Whole-word search accepts a space before or after the word.
- Linux, macOS: the update check no longer sends your language.
- Save As gives the new file your bookmarks.
- Linux: Waddle also reloads a file that changes right after you saved it. If the changed file can't be read, the version you had open stays open.
- Linux: cancelling a print no longer prints the pages finished so far, and a double click on Print no longer prints twice.
- Linux: printing starts with the printer's own paper size, keeps the chosen orientation on printers with wide margins, and no longer cuts off pages on wide paper such as Ledger.
- Linux: "Pages" and "Page Set" in the system print dialog print the right pages, also in reverse order.
- Linux: the print dialog counts sheets for copies and two-sided printing, turns one page per wheel step, and says when a page can't be rendered. Save as PDF says where it saved.
- Linux: `Ctrl++` zooms in, and the zoom box uses the number you type (20 no longer becomes 200%).
- Linux: dark pages, annotation color and pen width change in every open window.
- Linux: opening a file from the file manager brings its window forward if it's already open. It also works while Waddle asks for a password at startup, or when the name contains a line break.
- Linux: leaving full screen returns to a maximized window, and restored tabs select the right one when a file is missing.
- Linux: file names with `&` show correctly in tabs and Open Recent, which shows the full path as a tooltip.
- Linux: Show Sidebar matches the sidebar restored with a file, and Preferences keeps a presentation monitor that isn't connected.
- Linux: a presentation no longer shows a blank page when the file gets shorter, and forgets a typed page number once you move on.
- Linux: Check for Updates answers even while an automatic check runs, quitting during a download leaves no partial file, and updating from a `--new-window` window reopens its files.
- Linux: the `.rpm` and `.deb` include the license files.
- Linux: a PDF with damaged page labels no longer crashes Waddle.
- Linux: Match Case and Whole Words find phrases that run over a line break, and Hebrew and Arabic matches are highlighted in full.
- Linux: Select All Text on Page includes every column.
- Linux: links work with the Hand tool, and links, outline entries and annotations open at the right place on rotated pages too.
- Linux: Home, End, Go to Page and a click on the current thumbnail work when you're already on that page.
- Linux: a page that can't be displayed no longer keeps the processor busy.
- Linux: thumbnails are no longer cut off, and the current page stays marked after saving or undoing.
- Linux: right-clicking in a text box opens its menu, clicking another field moves you there, and changing the color or size keeps the font.
- Linux: triple-clicking with a markup tool marks the line once, and a second mouse button no longer interrupts a drawing.
- Linux: the sidebar no longer deletes the wrong annotation when you click quickly, and its page names match the printed page numbers.
- Linux: an annotation export that runs out of space keeps the old file.
- macOS: saving a password-protected PDF keeps both of its passwords and its restrictions. For 256-bit files, where macOS can't do that, Waddle warns first.
- macOS: printing a password-protected PDF while the view is rotated no longer prints blank pages.
- macOS: printing uses the scale from Page Setup and accepts fractions such as 87.5%.
- macOS: changing a text box's font size no longer shifts its color, undo brings back its font, and boxes grow to fit edited text.
- macOS: making a thin pen stroke wider no longer cuts off its edges.
- macOS: pressing Esc or a tool key while moving or erasing annotations no longer loses the undo step.
- macOS: the annotation list and Markdown export quote only the marked words of multi-line highlights made on Linux or Windows.
- macOS: a file that changes on disk keeps your page and zoom even with "Reopen files where you left off" off, and no longer discards text you're typing.
- macOS: installing an update reopens your tabs and waits for open dialogs, and Cancel no longer marks other documents as saved.
- macOS: closing a tab right after changing pages no longer crashes Waddle, nor does a PDF with an extremely deep table of contents.
- macOS: `⌘X` works in text boxes, notes and search.
- macOS: presentations accept Arabic digits, forget a stray digit and center the page when scroll bars are always shown.
- macOS: bookmarks past the end of a shortened PDF survive removing another one.
- Windows: if settings can't be read when Waddle starts, for example because a backup tool has them open, they are no longer replaced by empty ones. A `--new-window` copy no longer overwrites the main window's settings.
- Windows: a PDF that was deleted or renamed while open can be saved again, and saving says when another program has the file locked.
- Windows: a print that stops partway says so and prints every page it can, and closing the print dialog during the preview no longer crashes Waddle.
- Windows: opening several files while Waddle is starting opens all of them, also with relative paths.
- Windows: dropping something that isn't a file on disk no longer crashes Waddle.
- Windows: a presentation follows changes to its file, ends when its tab closes, and a touchpad swipe turns one page at a time.
- Windows: closing a tab in the background keeps the one you're reading, and restored tabs select the right one when a file is missing.
- Windows: search finds every match on pages with more than 512, and deeply nested outlines show up in the sidebar.
- Windows: a PDF with damaged page labels, or a text box with an absurd font size, no longer crashes Waddle.
- Windows: changing the color or size of a text box keeps its font, and a color picked for one tool no longer ends up on another.
- Windows: installing an update reopens your tabs even if that's off in Preferences, and Cancel always stops the download.
- Windows: the installer and uninstaller ask you to quit Waddle first, and Waddle appears under "Open with" for all its file types.
- Windows: `Shift+F3` in the find bar finds the previous match. Before, it changed the case of the typed word.
- Windows: a file that another program changes right after you saved it is reloaded.
- Windows: the downloads include Leptonica's license.
- Windows: a reload updates the printed page numbers, and no longer crashes or leaves old selections behind.
- Windows: reopening a file with short pages, such as slides, no longer moves ahead each time, and tabs you never looked at keep their page.
- Windows: `Alt+Left` and `Alt+Right` go back and forward, and tool letters work after clicking a page.
- Windows: tapping with a finger follows links and uses the selected tool.
- Windows: links to other PDFs open in a tab at the right page.
- Windows: copied text stays on the clipboard after Waddle quits.
- Windows: a slightly shaky click no longer moves an annotation.
- Windows: deleting from the Notes list right after another change no longer deletes the wrong annotation.
- Windows: big zoomed pages no longer flash blank after an edit, and rendering no longer runs forever at high zoom.
- Windows: the find bar searches again after you reopen it.
- Windows: Save As updates Open Recent at once.
- Windows: choosing Save while a save is running now closes the tab.

## [0.2.1] - 2026-12-24

### Added

- Waddle tells you when a new version is available and can install it and restart, so you don't have to download it again yourself. It works from the Windows installer, the macOS app and the Linux AppImage, checks GitHub once a day, and can be turned off in Preferences. **Check for Updates…** checks right away.
- Every download includes Waddle's license, the licenses of the components it bundles, and links to the exact source code. Releases also carry MuPDF's source.
- Linux: smooth scrolling. The mouse wheel and the arrow, Page Up/Down and Space keys ease into motion and glide to a stop. Scrolling also paints less per frame and renders further ahead in the direction you're going.

### Changed

- Linux wheel scrolling now moves 160 logical pixels per notch with the default three-line setting. Each notch moves the same distance regardless of how fast you turn the wheel. Adjust **Mouse wheel speed** in **Edit → Preferences** from 25% to 300%.
- macOS: the app no longer runs in Apple's App Sandbox, so it can replace itself when updating. Your settings are moved over the first time the new version starts.

### Fixed

- Linux waits for active page renders when quitting to prevent a crash if a page was still rendering.
- Linux wheel scrolling now follows Wayland frame callbacks, carries speed between notches and stops promptly at the end of a roll. On scaled displays the view moves in physical pixel increments and avoids copying an entire page every frame.

## [0.2.0] - 2026-12-17

The first public release.

### Added

- Windows: the native app (C#, WinUI 3 and a C++ core around MuPDF), with the full feature set.
- Printing with live preview in the print dialog, with page ranges, orientation and scaling.
- Linux: a new print dialog that opens instantly, finds printers in the background, and adds Save as PDF, margins, scaling and grayscale.
- Zoom with Super or ⌘ plus the scroll wheel, as well as Ctrl.
- Downloads on GitHub Releases: a Windows installer and portable zip, a macOS disk image for Apple silicon, and a Linux AppImage.

### Fixed

- macOS: printing from the sandboxed app.
- macOS: a crash when opening scanned or flat PDFs.
- macOS: rotated thumbnails in the sidebar.
- Linux: several save and reload bugs.
