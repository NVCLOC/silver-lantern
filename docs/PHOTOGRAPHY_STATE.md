# Photography State — Silver Lantern (Thread B)

## Status (2026-11-30, baseline aecbfb2)
- Portable film engine: 13 profiles, host tests **38 passed, 0 failed**.
- ARM cross-compile: OK.
- Config/recipe backend: versioned serialize/parse, validation, defaults, custom recipe selection (reuses `sl_profile_t`), host persistence with dual-slot sequence recovery (no FAT-atomicity assumption) plus legacy backup/primary migration. Independently runnable config tests **110 passed, 0 failed**; `config.c` and `config_apply.c` ARM cross-compile OK. `[HOST]` only. See `docs/CONFIG_BACKEND.md`.
- No camera-side integration. Preview renderer and host simulator to be developed.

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
- Engine: 38 passed, 0 failed (host). ARM cross: OK.
- Config backend (independently runnable): 110 passed, 0 failed (host, `[HOST]`). `config.c` and `config_apply.c` ARMv5te cross: OK. Full `make test` on this recovered snapshot blocked by pre-existing missing engine sources referenced by Makefile/tests; config verified via standalone `engine/tests/config_test.c`.

## Remaining uncertainties
- Whether 30D RAWs are available for calibration.
- Performance budgets on DIGIC II (unbenchmarked).