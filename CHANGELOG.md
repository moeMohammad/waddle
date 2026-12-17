# Changelog

All notable changes to Waddle are listed here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). All three apps share one version: see [docs/releasing.md](docs/releasing.md) for when each number is bumped.

## [Unreleased]

### Added

- Every download includes Waddle's license, the licenses of the components it bundles, and links to the exact source code. Releases also carry MuPDF's source.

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
