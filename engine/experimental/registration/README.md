# Experimental subpixel registration

**Status: experimental, [HOST] only, outside the frozen photography surface.**
This module is not part of the offline ARM alpha (`docs/PHOTOGRAPHY_STATE.md`). It exists on
branch `photo/subpixel-registration-02`; the 37 files in `docs/PHOTOGRAPHY_FREEZE.sha256` are
unchanged.

It extends the translation-only idea in `engine/src/align.c` with a separate, bounded,
fixed-point pipeline. Nothing in `engine/src/` is modified.

## Files

| File | Purpose |
|---|---|
| `sl_register.h` | public API, parameters, result and motion-tile types |
| `sl_register.c` | estimator (no malloc, no floating point, no stdio) |
| `test_register.c` | 87 host assertions + optional real-sequence hook |
| `Makefile` | host tests, benchmark, ARMv5 cross sanity |

## Build and run (WSL Bash)

```sh
cd engine/experimental/registration
make test      # 87 passed, 0 failed on this host
make bench     # timing/arena report
make cross     # armv5te soft-float compile + 1 KiB stack gate
```

The host test links the existing host-only `image.c`, `cr2_decode.c`, `cr2_meta.c` and
`lj92.c` for the optional PPM/CR2 sequence hook. The estimator itself has no dependency on
those files.

## API in one paragraph

`sl_reg_arena_bytes(w, h, params, ...)` reports the working-memory requirement.
`sl_reg_estimate(ref, ref_stride, src, src_stride, w, h, params, arena, arena_bytes,
result, tiles, tile_capacity)` estimates the motion of `src` relative to `ref`.
Positive `dx/dy` means the source content moved right/down (`src(x+dx, y+dy) ~= ref(x,y)`),
matching `sl_align_translation()`. Rotation is about the image centre, in microradians,
positive clockwise on screen. `accepted` applies the caller's confidence and local-motion
budgets; `tiles` optionally returns the per-tile motion map in input pixels.

Input is 8-bit luma. Camera callers should build it from the preview/RAW buffer; 12-bit RAW
is an alignment signal only and is scaled to 8 bits before this call. The module never
allocates, never reads a file, and never uses floating point.

## Pipeline

1. **Bounded working image.** The input is box-averaged by an integer power of two until the
   longest side is at most `max_dim` (default 640). Memory and cost therefore depend on
   `max_dim`, not on the sensor resolution.
2. **Luma pyramid.** 2x2 averages down to a minimum level dimension of 80 px (at most 6
   levels).
3. **Exposure-normalised SAD.** Each level's source is mapped into the reference's mean and
   mean-absolute-deviation (a gain + offset correction) before the SAD, so a different
   shutter/aperture does not bias the match. The coarse level is searched exhaustively;
   subsequent levels refine around twice the previous subpixel estimate. A search that
   reaches its boundary is expanded once (up to 16 px).
4. **Subpixel.** A three-point parabola is fitted to the SAD surface in x and y at level 0.
   The result is Q16.16 subpixel; the public displacement is milli-pixels in input pixels.
5. **Motion tiles.** The level-0 image is divided into ~64 px tiles (bounded to 256). Each
   textured tile is matched in a small window around the predicted global displacement and
   refined subpixel. A weighted least-squares fit of `d = t + (R-I)(p-c)` estimates rotation;
   the lever arms are centred on the tile centroid so a constant measurement bias cannot
   become false rotation.
6. **Local motion and rejection.** A tile is `moving` when its displacement is an outlier to
   the fitted model **or** its post-warp normalised residual exceeds 0.6 of its local
   contrast. The latter catches partly covered tiles (moving subjects) that still match
   background content at the global displacement.
7. **Confidence.** Confidence combines the full-image post-warp residual ratio
   (`1 - mean_abs_error / reference_contrast`, clamped) with the inlier tile fraction.
   Frames are accepted when confidence >= `min_confidence`, motion <= `max_motion_milli`,
   at least 8 textured tiles exist and the reference has non-trivial contrast.

The rotation model uses the second-order radial term, so a 2° rotation is represented with
sub-0.01 px model error; the fit itself is a small-angle first-order least squares. Rotation
is clamped to ±0.12 rad (6.9°); larger rotations are rejected rather than silently accepted.

## Defaults

