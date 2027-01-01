# TODO

Differences between the apps are listed in [docs/shared-spec.md](docs/shared-spec.md#open-parity-gaps).

## macOS

- Saving a 256-bit encrypted PDF that needs a password keeps only the typed password and 128-bit encryption (after a warning).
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
- A setting for the scroll speed of the mouse wheel, as on Linux (25 to 300%).

## Linux

Nothing open.

## Windows

Nothing open.
