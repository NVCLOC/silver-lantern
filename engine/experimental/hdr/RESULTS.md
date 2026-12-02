# HDR reconstruction benchmark results

Synthetic analytic reference, 12-bit RAW brackets, no real photograph.
Host: WSL2 Ubuntu 24.04, gcc 13.3.0, `-O2 -std=c99`. `[HOST]` only.

| frames | tile | ms | Mpx/s | peak B | log2 RMSE | ghost MAE |
|---:|---|---:|---:|---:|---:|---:|
| 2 | 64x32 | 122.3 | 5.0 | 227744 | 1.5671 | 0.20574 |
| 4 | 64x32 | 452.9 | 2.7 | 227744 | 0.0088 | 0.00020 |
| 8 | 64x32 | 896.6 | 2.7 | 227744 | 0.0022 | 0.00016 |
| 16 | 64x32 | 1760.4 | 2.8 | 227744 | 0.0012 | 0.00016 |
| 64 | 64x32 | 7315.4 | 2.7 | 227744 | 0.0006 | 0.00004 |

Deghost ablation, 8 frames: on 0.00016, off 0.00541 (32.9x lower).

Tile invariance, 8 frames: 64x32 vs 128x64 is bit-identical.

Peak working set at 32x24 tiles: 2 frames 85984 B, 64 frames 85984 B (constant).
Peak reconstructed radiance at 8 frames: 25.45 (reference peak is above the brightest single exposure).
