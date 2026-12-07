# Results — storage-backed tile cache `[SRC]` `[HOST]`, offline

Recorded 2026-12-02. Branch `photo/storage-backed-tiles-05`, base `431e33a`.
WSL Ubuntu 24.04, gcc 13.3.0, GNU Make 4.3, Python 3.12.3, arm-none-eabi-gcc 13.2.1
20231009. Host CPU timings vary between runs; byte counts and cache operations are
deterministic. Nothing here ran on an EOS 30D and no camera media was touched.

## Test suite

`make test` → **424 checks passed, 0 failed** across:

- host store round-trip, size/truncate/remove, short-read rejection, path rejection;
- cache configuration rejection (tiny budget, no files, file smaller than a tile, bad
  channel count);
- spill and dirty-tile eviction with one write per tile, forward write order, full content
  round-trip, RAM within budget;
- in-place update of a spilled tile; bounded-slot exhaustion (`SL_SCR_EBUSY`), drop and reuse;
- cache storage exhaustion (`SL_SCR_ENOSPC`), retry after capacity returns, all tiles intact;
- torn cache-tile write: 50 bytes reach the device, the write reports failure, the tile
  stays dirty, and the retry rewrites the whole tile with no torn bytes left;
- prefetch issue/use, lookahead depth, and the controls *plain load is not a prefetch hit*
  and *depth 0 issues nothing*;
- multi-layer addressing and bounds;
- job completion, whole-image reference equality for a non-multiple 37x29 image with
  clipped edges, source-file CRC unchanged, reopen as a no-op, job-signature mismatch
  rejected (`SL_SCR_ECORRUPT`);
- cancellation after 7 of 20 tiles, resume at 7, only unfinished tiles re-rendered;
- torn journal write (7 bytes reach the device), tail truncated, job recomputed;
- storage exhaustion after a partial prefix, resume with exactly that prefix, final output
  equal to the reference;
- damaged journal record and damaged output tile both roll the resume point back;
- crash cleanup removes only the selected instance's cache and job temp files, preserving
  another instance and an unrelated file;
- bounded file count and per-file cap; source image preserved end to end.

## Negative controls

`make controls` rebuilds the suite three times with one behaviour removed:

```
CONTROL 1 rejected: scratch writes ignore the assigned tile slot
CONTROL 2 rejected: dirty frames are dropped instead of written back
CONTROL 3 rejected: journal trusts a record without checking its output tile

== 3/3 negative controls rejected ==
```

The third control is the one that matters for the resumability claim: without the
output-tile CRC cross-check, the damaged-output test would accept a wrong image.

## ARM portability

`make cross` compiles `sl_scratch.c` and `sl_journal.c` for `armv5te` soft-float
(DIGIC II instruction set): **OK**, `sl_scratch.arm.o` 14,100 B, `sl_journal.arm.o`
6,852 B. This is a compile check only; the host store is POSIX and is not cross-built.

## Benchmark method

