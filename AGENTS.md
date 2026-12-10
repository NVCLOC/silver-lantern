# AGENTS — roles, branches, and self-review protocol

## Roles

- **Lead engineer / coordinator** (primary): research, RE, implementation, host testing,
  integration, and keeping the authoritative files (`PROJECT_STATE`, `HARDWARE_MAP`,
  `RESEARCH`, `ROADMAP`, `VERIFICATION`, `RISK_REGISTER`, `THIRD_PARTY_LICENSES`) in sync
  with reality.
- No reviewer, Skeptic, or additional subagent is spawned. Do not spawn subagents for
  review or for any other part of the work. Review is done by the lead through the
  self-review checklist below, backed by automated regression tests, negative controls,
  and reproducible builds.

## Project-wide operating rules

- **Shell**: run Linux commands (`payload/*/build.sh`, `make`, `tools/*`, any POSIX script) through
  WSL Bash. Do not execute Bash syntax directly in Windows PowerShell.
- **Branches and worktrees**:
  - Worktrees have been consolidated to `master` in `C:/Users/Ari/.t3/projects/silver-lantern`.
  - Work on `master` or a short-lived worktree/branch; once merged or superseded, always
    remove temporary worktrees (`git worktree remove` + `git worktree prune`) and delete
    stale local branches before finishing.
- **Verify before implementing**: run `git branch --show-current`, `git worktree list`, and
  `git status` in the target location first. Confirm the branch and worktree match the
  work being done before editing anything.
- **Preserve others' work**: keep existing uncommitted changes and other agents' changes.
  Do not reset, checkout, stash, clean, or overwrite files you did not write for the current
  task. Stage and commit only the paths your task owns (`git commit -- <path>`).
- **Scope**: focus only on the assigned objective. Avoid unrelated changes and unnecessary
  architectural deliberation. Do not speculate about hidden tests, and do not create
  unnecessary API aliases.
- **Progress**: implement and verify achievable work. Do not substitute progress reports
  for implementation. If the full assignment cannot be completed, implement and verify the
  largest independently functional portion and state exactly what remains.
- **Commit**: commit completed, verified changes before finishing.
- **Search scope**: never perform unrestricted recursive filesystem searches. Restrict
  searches to relevant project directories and known dataset locations. Use metadata-aware
  tools for identifying RAW camera models.
- **Process cleanup**: terminate all outstanding commands started by your own session before
  reporting task completion. Do not terminate commands belonging to other agents.

## Git synchronization policy

- Push every verified commit to its assigned remote branch immediately after committing.
- Use native Windows `git.exe` for remote operations if WSL authentication is unavailable.
- Verify that the remote branch contains the new commit.
- Never force-push or merge unrelated branches.
- Never stage unrelated worker changes, credentials, private photographs, or excluded proprietary artifacts.
- If pushing fails, preserve the local commit and report the failure explicitly.
- Include the branch, commit SHA, push status, and verification results in every completion report.
- Preserve all existing AGENTS.md instructions and worktree isolation requirements.

## Hardware input model (EOS 30D)

Use the camera's physical controls only: the rear Quick Control Dial, SET, MENU, the top
Main Dial, and the existing buttons. UP and DOWN are logical navigation events mapped from
those controls; they are not physical buttons. Do not design UI or payloads that assume a
physical UP/DOWN button.

## Self-review checklist

Before a milestone claim is recorded in `VERIFICATION.md`, the lead checks each item and
records the result (pass / fail / deferred as a risk in `RISK_REGISTER.md`):

1. Hardware assumptions are supported by evidence for this camera. Claims about a chip
   (e.g. "DIGIC II can do X") need a source or measurement, not family resemblance.
2. Firmware function identities, addresses, and register meanings are traced to a source
   or a dump, and the trace is noted in `RESEARCH.md`.
3. Compatibility claimed from a *related* model is labelled as such, and is not carried
   over to the 30D without 30D-specific evidence.
4. Processing-performance estimates are backed by a measurement, or labelled as estimates.
5. Install and flash procedures are checked for reversibility and for any step that could
   brick or persistently alter the camera (see M4 below).
