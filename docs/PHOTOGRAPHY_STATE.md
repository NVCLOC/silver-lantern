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


## Status (2026-11-30, photography/integration eb3c5c8 + config backend)
- Portable film engine: 13 profiles, host regression suite **112 passed, 0 failed** (`[HOST]`).
- JPEG streaming encoder tests: **587 passed, 0 failed** (`[HOST]`).
- Config/recipe backend: versioned serialize/parse, validation, defaults, custom recipe selection (reuses `sl_profile_t`), host persistence with dual-slot sequence recovery (no FAT-atomicity assumption) plus legacy backup/primary migration. Independently runnable config tests **110 passed, 0 failed** (`[HOST]`). See `docs/CONFIG_BACKEND.md`.
- ARM cross-compile: OK for engine, JPEG, and config backend sources (`[HOST]` cross-sanity only).
- No camera-side integration. Preview renderer and host simulator exist as host-side code; camera-side integration remains unverified.

## Active tasks
1. Establish host-side simulator (320x240 preview, film selection, ME overlay).
2. Strengthen film profiles (tone curves, grain, halation) using EOS 30D RAWs where available.
3. Multiple-exposure compositor validation (add/avg/lighten/darken/weighted).
4. Low-light: sensor noise characterization from real RAWs.
5. Preview-to-final consistency tests.
6. Memory-efficient tiled processing benchmarks.

## Dependencies on platform thread
- Platform contract v0.1 (provided).
- Frame acquisition unavailable until platform proves it; use simulated (labelled) frames.
- `platform_free_ram()` needed for memory budgets.

## Test results
- Host regression suite (`make test`): 112 passed, 0 failed (`[HOST]`).
- JPEG streaming encoder tests (`make test`): 587 passed, 0 failed (`[HOST]`).
- Config backend standalone (`make config-test`): 110 passed, 0 failed (`[HOST]`).
- ARM cross-compile (`make cross`): OK, including `src/config.c` and `src/config_apply.c` (`[HOST]` cross-sanity only; not camera evidence).

## Remaining uncertainties
- Whether 30D RAWs are available for calibration.
- Performance budgets on DIGIC II (unbenchmarked).