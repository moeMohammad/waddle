# AGENTS.md — working on Waddle

Waddle is a PDF reader built as separate native apps. They share no code, only the name, features and file format. The owner uses the installed build every day as their PDF viewer.

## Platforms

Check which OS you're on first, then read that platform's doc before changing its code.

| Platform | Code | Stack | Status | Read first |
|---|---|---|---|---|
| Linux | Repository root: `src/`, `tests/`, `data/`, `packaging/`, `CMakeLists.txt` | C++20, Qt 6 Widgets, MuPDF 1.26 | In daily use | [docs/linux.md](docs/linux.md) |
| macOS | `macos/` | Swift, AppKit, PDFKit | Working | [docs/macos.md](docs/macos.md) |
| Windows | `windows/` | C#, WinUI 3, C++20 core, MuPDF 1.26 | Early: viewing only | [docs/windows.md](docs/windows.md) |

**Each platform doc is required reading**, not background. It has that platform's machine facts, build, test and install steps, architecture rules and definition of done. A change isn't done until it meets the definition of done for that platform.

[docs/shared-spec.md](docs/shared-spec.md) defines what all the apps have in common: the feature list, the PDF annotation format, the Markdown export and the shortcuts. Read it before working on a feature.

## Adding a feature

**A feature request applies to every platform, unless the user names specific ones.** That means Linux, macOS and Windows.

The Windows app is still catching up. If a feature builds on something it doesn't have yet, such as a new annotation type before annotations exist there, build it on the other platforms and list it as planned for Windows in `docs/shared-spec.md`. That isn't a reason to push back.

1. **Build it in every app.** Use each platform's own conventions and frameworks. Don't port code line by line, and keep the behaviour and file format the same.
2. **Push back only if the feature won't work on a platform.** Being harder, slower or more code on one platform isn't a reason. If it really can't work there, explain why and suggest the closest alternative, then wait for the user's decision on that platform. Keep going on the others.
3. **If you can't build a platform on this machine, still write its code.** Then say plainly what wasn't built or tested, and give the user the commands to run there. Never report that code as verified. Each app only builds on its own OS: macOS code needs a Mac, and Windows code needs Windows.
4. **Update the docs in the same change:**
   - `docs/shared-spec.md`: the feature table, plus any change to the format, shortcuts or defaults.
   - The platform docs, if the architecture, layout, commands or pitfalls changed.
   - `README.md`, if users will notice the change.

If an agreed alternative makes a platform behave differently, record that difference in `docs/shared-spec.md`.

## Rules for every platform

- **Don't kill a running Waddle.** It may hold unsaved annotations. Tell the user to quit and reopen it.
- **Never write to the user's documents or real settings.** Tests make their own PDFs and use test settings.
- **Keep files compatible across apps.** A PDF annotated in one app must open correctly in the others, as defined in `docs/shared-spec.md`.
- **Never delete `third_party/`.** It's gitignored, and rebuilding it costs minutes and needs network access.
- **Don't commit or push unless the user asks.**

## Keeping these docs current

- Keep this file short: it's loaded in every session. Platform detail goes in the platform doc.
- `docs/linux.md`, `docs/macos.md` and `docs/windows.md` describe the code as it is now. `waddle-implementation-guide.md` and `waddle-macos-implementation-guide.md` are the original design specs, so read them for background and don't treat them as current.
- Keep "What's next" in `docs/windows.md` current as the Windows app grows.
