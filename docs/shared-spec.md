# Waddle shared spec

Waddle is one product built as separate native apps that share no code. This file is what keeps them the same: the features, the file format and the behaviour every app must follow. A new app must meet this spec, and a change to any of it must go into every app (see "Adding a feature" in [AGENTS.md](../AGENTS.md)).

## Identity

| Item | Value |
|---|---|
| Name | Waddle |
| App ID | `io.github.moeMohammad.Waddle` |
| Master logo | `logo.svg`, copied to `macos/shared/waddle.svg` and `data/icons/hicolor/scalable/apps/`. `windows/app/Assets/waddle.ico` is packed from the PNGs in `data/icons` |
| Current version | 0.1.0 on Linux, macOS and Windows |

## Features

**Status:** Yes, No, or a short note where an app does it differently. Add a planned feature with `Planned` in the column of any app that can't have it yet.

| Feature | Linux | macOS | Windows |
|---|---|---|---|
| Tabs; opening a file adds a tab to the running app | Yes | Yes | Tabs yes; a second launch opens another window |
| Sharp rendering on every display, including mixed scales | Yes | Yes | Yes |
| Continuous scroll, one or two pages | Yes | Yes | Yes |
| Fit width, fit page, actual size, zoom | Yes | Yes | Yes |
| Rotate view | Yes | Yes | Yes |
| Dark pages | Yes | Yes | Yes |
| Sidebar: thumbnails, outline, bookmarks, annotations | Yes | Yes | No |
| Printed page numbers | Yes | Yes | No |
| Links | Yes | Yes | No |
| Ask before opening links that aren't web or mail addresses | Yes | No | No |
| Back and forward after jumps | Yes | Yes | No |
| Bookmarks per file | Yes | Yes | No |
| Go to page | Yes | Yes | No |
| Select and copy text | Yes | Yes | No |
| Search with all matches highlighted, match case, whole words | Yes | Yes | No |
| Highlight, underline, strike-out | Yes | Yes | No |
| Sticky notes, text boxes | Yes | Yes | No |
| Pen with stylus pressure, eraser | Yes | Yes | No |
| Select, move and delete annotations | Yes | Yes | No |
| Change colour, line width or font size of an existing annotation | Yes | Yes | No |
| Undo and redo for annotations | Yes | Yes | No |
| Export annotations to Markdown | Yes | Yes | No |
| Save, Save As, unsaved-changes prompts | Yes | Yes | No |
| Encrypted PDFs | Yes | Yes | Opening only |
| Reload when the file changes on disk | Yes | Yes | No |
| Remember page, zoom and rotation per file | Yes | Yes | No |
| Reopen closed tab, recent files | Yes | Yes | No |
| Restore the open tabs on launch | Yes | No Waddle code for it; macOS may restore windows itself | No |
| Presentation mode on a chosen display | Yes | Yes | No |
| Hand (pan) tool | Yes | No | No; touch drag scrolls |
| Print | No | Yes | No |
| EPUB, XPS, CBZ and FB2, read-only | Yes | No, PDF only | MuPDF supports them; not tested yet |

Non-goals in every app: editing a PDF's existing text or images, filling forms, and adding digital signatures.

### Open parity gaps

These rows differ between apps. On Linux and macOS, the print, hand tool, link prompt and session rows are candidates to close. The EPUB row exists because PDFKit only reads PDF. The Windows app is new, so its No rows are its backlog, in the order given in [windows.md](windows.md).

## File format

This is the contract that lets a file annotated in one app open correctly in another, or in any other PDF reader.

