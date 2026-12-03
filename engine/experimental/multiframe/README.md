# Streaming multi-frame noise reduction (experimental)

Status: **experimental, host-only evidence (`[HOST]`)**. This directory is outside
the frozen photography surface (`docs/PHOTOGRAPHY_FREEZE.sha256`) and is not linked
into the alpha product. No frozen file or profile is modified; the freeze hashes
still verify. There is no `[EXEC]`, `[FEAT]` or `[PHOTO]` camera claim here.

## What it does

`sl_multiframe.c` merges 2–64 aligned linear-light exposures into one image:

- **External alignment.** The caller supplies a per-frame displacement in the same
  sense as `sl_align_translation(frame, reference)`:
  `out(x,y) = frame(x + dx, y + dy)`. Q16 subpixel transforms are sampled
  bilinearly in linear light.
- **Robust weighted accumulation.** Five evenly spaced frames seed a per-pixel
  per-channel median. Every frame is then weighted by a Cauchy function of its
  deviation from that median, scaled by the supplied per-sample noise sigma, with a
  hard rejection threshold at `reject_k` sigma.
- **Hot-pixel rejection.** Before sampling, isolated spikes are replaced with the
  4-neighbour median (the same test as `sl_denoise_hotpixel`, but on linear Q16
  samples and over the fetched source block). A sensor-fixed hot pixel is therefore
  removed even though a temporal median cannot distinguish it.
- **Motion-aware rejection.** Deviations beyond the hard threshold contribute zero
  weight, so a moving object present in a minority of frames cannot pull the mean.
- **Highlight preservation.** The maximum accepted sample is blended back above
  `highlight_start`, preventing a consistent highlight from being averaged down by
  darker/clipped frames.
- **Bounded memory.** Frames are read through a random-access row source. Five
  seed tiles (not full frames) plus the accumulator and one source block are
  resident; peak memory is `O(width * tile_height)` and independent of the exposure
  count. The output is bit-identical for every tile height.

`sl_multiframe_metrics.c` provides objective comparisons against ground truth:
RMS luma error / PSNR in a static mask, Laplacian-luma correlation for detail, and
mean absolute luma error in a motion mask for ghosting.

## Relationship to the existing foundations

| Foundation | Reused convention |
|---|---|
| `engine/src/expo.[ch]` | linear Q16 blending; averaging is the noise-reduction baseline |
| `engine/src/denoise.[ch]` | 4-neighbour median hot-pixel test |
| `engine/src/tile.[ch]` | bounded row tiles; output is tile-invariant |
| `engine/src/align.[ch]` | transform sense and integer search output |
| `engine/src/fixed.h` | Q16.16 arithmetic; no floating point on the pixel path |

The module is deliberately additive: `engine/src` is unchanged, so the frozen
alpha and the existing `make test` tree are untouched.

## Execution policy

```c
SL_MF_CAMERA_MAX_FRAMES  == 8
SL_MF_MAX_FRAMES         == 64
```

`SL_MF_POLICY_CAMERA` rejects 9 or more exposures with `SL_MF_ERR_POLICY`;
`SL_MF_POLICY_DESKTOP` accepts up to 64. The camera limit is a proposed execution
policy, not a hardware measurement: eight exposures bounds capture time, card
traffic and the tile read budget for the DIGIC II path. The core still compiles for
`armv5te` soft-float (`make cross`), but no camera timing or RAM measurement exists.

`sl_mf_tile_height_for_ram()` chooses a tile height whose calculated working set
fits a byte budget, and `sl_mf_working_set_bytes()` reports that bound. On the
3504x2336 sensor, an 8 MiB budget selects 19 rows.

## Build, test, benchmark

Run through WSL Bash from this directory:

```sh
make test     # host regression suite, 80 checks
make bench    # averaging comparison + memory/throughput
make cross    # armv5te soft-float compile of the portable core
```

The benchmark uses a synthetic 640x480 stack with integer shifts, uniform
±0.02 noise, three sensor-fixed hot pixels and one 12x12 moving object in every
eighth frame. Truth is known, so noise/detail/ghost metrics are objective. Frames
are generated row-by-row from the scene function; no frame buffer is stored.

Measured 2026-12-02, WSL2 Ubuntu 24.04, gcc 13.3.0, AMD Ryzen 7 7700X:

