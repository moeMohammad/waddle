# Releasing Waddle

This file is the reference for Waddle's version number, the changelog and releases. Agents follow it on their own, but only cut a release when the user asks for one.

## Current version

Current version: **0.2.3** (released 2026-12-26)

0.2.0 was the first public release. This line is the one place in prose that states the current version. `packaging/set-version.sh` updates it, along with every other place the version lives:

- `project(waddle VERSION …)` in `CMakeLists.txt`
- a new `<release>` in `data/io.github.moeMohammad.Waddle.metainfo.xml`
- `MARKETING_VERSION` in `macos/project.yml`, and `CURRENT_PROJECT_VERSION` + 1
- `<Version>` in `windows/Directory.Build.props`
- the "Current version" line in this file

Never edit these by hand. The script needs GNU `sed` and `grep`, so run it on Linux (or WSL). `packaging/check-version.sh` checks that the four build files agree.

## Versioning rules

- **One version for all three apps,** in the form MAJOR.MINOR.PATCH. Git tags are `vX.Y.Z`.
- **Bump only when cutting a release,** never per change. Between releases, changes go into `CHANGELOG.md` (see below).
- **A change to one platform still bumps the shared version.** The other apps ship unchanged in that release.
- **No pre-releases.** No `-beta`, `-rc` or similar suffixes.

Which number to bump, while below 1.0:

- **MINOR** for any new feature, new platform, notable UI or behaviour change, or a change to anything in `docs/shared-spec.md` (features table, shortcuts, defaults, annotation format, Markdown export).
- **PATCH** when the release only has fixes, performance work, packaging or CI fixes, or doc changes that ship.

In short: anything under Added, Changed or Removed in the changelog means a minor bump. Only Fixed means a patch bump.

From 1.0 on, **MAJOR** is for a change that breaks compatibility, such as files or settings that older Waddle versions can't read, or a removed feature. MINOR and PATCH work as above. Going to 1.0.0 is the owner's decision. Agents never pick it.

## Changelog rules

[`CHANGELOG.md`](../CHANGELOG.md) uses the [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) format.

- **Every user-visible change gets an entry under `## [Unreleased]`,** in the same change that makes it. Internal refactors, tests and doc-only changes that don't ship don't need one.
- Group entries under `### Added`, `### Changed`, `### Fixed` and `### Removed`. Leave out empty sections.
- Prefix an entry with its platform when it isn't all three: `- Windows: …` or `- Linux, macOS: …`. An entry without a prefix applies to all three.
- Write for users: what they'll notice, in one line each.
- Release headings look exactly like `## [0.2.0] - 2026-12-17`. The release workflow finds a version's notes by matching `## [X.Y.Z]` up to the next `## [` heading, so keep that shape and don't add other `## ` headings.

## Release procedure

Only when the user asks for a release. Committing and pushing are part of it, so they're allowed here even though AGENTS.md says not to commit or push unasked.

1. **Check CI is green on `main`.** `gh run list --branch main --workflow ci.yml --limit 1` must show success for the commit you're about to release. CI skips pushes that only change Markdown, so if the newest commits are doc-only, the run for the last commit before them counts. A green run may have skipped apps that hadn't changed since they last passed; the Release workflow tests all three again. Make sure your local `main` matches `origin/main`.
2. **Choose the number.** Read `## [Unreleased]` in `CHANGELOG.md` and apply the rules above. If it's empty, there's nothing to release: tell the user.
3. **Set the version:**
   ```bash
   ./packaging/set-version.sh X.Y.Z
   ```
   It ends by running `check-version.sh`, which must print `X.Y.Z`.