| Parameter | Default | Meaning |
|---|---|---|
| `max_dim` | 640 | longest working-image side (0 = unlimited) |
| `levels` | 0 (auto) | pyramid depth 1..6 |
| `search` | 8 | coarsest exhaustive radius, px |
| `refine_search` | 2 | per-level radius around the prediction |
| `tile` | 64 | tile edge at working resolution |
| `tile_search` | 3 | level-0 tile search radius |
| `min_tile_contrast` | 4 | flat-tile threshold (MAD) |
| `min_confidence` | 450 | acceptance threshold (0..1000) |
| `max_motion_milli` | 250 | local-motion budget (0..1000) |
| `inlier_milli_px` | 1500 | rotation inlier tolerance, 1/1000 working px |

## Measured results (this host)

WSL Ubuntu 24.04, gcc 13.3.0, `-O2`, x86-64. Synthetic ground truth; `[HOST]` only.

| Case | Ground truth | Result | Error |
|---|---|---|---|
| translation, 6 cases | up to (31, 24) px | exact integers; subpixel (`3.4,-2.6`) | max 0.188 px |
| rotation, 3 cases | 1.0°, -1.5°, 2.0° | 0.979°, -1.506°, 1.991° | max 0.021° |
| rotation translation | (6,-4), (-9,7), (12,-6) px | within 0.108 px | max 0.108 px |
| exposure gain/offset | 1.4/+18, 0.65/-10, 1.8/0 | accepted | max 0.219 px |
| additive noise | sigma 4, 8, 14 | accepted through sigma 8 | max 0.137 px |
| small moving subject | 120x90 px, +24/+15 local | 2/63 tiles moving | global error 0.001 px |
| large moving subject | 320x260 px, +30/-18 local | 31.7% motion | rejected |
| flat / clipped / unrelated | negative controls | confidence 0 | rejected |
| full-resolution input | 3504x2336, shift (40,-32) | scale 8 | 0.000 px |

Timing, 20-40 iterations, single call including arena fill:

| Input | Working scale | Mean time | Arena (peak working memory) |
|---|---|---|---|
| 320x240 | 1 | 5.6-6.2 ms | 204,288 B (199.5 KiB) |
| 640x480 | 1 | 15.4-16.0 ms | 818,688 B (799.5 KiB) |
| 3504x2336 | 8 | 14.8-18.9 ms | 332,032 B (324.3 KiB) |

The pathological unrelated-noise rejection path costs 41 ms because the coarse search
expands; normal pairs are 15-22 ms at 640x480. The module performs no heap allocation; the
arena is the peak working set. ARMv5 `-fstack-usage` reports 944 B for `sl_reg_estimate` and
<= 448 B for every other function, inside the 1 KiB frame gate.

`make cross` compiles with `arm-none-eabi-gcc -march=armv5te -mfloat-abi=soft`; this is a
compile/stack sanity check, **not** a DIGIC II timing measurement.

## Real sequences

The four EOS 30D fixtures in `artifacts/fixtures/canonraw/` were checked: they are not a
handheld sequence (different scenes/orientations, and `IMG_9955` is a flat white frame).
`IMG_8676` versus `IMG_9013` was decoded through the real host path and decisively rejected
(confidence 0, residual 856/1000, motion 1000/1000), which exercises the RAW decode plus the
negative path. No usable sequence pair was available.

When a real pair is available:

```sh
# two frames exported to PPM
SL_REG_PPM_PAIR=ref.ppm,src.ppm ./test_register

# two EOS 30D CR2s (needs dcraw on PATH)
SL_TEST_CR2_PAIR=IMG_0001.CR2,IMG_0002.CR2 ./test_register

# require acceptance for a known handheld sequence
SL_TEST_CR2_PAIR=ref.cr2,src.cr2 SL_REG_EXPECT_ACCEPT=1 ./test_register
```

The module does not decode RAW itself; the test uses the existing host decoder. Real handheld
pairs have no ground truth, so by default the hook requires a decisive result (usable
confidence or a clear rejection) and checks only that the estimate runs and returns a
plausible displacement. `SL_REG_EXPECT_ACCEPT=1` additionally requires acceptance.

## Limitations

- Translation/rotation only; no scale or perspective. Focus breathing beyond ~1% is not
  modelled.
- Small-angle rotation (±6.9°), first-order fit; validated to 2°.
- Exposure normalization assumes a roughly linear gain/offset between the two luma planes.
  Strong tone-curve differences or clipped highlights reduce confidence, which is the
  intended fail-safe.
- Alignment is estimated on downsampled luma. Subpixel accuracy is in working pixels; the
  input-pixel error is multiplied by `scale` (8 px working precision is not claimed for a
  3504-wide input beyond the measured 0.0 px case with an exact working-level shift).
- No warping/compositing is performed; callers apply the returned transform and use the tile
  map to exclude moving regions from stacking.
- Host-only evidence. DIGIC II wall time and camera integration are unmeasured (R-62).