6. Tests exercise real behaviour (real binaries, real files, real hardware captures where
   available), not only mocks. A test that only validates a mock is recorded as such and
   does not support any tag above `[HOST]`.
7. Every completion claim carries the evidence tag it requires (`VERIFICATION.md`).

## Verification support mechanisms

- **Automated regression tests** run on every change that touches firmware-facing code,
  loader code, or tools. A failing test blocks the milestone claim.
- **Negative controls**: each positive test has a companion that must fail when the
  behaviour under test is absent (for example, a payload with the target address wrong, or
  a feature disabled). A test without a demonstrated failing control is not counted as
  evidence.
- **Reproducible builds**: builds are scripted (`payload/*/build.sh` / tools in `tools/`, run via
  WSL Bash) and the output hash and toolchain version are recorded in `VERIFICATION.md`
  with each milestone claim, so another person can rebuild and compare.

## Verification tags (shared vocabulary)

`[SRC] [HOST] [EMU] [EXEC] [FEAT] [PHOTO] [RE] [DOC]` — defined in `PROJECT_STATE.md`.
Rule: **host/emulator success is never evidence of camera compatibility.** A claim may only
carry the highest tag whose evidence exists.

## Milestones that require a self-review pass before proceeding

- M0: Phase 0/1 feasibility evidence (firmware RE, loader plan, Live View finding).
- M1: Diagnostic payload design, before it is handed to the user for a physical test.
- M2: First `[EXEC]` claim on real hardware.
- M3: First `[FEAT]`/`[PHOTO]` claim.
- M4: Any step that writes the bootflag or flashes persistent state.

At each milestone the lead runs the self-review checklist, the automated regression tests,
and the negative controls, rebuilds from the recorded toolchain to confirm the hash, and
writes the results under "Self-review" in `VERIFICATION.md`. Findings that are not resolved
are logged in `RISK_REGISTER.md`.

## Command lifecycle

- Never search filesystem roots, entire user directories, or entire drives. Restrict
  searches to relevant project directories and apply explicit timeouts.
- Before reporting completion, ensure all commands launched by this session have
  terminated.
- Once the acceptance criteria are met, stop executing commands.

## Working agreements

- Don't declare the project (or the runtime) "functional" until `[EXEC]` exists.
- Reversible validation before installation; establish compatibility before flashing.
- The lead proceeds autonomously through research, source, host testing, compilation, and
  docs without re-asking; it stops for explicit authorization only before irreversible or
  persistent hardware changes.

## Repo Tidiness & Anti-Bloat Policy

- **Simplicity & anti-bloat**: Solve problems surgically — never blow simple fixes into
  thousands of lines or speculative abstraction layers. Keep new source/script files
  concise (soft guideline <= ~500–800 LOC); refactor/extract shared helpers instead of
  duplicating functions or growing monoliths.
- **Deprecate & remove unused code**: Delete or archive superseded code, duplicate
  adapters, obsolete scripts, and stale docs as soon as a replacement lands. Never leave
  parallel implementations or abandoned review scratch (`SKEPTIC_REVIEW_*`, unfinished
  integration folders) in the tree.
- **No one-off probes in `tools/`**: Ad-hoc RE/debug scripts (`m3_*.py`, `_probe.sh`,
  etc.) must be deleted once findings are recorded in `RESEARCH.md` / `HARDWARE_MAP.md`.
- **Worktree & branch hygiene**: Work on `master` or a short-lived worktree/branch; once
  merged or superseded, always remove worktrees (`git worktree remove` +
  `git worktree prune`) and delete local branches before finishing. Leave `git status` clean.
- **Build & binary artifact hygiene**: Never commit `.o`, `.elf`, `.BIN`, `.img`,
  uncompressed `.ppm` intermediates, `__pycache__`, or generated outputs. Stage flashable
  images and packages in `dist/` or `/tmp/` and keep `.gitignore` up to date.
- **Log rotation**: Keep top-level logs (`VERIFICATION.md`, `RESEARCH.md`,
  `RISK_REGISTER.md`, `PROJECT_STATE.md`, `HANDOFF.md`) under ~100 KB by archiving
  completed past milestones to `docs/archive/` with a link header.
