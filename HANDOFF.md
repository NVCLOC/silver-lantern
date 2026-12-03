# Photographic camera alpha: offline architecture integration

## Assignment and checkout

Create an isolated offline integration branch from `87a235c`. Review the completed GUI
(`ac6de7f`), the portable CR2 correction proposal (`3f7c210`) and the CF storage policy
(`9a35308`). Establish code placement, runtime memory ownership, interface boundaries,
processing budgets and storage capability requirements. Keep R-78 as an independent baseline.
Do not expand the startup reserve or change the photography freeze. Implement verifiable
integration components, keep hardware services capability-gated, and record a re-freeze
recommendation. No deployment, persistent writes or release-gate changes.

- Base `87a235c80ecc22f92361b88f841a3a2dcd4f23c7` (`review/r78-offline-qual-11aa`)
- Branch `integration/alpha-architecture-e5a7`
- Worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/alpha-architecture-e5a7`
- The main checkout has pre-existing uncommitted changes that belong to other work. They were
  not touched.

## Result

The decision record is [docs/ALPHA_INTEGRATION_30D.md](docs/ALPHA_INTEGRATION_30D.md).

| Commit | Content |
|---|---|
| `3892558` | Merge of the six-page offline GUI `ac6de7f` (VERIFICATION.md conflict resolved by keeping both records) |
| `70b460a` | Merge of the CF storage policy `9a35308` (HANDOFF.md and VERIFICATION.md kept both records) |
| `13e8c64` | `runtime/sl_cf_bridge.[ch]`, its real-file host test, 7 mutation controls, and the runtime commit |
| `a9fb2d6` | Commit moved into the output-close block (48 B, which keeps the re-freeze under the alpha's text ceiling); controls link-set fix |
| this commit | Architecture record, re-freeze recommendation, R-79/R-80, ledgers, this handoff |

- **Not merged:** `3f7c210`. It changes three frozen files. A trial merge (throwaway worktree,
  removed) shows that it composes. The recommendation and its conditions are in §7 of the record.
- **Unchanged:** R-78 BIN `e345096c…cec9` and ELF `38f99b1f…bd89`. The photography freeze is
  37/37. `release/`, `docs/PHOTOGRAPHY_FREEZE.sha256` and both release gates (`WITHHELD`) are
  untouched.
- **Owned paths:** `runtime/sl_cf_bridge.[ch]`, `runtime/test_cf_bridge.c`,
  `runtime/controls_cf_bridge.sh`, the bridge targets in `runtime/Makefile`, the commit block in
  `runtime/sl_runtime.c`, the `file_sync` comment in `runtime/sl_contract.h`,
  `docs/ALPHA_INTEGRATION_30D.md`, and the integration entries in `PROJECT_STATE.md`,
  `VERIFICATION.md`, `RISK_REGISTER.md`, `docs/PHOTOGRAPHY_STATE.md` and
  `docs/EMBEDDED_ARCHITECTURE.md`.

## Verification

Commands, results and the self-review are in
[VERIFICATION.md](VERIFICATION.md#2026-12-02--photographic-alpha-integration-architecture-integrationalpha-architecture-e5a7-src-host-emu).
Re-run them from WSL Bash with §9 of the record. Private 30D fixtures stay in the main
checkout's git-ignored `artifacts/fixtures/canonraw/` and are only read.

## Open work and next actions

1. **Coordinator:** decide the CR2 re-freeze (§7). The trial merge conflicts only in
   `HANDOFF.md`.
2. **B3 (R-80):** add a headless runtime mode, or give it a null display/input base, so the
   offline UI can drive real develop jobs. Then wire the UI's saved values into `sl_config_t`.
3. **Settings and profiles on the card (R-80):** route the runtime's config through
   `sl_cf_settings_*`. Embed the 13 profiles or add a read-only private policy open.
4. **Physical gates:** R-79 (placement and loader), R-28/Q5 (heap and stack), R-29/R-30/R-46/
   R-47 (every policy callback). R-78 Q1–Q5 and B-R2 are unchanged.

## Component handoffs

The merged and reviewed branches' own handoffs stay readable at their commits:
`git show ac6de7f:HANDOFF.md`, `git show 9a35308:HANDOFF.md` and `git show 3f7c210:HANDOFF.md`.
