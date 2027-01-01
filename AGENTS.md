# AGENTS.md — working on Waddle

Waddle is a PDF reader built as separate native apps. They share no code, only the name, features and file format. The owner uses the installed build every day as their PDF viewer.

## Platforms

Check which OS you're on first, then read that platform's doc before changing its code.

**Only change the app for the OS of the machine you're on.** On Windows that is `windows/`, on a Mac `macos/`, and on Linux the Linux app at the repository root. Don't edit the code or tests of the other two, not even for a small or obvious change. If they're missing something, add it to their sections in [TODO.md](TODO.md) instead. The shared docs can be changed from any machine.

| Platform | Code | Stack | Status | Read first |
|---|---|---|---|---|
| Linux | Repository root: `src/`, `tests/`, `data/`, `packaging/`, `CMakeLists.txt` | C++20, Qt 6 Widgets, MuPDF 1.26 | In daily use | [docs/linux.md](docs/linux.md) |
| macOS | `macos/` | Swift, AppKit, PDFKit | Working | [docs/macos.md](docs/macos.md) |
| Windows | `windows/` | C#, WinUI 3, C++20 core, MuPDF 1.26 | Working | [docs/windows.md](docs/windows.md) |

**Each platform doc is required reading**, not background. It has that platform's machine facts, build, test and install steps, architecture rules and definition of done. A change isn't done until it meets the definition of done for that platform.

[docs/shared-spec.md](docs/shared-spec.md) defines what all the apps have in common: the feature list, the PDF annotation format, the Markdown export and the shortcuts. Read it before working on a feature.

## Adding a feature

**Build a feature only in the app for this machine's OS,** and add it to `TODO.md` for each of the other apps that should have it. If it's unclear whether a feature belongs in all of them (it only makes sense on one OS, or the request hints at one platform), ask the user before you start.

1. **Build it with that app's own conventions and frameworks.** The apps share behaviour, not code: follow `docs/shared-spec.md`.
2. **Push back only if the feature won't work on this platform.** Being harder, slower or more code isn't a reason. If it really can't work, explain why and suggest the closest alternative.
3. **Update the docs in the same change:**
   - `docs/shared-spec.md`: the feature table, plus any change to the format, shortcuts or defaults. A feature an app doesn't have shows as No for it.
   - Each platform doc whose architecture, layout, commands or pitfalls changed.
   - `README.md`, if users will notice the change.

Build and test the app as its definition of done says. Never report unbuilt code as verified.

## Tracking unfinished work (`TODO.md`)

[TODO.md](TODO.md) tracks unfinished work per platform (`macOS`, `Linux`, `Windows`).

- **Incomplete work:** if something feels incomplete or still needs follow-up on a platform, add it under that platform's section in `TODO.md`.
- **Cross-platform gaps:** when work is done on one platform and is missing from the others, add it under each remaining platform's section in `TODO.md`.
- **Removing items:** only remove an item from `TODO.md` once it is verifiably done (built, tested and verified for that platform — not while it is still unbuilt or unverified).

## CI and releases

Every push builds the apps it affects and runs their tests on GitHub Actions (`.github/workflows/ci.yml`). Releases always test all three. All apps share one version, bumped only when cutting a release. **[docs/releasing.md](docs/releasing.md) is the reference for the current version, when to bump which number, the changelog and the release steps.** Read it before touching versions or releasing, and only release when the user asks.

## Rules for every platform

- **Don't kill a running Waddle.** It may hold unsaved annotations. Tell the user to quit and reopen it.
- **Never write to the user's documents or real settings.** Tests make their own PDFs and use test settings.
- **Keep files compatible across apps.** A PDF annotated in one app must open correctly in the others, as defined in `docs/shared-spec.md`.
- **Check a dependency's license before adding it,** and update `THIRD_PARTY_NOTICES.md` in the same change. See [docs/licensing.md](docs/licensing.md).
- **Never delete `third_party/`.** It's gitignored, and rebuilding it costs minutes and needs network access.
- **Don't commit or push unless the user asks.**

## Keeping these docs current

- Keep this file short: it's loaded in every session. Platform detail goes in the platform doc.
- **Update every Markdown file a change affects, in the same change** (`AGENTS.md`, `README.md`, `CHANGELOG.md`, `TODO.md`, `docs/*.md`), so the docs never describe an old state. That includes machine facts such as OS and toolchain versions, paths and scripts. A change is not done while a doc is out of date.
- **Every user-visible change gets an entry under `## [Unreleased]` in `CHANGELOG.md`.** Don't bump the version per change.
- `docs/linux.md`, `docs/macos.md` and `docs/windows.md` describe the code as it is now.
