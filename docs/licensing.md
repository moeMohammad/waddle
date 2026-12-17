# Licensing

Waddle is AGPL-3.0-or-later because it links MuPDF (© Artifex, AGPL-3.0-or-later, or a commercial license from Artifex). This file records what each download bundles, what the licenses require, and one open question about the Windows build. It is an engineering summary from reading the license texts (December 2026), not legal advice.

## What ships with each download

Every download carries `LICENSE.txt`, [`THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md) and a generated `SOURCE.txt` that links the exact source of that build. Each release also attaches `mupdf-<version>-source.tar.gz`, because `third_party/` isn't in git, so the tag alone isn't the complete source.

| Download | License files | Written by |
|---|---|---|
| Linux AppImage | `usr/share/doc/waddle/` inside the AppImage: the above, MuPDF and its libraries' notices, GPL-3.0 and LGPL-3.0 (for Qt), and the copyright file of each bundled system package | `packaging/write-notices.sh`, `packaging/build-appimage.sh` |
| Windows zip and installer | Next to `Waddle.exe`: the above, MuPDF notices, and Microsoft's license and notice files from the NuGet packages | `windows/scripts/package.ps1` |
| macOS disk image | Next to `Waddle.app`: the above. The app has no third-party code | `packaging/write-notices.sh`, `macos/scripts/make-dmg.sh` |

**When you add or upgrade a dependency,** update `THIRD_PARTY_NOTICES.md`, check its license against the rules below, and make sure its license file ends up in the downloads.

## Status per component

| Component | License | Fine with AGPL? |
|---|---|---|
| MuPDF and its bundled libraries | AGPL-3.0, plus permissive licenses | Yes, it's why Waddle is AGPL |
| Qt 6 (Linux) | LGPL-3.0, shared libraries | Yes: license texts included, Qt source linked, libraries replaceable by extracting the AppImage |
| Bundled Linux system libraries | Mostly MIT, LGPL and BSD | Yes, with their copyright files included |
| .NET runtime (Windows) | MIT | Yes |
| WebView2 loader (Windows) | BSD 3-clause | Yes |
| Visual C++ runtime (Windows) | Microsoft distributable code | Probably, as a "System Library" (part of the compiler). The FSF FAQ is stricter when the DLLs ship with the program |
| **Windows App SDK 2.6.5 (Windows)** | Microsoft proprietary terms for the NuGet binaries (the GitHub source is MIT) | **Unclear, probably not** |
| **Win2D 1.4.0 (Windows)** | Microsoft proprietary terms for the NuGet binary (the GitHub source is MIT) | **Unclear, probably not** |

## Open question: the Windows App SDK and Win2D

The self-contained Windows build bundles the Windows App SDK runtime and Win2D as Microsoft-licensed binaries. Their terms require end users to agree to terms that protect Microsoft, forbid reverse engineering, and forbid making them subject to a license that requires source disclosure (Windows App SDK `license.txt` §3.b.ii, §3.c.ii, §4.b, and the same kind of terms for Win2D).

AGPLv3 allows linking to such code only if it is a "System Library": part of the normal packaging of the operating system or compiler. These are NuGet packages bundled with the app, not parts of Windows, so they probably don't qualify. On that reading, the Windows binaries add restrictions the AGPL forbids (§10, §12). Waddle's owner could grant an extra permission (§7) for Waddle's own code, but not for MuPDF's, which belongs to Artifex.

The options, from most to least certain:

1. **Ask Artifex** for written permission or a commercial MuPDF license that covers this. That settles it for MuPDF. Waddle's own code could then carry a §7 exception.
2. **Remove the proprietary binaries:** build Win2D from its MIT source (or drop it), and switch to the framework-dependent Windows App SDK so the Windows App Runtime is installed from Microsoft rather than bundled. That strengthens the System Library argument but doesn't settle it.
3. **Keep shipping as is** and accept the risk.

The owner hasn't chosen yet. Until then, the Windows downloads ship as they are, with all notices included.

Sources: Windows App SDK license (`license.txt` in each `microsoft.windowsappsdk*` NuGet package), [Win2D EULA](https://www.microsoft.com/web/webpi/eula/eula_win2d_10012014.htm), [AGPLv3](https://www.gnu.org/licenses/agpl-3.0.html) §1 and §7, [GPL FAQ: Windows runtime](https://www.gnu.org/licenses/gpl-faq.html#WindowsRuntimeAndGPL), [GPL FAQ: incompatible libraries](https://www.gnu.org/licenses/gpl-faq.html#GPLIncompatibleLibs), [VS 2026 distributable code](https://learn.microsoft.com/visualstudio/releases/vs18/redistribution).