- Annotations are **standard PDF annotations**, written into the PDF. There are no sidecar files or private formats.
- The types Waddle creates are `Highlight`, `Underline`, `StrikeOut`, `Text` (sticky note), `FreeText` (text box) and `Ink` (pen).
- Text markup must include **QuadPoints**, or other readers won't show it.
- Text boxes use a standard PDF font (Helvetica) so they look the same everywhere.
- Annotation geometry is stored in PDF page space, in points.
- Links, form widgets and popups are never erased, moved or deleted. macOS edits only the six types above, while Linux also edits types such as squares, stamps and carets that other tools created.
- View state stays out of the file. Rotation, zoom and page position are reader state, kept in the app's settings.
- Nothing changes on disk without an explicit save. Saving keeps encrypted files encrypted, and warns before a save that would invalidate a digital signature.

When you change how an annotation is written, check that the file still opens correctly in the other app's engine. `mutool` shows a file the way MuPDF sees it. `AnnotationRoundTripTests` on macOS and `annotateSaveReopen` on Linux cover the round trip within each app.

## Markdown export

The format must match byte for byte across apps. It is implemented in `src/tools/AnnotationExport.cpp` and `macos/Waddle/PDF/AnnotationIndex.swift`.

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
- Kind names are `Highlight`, `Underline`, `Strike-out`, `Note`, `Text box` and `Drawing`. Linux also reads `Squiggly` annotations, and uses `Annotation` for other types.
- An item with no text is just its bold kind name.

## Tools and defaults

Tool letters work whenever a text field doesn't have focus:

| Tool | Select | Highlight | Underline | Strike-out | Note | Text box | Pen | Eraser |
|---|---|---|---|---|---|---|---|---|
| Key | `S` | `H` | `U` | `K` | `N` | `T` | `P` | `E` |

The default pen width is 2 pt and the default text size is 12 pt.

Default colours have drifted between the apps and should be aligned:

| Tool | Linux | macOS |
|---|---|---|
| Highlight | `#FFEB3B` | `#FFD84D` |
| Underline | `#2196F3` | `#E5484D` |
| Strike-out | `#E53935` | `#E5484D` |
| Note | `#FFD54F` | `#FFCC00` |
| Pen | `#E53935` | `#E5484D` |
| Text | `#000000` | `#000000` |

## Shortcuts

Each app follows its platform's conventions, so these differ on purpose. Windows uses the Linux keys for the actions it has so far.

| Action | Linux | macOS |
|---|---|---|
| Open / Save / Save As | `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` | `⌘O` / `⌘S` / `⇧⌘S` |
| Close tab / Reopen closed tab | `Ctrl+W` / `Ctrl+Shift+T` | `⌘W` / `⇧⌘T` |
| Undo / Redo | `Ctrl+Z` / `Ctrl+Shift+Z` | `⌘Z` / `⇧⌘Z` |
| Find / next / previous | `Ctrl+F` / `F3` / `Shift+F3` | `⌘F` / `⌘G` / `⇧⌘G` |
| Zoom in / out / actual size | `Ctrl+=` / `Ctrl+-` / `Ctrl+0` | `⌘+` / `⌘-` / `⌘0` |
| Fit width / fit page / two pages | `Ctrl+1` / `Ctrl+2` / `Ctrl+3` | `⌘1` / `⌘2` / `⌘3` |
| Rotate right / left | `Ctrl+R` / `Ctrl+Shift+R` | `⌘R` / `⌘L` |
| Go to page | `Ctrl+G` | `⌥⌘G` |
| Back / forward | `Alt+Left` / `Alt+Right` | `⌘[` / `⌘]` |
| Bookmark | `Ctrl+B` | `⌘D` |
| Dark pages | `Ctrl+D` | `⇧⌘D` |
| Sidebar | `F4` | `⌃⌘S` |
| Full screen | `F11` | `⌃⌘F` |
| Present from start | `F5` | `⌥⇧⌘P` |
| Present from current page | `Shift+F5` | `⌥⌘P` |

In presentation mode, the Linux and macOS apps support next and previous with the arrow keys and Page Up/Down (which is what clickers send), Space for next, Home and End, a page number followed by Enter, `B` or `.` for a black screen, `W` or `,` for a white screen, and Esc to leave.
