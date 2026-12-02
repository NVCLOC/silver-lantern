# Multi-frame super-resolution benchmark

Reference: 480x360 synthetic high-resolution scene (zone plate, slanted
edges, gratings near Nyquist, texture, radial star, chroma).  Frames are
simulated by integrating that reference over each sensor pixel, applying
known subpixel translation/rotation/scale, adding Gaussian noise in linear
light and quantising to sRGB8.  Metrics exclude an 8 px border.

Noise sigma: 0.0040 (linear).  Frames: 8 (3x uses 18 unless --frames is
given).  Iterations: 5.  Kernel: auto.  Lambda: 0.080.  PSF: 0.55 LR px.
Seed: 20261202.

| variant | PSNR dB | detail dB | grad ratio | SSIM | flat noise | overshoot | time s | peak B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **1x** | | | | | | | |
| bicubic (frame 0)  |  21.754 |  21.260 |  0.620 | 0.8994 |  0.1011 |   0.00% |     0.00 |        0 |
| multi-frame SR     |  26.941 |  26.516 |  0.792 | 0.9738 |  0.0627 |   0.00% |     2.62 |  4683696 |
| **1.5x** | | | | | | | |
| bicubic (frame 0)  |  17.232 |  16.701 |  0.425 | 0.6440 |  0.1631 |   0.00% |     0.00 |        0 |
| multi-frame SR     |  19.919 |  19.232 |  0.640 | 0.8506 |  0.1140 |   0.10% |     1.60 |  2875872 |
| **2x** | | | | | | | |
| bicubic (frame 0)  |  16.436 |  16.111 |  0.318 | 0.5223 |  0.1816 |   0.00% |     0.00 |        0 |
| multi-frame SR     |  17.551 |  16.864 |  0.489 | 0.6937 |  0.1572 |   0.41% |     1.29 |  2124592 |
| single-frame SR    |  16.566 |  16.146 |  0.455 | 0.5756 |  0.1767 |   0.07% |     0.06 |  1233796 |
| **3x*** | | | | | | | |
| bicubic (frame 0)  |  16.012 |  15.981 |  0.219 | 0.4059 |  0.1861 |   0.11% |     0.00 |        0 |
| multi-frame SR     |  16.518 |  16.061 |  0.324 | 0.5225 |  0.1838 |   0.46% |     1.77 |  2322504 |

### 2x ablations

| variant | PSNR dB | detail dB | grad ratio | SSIM | flat noise | overshoot | time s | peak B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| registered + conf  |  17.596 |  17.065 |  0.573 | 0.8168 |  0.1581 |   0.35% |     0.35 |  1760760 |
| no registration    |  15.349 |  15.859 |  0.274 | 0.4642 |  0.1898 |   0.09% |     0.36 |  1747320 |
| corrupt, no mask   |  15.675 |  16.686 |  0.534 | 0.7933 |  0.1585 |   0.35% |     0.35 |  1587648 |
| corrupt, masked    |  17.552 |  17.025 |  0.574 | 0.8118 |  0.1581 |   0.35% |     0.33 |  1760760 |
| one noisy, equal   |  16.942 |  16.846 |  0.655 | 0.7195 |  0.1604 |   2.79% |     0.34 |  1760760 |
| one noisy, weighted |  17.294 |  16.843 |  0.570 | 0.7843 |  0.1604 |   0.23% |     0.34 |  1760760 |

Total benchmark wall/CPU time: 10.28 s

`3x*` is the experimental desktop-only mode.  All results are [HOST] on
simulated sampling; they are not camera evidence.  No genuine multi-frame
capture sequence is present in the repository; `sr_cli recon` accepts
external PPM/PGM sequences and caller-supplied transforms, so real captures
can be benchmarked with the same metrics when available.

Process peak RSS: 15.0 MiB
