# Photography State — Silver Lantern (Thread B)

> **FEATURE FREEZE (2026-12-01).** Photography is frozen for the offline ARM alpha build. No
> new photography feature, profile, calibration or rendering path is part of this alpha. The
> frozen surface is recorded in `docs/PHOTOGRAPHY_FREEZE.sha256` (37 files) and enforced by the
> photography-freeze gate in `tools/arm_alpha_build.py`; it covers the film/color/grain/
> profile/RAW/JPEG/image/CR2 sources, their headers, `runtime/sl_cr2src.[ch]` and all 13
> `.film` profiles. A photography change must be an explicit re-freeze with a recorded
> rationale (see `docs/EMBEDDED_ARCHITECTURE.md` §3). The alpha does not exercise photography:
> with no storage capability, develop jobs are refused. Existing host results below remain
> the evidence baseline; they are not advanced by the alpha build.

## Status (2026-12-01, reconciled at `6728c57`)
- Portable film engine: 13 profiles, frozen. Consolidated engine host suites at this base:
  **158, 654, 392, 154 and 16 checks passed, 0 failed** (`[HOST]`, `VERIFICATION.md`
  "Embedded alpha architecture"). The earlier 112/587/110 counts recorded at
  `photography/integration eb3c5c8` are superseded and kept in git history only.
- Config/recipe backend: versioned serialize/parse, validation, defaults, custom recipe selection (reuses `sl_profile_t`), host persistence with dual-slot sequence recovery (no FAT-atomicity assumption) plus legacy backup/primary migration. See `docs/CONFIG_BACKEND.md`.
- ARM cross-compile: OK for engine, JPEG, and config backend sources (`[HOST]` cross-sanity only).
- No camera-side integration. Preview renderer and host simulator exist as host-side code; camera-side integration remains unverified.

## Active tasks

**Frozen — no active photography feature work for the embedded alpha.** The items below are
retained as the pre-freeze backlog and must not start until the freeze is explicitly lifted.

1. Establish host-side simulator (320x240 preview, film selection, ME overlay).
2. Strengthen film profiles (tone curves, grain, halation) using EOS 30D RAWs where available.
3. Multiple-exposure compositor validation (add/avg/lighten/darken/weighted).
4. Low-light: sensor noise characterization from real RAWs.
5. Preview-to-final consistency tests.
6. Memory-efficient tiled processing benchmarks.

## Dependencies on platform thread
- Platform contract v0.2 (`docs/handover/PLATFORM_CONTRACT_V2.md`; one versioned header
  `runtime/sl_contract.h`). The v0.1 draft in `docs/PLATFORM_CONTRACT.md` is historical.
- Frame acquisition unavailable until platform proves it; use simulated (labelled) frames.
- `platform_free_ram()` needed for memory budgets.

## Test results
- Consolidated engine host suites (`engine/`: `make test`): 158, 654, 392, 154 and 16 checks
  passed, 0 failed (`[HOST]`; `VERIFICATION.md` "Embedded alpha architecture").
- ARM cross-compile (`make cross`): OK, including `src/config.c` and `src/config_apply.c` (`[HOST]` cross-sanity only; not camera evidence).

## Remaining uncertainties
- Whether 30D RAWs are available for calibration.
- Performance budgets on DIGIC II (unbenchmarked).