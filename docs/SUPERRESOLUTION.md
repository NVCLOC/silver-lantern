# Experimental multi-frame super-resolution `[SRC]` `[HOST]`

**Status: experimental host path, 2026-12-02. No camera, ARM, emulator or photographic claim.
Not part of the frozen alpha and not a deployment.**

Branch `photo/superresolution-04`, from `431e33a`. Code lives in
`engine/experimental/superresolution/`; the detailed user/algorithm notes and the final benchmark
are in `engine/experimental/superresolution/README.md` and
`engine/experimental/superresolution/RESULTS.md`.

An optional desktop Vulkan backend was added on `photo/sr-vulkan-5c81b25` (from `5c81b25`):
`engine/experimental/superresolution/gpu/vulkan/` accelerates stage-A splat, stage-B
residual/back-projection and regularisation, while the CPU path remains the default and the
portable fallback. It is not in the embedded engine or the alpha. Measured speedups, VRAM,
transfer overhead, numerical agreement and refusal tests are in
`engine/experimental/superresolution/gpu/vulkan/RESULTS_GPU.md` and `VERIFICATION.md`; the
residual host-only risk is R-75.

**Desktop integration, 2026-12-02 (`photo/sr-vulkan-native`, from `e25c033`).** The bridge now
compiles the optional backend and exposes `--sr-backend auto|cpu|vulkan`, `--sr-gpu N` and
`--vram-budget-mb N`; `gpu-probe` enumerates devices without creating one and reports the
supported flag and reason. The desktop default is `auto`: a usable GPU is used, anything
refused completes on the CPU with an actionable reason in the `develop` JSON. Resource
budgets are checked before every device allocation; progress is reported per tile inside each
journaled band; Ctrl+C/SIGTERM stops at a band or tile boundary and keeps finished bands.
Full-resolution (3504x2334 active crop) 1x/1.5x/2x/3x runs differ by at most 1 sRGB code
between CPU and both GPUs, and refusal/over-budget runs are byte-identical to CPU. The
benchmark input was a duplicated genuine 30D frame because no genuine burst exists in the
repository; it measures the desktop path, not a detail gain. Details:
`engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md`.

## What was built

A tiled, linear-light, multi-frame reconstruction that consumes **caller-supplied subpixel
affine transforms and confidence masks**. It supports native 1x, 1.5x and 2x reconstruction and
an explicitly gated experimental 3x desktop mode.

The reconstruction is not interpolation plus sharpening:

- **Shift-and-add over the union of frames.** Each measured low-resolution sample is placed at
  its true subpixel position on the high-resolution grid and splatted with a narrow Gaussian
  kernel. This creates detail above a single frame's Nyquist limit.
- **Confidence- and noise-weighted fusion.** Sample weight is `confidence * 1/sigma^2`; noise is
  supplied per frame or estimated robustly with a high-pass MAD estimate.
- **Iterative back-projection.** Each frame's measured samples constrain the current estimate
  through a five-tap sensor PSF and a weighted residual back-projection.
- **Edge-preserving regularisation.** A small Perona-Malik diffusion limits noise amplification
  and ringing. It is not an unsharp mask and the output is never sharpened.
- **Tiled delivery.** Tiles are emitted through `sl_sr_tile_cb`; internal working memory is
  bounded by the tile, frame count and transform footprint, not the output image.

The public API is `engine/experimental/superresolution/sr.h`. A CLI accepts external PPM frames
(and CR2 via the existing `sl_raw_develop_file()` primitive), an affine-transform file and PGM
confidence masks.

## Evidence

Host toolchain: gcc 13.3.0, Ubuntu 24.04 under WSL2, AMD Ryzen 7 7700X, `-O2 -std=c99`.
Measured 2026-12-02.

