# Storage-backed tile cache (experimental)

Status: **`[SRC]` `[HOST]`, offline.** This is an experimental host module. It is not
part of the frozen `v0.1.0-alpha` release, it does not run on the EOS 30D, and it makes no
claim about camera storage.

## What it is

A bounded, portable tile cache for computational-photography jobs whose working set does
not fit in RAM. Tiles spill to a caller-supplied byte store, come back on demand, and
dirty tiles are written back instead of being dropped. A resumable job layer on top keeps
finished output tiles in a stable file plus an append-only journal, so a cancelled or
storage-starved run continues from the first unfinished tile.

It is deliberately **not**:

- operating-system swap or a virtual-memory replacement;
- a camera filesystem, ATA/FAT driver or flash writer;
- a durable cache (scratch files are transient and trimmed on open);
- a replacement for `engine/src/tile.c`, which bounds *whole-image* passes in RAM.

No code here opens a source image for writing, writes the bootflag, touches flash, or
addresses Canon hardware. All persistence is through the abstract `sl_store` callbacks.

## Files

| File | Role |
|---|---|
| `sl_scratch.h/.c` | storage contract, tile cache, prefetch, CRC-32, temp cleanup |
| `sl_journal.h/.c` | resumable job, output file, append-only journal and recovery |
| `sl_store_file.h/.c` | POSIX host-directory store (tests) |
| `sl_store_sim.h/.c` | capacity, rate and fault-injection wrapper (tests) |
| `test_scratch.c` | [HOST] test suite (files, simulated device, jobs) |
| `controls.py` | negative controls: each removes one behaviour, suite must fail |
| `bench_scratch.c` | RAM/storage benchmark matrix |
| `RESULTS.md` | recorded run, benchmark tables and limits |

## Model and invariants

- **Geometry.** The image is cut into `tiles_x * tiles_y` full-size tiles (edge tiles are
  zero-padded). `layers` aligned layers share the geometry, so a four-frame composite can
  stage inputs in layers 1..4 and keep its output in layer 0. Indices are layer-major;
  `sl_scratch_index(c, layer, tx, ty)` builds one.
- **RAM window.** All frames are allocated at open. `frames = floor((budget - metadata) /
  tile_bytes)`, at least two (one for a single-tile image). A frame is pinned only while
  the caller holds the tile; eviction is LRU over unpinned frames.
- **Bounded scratch files.** At most `max_files` files, each capped at `max_file_bytes`.
  Slots are `min(layers * tiles, max_files * floor(max_file_bytes / tile_bytes))`. A slot
  is a fixed tile-sized extent, so the maximum scratch footprint is
  `slots * tile_bytes <= max_files * max_file_bytes`.
- **Sequential I/O.** Slots are allocated from a forward-moving cursor and wrap only when
  every slot has been consumed. Cache writes therefore walk each file's extents in order;
  `seq_reads`/`seq_writes` count contiguous operations. Reads for prefetch are issued in
  ascending tile order.
- **Dirty-tile eviction.** A dirty frame is written to its slot before the frame is
  reused. A failed write leaves the tile dirty so a retry rewrites the whole tile. The
  cache never treats a partial tile write as valid.
- **Transient cache, durable job.** Opening a cache truncates its own `slc<instance>_*`
  files; it never touches `slj<instance>_*`. A job writes each finished tile to
  `slj...out` at a fixed offset, then appends a checksummed 32-byte record to
  `slj...jnl`. On open, records are validated (CRC, job signature, sequence, length) and
  cross-checked against the output tile; recovery keeps the longest valid prefix, truncates
  the torn tail and resumes there.
- **Original images.** The module never writes a source path. Callers open sources
  read-only; the tests hash the original PPM before and after every job.

### Stop conditions

| Condition | Result | State left behind |
|---|---|---|
| Caller cancels | `SL_SCR_ECANCEL` between tiles | journal prefix intact; resume continues |
| Journal torn write | `SL_SCR_EIO` from the append | prefix intact; torn tail truncated on reopen |
| Output tile write fails | `SL_SCR_ENOSPC`/`SL_SCR_EIO` | tile not journaled; rewritten on resume |
| Cache write fails | error to the caller, tile stays dirty | retry or abandon the transient cache |
| Storage full | `SL_SCR_ENOSPC` | job prefix intact; resumes when space returns |
| All scratch slots live | `SL_SCR_EBUSY` | caller drops consumed tiles; data already stored is intact |
| Crash | — | `sl_scratch_cleanup(store, instance)` removes only that instance's temp files |

## Sizing

```
tile_bytes   = tile_w * tile_h * channels
frames       = floor((ram_budget - metadata) / tile_bytes)        # >= 2
scratch      = min(layers * tiles_x * tiles_y,
                   max_files * floor(max_file_bytes / tile_bytes))
live_tiles   <= scratch           # drop consumed tiles; jobs do this per output tile
```

For the 3504x2336 EOS 30D frame at 512x512 RGB tiles: 35 tiles, 786,432 B per tile. A
3.5 MB budget yields 4 frames; 8 files at 8 MB give 80 slots (about 63 MB of scratch).

## Build, test, benchmark

Run through WSL Bash (see `AGENTS.md`):

```sh
cd engine/experimental/scratch
make test        # [HOST] suite
make controls    # 3 mutations, each must make the suite fail
make cross       # armv5te soft-float compile of cache + journal
make bench       # RAM budgets x 2/3/4/5/7 MB/s model
```

`make test` is not evidence of camera behaviour. The benchmark's storage time is a byte
model, not a measurement of a CF card, and its compute time is measured on the host.

## Benchmark workloads

- `single` — stage one 8.19 MP frame into scratch (decode), develop it tile by tile with a
  256-entry LUT, then assemble. Exercises spilling, dirty eviction and prefetch.
- `composite-4` — stream four 8.19 MP inputs through a four-layer cache into one output,
  blending in linear-ish integer arithmetic, then assemble. Exercises the bounded slot
  ring under a multi-frame working set.

Reported traffic is the cache's counted reads/writes plus one read-only source pass per
frame. Total modelled time = counted source/cache bytes / rate + measured host time.
