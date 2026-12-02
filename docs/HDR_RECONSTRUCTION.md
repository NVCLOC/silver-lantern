# Experimental HDR reconstruction from bracketed RAW `[SRC]` `[HOST]`

**Status: experimental host path, 2026-12-02. No camera, ARM, emulator, photographic
or deployment claim. Not part of the frozen alpha.**

Branch `photo/hdr-reconstruction-7c3a`, isolated worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/hdr-reconstruction-7c3a`, from `5c81b25`.
Code lives in `engine/experimental/hdr/`; the algorithm notes, build commands and
benchmark are in `engine/experimental/hdr/README.md` and `RESULTS.md`.

## What was built

A tiled, linear-light reconstruction that consumes **2–64 bracketed RAW exposures**
and produces scene-linear radiance through a double-precision callback, with an
optional adjustable-tone-mapped 16-bit display callback.

- **Exposure-normalised radiance fusion.** Every RAW sample is black/white normalised
  and divided by its frame's linear exposure. Fusion is a weighted mean in linear
  light, not an average of gamma-encoded values.
- **Saturation-aware weighting.** A smooth ramp removes samples approaching the
  sensor white level; darker frames supply the highlights.
- **Shadow and noise weighting.** A shadow reliability ramp is multiplied by an
  inverse-variance term for read plus shot noise. One weight applies to R/G/B so hue
  does not shift.
- **Registration reuse.** `sl_reg_result` supplies subpixel `dx,dy`, confidence and
  acceptance; `sl_reg_tile_info` supplies moving tiles. The module does not
  reimplement registration. Rotation is not applied yet.
- **Deghosting.** A per-pixel reference radiance from a single best-exposed frame is
  compared with every sample in radiance units; large deviations are soft-rejected,
  and registration moving tiles independently remove local motion. A reference taken
  from one frame prevents a bright mover from pulling a mean and inverting the
  rejection.
- **Bounded-memory tiling.** Random-access RAW row input; one translated source tile,
  the reference/accumulator tile and the output tile are resident. Working memory is
  independent of exposure count and reported by `sl_hdr_working_set_bytes()`.
  Pointwise tiling makes any tile partition or output band bit-identical.
- **Adjustable tone mapping.** Linear, extended Reinhard and Hable filmic curves with
  exposure, white point and gamma. The radiance callback remains the high-precision
  output.

The public API is `engine/experimental/hdr/sl_hdr.h`.

## Evidence

Host toolchain: WSL2 Ubuntu 24.04, gcc 13.3.0, `-O2 -std=c99`, AMD Ryzen 7 7700X.
Measured 2026-12-02.

| Check | Result | Evidence |
|---|---|---|
| Regression suite | **528 passed, 0 failed** | `make test` |
| Sanitizers | **528 passed, 0 failed**, no leaks | `make asan` |
| Known HDR reference | Step wedge 0.002..32, every band mean within 4%; log2 RMSE < 0.05 | `test_hdr.c` |
| Exposure normalisation | Correct exposures vs all-1 control: >4x lower error | `test_hdr.c` |
| Saturation weighting | Zero at white, ramp below it; disabled control restores clipped weight | `test_hdr.c` |
| Shadow/noise weighting | Near-black weight <0.2 of midtone; exposure-squared scaling; both have disabled controls | `test_hdr.c` |
| Subpixel alignment | Known shifts: aligned error <0.5x identity control | `test_hdr.c` |
| Registration interface | Real `sl_reg_estimate()` recovers known shifts within 0.5 px, accepts, feeds HDR and improves fusion | `test_hdr.c` |
| Deghosting | Moving-patch MAE 0.00541 -> 0.00016 at 8 frames (32.9x) | `bench_hdr` |
| Motion tiles | Moving `sl_reg_tile_info` tiles alone cut ghost MAE by >2x | `test_hdr.c` |
| Tile invariance | 96x72, 13x7 and 1x1 tiles bit-identical | `test_hdr.c` |
| Band invariance | Two bands reproduce the whole-image output bit-exactly | `test_hdr.c` |
| Bounded memory | 85,984 B at 32x24 tiles for both 2 and 64 frames; auto plan honours 32 KiB | `test_hdr.c`, `bench_hdr` |
| Output precision | Double radiance and 16-bit display callbacks both carry more than 8 bits | `test_hdr.c` |
| Frame policy | Camera 8 accepted / 9 refused; desktop 64 accepted; 1 and 65 refused | `test_hdr.c` |
| Photography freeze | 37/37 recorded hashes unchanged | `sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256` |
| Camera evidence | **None.** Synthetic 12-bit RAW brackets only. | - |

Benchmark, 640x480, 64x32 tiles, synthetic analytic reference:

| frames | ms | peak working B | log2 RMSE | ghost MAE |
|---:|---:|---:|---:|---:|
| 2 | 122.3 | 227,744 | 1.5671 | 0.20574 |
| 4 | 452.9 | 227,744 | 0.0088 | 0.00020 |
| 8 | 896.6 | 227,744 | 0.0022 | 0.00016 |
| 16 | 1760.4 | 227,744 | 0.0012 | 0.00016 |
| 64 | 7315.4 | 227,744 | 0.0006 | 0.00004 |

The two-frame row uses the same very wide bracket and leaves part of the 1:20000
synthetic range uncovered; it is a support check, not a quality target. No genuine
bracketed sequence is in the repository, so no real-capture result is claimed.

## Self-review

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions | **Not applicable.** No 30D/chip/register/timing assumption; host double/libm path. |
| 2 | Firmware identities/addresses | **Not applicable.** None used. |
| 3 | Related-model compatibility | **Not applicable.** No camera compatibility claimed. |
| 4 | Performance estimates | **Measured on host only**, with toolchain and CPU recorded; not extrapolated to DIGIC II. |
| 5 | Install/flash reversibility | **Not applicable.** Nothing installed, flashed, written to a camera/card or deployed. |
| 6 | Real behaviour, not mocks | Real C module, real registration code, real tiling, real callbacks and real sanitizer runs. Sensor input is synthetic and labelled; negative controls cover exposure normalisation, saturation, shadow/noise, alignment, deghosting, motion tiles, tiling and error paths. No result above `[HOST]`. |
| 7 | Evidence tag | **`[SRC]` `[HOST]` only.** No `[EMU]`, `[EXEC]`, `[FEAT]`, `[PHOTO]` or deployment. |

Residual risks are recorded as R-74 in `RISK_REGISTER.md`. The eight-exposure camera
development policy is unchanged and asserted against `sl_seq_policy.h`.

## What this does not do

- It does not estimate registration; transforms and confidence are an input contract.
- It does not apply registration rotation, perspective, scale or lens distortion.
- It does not validate against real EOS 30D brackets, sensor calibration, demosaic
  error, rolling shutter or real moving subjects.
- It does not provide a fixed-point, ARM or DIGIC II implementation or memory budget.
- It does not alter the frozen photography surface or the alpha build.
- It does not perform colour management, gamut mapping or film rendering.