| Check | Result | Evidence |
|---|---|---|
| Regression suite | **45 passed, 0 failed** | `make test` (includes ASan/UBSan clean run) |
| Invariants | Constant image stays constant (<=2 codes) at 1.5x/2x; singular/non-finite transforms rejected; 3x gated | `sr_test` |
| Tiled equivalence | 32x24 tiles vs one whole-image tile: max 1 sRGB code | `sr_test` |
| Bounded memory | 240x180 and 120x90 LR inputs at 2x both peak 332,152 B of working memory with a fixed 64x48 tile; output differs 4x | `sr_test` |
| Known-reference 2x detail | bicubic 16.44 dB / detail 16.11 / SSIM 0.522 / grad 0.318; SR 17.55 dB / detail 16.86 / SSIM 0.694 / grad 0.489; overshoot 0.41% | `sr_bench`, 480x360 reference, 8 simulated frames |
| 1.5x detail | bicubic 17.23 dB; SR 19.92 dB; detail 16.70 -> 19.23; SSIM 0.644 -> 0.851 | `sr_bench` |
| Native 1x fusion | bicubic 21.75 dB; SR 26.94 dB; SSIM 0.899 -> 0.974 | `sr_bench` |
| Experimental 3x | bicubic 16.01 dB; SR 16.52 dB; SSIM 0.406 -> 0.523; sampling-limited, desktop-only | `sr_bench`, 18 frames |
| Single-frame ablation (2x) | 16.57 dB vs 17.55 multi-frame: the gain needs the extra frames | `sr_bench` |
| Negative control: no subpixel diversity | identity capture, 4 identical frames, no back-projection: SR 15.645 dB vs bicubic 15.647 dB (delta 0.002) | `sr_test` |
| Registration ablation | true frames, claimed identity transforms: 17.60 -> 15.35 dB | `sr_bench` |
| Confidence ablation | corrupt frame, no mask 15.68 dB; with mask 17.55 dB | `sr_bench` |
| Noise-aware fusion | one noisy frame, equal weights 16.94 dB / overshoot 2.79%; noise-weighted 17.29 dB / 0.23% | `sr_bench` |
| CLI path | `sr_cli recon` on three 64x48 PPM frames + transforms -> 128x96 PPM; PGM mask accepted | manual integration run |
| Photography freeze | 37/37 recorded hashes unchanged; no frozen file edited | `tools/arm_alpha_build.py` `check_freeze()` |
| Camera evidence | **None.** Simulated sampling and synthetic PPM/PGM only. | - |

The benchmark's reference is synthetic and deliberately stresses the reference Nyquist limit
(zone plate, 3-6 px gratings, slanted edges, texture, radial star). Scores compare the SR path
against bicubic **within this harness**; they are not a photographic-quality prediction. No
genuine multi-frame sequence is present in the repository, so none was benchmarked. `sr_cli`
exists so real sequences can be measured with the same metrics when available.

## Self-review

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions | **Not applicable.** No 30D/chip claim, no register, no timing. Desktop/experimental only; 3x is compiled out under `SL_ENGINE_NO_HOST_IO`. |
| 2 | Firmware identities/addresses | **Not applicable.** None used. |
| 3 | Related-model compatibility | **Not applicable.** No camera compatibility claimed. |
| 4 | Performance estimates | **Measured on host only**, with toolchain and CPU recorded; not extrapolated to DIGIC II. |
| 5 | Install/flash reversibility | **Not applicable.** Nothing is installed, flashed or written to a camera or card. |
| 6 | Real behaviour, not mocks | Real engine binaries, real PPM/PGM/CR2 code paths, real tiling and real CLI. Sensor input is simulated and is labelled as such; no result above `[HOST]`. Negative controls include identity capture, wrong transforms, an unmasked corrupt frame and equal noise weights. |
| 7 | Evidence tag | **`[SRC]` `[HOST]` only.** No `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

Residual risks are recorded as R-70 in `RISK_REGISTER.md`.

## What this does not do

- It does not estimate registration or optical flow; transforms are an input contract.
- It does not validate against real EOS 30D captures, real lens PSFs, moiré, demosaic error or
  rolling shutter.
- It does not provide a camera memory budget or a fixed-point implementation.
- It does not alter the frozen photography surface or the alpha build.
- 3x is experimental and sampling-limited; it is not a 24 MP camera feature and is not proposed
  for one without more frames, a measured PSF and a camera resource budget.
