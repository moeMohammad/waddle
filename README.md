# Waddle

[![CI](https://github.com/moeMohammad/waddle/actions/workflows/ci.yml/badge.svg)](https://github.com/moeMohammad/waddle/actions/workflows/ci.yml)

A fast PDF reader with tabs and annotations, built as a separate native app for each desktop:

| Platform | Stack | Code |
|---|---|---|
| Linux (Wayland-native) | C++20, Qt 6, MuPDF | repository root |
| macOS | Swift, AppKit, PDFKit | [`macos/`](macos/) |
| Windows | C#, WinUI 3, C++ core around MuPDF | [`windows/`](windows/) |

The apps share no code, only the feature set and annotation format ([docs/shared-spec.md](docs/shared-spec.md)), so a PDF annotated in one opens correctly in the others. The rest of this page covers the Linux app first. See [macOS](#macos) and [Windows](#windows) below for those.

## Download

Get the latest build from [Releases](https://github.com/moeMohammad/waddle/releases):

- **Windows 10/11 (x64):** `Waddle-<version>-windows-x64-setup.exe` installs for your user, with no admin rights needed. The `.zip` is a portable copy.
- **macOS 14+ (Apple silicon):** `Waddle-<version>-macos-arm64.dmg`. The app isn't notarized, so the first time, open it, then choose **Open Anyway** in *System Settings → Privacy & Security*.
- **Linux (x86_64):** `Waddle-<version>-x86_64.AppImage`. Make it executable (`chmod +x`) and run it.

Waddle tells you when a new version is out and can install it and restart, with no manual download. That works from the Windows installer, the macOS app and the Linux AppImage. It checks GitHub once a day and sends only its version number. Turn it off in Preferences/Settings → "Check for updates automatically", or check by hand with **Check for Updates…**.

What changed in each version: [CHANGELOG.md](CHANGELOG.md).

To build from source instead, see below. Maintainers: [docs/releasing.md](docs/releasing.md).

## Features (Linux)

- **Tabs.** Opening a file from the file manager adds a tab to the running window.
- **Sharp on every monitor**, including fractional scaling. Pages re-render when the window moves to another screen.
- **Viewing.** Continuous, smooth scrolling, one or two pages side by side, fit width, fit page, zoom at the cursor (Ctrl+wheel, Super+wheel or pinch), rotation, dark pages, thumbnails, outline, printed page numbers and clickable links. Links that aren't web or mail addresses ask first.
- **Mouse wheel speed on Linux.** Each notch scrolls the same distance, even during a fast roll. **Edit → Preferences → Mouse wheel speed** adjusts the distance per notch in all open tabs.
- **Navigation.** Back and forward after following a link or jumping to a page, and bookmarks per file.
- **Text.** Select, copy, and search with highlighted results, optionally matching case or whole words.
- **Annotations.** Highlight, underline, strike-out, sticky notes, text boxes, freehand pen with stylus pressure and line smoothing, and an eraser, with undo/redo. Change the colour, line width or font size of existing ones from their context menu. On Linux and Windows you can also mark lines on scanned pages, even sideways ones, and click a highlight to remove it or change its colour. Text boxes can be edited, moved and resized in place, in Helvetica, Times or Courier, with bold, italic and underlined text and with lists (Linux for now). A sidebar lists them all and exports them to Markdown. They are saved as standard PDF annotations, so other readers show them too.
- **Presentation mode** on a monitor you choose, with clicker support and black/white screen.
- **Printing** with live print preview right in the print dialog (`Ctrl+P`), Save as PDF, custom page ranges, margins, scaling, grayscale, annotations, and background printer discovery so opening Print never stalls.
- Also opens EPUB, XPS, CBZ and FB2 files, read-only.

## Install (per user, no root)

```bash
./packaging/install-local.sh
```

This builds MuPDF as a static library under `third_party/`, then builds Waddle and installs it to `~/.local`. It also registers the `.desktop` file and icons, so Waddle shows up in the app menu and in "Open With" for PDFs.

To make it the default PDF viewer, run:

```bash
xdg-mime default io.github.moeMohammad.Waddle.desktop application/pdf
```

You can also pick it in *System Settings → Default Applications → File Associations*.

### Build dependencies (Fedora)

```bash
sudo dnf install gcc-c++ cmake qt6-qtbase-devel qt6-qtwayland rpm-build
```

If you can't install `qt6-qtbase-devel`, run `packaging/qt-sysroot.sh`. It unpacks the matching Qt headers into `third_party/qt-sysroot` without root, and CMake uses them automatically when the system headers are missing.

Contributors and coding agents: start with [AGENTS.md](AGENTS.md), which points to the architecture and rebuild/install docs for each platform in [docs/](docs/).

## Development

```bash
./packaging/build-mupdf.sh
cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
./build/waddle file.pdf
(cd build && ctest --output-on-failure)     # headless Qt Test suite
```

To build the `.rpm` (and the `.deb`, if an `ubuntu-build` distrobox exists), run `./packaging/build-packages.sh`. The packages land in `dist/`.

[docs/linux.md](docs/linux.md) explains the architecture: threading model, render pipeline, HiDPI handling and saving.

## Shortcuts

| Action | Shortcut |
|---|---|
| Open / Save / Save as | `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` |
| Print | `Ctrl+P` |
| Close tab / Reopen closed tab | `Ctrl+W` / `Ctrl+Shift+T` |
| Next / previous tab, jump to tab | `Ctrl+Tab` / `Ctrl+Shift+Tab`, `Alt+1..9` |
| Find / next / previous | `Ctrl+F` / `F3` / `Shift+F3` |
| Undo / redo | `Ctrl+Z` / `Ctrl+Shift+Z` |
| Zoom in / out / 100% | `Ctrl+=` / `Ctrl+-` / `Ctrl+0` |
| Zoom at cursor | `Ctrl+wheel` / `Super+wheel` |
| Fit width / fit page | `Ctrl+1` / `Ctrl+2` |
| Rotate right / left | `Ctrl+R` / `Ctrl+Shift+R` |
| Go to page | `Ctrl+G` |
| Back / forward | `Alt+Left` / `Alt+Right` |
| Two pages | `Ctrl+3` |
| Toggle bookmark | `Ctrl+B` |
| Dark pages | `Ctrl+D` |
| Sidebar / full screen | `F4` / `F11` |
| Present from start / current page | `F5` / `Shift+F5` |
| Tools: select, highlight, underline, strike, note, text, pen, eraser | `S` `H` `U` `K` `N` `T` `P` `E` |

On Linux and Windows, drag across pages to select and copy text, highlight it, underline it or strike it out. Each page gets its own mark, and one undo removes them all. Click a mark to remove it or change its colour. You can also select text in Select mode and right-click it to mark it. In Select mode, click an annotation to select it. Drag it to move it, and press `Delete` to remove it. Click a sticky note to edit it.

With the text box tool (`T`), click or drag to make a text box, or click an existing one to edit it. Drag its frame or the tab above it to move it, and the handles to resize it. While it's open or selected, the toolbar shows its font, colour and size, and buttons for bold, italic, underline, bulleted and numbered lists. They apply to the selected text, or to the whole box if it isn't open. While typing, use `Ctrl+B`, `Ctrl+I` and `Ctrl+U`. Enter starts the next list item, and Enter on an empty one ends the list. Click beside it or press `Ctrl+Enter` when you're done, or `Esc` to give the changes up. In Select mode, double-click a text box to edit it.

## Notes

- Saving writes a temporary file next to the original and atomically renames it over the original. Saves are incremental unless you used undo or redo since the last save. In that case Waddle rewrites the whole file, working around a MuPDF 1.26 issue with incremental saves after redo. Undo history resets after each save.

## macOS

`macos/` holds a separate native Mac app (Swift, AppKit, PDFKit) with most of the same features (see the table in [docs/shared-spec.md](docs/shared-spec.md)), the same annotation format and Mac shortcuts (⌘[ and ⌘] for back and forward, ⌘D for a bookmark, ⌘L and ⌘R to rotate, ⌘3 for two pages), so files annotated on one platform open correctly on the others. Build and install it on a Mac with Xcode and `xcodegen` (`brew install xcodegen`):

```bash
macos/scripts/install.sh
```

This builds `Waddle.app` and installs it into `/Applications`. Run the tests with `macos/scripts/test.sh`. To make it the default PDF app, select any PDF in Finder, choose Get Info, set Open with to Waddle and click **Change All…**. [docs/macos.md](docs/macos.md) describes the design.

## Windows

`windows/` holds a native Windows app (C#, WinUI 3, and a C++ core around MuPDF) with the same features, annotation format and Linux-style shortcuts. It builds on Windows with Visual Studio's C++ tools and the .NET 10 SDK, and installs for the current user without admin rights:

```powershell
windows\scripts\install.ps1
```

That adds Waddle to the Start menu and to "Open with" in Explorer. To make it the default PDF app, choose it in *Settings → Apps → Default apps*. [docs/windows.md](docs/windows.md) describes the design.

## License

Copyright © 2026 Mohammad Mohammad. Licensed under AGPL-3.0-or-later (see [LICENSE](LICENSE)), because MuPDF is AGPL. [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists the components each download bundles, and [docs/licensing.md](docs/licensing.md) explains the licensing. Waddle uses MuPDF © Artifex Software and Qt (LGPL-3.0).
