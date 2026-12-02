# Vulkan SR backend — measured results

Status: **experimental host result `[SRC]` `[HOST]` only.** No camera, ARM or
emulator claim. Every number below was produced by `sr_gpu_bench.exe` on the
host described here; nothing is modelled or extrapolated.

## Host and build

- CPU: AMD Ryzen 7 7700X (single-threaded reconstruction).
- OS: Windows 11, native `.exe` execution. The tools were built from WSL.
- GPU 0: NVIDIA GeForce RTX 4060, 8188 MiB, driver 621.01, Vulkan 1.4.357.
- GPU 1: AMD Radeon(TM) Graphics (integrated), driver 32.0.21036.18,
  Vulkan 1.4.315.
- Compiler: `x86_64-w64-mingw32-gcc (GCC) 13-win32`, `-O2 -std=c99`.
- Shaders: `glslangValidator` 15.1.0, `--target-env vulkan1.1`.
- Build: `make -f Makefile.win` from
  `engine/experimental/superresolution`; run `./sr_gpu_bench.exe`.
- The CPU baseline in this file is the same C99 source compiled with the same
  mingw toolchain and run natively on Windows, so CPU and GPU rows are
  like-for-like. Linux/WSL CPU timings in `../RESULTS.md` are a different host
  binary and are not mixed into the speedup ratios.

## Configuration

Reference scene 480x360 (synthetic zone plate, slanted edges, gratings, texture,
radial star, chroma), captured through simulated sensor sampling at the stated
scale. Noise sigma 0.004 linear, 8 frames (3x uses 18), 5 back-projection
iterations, lambda 0.08, PSF 0.55 LR pixel, engine tile plan (192x96 for these
scenes unless stated). Each wall time is the median of 5 runs of the complete
`sl_sr_reconstruct()` call: extraction, upload, all GPU stages, download and
sRGB encoding. The first GPU run (context and pipeline creation) is a discarded
warm-up.

## End-to-end throughput, all scales

| scale | frames | CPU s | RTX 4060 s | RTX speedup | Radeon iGPU s | Radeon speedup | max diff RTX / Radeon | agreement PSNR RTX / Radeon |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1x | 8 | 2.617 | 0.022 | **119.55x** | 0.075 | **34.75x** | 1 / 1 | 83.18 / 82.70 dB |
| 1.5x | 8 | 1.477 | 0.017 | **87.87x** | 0.063 | **23.59x** | 2 / 2 | 83.46 / 83.32 dB |
| 2x | 8 | 1.064 | 0.011 | **100.05x** | 0.039 | **27.19x** | 4 / 5 | 80.67 / 81.35 dB |
| 3x* | 18 | 1.908 | 0.013 | **151.69x** | 0.064 | **29.93x** | 1 / 1 | 81.46 / 81.37 dB |

`*` desktop-only experimental scale. Speedup is CPU median wall divided by the
device median wall for the same inputs and tile plan.

## 2x detail: throughput, VRAM and transfer

| backend | device | wall s | output MP/s | speedup | peak device MiB | transfer MiB | transfer / wall | peak host MiB |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| CPU | portable C99 | 1.064 | 0.16 | - | - | - | - | 2.03 |
| Vulkan | RTX 4060 | 0.011 | 16.24 | 100.05x | 3.4 | 10.6 | 10.3% | 1.02 |
| Vulkan | Radeon iGPU | 0.039 | 4.41 | 27.19x | 3.4 | 10.6 | 3.0% | 1.02 |

- Peak device is the backend's own Vulkan allocation peak (storage plus
  coherent staging), not total board VRAM. Device-local heaps reported by the
  driver are 7,956 MiB (RTX 4060) and 10,815 MiB (Radeon iGPU).
- Transfer is the measured host staging copy time; it is 10.6 MiB for the whole
  2x run and 10.3%/3.0% of end-to-end wall time on the two devices. All staging
  memory selected cached+coherent host-visible memory; with write-combined
  staging the same run moved the same bytes but spent most of its wall time in
  the copies.
- CPU peak host working memory is 2.03 MiB for the 2x run; the GPU path leaves
  the host working set at 1.02 MiB because the reconstruction buffers live on
  the device.

## Stage priority: measured split at 2x

`--iterations 0` disables back-projection and regularisation, leaving stage A
plus extraction/upload/encode. Both rows are measured runs, median of 5.

