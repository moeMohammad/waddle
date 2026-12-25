# Licensing

Waddle is AGPL-3.0-or-later because it links MuPDF (© Artifex, AGPL-3.0-or-later, or a commercial license from Artifex). This file records what each download bundles and what the licenses require. It is an engineering summary from reading the license texts (December 2026), not legal advice.

## What ships with each download

Every download carries `LICENSE.txt`, [`THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md) and a generated `SOURCE.txt` that links the exact source of that build. Each release also attaches `mupdf-<version>-source.tar.gz`, because `third_party/` isn't in git, so the tag alone isn't the complete source.

| Download | License files | Written by |
|---|---|---|
| Linux AppImage | `usr/share/doc/waddle/` inside the AppImage: the above, MuPDF and its libraries' notices, GPL-3.0 and LGPL-3.0 (for Qt), and the copyright file of each bundled system package | `packaging/write-notices.sh`, `packaging/build-appimage.sh` |
| Linux `.rpm` and `.deb` (built locally, not released) | `/usr/share/doc/waddle/`: the above, MuPDF and its libraries' notices, GPL-3.0 and LGPL-3.0. Qt comes from the distribution | `packaging/write-notices.sh`, `packaging/build-packages.sh` |
| Windows zip and installer | Next to `Waddle.exe`: the above, MuPDF notices, and Microsoft's license and notice files from the NuGet packages | `windows/scripts/package.ps1` |
| macOS disk image | Next to `Waddle.app`: the above. The app has no third-party code | `packaging/write-notices.sh`, `macos/scripts/make-dmg.sh` |

**When you add or upgrade a dependency,** update `THIRD_PARTY_NOTICES.md`, check that its license allows shipping it with an AGPL program, and make sure its license file ends up in the downloads.

## Licenses of the bundled components

| Component | License | What the download includes |
|---|---|---|
| MuPDF and its bundled libraries | AGPL-3.0, plus permissive licenses | Their license files, and MuPDF's source attached to the release |
| Qt 6 (Linux) | LGPL-3.0, shared libraries | LGPL and GPL texts and a link to Qt's source. Users can replace the libraries by extracting the AppImage |
| Bundled Linux system libraries | Mostly MIT, LGPL and BSD | The copyright file of each package |
| Windows App SDK and WebView2 loader (Windows) | Microsoft Software License Terms; WebView2 loader BSD 3-clause | Microsoft's `license.txt` and `NOTICE.txt` files. Microsoft's terms forbid removing them |
| Win2D (Windows) | Microsoft Software License Terms (the package ships only a link) | A file with the link to its terms |
| .NET runtime (Windows) | MIT | `LICENSE.TXT` and `THIRD-PARTY-NOTICES.TXT` |
| Visual C++ runtime (Windows) | Microsoft distributable code | Nothing extra is required |

Sources: Windows App SDK license (`license.txt` in each `microsoft.windowsappsdk*` NuGet package), [Win2D EULA](https://www.microsoft.com/web/webpi/eula/eula_win2d_10012014.htm), [AGPLv3](https://www.gnu.org/licenses/agpl-3.0.html), [LGPLv3](https://www.gnu.org/licenses/lgpl-3.0.html), [VS 2026 distributable code](https://learn.microsoft.com/visualstudio/releases/vs18/redistribution).
