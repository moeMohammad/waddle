# Waddle shared spec

Waddle is one product built as separate native apps that share no code. This file is what keeps them the same: the features, the file format and the behaviour every app must follow. A new app must meet this spec. Features can differ between apps, as the table below records (see "Adding a feature" in [AGENTS.md](../AGENTS.md)), but the file format must not.

## Identity

| Item | Value |
|---|---|
| Name | Waddle |
| App ID | `io.github.moeMohammad.Waddle` |
| Master logo | `logo.svg`, copied to `data/icons/hicolor/scalable/apps/`. `macos/scripts/make-icons.sh` makes the Mac icon from it. `windows/app/Assets/waddle.ico` is packed from the PNGs in `data/icons` |

## Features

**Status:** Yes, No, or a short note where an app does it differently. 

| Feature | Linux | macOS | Windows |
|---|---|---|---|
| Tabs; opening a file adds a tab to the running app | Yes | Yes | Yes |
| Sharp rendering on every display, including mixed scales | Yes | Yes | Yes |
| Continuous scroll, one or two pages | Yes | Yes | Yes |
| Fit width, fit page, actual size, zoom | Yes | Yes | Yes |
| Rotate view | Yes | Yes | Yes |
| Dark pages | Yes | Yes | Yes |
| Sidebar: thumbnails, outline, bookmarks, annotations | Yes | Yes | Yes |
| Printed page numbers | Yes | Yes | Yes |
| Links | Yes | Yes | Yes |
| Ask before opening links that aren't web or mail addresses | Yes | No | Yes |
| Back and forward after jumps | Yes | Yes | Yes |
| Bookmarks per file | Yes | Yes | Yes |
| Go to page | Yes | Yes | Yes |
| Select and copy text | Yes | Yes | Yes |
| Search with all matches highlighted, match case, whole words | Yes | Yes | Yes |
| Highlight, underline, strike-out | Yes | Yes | Yes |
| Select and mark what is dragged over, whatever order the file stores it in (see [Marking text](#marking-text)) | Yes | PDFKit decides | Yes |
| Select and mark text across pages | Yes | PDFKit decides | No, one page at a time |
| Mark text on scanned pages | Yes | No | Yes, except scans turned by 90° |
| Highlight, underline or strike out selected text from its context menu | Yes | No | Yes |
| Click a highlight to remove it or change its colour | Yes | No, with Delete or the context menu | Yes |
| Sticky notes, text boxes | Yes | Yes | Yes |
| Pen with stylus pressure, eraser | Yes | Yes | Yes |
| Pen line smoothed while drawing, no page flicker after a stroke (see [Pen](#pen)) | Yes | No | Yes |
| Select, move and delete annotations | Yes | Yes | Yes |
| Change colour, line width or font size of an existing annotation | Yes | Yes | Yes |
| Edit an existing text box in place, by clicking it with the text box tool | Yes | Yes | Yes |
| Resize a text box with handles, and move it while typing | Yes | No, moving only, with the select tool | Yes |
| Font, size and colour of the open text box in the toolbar | Yes | No | Yes |
| Basic colours one click away from the toolbar, besides the full picker | Yes for text boxes; a clicked mark has them next to it | No | Yes |
| Text box font: Helvetica, Times or Courier | Yes | No, always Helvetica | Yes |
| Bold, italic, underline, bulleted and numbered lists in text boxes | Yes | No | Yes |
| Undo and redo for annotations | Yes | Yes | Yes |
| Export annotations to Markdown | Yes | Yes | Yes |
| Save, Save As, unsaved-changes prompts | Yes | Yes | Yes |
| Encrypted PDFs | Yes | Yes | Yes |
| Reload when the file changes on disk | Yes | Yes | Yes |
| Remember page, zoom and rotation per file | Yes | Yes | Yes |
| Reopen closed tab, recent files | Yes | Yes | Yes |
| Restore the open tabs on launch | Yes | No Waddle code for it; macOS may restore windows itself | Yes |
| Presentation mode on a chosen display | Yes | Yes | Yes |
| Hand (pan) tool | Yes | No | Yes |
| Smooth wheel and key scrolling | Yes, with a fixed distance per notch and direct touchpad scrolling | Yes | Yes |
| Mouse wheel speed in the preferences, 25 to 300% | Yes | No | Yes |
| Print | Yes | Yes | Yes |
| Print preview | Yes (in Print dialog) | Yes (in Print sheet) | Yes (in Print dialog) |
| EPUB, XPS, CBZ and FB2, read-only | Yes | No, PDF only | Yes |
| Update check, then install and restart from inside the app | Yes (AppImage) | Yes | Yes (installer) |

Non-goals in every app: editing a PDF's existing text or images, filling forms, and adding digital signatures.

### Open parity gaps

These rows differ between apps. The hand tool, the link prompt and session restore are candidates to close. The rows about marking text, text boxes and the smooth pen line are to be brought to macOS (see [TODO.md](../TODO.md)). The EPUB row exists because PDFKit only reads PDF.

## Updates

Every app checks GitHub for a newer release and can install it itself. The apps share this behaviour, not code.

- **Feed:** `GET https://api.github.com/repos/moeMohammad/waddle/releases/latest` (drafts and pre-releases excluded) with `Accept: application/vnd.github+json` and `User-Agent: Waddle/<version>`. Where the system would add the user's language (Linux, macOS), the app sends `Accept-Language: en` instead. Nothing else about the user or machine is sent. The env var `WADDLE_UPDATE_FEED` replaces the URL, for testing only.
- **Fields:** `tag_name` (leading `v` stripped), `html_url`, `body`, and `assets[]` (`name`, `browser_download_url`, `size`). The notes shown are `body` up to the `## Downloads` heading: rendered as Markdown on Linux, and as simplified text (headings and bullets) on macOS and Windows.
- **Newer** means a strictly greater numeric MAJOR.MINOR.PATCH. A tag that doesn't parse is never offered.
- **Assets:** `Waddle-<v>-x86_64.AppImage`, `Waddle-<v>-windows-x64-setup.exe` and `Waddle-<v>-macos-arm64.dmg`, plus `SHA256SUMS`. The release workflow produces these names, so **renaming a release asset breaks updates** for every installed copy.
- **Integrity:** the download must match the asset's `size` and its line in the same release's `SHA256SUMS`. Anything else is deleted and never run.
- **When:** automatically a few seconds after launch and then hourly, but only if "Check for updates automatically" is on (default) and the last successful check was 24 hours ago or more. Automatic checks are silent when up to date or offline, and they don't interrupt a presentation or full screen. The manual **Check for Updates…** command (Help menu on Linux and Windows, app menu on macOS) reports "You're using the latest version (X)" or the error.
- **Prompt:** "Update Available", "Waddle <new> is available. You have <current>.", the notes, and **Install and Restart**, **Skip This Version** and **Later**. A skipped version isn't offered automatically again, but a manual check still offers it. An install that can't update itself shows **Open Download Page** instead, with the reason.
- **Installing** downloads with progress and Cancel, verifies, and goes through the normal quit path, so unsaved annotations get the usual Save/Discard/Cancel prompt. The new version then starts with the previous tabs. Which installs can update themselves, and how the swap works, is in each platform doc.

## File format

This is the contract that lets a file annotated in one app open correctly in another, or in any other PDF reader.

- Annotations are **standard PDF annotations**, written into the PDF. There are no sidecar files or private formats.
- The types Waddle creates are `Highlight`, `Underline`, `StrikeOut`, `Text` (sticky note), `FreeText` (text box) and `Ink` (pen).
- Text markup must include **QuadPoints**, or other readers won't show it.
- Text boxes use a standard PDF font so they look the same everywhere. `/DA` holds the font, size and colour, such as `/Helv 12 Tf 0 0 0 rg`. The font is `Helv` (Helvetica, the default), `TiRo` (Times) or `Cour` (Courier), the only text fonts MuPDF draws from `/DA`.
- A text box with bold, italic or underlined text or a list also has the PDF standard's rich text. A box without any has neither of these keys:
  - `/RC` is XHTML: a `<body>` with one `<p>` per line and `<span style="…">` around text with `font-weight:bold`, `font-style:italic` or `text-decoration:underline`. An empty line is `<p>&#160;</p>`.
  - `/DS` is the style of the whole box, such as `font-family:Helvetica;font-size:12.00pt;color:#000000`, with the family `Helvetica`, `Times` or `Courier`. It says the same as `/DA`, and the `<body>` repeats it.
  - A list item has its marker as text, `• ` or `1. `, and a hanging indent: `<p style="margin-left:18.00pt;text-indent:-7.56pt">• item</p>`. The negative `text-indent` is the marker's width, and is how an app recognises an item. All items of a box have the same `margin-left`: 1.5 font sizes, or the widest marker if that is more.
  - `/Contents` always has the same text without formatting, with the markers and one line per paragraph. If the two differ, `/Contents` wins: another program changed it.
  - Moving or resizing a box from another program leaves its `/RC` and `/DS` alone.
- Line breaks in annotation text are stored as `\n`.
- Annotation geometry is stored in PDF page space, in points.
- Links, form widgets and popups are never erased, moved or deleted. macOS edits only the six types above, while Linux and Windows also edit types such as squares, stamps and carets that other tools created.
- View state stays out of the file. Rotation, zoom and page position are reader state, kept in the app's settings. So are bookmarks, which belong to the file's path: Save As gives the new file a copy of them, in place of any that path had.
- Nothing changes on disk without an explicit save. Saving keeps encrypted files encrypted, and warns before a save that would invalidate a digital signature.
- If another program has changed the file since it was opened or last saved, saving asks before replacing that version.

When you change how an annotation is written, check that the file still opens correctly in the other engine (PDFKit on macOS, MuPDF on Linux and Windows). `mutool` shows a file the way MuPDF sees it. `AnnotationRoundTripTests` on macOS, `annotateSaveReopen` on Linux and `AnnotationsSurviveSavingAndReopening` on Windows cover the round trip within each app.

## Markdown export

The format must match byte for byte across apps. It is implemented in `src/tools/AnnotationExport.cpp`, `macos/Waddle/PDF/AnnotationIndex.swift` and `windows/engine/AnnotationExport.cs`.

```markdown
# Annotations: <document title>

## Page <printed page label>

- **Highlight:** "<quoted text>"
  - Note: <note text>
- **Note:** <note text>
- **Drawing**
```

- There is one section per page, in document order. The heading uses the printed page label.
- Quoted and note text have runs of whitespace collapsed to single spaces.
- Kind names are `Highlight`, `Underline`, `Strike-out`, `Note`, `Text box` and `Drawing`. Linux and Windows also read `Squiggly` annotations, and use `Annotation` for other types.
- An item with no text is just its bold kind name.

## Tools and defaults

Tool letters work whenever a text field doesn't have focus:

| Tool | Select | Highlight | Underline | Strike-out | Note | Text box | Pen | Eraser |
|---|---|---|---|---|---|---|---|---|
| Key | `S` | `H` | `U` | `K` | `N` | `T` | `P` | `E` |

The default pen width is 2 pt and the default text size is 12 pt.

### Marking text

How highlighting, underlining and striking out work, where the feature table says so:

- While the user drags, the text already looks as it will when the button is released, in the tool's colour.
- The page decides what is between the two ends of a drag, not the order of the text in the file. In one line, that is the text between them. In one column, it's the lines between them, without the next column. From one column or table cell to another, it's what the file has between them, but never a lower line before the one above it.
- Beside the text, the line at the height of the pointer counts. A drag goes on to another column only once it reaches it.
- A drag can go on to other pages. It then takes the rest of the first page, all of the pages between, and the last page down to the pointer. In the margin above or below the text of a page there is nothing of it yet. Each page gets its own annotation, and all of them are one undo step.
- There is one quad per line in `/QuadPoints`, about as high as the font size, whatever height the font states.
- On a page without text, or away from it, the lines of writing in the page's picture are marked instead. The lines can also run up or down the page, as in a landscape page scanned upright. Nothing is recognised as text, so there is nothing to copy or quote.
- With the select tool, the context menu of selected text has **Highlight**, **Underline** and **Strike Out** after Copy. They use the colours of those tools, are one undo step each, and end the selection. Formats that can't be annotated don't have them.
- A click on a highlight, underline or strike-out, with one of their tools or the select tool, opens a small bar next to it with six colours and **Remove Highlight** (or Underline, Strike-out). Delete removes it too, and Esc or a click elsewhere closes the bar. A click never marks anything, and a double click on marked text doesn't mark it again.
- The text quoted in the annotation list and the export is what is under the quads.

### Pen

How drawing works, where the feature table says so:

- The line under the pen is already the smoothed one, in its final colour and width. Lifting the pen doesn't change it.
- Nothing else on the page changes when a stroke or text markup is added: the page stays sharp, and the new annotation is there from the first moment.
- Smoothing first spaces the points evenly along a curve through them, so that it doesn't depend on how fast the pen moved. Then it blurs them over about 3 screen pixels, without making small letters smaller. Both ends stay where the pen was. It works in screen pixels, so zooming in gives finer control.
- The smoothed line is what `/InkList` holds, without the points that make no visible difference. Other apps and readers show it as it is, and never smooth it again.

### Text boxes

How they work, where the feature table says so:

- With the text box tool, a click or a drag on an empty spot makes a box, a click on an existing text box opens it with the caret there, and a drag on one moves it. Double-clicking a box with the select tool opens it too.
- An open box has a frame with eight resize handles and a tab to move it by; dragging the frame moves it as well. A box that is only selected has the same handles.
- A box never gets smaller than its text or leaves the page, and it grows while the user types.
- While a box is open or selected, the toolbar shows its font, size and colour. A change applies to that box and becomes the default for new ones.
- Buttons for bold, italic, underline, bulleted list and numbered list are in the toolbar only while a box is open or selected. They show what the selection or the caret has. Bold, italic and underline apply to the selection, otherwise to the word around the caret, otherwise to what is typed next. Lists apply to the selected lines. For a box that is only selected, everything applies to all of its text.
- `Ctrl+B`, `Ctrl+I` and `Ctrl+U` (`⌘B`, `⌘I`, `⌘U`) do the same while typing in a box. Elsewhere `Ctrl+B` stays the bookmark.
- Enter continues a list, and Enter on an empty item ends it. Backspace at the start of an item takes it out of the list. Numbers follow from the order, and go on after a line in between that is no item.
- A click beside the box or `Ctrl+Enter` (`⌘Return`) finishes it, and Esc gives the changes up. All changes made while it was open are one undo step. Removing all the text deletes the box.

Default colours have drifted between the apps and should be aligned. Windows uses the Linux values:

| Tool | Linux | macOS |
|---|---|---|
| Highlight | `#FFEB3B` | `#FFD84D` |
| Underline | `#2196F3` | `#E5484D` |
| Strike-out | `#E53935` | `#E5484D` |
| Note | `#FFD54F` | `#FFCC00` |
| Pen | `#E53935` | `#E5484D` |
| Text | `#000000` | `#000000` |

## Shortcuts

Each app follows its platform's conventions, so these differ on purpose. Windows uses the same keys as Linux (with `Win` as `Super`).

| Action | Linux | macOS |
|---|---|---|
| Open / Save / Save As | `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` | `⌘O` / `⌘S` / `⇧⌘S` |
| Print | `Ctrl+P` | `⌘P` |
| Close tab / Reopen closed tab | `Ctrl+W` / `Ctrl+Shift+T` | `⌘W` / `⇧⌘T` |
| Undo / Redo | `Ctrl+Z` / `Ctrl+Shift+Z` | `⌘Z` / `⇧⌘Z` |
| Find / next / previous | `Ctrl+F` / `F3` / `Shift+F3` | `⌘F` / `⌘G` / `⇧⌘G` |
| Zoom in / out / actual size | `Ctrl+=` / `Ctrl+-` / `Ctrl+0` | `⌘+` / `⌘-` / `⌘0` |
| Zoom at cursor | `Ctrl+wheel`, `Super+wheel`, pinch | `⌘+scroll`, pinch |
| Fit width / fit page / two pages | `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | `⌘1` / `⌘2` / `⌘3` |
| Rotate right / left | `Ctrl+R` / `Ctrl+Shift+R` | `⌘R` / `⌘L` |
| Go to page | `Ctrl+G` | `⌥⌘G` |
| Back / forward | `Alt+Left` / `Alt+Right` | `⌘[` / `⌘]` |
| Bookmark | `Ctrl+B` (bold while typing in a text box) | `⌘D` |
| Dark pages | `Ctrl+D` | `⇧⌘D` |
| Sidebar | `F4` | `⌃⌘S` |
| Full screen | `F11` | `⌃⌘F` |
| Present from start | `F5` | `⌥⇧⌘P` |
| Present from current page | `Shift+F5` | `⌥⌘P` |

In presentation mode, every app supports next and previous with the arrow keys and Page Up/Down (which is what clickers send), Space for next, Home and End, a page number followed by Enter, `B` or `.` for a black screen, `W` or `,` for a white screen, and Esc to leave. Moving to another page shows `current / total` for a moment.
