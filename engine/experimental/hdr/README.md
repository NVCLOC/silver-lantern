# Experimental HDR reconstruction (bracketed RAW)

Status: **experimental, host-only evidence (`[SRC]` `[HOST]`)**. This directory is
outside the frozen photography surface (`docs/PHOTOGRAPHY_FREEZE.sha256`) and is not
linked into the alpha product. No frozen file or profile is modified; the 37 freeze
hashes still verify. There is no `[EXEC]`, `[FEAT]`, `[PHOTO]`, ARM or deployment
claim here.

## What it does

`sl_hdr.c` reconstructs one high-dynamic-range scene-linear radiance image from
**2–64 bracketed linear RAW exposures**:

- **Exposure-normalised linear light.** A RAW sample is normalised by its black and
  white levels and divided by the frame's linear exposure relative to the reference.
  Every frame therefore estimates the same scene radiance; no gamma-encoded
  arithmetic is used.
- **Saturation-aware weighting.** A smooth ramp removes samples approaching the
  sensor white level, so a clipped exposure cannot pull a highlight down. Darker
  frames take over exactly where the brighter ones clip.
- **Shadow and shot/read-noise weighting.** Weight is the product of a shadow
  reliability ramp (`s / (s + shadow_floor)`) and an inverse-variance term
  (`exposure^2 / (read_noise^2 + shot_noise*s)`). Consistent with the existing
  linear-light engine, the same weight is applied to R, G and B to avoid hue shifts.
- **Registration reuse.** Per-frame `dx,dy`, global confidence and acceptance come
  directly from `sl_reg_result`; moving tiles come from `sl_reg_tile_info`. The
  module does not re-estimate alignment. `sl_hdr_frame_from_registration()` copies
  the subpixel displacement, confidence and acceptance. Registration rotation is not
  applied yet (see limits).
- **Deghosting.** A reference radiance image is built from a single best-exposed
  frame per pixel (an explicit `ref_frame`, or the frame whose linear exposure is
  closest to 1.0). Each sample is compared with that reference in radiance units;
  deviations beyond `deghost_k` combined noise sigmas and `deghost_rel` relative
  radiance are soft-rejected. Because the reference is one frame, a bright moving
  subject cannot drag the reference mean and invert the rejection. Registration
  moving tiles independently zero the affected frame's weight.
- **Fusion.** A weighted mean of accepted, exposure-normalised samples. If deghosting
  or motion tiles remove every sample at a pixel, an un-deghosted fallback mean keeps
  the pixel defined; if every sample is clipped, a uniform fallback mean is used
  rather than zero.
- **Bounded-memory tiling.** Frames are read through a random-access RAW row
  callback. Only one translated source tile, the reference/accumulator tile and the
  output tile are resident. Peak memory is independent of the exposure count; it
  depends on the tile, the largest supplied shift and the image width. Tiles are
  pointwise, so any tile partition and any output band produces bit-identical
  pixels.
- **High-precision output callbacks.** `write_radiance` receives row-major 3-channel
  `double` scene radiance (unbounded above 1.0). An optional `write_display` receives
  adjustable-tone-mapped 16-bit codes. Tone mapping supports linear, extended
  Reinhard and Hable filmic curves with exposure, white point and gamma controls.

## API in one paragraph

`sl_hdr_config_init()` fills defaults for a `w x h`, `n`-frame job.
`sl_hdr_frame_from_registration()` fills a frame descriptor from `sl_reg_result` and
`sl_reg_tile_info`. `sl_hdr_tile_plan()` returns the deterministic tile size (explicit
or chosen from `ram_budget`), and `sl_hdr_working_set_bytes()` reports the matching
upper bound. `sl_hdr_process()` reads RAW rows through `sl_hdr_source_t`, fuses them,
and delivers tiles through `sl_hdr_sink_t`. `sl_hdr_sample_weight()` exposes the
per-sample weight for analysis; `sl_hdr_tonemap_channel()` / `sl_hdr_tonemap_pixel()`
expose the display curve.

The public header is `engine/experimental/hdr/sl_hdr.h`.

## Execution policy

```c
SL_HDR_CAMERA_MAX_FRAMES  == 8
SL_HDR_MAX_FRAMES         == 64
SL_HDR_MIN_FRAMES         == 2
```

`SL_HDR_POLICY_CAMERA` refuses 9 or more exposures with `SL_HDR_ERR_POLICY`;
`SL_HDR_POLICY_DESKTOP` accepts up to 64. These constants agree with
`engine/experimental/sequence/sl_seq_policy.h` and the tests assert the agreement.
The eight-exposure camera development policy is therefore preserved; this module does
not change it, and it is not wired into the camera development path.

The host implementation uses `double` and libm. A DIGIC II port would need a
fixed-point/soft-float design and a measured resource budget; none exists.

## Build, test, benchmark

Run through WSL Bash from this directory:

```sh
make test     # host regression suite, 528 checks
make bench    # synthetic-reference benchmark, rewrites RESULTS.md
make asan     # ASan/UBSan rebuild and run (528 checks, clean)
```

