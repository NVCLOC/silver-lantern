# Experimental multi-frame super-resolution

Status: **experimental, host-verified `[SRC]` `[HOST]` only.** This directory is outside the
frozen photography surface (`docs/PHOTOGRAPHY_FREEZE.sha256`) and is not linked into the ARM
alpha. It makes no camera claim and is not a deployment.

The module reconstructs a higher-resolution image from several low-resolution frames whose
subpixel transforms and confidence masks are supplied by the caller. It does **not** guess
registration. Reconstruction happens in linear light and produces a genuinely new sampling of
the scene; bicubic interpolation is only the sampling operator, never the source of the extra
detail.

## Build and run

Run through WSL Bash from this directory:

```sh
make                 # sr_test, sr_bench, sr_cli (portable CPU only)
make test            # 61 checks: invariants, tiling, ablations, negatives
make bench           # writes RESULTS.md
make test-vk         # optional Vulkan backend + agreement/refusal tests
make shaders         # regenerate embedded SPIR-V (needs glslang-tools)
```

The optional desktop Vulkan backend lives in `gpu/vulkan/` and is not part of
the embedded engine. It is built only for host tools; the default `make` above
never includes it. A native Windows GPU build and its measured results are in
[`gpu/vulkan/README.md`](gpu/vulkan/README.md) and
[`gpu/vulkan/RESULTS_GPU.md`](gpu/vulkan/RESULTS_GPU.md).

`sr_cli` reconstructs an external sequence:

```sh
sr_cli recon --scale 2 --transforms t.txt --out out.ppm f0.ppm f1.ppm f2.ppm
sr_cli recon --scale 2 --transforms t.txt --out out.ppm --raw f0.cr2 f1.cr2 ...
```

`t.txt` has one line per frame (blank and `#` lines ignored):

```
# a b tx c d ty [confidence.pgm|-] [gain] [noise_sigma]
1 0  0.00  0 1  0.00  - 1.0 0.0
1 0  0.37  0 1 -0.21  conf1.pgm 1.0 0.004
1 0 -0.41  0 1  0.29  - 1.0 0.004
```

The transform maps frame coordinates to the reference frame:

```
ref_x = a*frame_x + b*frame_y + tx
ref_y = c*frame_x + d*frame_y + ty
```

Coordinates are continuous boundary coordinates: pixel `(i,j)` spans `[i,i+1) x [j,j+1)`, so
its centre is `(i+0.5, j+0.5)`. A translation of `(+0.37, -0.21)` means the frame content
appears 0.37 px right and 0.21 px up relative to the reference. Confidence masks are 8-bit PGM
(`P5`, maxval 255): 0 means untrusted, 255 fully trusted. `--raw` develops each CR2 through the
existing bounded-memory `sl_raw_develop_file()` path before reconstruction.

Programmatic use is in `sr.h`: fill `sl_sr_frame[]` and call `sl_sr_reconstruct()` (tile
callback) or `sl_sr_reconstruct_image()` (convenience). The caller owns all frame and mask
memory.

## Algorithm

1. **Linear-light preparation.** Each sRGB8 frame is converted to float linear RGB with the
   engine's `sl_srgb8_to_linear()`. The optional confidence mask and per-frame gain are applied
   here. Per-frame noise is supplied or estimated robustly from the median absolute high-pass
   response (MAD), and becomes a `1/sigma^2` fusion weight.
2. **Shift-and-add (non-uniform interpolation).** Every measured low-resolution sample is
   placed at its true subpixel position on the high-resolution grid and splatted with a narrow
   Gaussian reconstruction kernel. This is the step that creates detail above one frame's
   Nyquist limit: it uses the *union* of all frames' samples, not a per-frame interpolation.
   Weights combine confidence, noise and the kernel. High-resolution pixels with no support
   fall back to per-frame bicubic fusion, so no holes are emitted.
