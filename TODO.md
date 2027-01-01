# TODO

Differences between the apps are listed in [docs/shared-spec.md](docs/shared-spec.md#open-parity-gaps).

## macOS

- Saving a 256-bit encrypted PDF that needs a password keeps only the typed password and 128-bit encryption (after a warning).
- Multi-line text boxes show a stray character at line ends in MuPDF.
- Documents share one print setup until Page Setup is used.
- Check on a real install that App Management lets an update replace the app.
- Check on a real upgrade from 0.2.0 that Open Recent still opens the files it lists.
- Text boxes as on Linux (see [Text boxes](docs/shared-spec.md#text-boxes)). Clicking one with the text box tool already edits it in place. Still missing:
  - Eight resize handles on the open or selected box, never smaller than its text.
  - Moving the box while it's open, by its frame and a tab above it, and dragging a closed one with the text box tool.
  - Font, size and colour of the open or selected box in the toolbar, without closing the box. A change also becomes the default for new boxes.
  - Times and Courier besides Helvetica (`/TiRo` and `/Cour` in `/DA`), and keeping the font of boxes made on Linux.
  - Bold, italic, underline, bulleted and numbered lists, with toolbar buttons that only show while a box is open or selected, and `⌘B`, `⌘I`, `⌘U`. They go in `/RC` and `/DS` as the spec says (`RichText` on Linux reads and writes them). Until then, check that changing a formatted box from Linux doesn't leave an old `/RC` behind, and that one that is only moved keeps it.
  - One undo step for everything changed while the box was open.
  - Keeping the box open during a zoom, when another window comes to the front, and letting a click beside it only finish it.
- Marking text as on Linux (see [Marking text](docs/shared-spec.md#marking-text)):
  - Check PDFs that store their text in another order than they show it, two columns, and fonts with a wrong height. PDFKit chooses the text and the height of the marks there. If it gets them wrong, choose by position, as `PageText` does on Linux.
  - The selection in the tool's colour while dragging. PDFKit shows it in the system's selection colour.
  - Marking lines on scanned pages (`PageText` finds them on Linux). Check first whether macOS's own text recognition already makes them selectable.
  - **Highlight**, **Underline** and **Strike Out** in the context menu of text selected with the select tool. `pageMenu` in `WaddlePDFView` is the place, and `commitMarkup` already marks the current selection.
  - A click on a highlight, underline or strike-out opens a bar with colours and Remove, with their tools too. Now that takes the select tool and Delete.
- Smooth drawing as on Linux (see [Pen](docs/shared-spec.md#pen)):
  - The same smoothing (`StrokeSmoother` on Linux) in place of `AnnotationFactory.smooth`, which averages three points, so it does little for a slow mouse and leaves corners in fast strokes.
  - The smoothed line while drawing. `OverlayView` shows the raw points, so the line changes shape when the pen is lifted.
  - Redrawing only around the pen: `OverlayView` redraws all of itself for every point.
  - Check whether the page or its thumbnail flickers when a stroke or markup is added. If PDFKit redraws late, keep the finished stroke in the overlay until it has.

## Linux

- A reload collapses outline entries that were expanded.
- Text boxes, check by hand: typing with an input method, and the color dialog and font list on Wayland while a box is open.
- In a window narrower than about 920 px, the last text box controls still end up in the toolbar's » menu.
- Text boxes without formatting: the editor also breaks lines after hyphens, while MuPDF breaks only at spaces.
- MuPDF 1.26 crashes (in `flush_actualtext`) when it reads the text of `shaper-demo.pdf` from TeX Live's luaotfload, so searching or selecting there would end the app. The cause isn't known yet. Report it, and check newer versions.
- Marking text: a selection still ends at the page's edge, and scans turned by 90° inside the page aren't recognised.
- Check by hand: drawing with a real stylus, smooth scrolling on Wayland, printing to a real printer, cancelling a print, Pages in the system print dialog, leaving full screen from a maximized window, and the prompt for a file changed on disk.

## Windows

- Check on a Windows PC: the print dialog's preview, cancelling during it, a print and one that fails partway, which changed and can't run in CI. Then `install.ps1`, and dropping a mail attachment or a zip entry on the window.
- Text boxes as on Linux (see [Text boxes](docs/shared-spec.md#text-boxes)):
  - Clicking an existing box with the text box tool opens it in place, with the caret there, instead of making a new one. Double-clicking one with the select tool does too, and the "Edit text box" dialog goes away. The page must not draw the box meanwhile (`Document::hideAnnot` on Linux).
  - Eight resize handles on the open or selected box, never smaller than its text (`RichText::size` on Linux measures it).
  - Moving the box while it's open, by its frame and a tab above it, and dragging a closed one with the text box tool.
  - Font, size and colour of the open or selected box in the toolbar, without closing the box. A change also becomes the default for new boxes.
  - Times and Courier besides Helvetica (`TiRo` and `Cour` in `/DA`), and sizes up to 96 pt.
  - Bold, italic, underline, bulleted and numbered lists, with toolbar buttons that only show while a box is open or selected, and `Ctrl+B`, `Ctrl+I`, `Ctrl+U` while typing. They go in `/RC` and `/DS` as the spec says (`RichText` on Linux reads, writes and measures them). Until then, changing the text, color or size of a formatted box from Linux removes its formatting, because MuPDF's setters delete `/RC`. After an undo, MuPDF's font cache must be cleared (`forgetEmbeddedFonts` on Linux), or the next formatted box is garbled.
  - One undo step for everything changed while the box was open. Removing all the text deletes the box.
  - Text that looks the same while typing as on the page, in a box that grows with it. A click beside the box only finishes it.
- Marking text as on Linux (see [Marking text](docs/shared-spec.md#marking-text)):
  - Selecting by position. `Document.cpp` uses the same MuPDF functions that were broken on Linux (`fz_highlight_selection`, `fz_copy_selection`, `fz_snap_selection`): in many PDFs they take text from all over the page. `src/mupdf/PageText.cpp` replaces them there and needs only MuPDF and a few Qt types. `markupText` has the same problem.
  - The final look of the mark while dragging.
  - Marking lines on scanned pages (also `PageText`).
  - **Highlight**, **Underline** and **Strike Out** in the context menu of text selected with the select tool (`DocumentView::markSelection` on Linux).
  - A click on a highlight, underline or strike-out opens a bar with colours and Remove (`MarkupBar` on Linux), with their tools too.
- MuPDF 1.26 crashes (in `flush_actualtext`) when it reads the text of `shaper-demo.pdf` from TeX Live's luaotfload, so searching or selecting there would end the app. The cause isn't known yet. Report it, and check newer versions.
- Smooth drawing as on Linux (see [Pen](docs/shared-spec.md#pen)):
  - After a stroke or markup, keep showing the last sharp image of the page and draw the new annotation on top until the new image is ready (`RenderQueue::newest` and `AnnotationController::paintRecent` on Linux). The same for page tiles and thumbnails.
  - Keep the page's contents apart from its annotations (`Document::displayList` and `annotationList` on Linux), so that an edit or an undo doesn't read the whole page again.
  - The same smoothing (`StrokeSmoother` on Linux) in place of `InkSmoothing.Smooth`, which only averages neighbouring points.
  - The smoothed line while drawing. `DrawLiveStroke` shows the raw points, so the line changes shape when the pen is lifted.
  - Redrawing less while drawing: every pen move redraws the whole canvas.
- Polish: a resizable sidebar, remembering the window size, hiding the cursor during presentations, and a way to cancel a print.