Measured 2026-12-02, WSL2 Ubuntu 24.04, gcc 13.3.0, `-O2 -std=c99`, AMD Ryzen 7
7700X. Synthetic analytic reference at 640x480, 12-bit RAW brackets, 64x32 tiles.
Timings vary by a few percent; quality values are deterministic for the fixed seed.

| frames | ms | Mpx/s | peak working B | log2 RMSE | ghost MAE |
|---:|---:|---:|---:|---:|---:|
| 2 | 122.3 | 5.0 | 227,744 | 1.5671 | 0.20574 |
| 4 | 452.9 | 2.7 | 227,744 | 0.0088 | 0.00020 |
| 8 | 896.6 | 2.7 | 227,744 | 0.0022 | 0.00016 |
| 16 | 1760.4 | 2.8 | 227,744 | 0.0012 | 0.00016 |
| 64 | 7315.4 | 2.7 | 227,744 | 0.0006 | 0.00004 |

At eight frames deghosting lowers the moving-patch MAE from 0.00541 to 0.00016
(32.9x). Tile sizes 64x32 and 128x64 are bit-identical. At 32x24 tiles the peak
working set is 85,984 B for both 2 and 64 frames, so it does not grow with the
bracket. Peak reconstructed radiance at eight frames is 25.45, above the brightest
single exposure's clipping point.

The two-frame row uses the same very wide bracket as the others and therefore leaves
part of the 1:20000 synthetic range uncovered; it is a support check, not a quality
target. `engine/experimental/hdr/RESULTS.md` is the generated report.

## Regression coverage and controls

`test_hdr.c` passes **528 checks**. Every mechanism has a control that changes or
fails when it is disabled:

| Behaviour | Evidence / control |
|---|---|
| Known HDR reference | Step wedge with radiance 0.002..32; every band's mean within 4%; whole-image log2 RMSE < 0.05 |
| Exposure normalisation | Correct relative exposures vs all exposures claimed as 1: error rises by more than 4x |
| Saturation weighting | Weight is zero at white and lower inside the ramp; disabling it restores clipped samples |
| Shadow weighting | Near-black sample weight is < 0.2 of a midtone sample; disabling it restores unit weight |
| Noise weighting | Weight scales with exposure squared when enabled; the control removes that scaling |
| Subpixel alignment | Known shifts vs identity transforms: aligned log2 RMSE is under half the unaligned error |
| Registration interface | Real `sl_reg_estimate()` recovers known shifts within 0.5 px and accepts; its result feeds `sl_hdr_frame_from_registration()` and improves fusion |
| Deghosting | Moving subject MAE falls by >4x with deghosting enabled; rejected-sample count is non-zero |
| Registration motion tiles | Moving `sl_reg_tile_info` tiles alone (deghosting off) cut ghost MAE by >2x |
| Tile invariance | Tiles 96x72, 13x7 and 1x1 produce bit-identical radiance and display output |
| Band invariance | Two 36-row bands reproduce the whole-image output bit-exactly |
| Bounded memory | Measured peak working set is within the reported bound; 2 and 64 frames at the same tile have equal peaks; auto planning honours a 32 KiB budget |
| Output precision | Radiance callback carries values not representable in 8 bits; display callback carries 16-bit codes |
| Error paths | Callback abort, source I/O failure, NULL arguments, bad regions/RAW levels/confidence/gamma, no usable frames |
| Frame policy | 1 and 65 rejected; camera 8 accepted; camera 9 rejected; desktop 64 accepted |
| Freeze | `sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256`: 37/37 OK |

## Limits and residuals

- **No real photography.** The benchmark and tests use synthetic RAW brackets with an
  analytic reference. No genuine 30D bracketed sequence was available; no `[PHOTO]`
  claim is made.
- **No fixed-point or ARM path.** The host implementation allocates once per call and
  uses `double`, `sqrt`, `pow` and libm. No DIGIC II timing, stack or cache measurement
  exists. The camera policy is an API limit, not a camera implementation.
- **Translation only.** `sl_reg_result.rot_microrad` is not applied. Handheld rotation
  should be small; a rotation beyond the translation approximation will reduce
  sharpness. Perspective, scale and lens distortion are not modelled.
- **Reference-based deghosting.** The reference is one best-exposed frame per pixel.
  A subject that moves in the reference frame is retained; a subject that occupies
  most frames is treated as the scene. This is the usual reference-frame semantics,
  not full temporal median or optical flow.
- **Edge handling.** Bilinear taps outside the image are edge-clamped. A production
  path should crop the transformed border or carry a validity mask.
- **Noise model.** `read_noise`, `shot_noise` and `shadow_floor` are caller-supplied;
  sensor calibration from real 30D RAWs is still pending. A mismatch changes the
  weighting, not the exposure normalisation.
- **Tone mapping is a display transform.** It is not colour-managed, not gamut-mapped
  and not a film profile. The radiance callback is the high-precision result.
- **Not integrated.** Nothing is wired into `engine/cli.c`, the desktop bridge, the
  runtime or the alpha. Integration and camera use require a separate decision and a
  re-freeze review.

## Evidence tags

`[SRC]` implementation, `[HOST]` tests/benchmark. No `[EMU]`, `[EXEC]`, `[FEAT]`,
`[PHOTO]` or deployment claim. Frozen photography files verify unchanged with:

```sh
sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256
```
