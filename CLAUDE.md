# CLAUDE.md — Silver Lantern Project Instructions

`AGENTS.md` is the canonical ruleset for this repository; follow all rules in `AGENTS.md` in addition to the summary below.

## Core Operating Rules

- **Shell**: Run Linux commands (`payload/*/build.sh`, `make`, `tools/*`, any POSIX script) through **WSL Bash** (`wsl bash -lc ...`). Do not execute Bash syntax directly in Windows PowerShell.
- **Branches & worktrees**: Work on `master` in `C:/Users/Ari/.t3/projects/silver-lantern` or a short-lived worktree/branch; merge and remove temporary worktrees before finishing.
- **EOS 30D hardware input model**: Use physical controls only (rear Quick Control Dial, SET, MENU, top Main Dial, existing buttons). UP/DOWN are logical navigation events, not physical buttons.
- **Verification & evidence**: Use `[SRC] [HOST] [EMU] [EXEC] [FEAT] [PHOTO] [RE] [DOC]`. Host/emulator success is never evidence of camera compatibility. Stop for explicit authorization before irreversible or persistent hardware changes (e.g., bootflag/flash writes).

## Repo Tidiness & Anti-Bloat Policy

- **Simplicity & anti-bloat**: Solve problems surgically — never blow simple fixes into thousands of lines or speculative abstraction layers. Keep new source/script files concise (soft guideline <= ~500–800 LOC); refactor/extract shared helpers instead of duplicating functions or growing monoliths.
- **Deprecate & remove unused code**: Delete or archive superseded code, duplicate adapters, obsolete scripts, and stale docs as soon as a replacement lands. Never leave parallel implementations or abandoned review scratch (`SKEPTIC_REVIEW_*`, unfinished integration folders) in the tree.
- **No one-off probes in `tools/`**: Ad-hoc RE/debug scripts (`m3_*.py`, `_probe.sh`, etc.) must be deleted once findings are recorded in `RESEARCH.md` / `HARDWARE_MAP.md`.
- **Worktree & branch hygiene**: Once merged or superseded, always remove worktrees (`git worktree remove` + `git worktree prune`) and delete local branches before finishing. Leave `git status` clean.
- **Build & binary artifact hygiene**: Never commit `.o`, `.elf`, `.BIN`, `.img`, uncompressed `.ppm` intermediates, `__pycache__`, or generated outputs. Stage flashable images and packages in `dist/` or `/tmp/` and keep `.gitignore` up to date.
- **Log rotation**: Keep top-level logs (`VERIFICATION.md`, `RESEARCH.md`, `RISK_REGISTER.md`, `PROJECT_STATE.md`, `HANDOFF.md`) under ~100 KB by archiving completed past milestones to `docs/archive/` with a link header.
