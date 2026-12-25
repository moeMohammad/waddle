# Changelog

All notable changes to Waddle are listed here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). All three apps share one version: see [docs/releasing.md](docs/releasing.md) for when each number is bumped.

## [Unreleased]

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
