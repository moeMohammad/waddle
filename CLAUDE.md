# CLAUDE.md

All project instructions live in AGENTS.md, which is shared with other coding agents. Keep it up to date there, not here.

@AGENTS.md

## Claude Code specifics

- After any code change, follow **"Rebuild & install"** in AGENTS.md: build, run `ctest`, run `./packaging/install-local.sh`, then check `pgrep -a waddle` and tell the user to restart Waddle if an old instance is running. Don't kill it yourself; it may have unsaved annotations.
- Long builds and tests: the first MuPDF build takes a few minutes. Normal rebuilds take seconds. Use a timeout of at least 10 minutes for full rebuilds.
- To see what the UI looks like, use the offscreen screenshot test from AGENTS.md and read the PNG. Avoid launching GUI windows on the user's desktop except for a brief, isolated smoke test.
