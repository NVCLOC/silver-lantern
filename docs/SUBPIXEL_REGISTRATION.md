# Subpixel registration for handheld multi-exposure (experimental)

**Branch:** `photo/subpixel-registration-02` (from `431e33a`)
**Status:** experimental, host-verified, outside the photography freeze. Not part of the
offline ARM alpha and not camera evidence.
**Code:** `engine/experimental/registration/` (`sl_register.[ch]`, `test_register.c`,
`Makefile`, `README.md`).

## Why

`engine/src/align.c` estimates an integer translation with a full SAD search. Handheld
multi-exposure frames have subpixel translation, small rotation, exposure differences, noise
and moving subjects. Stacking without subpixel/rotation correction loses sharpness; accepting
a frame with local motion produces ghosting. The frozen photography surface cannot carry a new
feature for the alpha, so this work lives in a separate module and leaves all 37 frozen hashes
intact.

The module does not change `align.c`; it reuses the same displacement convention and the
Q16.16 conventions from `engine/src/fixed.h`.

## What it computes

For a reference and a source 8-bit luma plane it returns:

- `dx_milli`, `dy_milli` — source displacement in input milli-pixels
  (`src(x+dx, y+dy) ~= ref(x,y)`);
- `rot_microrad` — source rotation about the image centre (positive clockwise);
- `confidence` 0..1000 and `motion_milli` 0..1000;
- `accepted` from the caller's thresholds;
- optional per-tile `dx/dy`, residual, contrast, `valid` and `moving` flags in input pixels.

It does not warp, blend or write files. The caller decides whether to stack, skip the frame
or mask moving tiles.

## Method

The estimator is a bounded coarse-to-fine pipeline:

1. **Bounded working image.** Integer power-of-two box downsample so the longest side is at
   most `max_dim` (default 640). Peak memory is a function of `max_dim`, not the input size.
2. **Pyramid.** 2x2 luma averages down to a minimum level dimension of 80 px (max 6 levels).
3. **Exposure-normalised SAD.** Every level normalises the source to the reference mean and
   mean absolute deviation. This removes a global gain/offset exposure change before
   matching, without per-pixel floating point.
4. **Coarse-to-fine search.** Exhaustive search at the coarsest level; each finer level uses
   twice the previous subpixel estimate and a small integer refinement, expanding once if it
   hits the search boundary.
5. **Subpixel.** Three-point parabola on the SAD surface in x and y, Q16.16, clamped to
   ±0.5 px. Output is converted to input milli-pixels.
6. **Rotation and local motion.** Level-0 tiles (~64 px, max 256) are matched around the
   predicted displacement and fitted to `d = t + (R-I)(p-c)`. The fit is a weighted least
   squares with iterative outlier rejection; the tile centroid is the lever-arm origin.
   A tile is moving if it is a displacement outlier **or** its post-warp residual exceeds
   0.6 of its local contrast — the second test catches partially covered tiles.
7. **Confidence and rejection.** Confidence combines the full-image post-warp residual
   ratio with the inlier tile fraction. A frame is accepted only when the confidence and
   local-motion budgets pass and enough textured tiles remain.

Floating point is used nowhere in the estimator. All working memory is a caller-provided
arena; the module has no allocator, file or stdio dependency.

## Integration

```c
sl_reg_params p;
sl_reg_result r;
sl_reg_tile_info tiles[SL_REG_MAX_TILES];
size_t need = sl_reg_arena_bytes(w, h, NULL, NULL, NULL);
void  *arena = platform_alloc(need);

sl_reg_params_default(&p);
p.max_dim = 640;              /* preview budget */
if (sl_reg_estimate(ref_luma, ref_stride, src_luma, src_stride,
                    w, h, &p, arena, need, &r,
                    tiles, SL_REG_MAX_TILES) == 0 && r.accepted) {
    /* apply r.dx_milli/dy_milli/rot_microrad, or skip the frame */
}
platform_free(arena);
```

For a camera path the luma plane should come from the preview/RAW signal at the available
resolution; the default 640 px working bound keeps the arena under 1 MiB. A 320x240 preview
needs ~200 KiB. The caller owns the source buffers and the arena lifetime.

## Verification summary `[HOST]`

Toolchain: WSL Ubuntu 24.04, gcc 13.3.0 `-O2`; arm-none-eabi-gcc 13.2.1 for cross sanity.
`make test` reports **87 passed, 0 failed**; `make cross` compiles for armv5te soft-float and
the worst stack frame is 944 B.

| Evidence | Result |
|---|---|
| Known translations (6 cases, integer and subpixel) | max error 0.188 px |
| Known rotations 1.0°, -1.5°, 2.0° | max rotation error 0.021°, translation 0.108 px |
| Exposure gain/offset (1.4/+18, 0.65/-10, 1.8/0) | max translation error 0.219 px, all accepted |
| Additive noise sigma 4/8/14 | max error 0.137 px, accepted through sigma 8 |
| Moving subject, small (120x90) | global error 0.001 px, 2/63 tiles flagged |
| Moving subject, large (320x260) | 31.7% motion, frame rejected |
| Flat, clipped and unrelated frames | confidence 0, all rejected |
| 3504x2336 input, shift (40,-32) | scale 8, 0.000 px error, 332,032 B arena |
| Bounded `max_dim=320` on 640x480 | scale 2, 0.001 px error, 204,288 B arena |
| Undersized arena / NULL / short stride | refused with -1 |

Timing on this host (mean of 20-40 calls): 5.6-6.2 ms at 320x240, 15.4-16.0 ms at 640x480,
14.8-18.9 ms at 3504x2336 with scale 8. Peak working memory is exactly the arena:
204,288 B / 818,688 B / 332,032 B respectively. The module allocates nothing else.

This is host evidence only. DIGIC II wall time, cache behaviour and camera integration are
unmeasured (R-62). There is no `[PHOTO]` or `[EXEC]` claim.

## Real RAW sequences

The four fixtures under `artifacts/fixtures/canonraw/` were checked. They are not a handheld
sequence: three are different scenes/orientations and `IMG_9955` is a flat white frame. A real
pair (`IMG_8676` / `IMG_9013`, 3522x2348) was decoded through the existing host path and
decisively rejected (confidence 0, residual 856/1000, motion 1000/1000); the real decode and
negative path therefore ran, but no positive real-pair estimate is claimed.

The test accepts `SL_TEST_CR2_PAIR=ref.cr2,src.cr2` (via the existing host decoder and
dcraw) or `SL_REG_PPM_PAIR=ref.ppm,src.ppm`, and `SL_REG_EXPECT_ACCEPT=1` for a known handheld
sequence. Without ground truth the default hook requires a decisive result (usable confidence
or a clear rejection), not a silent zero. When fixtures are available, run it from the module
directory; the report includes time and arena.

## Limitations

- Translation + rotation only (no scale/perspective). Small-angle model, rotation clamped at
  ±6.9°.
- Gain/offset exposure normalisation; strong tone-curve differences or clipping reduce
  confidence and can reject an otherwise usable frame (fail-safe direction).
- Subpixel resolution is in working pixels. A 3504-wide input is registered at scale 8; the
  measured 0.0 px result uses an exact working-level shift. Input-pixel error scales with
  `max_dim`.
- No compositor/warp; the caller applies the transform and tile mask.
- Host-only; no camera or ARM timing evidence.

## Freeze

The photography freeze is unchanged: the 37 files in `docs/PHOTOGRAPHY_FREEZE.sha256` match
their recorded hashes, and this module is not linked into the alpha. Any future use in a
product build is a separate integration decision and, if it reaches the frozen surface, an
explicit re-freeze.
