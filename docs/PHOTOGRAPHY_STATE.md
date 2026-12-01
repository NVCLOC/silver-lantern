# Photography State — Silver Lantern (Thread B)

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