3. **Iterative back-projection.** For each frame, the current estimate is sampled at the
   measured low-resolution sample positions through a five-tap sensor PSF, the residual is
   weighted by confidence and noise, and the residual is splatted back onto the high-resolution
   grid. This uses the measured data as constraints rather than sharpening the interpolant.
4. **Edge-preserving regularisation.** A Perona-Malik-style diffusion with a small step limits
   noise amplification and ringing while preserving strong gradients.
5. **Encode.** Linear values are clamped and encoded through `sl_linear_to_srgb8()`.

`iterations=0` or `lambda=0` disable the corresponding stage, which is how the
negative controls isolate their contributions (`relaxation` is clamped to 0.05..1.5, so it
cannot disable back-projection). Bicubic is never applied as a final sharpening
pass.

## Scales and 3x

`SL_SR_NATIVE` (1x), `SL_SR_1_5X` (3/2) and `SL_SR_2X` use the same reconstruction. Native
resolution is still useful: it fuses subpixel samples without changing the grid and reduces
noise. The 3x mode is desktop-only and experimental:

- `SL_SR_3X_EXPERIMENTAL` requires `opts.allow_3x = 1`.
- Builds with `SL_ENGINE_NO_HOST_IO` reject it even if the flag is set (`SL_SR_HAVE_3X`).
- With realistic frame counts 3x is sampling-limited; its default reconstruction kernel is
  wider so it does not manufacture false detail. The benchmark reports the modest, honest gain.

## Memory model

Reconstruction is tiled in both axes and delivered through `sl_sr_tile_cb`; no full output
buffer is needed inside the module. Working memory is bounded by the high-resolution tile plus
its halo, the low-resolution support of each frame for that tile, one residual buffer and one
temporary regularisation buffer. It does not grow with the output image.

`opts.ram_budget` (default 16 MiB) feeds the engine's `sl_tile_height_for_ram()` and a detailed
per-tile estimate. `sl_sr_stats.peak_working_bytes` reports the true peak; the output buffer, if
the caller uses `sl_sr_reconstruct_image()`, is excluded and reported separately as
`output_bytes`.

Measured (`sr_test`): with a fixed 64x48 tile and three frames, a 240x180 LR input (480x360
output) and a 120x90 LR input (240x180 output) both peak at **332,152 B** of internal working
memory, while output bytes differ 4x. The tiled result matches a single whole-image tile to
within 1 sRGB code.

## Benchmark

`sr_bench` generates a known 480x360 linear-light reference (radial zone plate, slanted edges,
gratings near Nyquist, pseudo-random texture, radial star, chroma structure), integrates it over
simulated sensor pixels at known subpixel translation/rotation/scale, adds Gaussian noise and
quantises to sRGB8. It compares against linear-light bicubic upscaling of frame 0, and reports
PSNR, detail-band PSNR (luma minus a 3x3 box), gradient ratio, SSIM, flat-region noise,
overshoot and time/RAM. The 2x section also reports a single-frame ablation.

Final measured run (`RESULTS.md`, gcc 13.3.0, Ubuntu 24.04/WSL2, AMD Ryzen 7 7700X):

| scale | frames | bicubic PSNR | SR PSNR | bicubic detail | SR detail | bicubic SSIM | SR SSIM | SR overshoot | SR time | peak working |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1x | 8 | 21.75 | **26.94** | 21.26 | **26.52** | 0.899 | **0.974** | 0.00% | 2.6 s | 4.7 MB |
| 1.5x | 8 | 17.23 | **19.92** | 16.70 | **19.23** | 0.644 | **0.851** | 0.10% | 1.6 s | 2.9 MB |
| 2x | 8 | 16.44 | **17.55** | 16.11 | **16.86** | 0.522 | **0.694** | 0.41% | 1.3 s | 2.1 MB |
| 3x* | 18 | 16.01 | **16.52** | 15.98 | **16.06** | 0.406 | **0.523** | 0.46% | 1.8 s | 2.3 MB |

