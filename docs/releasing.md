# Releasing Waddle

Separately from releases, [`.github/workflows/ci.yml`](../.github/workflows/ci.yml) builds all three apps and runs their tests on every push to any branch and on every pull request. It skips changes that only touch Markdown files. Check that CI is green on the commit you're about to tag.

GitHub Actions builds the downloads for all three apps and attaches them to a GitHub release ([`.github/workflows/release.yml`](../.github/workflows/release.yml)). No Mac or Windows PC is needed: each app builds on a GitHub runner for its own OS.

| File | Platform | Built by |
|---|---|---|
| `Waddle-<version>-windows-x64-setup.exe` | Windows 10/11 x64, per-user installer | `windows/scripts/package.ps1` + `windows/installer/waddle.iss` (Inno Setup) |
| `Waddle-<version>-windows-x64.zip` | Windows 10/11 x64, portable folder | `windows/scripts/package.ps1` |
| `Waddle-<version>-macos-arm64.dmg` | macOS 14+, Apple silicon | `macos/scripts/make-dmg.sh` with `WADDLE_ARCHS=arm64` |
| `Waddle-<version>-x86_64.AppImage` | Linux x86_64, glibc 2.35+ | `packaging/build-appimage.sh` |
| `SHA256SUMS` | checksums of the files above | the workflow |

## Making a release

```bash
./packaging/set-version.sh 0.2.0     # same version for all three apps
git commit -am "Release 0.2.0"
git tag v0.2.0
git push origin main v0.2.0
```

The tag starts the workflow. When all three builds pass, it creates a **draft** release with the files, install notes and the changes since the last tag. Check the draft on GitHub, edit the notes if you want, then press **Publish release**.

`set-version.sh` changes `project(waddle VERSION …)` in `CMakeLists.txt`, adds a `<release>` to the metainfo, sets `MARKETING_VERSION` (and bumps `CURRENT_PROJECT_VERSION`) in `macos/project.yml`, and sets `<Version>` in `windows/Directory.Build.props`. It needs GNU `sed` and `grep`, so run it on Linux. The workflow's first job runs `packaging/check-version.sh` and stops if the tag doesn't match all four.

To test the builds without making a release, open **Actions → Release → Run workflow**. The files show up as artifacts on that run. The versions must still agree.

## How each build works

- **Linux** runs on `ubuntu-22.04`, the oldest supported runner, so the AppImage works on any distribution with glibc 2.35 or newer. Ubuntu's own Qt is too old, so `jurplel/install-qt-action` installs Qt 6.8 LTS. `build-appimage.sh` builds static MuPDF, installs Waddle into an AppDir, then uses `linuxdeploy` and `linuxdeploy-plugin-qt` to bundle Qt with both the Wayland and X11 platform plugins. It runs on Fedora too: without `QMAKE` it falls back to `qmake6` on `PATH` or the Qt sysroot. The linuxdeploy tools are cached in `third_party/appimage-tools`.
- **Windows** runs on `windows-2025-vs2026`, the only GitHub image with the v145 C++ toolset. `package.ps1` runs `build.ps1`, copies the Visual C++ runtime DLLs next to `waddle_core.dll` (clean PCs don't have them), zips the folder, and builds the installer. The installer mirrors `install.ps1`: `%LOCALAPPDATA%\Programs\Waddle`, a Start menu entry and "Open with" entries, no admin rights, and never the default app.
- **macOS** runs on `macos-latest` (Apple silicon) with XcodeGen from Homebrew. The app is ad-hoc signed, as in local builds.

MuPDF builds are cached per runner, so only the first run takes the extra minutes.

## Not done yet

- **macOS notarization.** Without a Developer ID certificate ($99/year Apple Developer Program), macOS blocks the first launch until the user chooses *Open Anyway* in System Settings. The release notes say so. Adding it means storing the certificate and an App Store Connect API key as repository secrets, signing with `codesign --options runtime`, then running `xcrun notarytool submit --wait` and `xcrun stapler staple` on the `.dmg`.
- **Windows code signing.** Unsigned installers get a SmartScreen warning until they build up reputation.
- **Licensing check.** `docs/windows.md` asks for the Windows App SDK's license terms to be checked against the AGPL before shipping Windows binaries.
- **Tests in the release run.** `release.yml` doesn't run the test suites itself. It relies on CI having passed on the tagged commit.
