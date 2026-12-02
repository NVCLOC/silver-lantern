# Experimental film look engine

**Status: experimental, `[SRC]` `[HOST]` only, outside the frozen photography surface.**
Not part of the offline ARM alpha, not linked into any release product, and no camera
claim. The 37 files in `docs/PHOTOGRAPHY_FREEZE.sha256` are unchanged (verified 2026-12-02).

This module extends `engine/src/film.c` + `engine/src/grain.c` without editing them. It
reads an existing `.film` profile (`sl_profile_t`) and renders through a second, richer
pipeline with exposure-dependent grain, a log-domain film curve, red-shifted halation,
two-scale bloom and shadow/highlight colour tints. All of it is adjustable, deterministic
and identical when rendered in tiles.

Design and measured results: `docs/EXPERIMENTAL_FILM.md`.

## Files

| File | Purpose |
|---|---|
| `sl_fx.h` | parameter, compiled-state and look-preset API |
| `sl_fx.c` | tone LUT, pixel stage, spatial stages, tile-independent renderer (no stdio) |
| `sl_cube.h`, `sl_cube.c` | host `.cube` 3D LUT importer into the existing `sl_lut3d_t`; `sl_cube_parse_float` keeps full precision; declared colour spaces must be sRGB |
| `sl_lutf.h`, `sl_lutf.c` | float 3D LUT (`.cube`/`.sl3d`) with the engine's tetrahedra, for the desktop 8/16-bit outputs |
| `sl_fx_cli.c` | host CLI: PPM/CR2 render, parameter overrides, tiling, cube conversion |
| `test_fx.c` | 143 host assertions incl. negative controls |
| `bench_fx.c` | throughput and whole-image vs tiled equality |
| `Makefile` | host tests/bench/CLI and an ARMv5 soft-float core compile |

## Build and run (WSL Bash)

```sh
cd engine/experimental/film
make test      # 143 passed, 0 failed
make bench     # whole-image vs 64x64 tiles
make slfx      # host CLI
make cross     # armv5te soft-float compile of the core (DIGIC II sanity)
```

Render a real frame (parameters default to a neutral look):

```sh
./slfx render ../../../artifacts/fixtures/canonraw/IMG_8676.CR2 /tmp/out.ppm \
    --profile ../../profiles/portra400.film --look warm --max-width 720 --stats
./slfx render /tmp/out.ppm /tmp/tiled.ppm --profile ../../profiles/portra400.film --tile 64
```

`.cube` conversion to the engine's SL3D container:

```sh
./slfx cube grade.cube grade.sl3d
```

## API in one paragraph

`sl_fx_from_profile(&params, &profile)` maps a frozen profile onto the new engine (WB, CCM,
tone, saturation, grain, halation, bloom); `sl_fx_apply_look` layers a named look; `sl_fx_parse`
applies `key value` lines; `sl_fx_sanitize` clamps every range. `sl_fx_compile` bakes the tone
LUT and spatial radii once (floating point allowed here). `sl_fx_render_image` renders a whole
`sl_image`; `sl_fx_render_rect` renders one rectangle and is the tiling primitive;
`sl_fx_render_inplace` is the convenience wrapper. `sl_cube_load_file` / `sl_cube_parse`
produce an `sl_lut3d_t` for the engine's existing tetrahedral interpolator.

## What changed relative to the frozen engine

| Area | Frozen `film.c`/`grain.c` | This module |
|---|---|---|
| Tone | linear Reinhard mix for the shoulder, contrast via `pivot*(x/pivot)^c` | log-exposure curve: contrast in stops, C1 exponential shoulder, smooth toe with film-base lift |
| Grain | one tent-shaped luma weight, same in all stocks | exposure-dependent weight: strongest in the shadows, highlight fall-off, separate shadow boost, deterministic on absolute coordinates |
| Halation | red glow from a luma mask, radius from the profile | threshold/radius/intensity adjustable, red-dominant with an explicit green leak, 3-pass box (Gaussian-like) |
| Bloom | one 4 px blurred mask | tight bloom plus a wide low-threshold veil, each with its own radius/threshold |
| Colour | saturation + hue nudge | plus independent shadow and highlight channel tints with strengths |
| Tiling | spatial stage runs on the full buffer | any rectangle is byte-identical to the whole image (tested) |
| LUT | SL3D files only | `.cube` import into the same `sl_lut3d_t`, host-side |

## Determinism and tile independence

Each output pixel is a pure function of `(src, params, seed, x, y)`. Spatial effects are
computed from an immutable tone-mapped source plane covering the rectangle plus a halo of
`3 * max(radius)`; blur taps clamp to the *image* bounds, and grain hashes the absolute
coordinate grid. `test_fx.c` renders one image 8 ways (16x16, 7x5, 1x1, 61x1, 1x47, 32x32,
10x3, 128x128) and requires byte equality, plus a cross-tile halation test and a different-seed
control. `bench_fx` re-checks equality at 320x240, 640x480 and 1000x1500.

## Measured results (this host)

WSL Ubuntu 24.04, gcc 13.3.0, `-O2`, x86-64. `[HOST]` only.

| Size | Whole image | 64x64 tiles | Throughput | Identical |
|---|---|---|---|---|
| 320x240 | 35.3 ms | 101.8 ms | 2.17 MP/s | yes |
| 640x480 | 98.0 ms | 370.2 ms | 3.13 MP/s | yes |
| 1000x1500 | 419.9 ms | 1691.3 ms | 3.57 MP/s | yes |

Pipeline in the bench: 3-pass halation (r=4), tight bloom (r=5), veil (r=9), grain and the
profile-style tone/colour stage. Times vary with host load (repeated runs spanned
2.0-3.6 MP/s).

Reproducible build: two clean `make all bench_fx` builds produced
`test_fx d0b2c9de...1bf9`, `slfx 9cf7c671...017e`, `bench_fx 44bb1a1e...e847`.
`make cross` compiles `sl_fx.c` for `armv5te` soft-float; the largest stack frame reported by
`-fstack-usage` is `sl_fx_parse` at 472 B. `make asan` (ASan + UBSan) is clean.

## Comparison sheets

`tools/film_comparison_sheet.py` builds 15-panel sheets from genuine EOS 30D CR2 files
(`artifacts/fixtures/canonraw/`, gitignored) with dcraw decoding and linear-light
downsampling. It compares the developed frame, the frozen engine, the new engine, each new
control and an imported `.cube` grade. Outputs stay outside Git next to the private
fixtures; see `docs/EXPERIMENTAL_FILM.md`.

## Limitations

- Host-only. No camera integration, no DIGIC II timing; the ARM build is a compile/stack
  sanity check only.
- The looks and tints are uncalibrated approximations, not colour-matched to real film.
- Halation and bloom are masks over encoded luma, not a physical light-transport model.
- Grain is deterministic synthetic noise shaped like silver-halide response, not a scanned
  grain plate.
- A whole-image render allocates the tone-mapped source plus up to four mask planes
  (O(image)); tiled rendering bounds that at O(tile + 2*halo) but recomputes the halo.
- Single-threaded.