| variant | CPU s | RTX 4060 s | RTX speedup | Radeon iGPU s | Radeon speedup |
|---|---:|---:|---:|---:|---:|
| stage A only, no back-projection | 0.037 | 0.007 | 5.26x | 0.013 | 2.86x |
| full reconstruction | 1.064 | 0.011 | 100.05x | 0.039 | 27.19x |

On the CPU the remaining back-projection + regularisation accounts for
1.027 s of the 1.064 s full run (96.5%); on the GPU the same remaining work is
4 ms of 11 ms (RTX) and 26 ms of 39 ms (Radeon iGPU). This is why the backend
spends its kernels on stage B, not on the cheap host extraction.

## Alternative tile size

An explicit 256x192 high-resolution tile reduces halo re-extraction and transfer
for both backends. Both columns use the same explicit tile.

| backend | wall s | speedup | peak device MiB | transfer MiB | transfer / wall |
|---|---:|---:|---:|---:|---:|
| CPU | 0.948 | - | - | - | - |
| Vulkan RTX 4060 | 0.007 | 133.14x | 6.6 | 8.5 | 13.4% |
| Vulkan Radeon iGPU | 0.032 | 29.27x | 6.6 | 8.5 | 3.6% |

The engine default plan is 192x96 after the tile-height fix described below; the
explicit tile is a caller choice, not a special case in the backend.

## Numerical agreement

All values compare the GPU image to the CPU reference image on identical
captured frames and identical tiling.

| scale | device | max abs sRGB code | mean abs code | PSNR | channel values >1 code | channel values >2 codes |
|---|---|---:|---:|---:|---:|---:|
| 1x | RTX 4060 | 1 | 0.0003 | 83.18 dB | 0.0000% | 0.0000% |
| 1x | Radeon iGPU | 1 | 0.0003 | 82.70 dB | 0.0000% | 0.0000% |
| 1.5x | RTX 4060 | 2 | 0.0003 | 83.46 dB | 0.0008% | 0.0000% |
| 1.5x | Radeon iGPU | 2 | 0.0003 | 83.32 dB | 0.0008% | 0.0000% |
| 2x | RTX 4060 | 4 | 0.0004 | 80.67 dB | 0.0025% | 0.0010% |
| 2x | Radeon iGPU | 5 | 0.0004 | 81.35 dB | 0.0015% | 0.0008% |
| 3x* | RTX 4060 | 1 | 0.0005 | 81.46 dB | 0.0000% | 0.0000% |
| 3x* | Radeon iGPU | 1 | 0.0005 | 81.37 dB | 0.0000% | 0.0000% |

Quality against the known reference is unchanged at the reported precision:
2x CPU, RTX 4060 and Radeon iGPU all score PSNR 17.55 dB, detail 16.86 dB,
SSIM 0.6937.

The focused agreement test (`sr_vk_test.exe --require-gpu`, 160x120 reference,
5 frames, 2x, confidence-masked) reports max 1 code and 90.96 dB on the RTX
4060, max 0 for stage A alone, max 1 with the mask, **17/17 checks passed**. The
same suite passes 17/17 on Mesa lavapipe in WSL (CPU-class Vulkan device), and
61/61 on the unchanged CPU suite. With no ICD (`VK_ICD_FILENAMES=/nonexistent`)
and with an impossible device index, the backend is refused, the reason is
reported, and the CPU image is byte-identical to the CPU reference.

## Tile-plan finding

While preparing the benchmark, `sr_choose_tiles()` was found to apply
`sl_tile_height_for_ram()` as an extra cap even though that helper already
divides by the row width. The default 480x360 2x run therefore used 192x5
tiles, re-extracting halos 96 times. The experimental planner now relies on its
own per-tile byte estimate (`sr_estimate_tile_bytes`), which already includes
the padded tile, all frame supports and the residual buffers. Measured effect on
the CPU path for the same 2x configuration: 4.287 s before, 1.064 s after. The
shared engine helper was not modified.

## Reproduce

```sh
cd engine/experimental/superresolution
make -f Makefile.win
./sr_vk_test.exe --require-gpu
./sr_gpu_bench.exe --report RESULTS_GPU.md          # 2x, engine tile plan
./sr_gpu_bench.exe --iterations 0 --reps 5          # stage A split
./sr_gpu_bench.exe --tile 256x192 --reps 5          # alternative tile
```