| frames | mode | ms | Mpx/s | noise RMSE | detail r | ghost MAE |
|---:|---|---:|---:|---:|---:|---:|
| 2 | average | 26.4 | 23.3 | 0.00640 | 0.982 | 0.00000 |
| 2 | robust | 83.9 | 7.3 | 0.00613 | 0.983 | 0.00000 |
| 4 | average | 42.8 | 28.7 | 0.00454 | 0.991 | 0.00000 |
| 4 | robust | 159.9 | 7.7 | 0.00467 | 0.990 | 0.00000 |
| 8 | average | 92.8 | 26.5 | 0.00323 | 0.996 | **0.08127** |
| 8 | robust | 307.0 | 8.0 | 0.00350 | 0.994 | **0.00397** |
| 16 | average | 160.2 | 30.7 | 0.00240 | 0.998 | 0.03530 |
| 16 | robust | 580.3 | 8.5 | 0.00261 | 0.997 | 0.00273 |
| 64 | average | 641.4 | 30.7 | 0.00150 | 0.999 | 0.00896 |
| 64 | robust | 2284.6 | 8.6 | 0.00160 | 0.999 | 0.00144 |

Timings are one run on a shared host and vary by a few percent; the quality metrics
are deterministic for the fixed synthetic seed.

Working set for the 640x480 runs is 4,985,032 B (4.75 MiB) at every exposure count
(the value depends only on width and tile height), versus a 28.1 MiB resident
8-frame stack.
At 3504x2336 the calculated ratio for a 64-frame resident stack is 5995 MiB to
6.8 MiB (887x). The 8-frame robust merge costs about 3.5x the aligned average on this
host because it repairs hot pixels, builds the median seed and evaluates the robust
weight per channel.

Interpretation:

- **Noise:** robust RMSE is within 1–13% of averaging; both fall as `1/sqrt(N)`.
- **Detail:** Laplacian correlation stays at 0.99+ for both; there is no spatial blur.
- **Ghosting:** robust reduces the moving-object error from 0.081 to 0.004 at eight
  exposures (about 20x), and from 0.0090 to 0.0014 at 64.
- **Memory:** the working set is constant across 2–64 frames.

These are host numbers. They do not predict DIGIC II throughput or the 30D's
available RAM.

## Regression coverage and controls

`test_multiframe.c` passes 80 checks. Every mechanism has a control that fails when
it is disabled:

| Behaviour | Control |
|---|---|
| Hot-pixel repair | set `hot_threshold = FX_ONE`: the fixed hot pixel stays at 1.0 instead of 0.2 |
| Motion rejection | set `noise_sigma/motion_k/reject_k = 1.0`: ghost error returns (0.079) |
| Highlight preservation | set `highlight_start = FX_ONE`: peak drops from 0.987 to 0.943 |
| Integer alignment | zero the transforms while the source stays shifted: RMSE 0.000 -> 0.069 |
| Subpixel alignment | zero a ±0.5 px transform set: RMSE 0.009 -> 0.037 |
| Tile invariance | tile heights 1, 4, 33 must be bit-identical |
| Frame bounds | 1 and 65 rejected; 9 camera-policy rejected; 64 desktop accepted |

`make test` also checks that `weight = 0` excludes a frame, linear gain is applied
before the merge, a 16-frame robust mean reduces noise, and source/sink I/O failures
propagate.

## Limits and residuals

- The seed subset (five evenly spaced frames) must contain a majority of the static
  scene at each pixel. If an object occupies the pixel for three of those five
  samples, the median follows it and the "static" samples are rejected. This is a
  streaming majority assumption, not a full temporal median over all exposures.
- Border pixels use edge-clamped sampling for out-of-range bilinear taps. A
  production path should crop the transformed border or supply a validity mask.
- The noise sigma is caller-supplied. A mismatch changes the effective rejection
  threshold; sensor calibration is still pending real 30D RAWs.
- Highlight preservation blends the maximum **accepted** sample. A single-frame
  specular that is rejected as motion is not retained; this is deliberate to avoid
  ghosting bright movers.
- The host benchmark uses a synthetic scene. No real photographs were used.
- The module is not wired into `engine/cli.c`, the runtime or the alpha. Integration
  and any camera execution require a separate decision and re-freeze review.

## Evidence tags

`[SRC]` implementation, `[HOST]` tests/benchmark. No `[EMU]`, `[EXEC]`, `[FEAT]` or
`[PHOTO]` claim. Frozen photography files verify unchanged with:

```sh
sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256
```