8.19 MP (3504x2336), RGB8, 512x512 tiles (35 tiles, 786,432 B each). The RAM window is real
(malloc'ed frames); the device is a byte-accounting store, so no large scratch tree is
written. Source bytes are counted as one read-only pass per frame. Total modelled time =
(cache traffic + source) / rate + measured host compute. Rates 2, 3, 4, 5, 7 MB/s decimal.

Whole-image baselines: single layer 24.6 MB; four inputs plus one output 122.8 MB.

### Cache traffic and operations

| Workload | RAM | Frames | Slots | Read/Write ops | Cache traffic | Source | Dirty evictions | Prefetch used/issued |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| single | 3.5 MB | 4 | 70 | 105 / 70 | 137.6 MB | 24.6 MB | 66 | 1 / 36 |
| single | 4 MB | 5 | 70 | 104 / 70 | 136.8 MB | 24.6 MB | 65 | 2 / 36 |
| single | 8 MB | 10 | 70 | 70 / 70 | 110.1 MB | 24.6 MB | 60 | 36 / 36 |
| single | 16 MB | 21 | 70 | 70 / 70 | 110.1 MB | 24.6 MB | 49 | 36 / 36 |
| single | 32 MB | 42 | 70 | 54 / 62 | 91.2 MB | 24.6 MB | 27 | 27 / 27 |
| composite-4 | 3.5 MB | 4 | 80 | 35 / 35 | 55.1 MB | 98.2 MB | 35 | 0 / 0 |
| composite-4 | 4 MB | 5 | 80 | 35 / 35 | 55.1 MB | 98.2 MB | 35 | 0 / 0 |
| composite-4 | 8 MB | 10 | 80 | 35 / 35 | 55.1 MB | 98.2 MB | 35 | 0 / 0 |
| composite-4 | 16 MB | 21 | 80 | 35 / 35 | 55.1 MB | 98.2 MB | 35 | 0 / 0 |
| composite-4 | 32 MB | 42 | 80 | 34 / 34 | 53.5 MB | 98.2 MB | 34 | 0 / 0 |

Measured host time (including staging) was 20–75 ms, so storage dominates every row.

### Modelled total seconds

| Workload | RAM | 2 MB/s | 3 MB/s | 4 MB/s | 5 MB/s | 7 MB/s |
|---|---:|---:|---:|---:|---:|---:|
| single | 3.5 MB | 81.11 | 54.08 | 40.57 | 32.46 | 23.19 |
| single | 4 MB | 80.72 | 53.82 | 40.37 | 32.30 | 23.08 |
| single | 8 MB | 67.35 | 44.91 | 33.69 | 26.95 | 19.26 |
| single | 16 MB | 67.35 | 44.91 | 33.69 | 26.96 | 19.26 |
| single | 32 MB | 57.92 | 38.63 | 28.98 | 23.19 | 16.57 |
| composite-4 | 3.5 MB | 76.70 | 51.16 | 38.38 | 30.72 | 21.96 |
| composite-4 | 4 MB | 76.70 | 51.16 | 38.38 | 30.72 | 21.96 |
| composite-4 | 8 MB | 76.70 | 51.16 | 38.38 | 30.72 | 21.96 |
| composite-4 | 16 MB | 76.71 | 51.16 | 38.39 | 30.73 | 21.97 |
| composite-4 | 32 MB | 75.94 | 50.65 | 38.01 | 30.43 | 21.76 |

### What the numbers say

- **Storage dominates.** At 2–7 MB/s the host compute component is below 0.1% of the
  modelled total. Cache design and I/O volume, not per-pixel work, set the runtime.
- **RAM below one frame's worth of tiles costs extra reads.** `single` at 3.5 MB performs
  105 reads and 137.6 MB of cache traffic (25% over the 110 MB ideal) because prefetched
  frames are evicted before use (1/36 hits). At 8 MB the same workload needs exactly 70
  reads, 110.1 MB and 36/36 prefetch hits; at 32 MB it drops to 91.2 MB because the last
  outputs stay resident until assembly.
- **The composite is source-bound.** Four streaming inputs plus one output fit in 4
  frames, so inputs never spill; only finished outputs are written once and read once
  (55.1 MB). The 98.2 MB source read dominates. At 32 MB the output spill mostly stops
  (53.5 MB).
- **A 256 MB free-RAM camera budget would avoid the scratch entirely** for this frame:
  four inputs plus output need 122.8 MB. The cache is for the cases where the engine can
  only be granted 3–32 MB, as on the 30D class.
- **Prefetch is worth having only above a threshold.** With fewer than ~10 frames it
  loses to eviction; from 8 MB upward it removes the reread cost.

## Limits

- The storage device is modelled, not measured. A real CF card's seek/erase behaviour,
  write amplification and contention with Canon firmware are not represented.
- Host compute is measured on an x86-64 WSL build; DIGIC II throughput is unknown and is
  not claimed.
- Scratch files are transient. Crash recovery re-renders all non-journaled tiles; only the
  output file and journal are durable.
- No OS swap, camera storage, flash write or bootflag access is implemented or exercised.
- The 37x29 tests are geometry/behaviour tests, not image-quality evidence.
