# Photography State — Silver Lantern (Thread B)

## Current photography snapshot (2026-12-03)

- [Q6b hardware evidence](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md) establishes native interactive UI and a 2.06 MiB free-heap observation, not photographic processing.
- [Corrected portable 30D decoder](https://github.com/NVCLOC/silver-lantern/blob/3f7c210/docs/CR2_30D_PORTABLE_PROPOSAL.md): two bounded entropy cursors, 25,800 B ARM workspace, four genuine fixtures match dcraw/LibRaw. The [functional-alpha branch](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md) records the three-file re-freeze; the old master and hardware baseline are not updated by this document.
- [Functional-alpha](https://github.com/NVCLOC/silver-lantern/commit/a57eda5) connects the offline GUI to real host develop jobs. Reconcile with the hardware-tested Q6b, not its older R-78 variant.
- [CF bridge](https://github.com/NVCLOC/silver-lantern/blob/d9c735d/docs/ALPHA_INTEGRATION_30D.md) and [storage policy](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md) are host evidence; the physical backend remains the Q7 dependency.
- [Digital Darkroom consolidated pipeline](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/DESKTOP_PIPELINE.md) includes HDR, advanced 8/16-bit film, Vulkan SR, recipes and batch workflow. Denoise/SR remain 8-bit; DNG is scene-linear and ungraded. Genuine matched captures remain outstanding.
- Q7 acceptance requires actual camera CR2 development with independent verification of output and untouched original; no [PHOTO] promotion yet.

Historical pre-freeze results below remain for provenance. See [feature specification](../FEATURES.md) for current product scope.


---


> **FEATURE FREEZE (2026-12-01).** Photography is frozen for the offline ARM alpha build. No
> new photography feature, profile, calibration or rendering path is part of this alpha. The
> frozen surface is recorded in `docs/PHOTOGRAPHY_FREEZE.sha256` (37 files) and enforced by the
> photography-freeze gate in `tools/arm_alpha_build.py`; it covers the film/color/grain/
> profile/RAW/JPEG/image/CR2 sources, their headers, `runtime/sl_cr2src.[ch]` and all 13
> `.film` profiles. A photography change must be an explicit re-freeze with a recorded
> rationale (see `docs/EMBEDDED_ARCHITECTURE.md` §3). The alpha does not exercise photography:
> with no storage capability, develop jobs are refused. Existing host results below remain
> the evidence baseline; they are not advanced by the alpha build.

> **Re-freeze 2026-12-01 (R-41).** `integration/product-dep-closure-6728` adds
> `#if !defined(SL_ENGINE_NO_HOST_IO)` guards around the JPEG encoder's FILE and heap-buffer
> output branches (`engine/src/jpeg.c`) and the LJ92 file-bitstream refill
> (`engine/src/lj92.c`), so a product build needs no host stdio or allocator. No arithmetic,
> table, band layout or emitted byte changed: the desktop engine compiles the unguarded code,
> and the alpha's `ALPHA_CHART.JPG` is byte-identical. The manifest is
> `docs/PHOTOGRAPHY_FREEZE.sha256` (37 files); the rationale is in `VERIFICATION.md` and
> `docs/EMBEDDED_ARCHITECTURE.md` §7.

## Status (2026-11-30, photography/integration eb3c5c8 + config backend)
- Portable film engine: 13 profiles, host regression suite **112 passed, 0 failed** (`[HOST]`).
- JPEG streaming encoder tests: **587 passed, 0 failed** (`[HOST]`).
- Config/recipe backend: versioned serialize/parse, validation, defaults, custom recipe selection (reuses `sl_profile_t`), host persistence with dual-slot sequence recovery (no FAT-atomicity assumption) plus legacy backup/primary migration. Independently runnable config tests **110 passed, 0 failed** (`[HOST]`). See `docs/CONFIG_BACKEND.md`.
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
- Platform contract v0.2 (`runtime/sl_contract.h`, normative; rationale
  `docs/handover/PLATFORM_CONTRACT_V2.md`).
- Frame acquisition unavailable until the platform proves it; use simulated (labelled) frames.
- A measured RAM budget is needed for memory work; the runtime reads it from the platform's
  capability set (`ram_budget_bytes`) and refuses to start at zero.

## Test results
- Host regression suite (`make test`): 112 passed, 0 failed (`[HOST]`).
- JPEG streaming encoder tests (`make test`): 587 passed, 0 failed (`[HOST]`).
- Config backend standalone (`make config-test`): 110 passed, 0 failed (`[HOST]`).
- ARM cross-compile (`make cross`): OK, including `src/config.c` and `src/config_apply.c` (`[HOST]` cross-sanity only; not camera evidence).

## Remaining uncertainties
- Whether 30D RAWs are available for calibration.
- Performance budgets on DIGIC II (unbenchmarked).