The default tile planner previously used 192x5 tiles because it applied
`sl_tile_height_for_ram()` (which already divides by the row width) as a second
cap. It now relies on `sr_estimate_tile_bytes()`, which already covers the
padded tile, every frame's support and the residual buffers; the shared engine
helper was not changed. The table above is the same CPU path with the corrected
192x96 default. `gpu/vulkan/RESULTS_GPU.md` records both the corrected CPU
baseline and the measured GPU speedups.

`*` desktop-only experimental. 2x single-frame SR reaches 16.57 dB / detail 16.15; the
multi-frame gain is therefore from fusion, not from back-projection alone.

2x ablations (320x240 reference, 6 frames):

| variant | PSNR | detail | SSIM | flat noise | overshoot |
|---|---:|---:|---:|---:|---:|
| registered + confidence | 17.60 | 17.07 | 0.817 | 0.158 | 0.35% |
| claimed identity (no registration) | 15.35 | 15.86 | 0.464 | 0.190 | 0.09% |
| corrupt frame, no mask | 15.68 | 16.69 | 0.793 | 0.159 | 0.35% |
| corrupt frame, masked | **17.55** | 17.03 | **0.812** | 0.158 | 0.35% |
| one noisy frame, equal weights | 16.94 | 16.85 | 0.720 | 0.160 | 2.79% |
| one noisy frame, noise-weighted | **17.29** | 16.84 | **0.784** | 0.160 | **0.23%** |

The no-registration and no-detail controls are the negative controls: the first shows that
wrong transforms hurt sharply; the identity control in `sr_test` shows that fusion of identical
frames stays within 0.01 dB of bicubic. The confidence row shows that rejecting corrupted
samples recovers the clean result; the noise row shows the `1/sigma^2` weighting reduces
ringing/overshoot by an order of magnitude.

## Reuse and invariants

- `engine/src/image.[ch]` for frame I/O and buffers.
- `engine/src/color.[ch]` for the sRGB <-> linear bridge; all fusion and reconstruction is in
  linear light.
- `engine/src/raw_dev.[ch]` in `sr_cli --raw` for bounded-memory CR2 development.

The RAM-to-tile bound is computed by the experimental module's own
`sr_estimate_tile_bytes()`. It does not call `sl_tile_height_for_ram()`: that
helper returns a height that has already been divided by the row width, so using
it as an additional cap produced 192x5 tiles for a 480x360 2x output.
- No source in the frozen photography manifest was changed. The freeze gate reports 37/37
  recorded hashes unchanged.

## Limits and risks

- **No genuine sequence was available in the repository.** No `.CR2` or other multi-frame
  capture sequence is present, so the measured results use simulated sensor sampling from a
  known high-resolution reference. `sr_cli recon` is the path for real sequences; it was
  exercised on real PPM/PGM files but those are synthetic too. See R-70.
- No camera, ARM, emulator or resource measurement. Float-per-pixel reconstruction is a
  desktop/experimental design; it is not proposed for the DIGIC II hot path.
- The optional Vulkan backend is host-only and outside the embedded engine. Its measured
  speedups, VRAM and numerical agreement are in `gpu/vulkan/RESULTS_GPU.md`; they are
  `[HOST]` evidence on one two-GPU desktop, not a camera or deployment claim.
- Transform accuracy is the dominant real-world dependency. The module does not estimate
  registration; a wrong transform is worse than bicubic (ablation above). Confidence masks are
  the caller's mechanism for rejecting unreliable regions.
- 3x is sampling-limited and only slightly better than bicubic on the measured scene. It is
  desktop-only and must not be presented as a camera feature.
- The benchmark scene is synthetic and deliberately contains high-frequency structure near the
  reference Nyquist limit. Scores are comparative within this harness, not a prediction of
  photographic quality on real 30D captures.
- `[HOST]` success is not evidence of camera compatibility (project verification rule).
