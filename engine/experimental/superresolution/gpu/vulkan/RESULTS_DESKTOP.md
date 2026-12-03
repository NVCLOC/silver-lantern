# Desktop super-resolution backend benchmark

Status: **[SRC] [HOST] only.** No camera, ARM, emulator or photographic claim.
Produced by `tools/bench_sr_desktop.py` through the real desktop bridge
(RAW development, registration, journaled fusion bands, film and TIFF encode).

## Host and input

- Platform: Windows-11-10.0.26200-SP0
- Python: 3.12.10
- Input: CR2 `IMG_8676.CR2` (genuine EOS 30D, 3504x2334 active crop)
- Exposures: 2
- Multi-frame sequence: **no** (the same genuine frame was duplicated; throughput and CPU/GPU agreement only, not a burst or a detail-gain result)
- Scales: 1x, 1.5x, 2x, 3x
- Memory budget: 1024 MiB host, 256 MiB GPU cap
- Vulkan probe: compiled=True, available=True
- GPU 0: NVIDIA GeForce RTX 4060 (discrete), 1.4.357 / driver 621.4.0, heap 7956.0 MiB, supported
- GPU 1: AMD Radeon(TM) Graphics (integrated), 1.4.315 / driver 2.0.353, heap 10815.0 MiB, supported

Wall time is the complete bridge call (RAW development, registration, all bands,
film and encode) for one export. GPU timing includes the first context and
pipeline creation, because it is measured through the bridge and is not
discarded as a warm-up. Agreement compares the full output RGB to the
CPU run at the same scale and tile plan.

## Results

| scale | backend | used | device | wall s | peak RSS MiB | device peak MiB | transfer MiB | max diff | mean diff | PSNR dB | note |
|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| 1x | cpu | cpu | - | 34.99 | 67.4 | 0.0 | 0.0 | - | - | - |  |
| 1x | auto | vulkan | NVIDIA GeForce RTX 4060 | 2.98 | 121.9 | 2.9 | 456.7 | 1 | 0.000004 | 102.44 |  |
| 1x | vulkan:1 | vulkan | AMD Radeon(TM) Graphics | 5.51 | 105.1 | 2.9 | 456.7 | 1 | 0.000004 | 102.03 |  |
| 1.5x | cpu | cpu | - | 50.55 | 67.4 | 0.0 | 0.0 | - | - | - |  |
| 1.5x | auto | vulkan | NVIDIA GeForce RTX 4060 | 4.54 | 121.9 | 1.7 | 663.4 | 1 | 0.000025 | 94.07 |  |
| 1.5x | vulkan:1 | vulkan | AMD Radeon(TM) Graphics | 5.51 | 105.7 | 1.7 | 663.4 | 1 | 0.000119 | 87.39 |  |
| 2x | cpu | cpu | - | 57.52 | 67.4 | 0.0 | 0.0 | - | - | - |  |
| 2x | auto | vulkan | NVIDIA GeForce RTX 4060 | 7.02 | 122.6 | 1.3 | 886.7 | 1 | 0.000001 | 106.81 |  |
| 2x | vulkan:1 | vulkan | AMD Radeon(TM) Graphics | 8.50 | 105.9 | 1.3 | 886.7 | 1 | 0.000001 | 109.18 |  |
| 3x | cpu | cpu | - | 100.89 | 67.4 | 0.0 | 0.0 | - | - | - |  |
| 3x | auto | vulkan | NVIDIA GeForce RTX 4060 | 11.50 | 171.3 | 1.1 | 1631.7 | 1 | 0.000035 | 92.68 |  |
| 3x | vulkan:1 | vulkan | AMD Radeon(TM) Graphics | 11.07 | 107.8 | 1.1 | 1631.7 | 1 | 0.000040 | 92.16 |  |

## Limits

- Host-only evidence on this machine and these drivers. Another GPU, driver,
  power state or Vulkan implementation can produce different numbers.
- The output is 8-bit sRGB TIFF from the desktop path; the comparison is to the
  CPU backend, not to an analytic reference.
- A duplicated frame is not a multi-frame capture: it measures the GPU/CPU
  path, resource use and numerical agreement, not an SR detail gain.

## Reproduce

```sh
python tools/bench_sr_desktop.py \
  --cr2 IMG_8676.CR2 --duplicate 2 \
  --scales 1x,1.5x,2x,3x --backends cpu,auto,vulkan:1 \
  --ram-budget-mb 1024 --vram-budget-mb 256 \
  --report engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md
```

For a genuine burst or SLN container, pass `--sln sequence.sln` (all entries)
or list the CR2 files with `--cr2 ...`; the report then labels the input as a
caller-supplied multi-frame sequence instead of a duplicated frame.