4. **Update the changelog.** Rename `## [Unreleased]` to `## [X.Y.Z] - YYYY-MM-DD` (today's date), and add a new empty `## [Unreleased]` above it.
5. **Commit, tag and push:**
   ```bash
   git commit -am "Release X.Y.Z"
   git tag vX.Y.Z
   git push origin main vX.Y.Z
   ```
6. **Watch the Release workflow** (`gh run watch`). The tag starts it. It runs the same tests as CI and builds the three apps at the same time. If everything passes, it drafts a GitHub release, using the `## [X.Y.Z]` section of `CHANGELOG.md` as the notes. If the workflow doesn't start (this can happen when the same push also changes the workflow file), run `gh workflow run release.yml --ref vX.Y.Z`.
7. **Check the draft:** `gh release view vX.Y.Z`. It should list every file in the table below, and the notes should match the changelog.
8. **Publish only if the user asked to publish:** `gh release edit vX.Y.Z --draft=false`. Otherwise tell them the draft is ready to check. Publishing is what makes every installed copy offer the update within a day: the apps read GitHub's "latest release", which skips drafts and pre-releases.

Never delete or move a tag once it's pushed. If a release is broken, fix it on `main` and release the next patch version.

To test the builds without making a release, open **Actions → Release → Run workflow** (or `gh workflow run release.yml --ref main`). The files show up as artifacts on that run, and no release is made. The versions must still agree.

## How each build works

Separately from releases, [`.github/workflows/ci.yml`](../.github/workflows/ci.yml) builds and tests the apps a push affects, on every branch. `.github/scripts/affected-platforms.sh` picks them by comparing the push with the newest earlier commit that passed CI, so a change whose run failed or was cancelled still gets tested by the next push. A push to `main` also builds an app whose caches are missing. A change it can't place, such as one to the workflow itself, builds all three. So do a release and a run started by hand (`gh workflow run ci.yml --ref <branch>`). Pull requests from a fork are tested too; those from this repository rely on their branch's push run. Changes that only touch Markdown files are skipped.

GitHub Actions builds the downloads for all three apps and attaches them to a GitHub release ([`.github/workflows/release.yml`](../.github/workflows/release.yml)). No Mac or Windows PC is needed: each app builds on a GitHub runner for its own OS. The workflow's first job runs `packaging/check-version.sh` and stops if the tag doesn't match all four build files. Then it runs the same tests as CI next to the builds, and drafts no release if any of them fail.

| File | Platform | Built by |
|---|---|---|
| `Waddle-<version>-windows-x64-setup.exe` | Windows 10/11 x64, per-user installer | `windows/scripts/package.ps1` + `windows/installer/waddle.iss` (Inno Setup) |
| `Waddle-<version>-windows-x64.zip` | Windows 10/11 x64, portable folder | `windows/scripts/package.ps1` |
| `Waddle-<version>-macos-arm64.dmg` | macOS 14+, Apple silicon | `macos/scripts/make-dmg.sh` with `WADDLE_ARCHS=arm64` |
| `Waddle-<version>-x86_64.AppImage` | Linux x86_64, glibc 2.35+ | `packaging/build-appimage.sh` |
| `mupdf-<version>-source.tar.gz` | MuPDF's source, which the AGPL requires next to the binaries | the workflow, from mupdf.com |
| `SHA256SUMS` | checksums of the files above | the workflow |

**The file names are an interface.** The apps' updaters look for `Waddle-<version>-x86_64.AppImage`, `Waddle-<version>-windows-x64-setup.exe`, `Waddle-<version>-macos-arm64.dmg` and `SHA256SUMS` in the latest release. They also show the release notes up to the `## Downloads` heading. Renaming a file, dropping `SHA256SUMS` or renaming that heading breaks updates for every installed copy (see [shared-spec.md](shared-spec.md#updates)).

Every download includes `LICENSE.txt`, `THIRD_PARTY_NOTICES.md`, `SOURCE.txt` and the license texts of what it bundles. See [licensing.md](licensing.md).

- **Linux** runs on `ubuntu-22.04`, the oldest supported runner, so the AppImage works on any distribution with glibc 2.35 or newer. Ubuntu's own Qt is too old, so `jurplel/install-qt-action` installs Qt 6.8 LTS. `build-appimage.sh` builds static MuPDF, installs Waddle into an AppDir, then uses `linuxdeploy` and `linuxdeploy-plugin-qt` to bundle Qt with both the Wayland and X11 platform plugins. It runs on Fedora too: without `QMAKE` it falls back to `qmake6` on `PATH` or the Qt sysroot. The linuxdeploy tools are cached in `third_party/appimage-tools`.
- **Windows** runs on `windows-2025-vs2026`, the only GitHub image with the v145 C++ toolset. `package.ps1` runs `build.ps1`, copies the Visual C++ runtime DLLs next to `waddle_core.dll` (clean PCs don't have them), zips the folder, and builds the installer. The installer mirrors `install.ps1`: `%LOCALAPPDATA%\Programs\Waddle`, a Start menu entry and "Open with" entries, no admin rights, and never the default app.
- **macOS** runs on `macos-latest` (Apple silicon) with XcodeGen from Homebrew. The app is ad-hoc signed, as in local builds.

MuPDF builds and the Windows NuGet packages are cached. Only runs on `main` save them, so branches can't fill GitHub's 10 GB cache limit and push `main`'s copies out. Branches and tags reuse `main`'s copies. A branch that changes a cache key, such as the MuPDF version, rebuilds on every push until it's merged. A push to `main` builds an app if one of its CI caches is missing there (GitHub deletes caches that go unused for 7 days), so they come back on their own. The release's MuPDF builds use other keys than CI. They aren't refilled like that, so for a warm cache, run the Release workflow on `main` first. Otherwise MuPDF is rebuilt, which takes a few extra minutes.

`mupdf-version.txt` sets the MuPDF version for the Linux and Windows builds, their caches and the source attached to a release.

## Not done yet

- **macOS notarization.** Without a Developer ID certificate ($99/year Apple Developer Program), macOS blocks the first launch until the user chooses *Open Anyway* in System Settings. The release notes say so. Adding it means storing the certificate and an App Store Connect API key as repository secrets, signing with `codesign --options runtime`, then running `xcrun notarytool submit --wait` and `xcrun stapler staple` on the `.dmg`.

The Windows downloads are not code-signed, by choice, so SmartScreen warns on first run. The release notes tell users how to get past it.
