# Integration provenance

This directory records provenance for the `photography/integration` branch created from `photography/engine` commit `2584bcf`.

## Integrated commits

- `81a1f6e` (`photo/memory-fix`): "photo: fix raw-dev peak accounting and tile-boundary demosaic" — cherry-picked as `c2c0008` in this branch. Fixes whole-pipeline peak accounting, removes redundant tile buffering in raw_dev via 3-row sliding window over `sl_cr2_decode_raw_stream`, reuses RGB scratch row, fixes tile-boundary demosaic addressing. Adds tile-boundary and peak-accounting regression checks.
- `d4c4586` (`test/jpeg-encoder-c9d35b2`): "test(jpeg): add isolated streaming JPEG encoder regression tests" — cherry-picked as `28258fc` in this branch. Adds `engine/tests/test_jpeg_stream.c`, `engine/tests/JPEG_STREAM_FINDINGS.md`, and Makefile targets.

## Recovered build-support modules

The committed `2584bcf` tree was not self-contained for `make test`/default targets: `engine/Makefile` and tests referenced modules not present in the committed tree. The following files were recovered read-only from the existing local photography engine worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/photography-engine-cc101d2fa3fe95b2` (uncommitted/untracked state, inspected read-only; original worktree preserved unchanged):

- `engine/src/platform.h`, `engine/src/platform_host.c`, `engine/src/platform_host.h`
- `engine/src/preview.c`, `engine/src/preview.h`
- `engine/src/simulator.c`, `engine/src/simulator.h`
- `engine/src/tile.c`, `engine/src/tile.h`
- `engine/src/calib.c`, `engine/src/calib.h`
- `engine/src/lut3d.c`, `engine/src/lut3d.h`
- `engine/src/align.c`, `engine/src/align.h`
- `engine/src/cr2_meta.c`, `engine/src/cr2_meta.h`
- `engine/bench.c`, `engine/sim_cli.c`
- `engine/src/denoise.c`, `engine/src/denoise.h` (recovered because committed tests reference `sl_denoise_fpn/banding/sharpen/apply_ex` missing from committed denoise)

These are build-support/provenance recoveries, not new feature work in this integration. Their provenance is the photography-engine-cc101d2fa3fe95b2 worktree uncommitted state as of 2026-11-30.

## Unfinished film integration (preserved, NOT complete)

The dirty photography-engine worktree also contained partially completed film-integration work. It was **not** merged into the build because it is unfinished and must not be falsely declared complete. Preserved artifacts:

- `photography-engine-uncommitted.diff` — full diff of dirty photography-engine worktree.
- `photography-engine-status.txt` — status snapshot.
- `unfinished_film_integration/` — copies of modified files: `src/jpeg.c`, `src/jpeg.h`, `src/film.c`, `src/profile_io.c`, `cli.c`, `src/denoise.c`, `src/denoise.h`, `src/expo.h`, `src/grain.c`, `README.md`, `tests/RESULTS.md`.

Observed scope of unfinished film integration: JPEG row-callback film application and many `sl_raw_develop_to_jpeg_*` profile/film variant APIs in jpeg.c/jpeg.h; film black-level handling in film.c; parse_fx improvement in profile_io.c; CLI/denoise/expo/grain/README/RESULTS changes. These need deliberate review, API/behavior reconciliation, and tests before integration.

## Not integrated

- `photography/config-backend` changes — explicitly excluded while its separate worker is active.
- No new photographic features were implemented in this assignment.
- Private CR2 fixtures were not uploaded/committed.