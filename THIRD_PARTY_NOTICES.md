# Third-party notices

Waddle is Copyright © 2026 Mohammad Mohammad and is licensed under the GNU Affero General Public License, version 3 or later (`LICENSE.txt`). The source code of every release is at https://github.com/moeMohammad/waddle, tagged `vX.Y.Z`. `SOURCE.txt`, next to this file in each download, links the exact sources for that build.

Each download contains the components below. Their full license texts are in the `licenses` folder next to this file.

## Linux AppImage and Windows

### MuPDF

Copyright © 2006-2023 Artifex Software, Inc. Licensed under the GNU AGPL v3 or later (`licenses/mupdf/COPYING`). Waddle links MuPDF statically. Its source for each release is attached to the release as `mupdf-<version>-source.tar.gz`.

MuPDF includes these libraries, whose notices are in `licenses/mupdf/thirdparty/`: Brotli (MIT), Extract (AGPL), FreeType (FreeType License), Gumbo (Apache 2.0), HarfBuzz (MIT), jbig2dec (AGPL), Little CMS (MIT), libjpeg (IJG License), MuJS (ISC), OpenJPEG (BSD 2-clause), zlib (zlib License), plus the others in that folder. The Windows build also links Leptonica (BSD 2-clause), Tesseract (Apache 2.0), Zint (BSD 3-clause) and ZXing-C++ (Apache 2.0).

## Linux AppImage only

### Qt

Qt 6 is Copyright © The Qt Company Ltd. and other contributors. Waddle uses it, unmodified, under the GNU Lesser General Public License v3 (`licenses/LGPL-3.0.txt`, which builds on `licenses/GPL-3.0.txt`). Qt is bundled as shared libraries in `usr/lib` inside the AppImage. To use your own build of Qt, extract the AppImage (`--appimage-extract`) and replace those libraries. `SOURCE.txt` links the matching Qt source. Qt's binaries include ICU (Unicode License V3, https://www.unicode.org/license.txt).

### Other bundled libraries

The AppImage also bundles libraries from the build system, such as libxcb, xkbcommon, Wayland, fontconfig, FreeType, HarfBuzz, libpng, D-Bus and CUPS. The copyright file of each package they come from is in `licenses/system/`.

## Windows only

These Microsoft components are redistributed under Microsoft's terms, which apply to those components only. Their license and notice files are in `licenses/microsoft/`.

- **Windows App SDK** (WinUI 3 and the Windows App Runtime) 2.6.5: Microsoft Software License Terms for the Windows App SDK. These components are subject to Microsoft's license terms in `licenses/microsoft/microsoft.windowsappsdk*/license.txt`.
- **WebView2 loader** (a Windows App SDK dependency): BSD 3-clause.
- **Win2D** 1.4.0: Microsoft Software License Terms for Win2D, at https://www.microsoft.com/web/webpi/eula/eula_win2d_10012014.htm. Its source is MIT-licensed at https://github.com/microsoft/Win2D.
- **.NET** runtime: MIT, with its own third-party notices.
- **Microsoft Visual C++ runtime** (`msvcp140*.dll`, `vcruntime140*.dll`): distributable code under the Visual Studio license terms.

## macOS

The macOS app uses only Apple's system frameworks. It contains no third-party code.

## Build tools

The Windows installer is built with Inno Setup, Copyright © 1997-2026 Jordan Russell and Martijn Laan (https://jrsoftware.org/files/is/license.txt). Its notices remain in the installer.
