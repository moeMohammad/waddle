# AGENTS.md — working on Waddle

Waddle is a PDF reader built as separate native apps. They share no code, only the name, features and file format. The owner uses the installed build every day as their PDF viewer.

## Platforms

Check which OS you're on first, then read that platform's doc before changing its code.

| Platform | Code | Stack | Status | Read first |
|---|---|---|---|---|
| Linux | Repository root: `src/`, `tests/`, `data/`, `packaging/`, `CMakeLists.txt` | C++20, Qt 6 Widgets, MuPDF 1.26 | In daily use | [docs/linux.md](docs/linux.md) |
| macOS | `macos/` | Swift, AppKit, PDFKit | Working | [docs/macos.md](docs/macos.md) |
| Windows | `windows/` | C#, WinUI 3, C++20 core, MuPDF 1.26 | Working | [docs/windows.md](docs/windows.md) |

**Each platform doc is required reading**, not background. It has that platform's machine facts, build, test and install steps, architecture rules and definition of done. A change isn't done until it meets the definition of done for that platform.

[docs/shared-spec.md](docs/shared-spec.md) defines what all the apps have in common: the feature list, the PDF annotation format, the Markdown export and the shortcuts. Read it before working on a feature.

## Adding a feature

**A feature request applies only to the platform you're working on, which is this machine's OS, unless the user names others.** Don't change the other apps.

1. **Build it in this platform's app,** using its own conventions and frameworks.
2. **Push back only if the feature won't work on this platform.** Being harder, slower or more code isn't a reason. If it really can't work, explain why and suggest the closest alternative.
3. **Update the docs in the same change:**
   - `docs/shared-spec.md`: the feature table, plus any change to the format, shortcuts or defaults. A feature only one app has shows as No for the others.
   - The platform doc, if the architecture, layout, commands or pitfalls changed.
   - `README.md`, if users will notice the change.
4. **When you're done, ask the user whether they want it on the other platforms.** Name the features, and wait for their answer before changing those apps.

If the user asks for work on a platform you can't build here, still write its code. Then say plainly what wasn't built or tested, and give them the commands to run there. Never report that code as verified. Each app only builds on its own OS.

## CI and releases

Every push builds all three apps and runs their tests on GitHub Actions (`.github/workflows/ci.yml`). All apps share one version, bumped only when cutting a release. **[docs/releasing.md](docs/releasing.md) is the reference for the current version, when to bump which number, the changelog and the release steps.** Read it before touching versions or releasing, and only release when the user asks.

## Rules for every platform

- **Don't kill a running Waddle.** It may hold unsaved annotations. Tell the user to quit and reopen it.
- **Never write to the user's documents or real settings.** Tests make their own PDFs and use test settings.
- **Keep files compatible across apps.** A PDF annotated in one app must open correctly in the others, as defined in `docs/shared-spec.md`.
- **Check a dependency's license before adding it,** and update `THIRD_PARTY_NOTICES.md` in the same change. See [docs/licensing.md](docs/licensing.md).
- **Never delete `third_party/`.** It's gitignored, and rebuilding it costs minutes and needs network access.
- **Don't commit or push unless the user asks.**

## Keeping these docs current

- Keep this file short: it's loaded in every session. Platform detail goes in the platform doc.
- **Update every Markdown file a change affects, in the same change** (`AGENTS.md`, `README.md`, `CHANGELOG.md`, `docs/*.md`), so the docs never describe an old state. That includes machine facts such as OS and toolchain versions, paths and scripts. A change is not done while a doc is out of date.
- **Every user-visible change gets an entry under `## [Unreleased]` in `CHANGELOG.md`.** Don't bump the version per change.
- `docs/linux.md`, `docs/macos.md` and `docs/windows.md` describe the code as it is now. `waddle-implementation-guide.md` and `waddle-macos-implementation-guide.md` are the original design specs, so read them for background and don't treat them as current.
