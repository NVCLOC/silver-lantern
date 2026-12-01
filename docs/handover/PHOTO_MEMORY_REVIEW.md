# PHOTO_MEMORY_REVIEW.md — independent audit

**Date**: 2026-11-30  
**Auditor**: independent engineering audit (this session)  
**Branch/worktree**: `photography/engine` at `C:/Users/Ari/.t3/worktrees/silver-lantern/photography-engine-cc101d2fa3fe95b2`  
**HEAD reviewed**: `da3b9ba` (`docs: audit RAW pipeline memory at 9584571`) with implementation commits `4d16ec8`, `9584571`, `c9d35b2` present in history; working tree has unrelated uncommitted modifications (see Scope).  
**Baseline**: `docs/handover/PHOTO_MEMORY.md` (commit `da3b9ba`, auditing code at `9584571`) — treated as the original audit baseline per task.  
**Platform contract reference**: `docs/handover/PLATFORM_CONTRACT_V2.md` (master `9f4908e`, proposal, not implemented API).

## Scope and constraints

- Read-only audit of functional code; no functional code modified.
- No subagents; no hardware deployment.
- Commands run through WSL Bash for Linux build/test commands; Windows `git` used for worktree inspection.
- Genuine EOS 30D CR2 fixture used for measurements: `artifacts/cr2_fixtures/IMG_9678.CR2` (6,984,870 bytes, `file` reports Canon CR2 raw image data v2.0; dcraw identifies Canon EOS 30D, 3596x2360 full, 3522x2348 image, RGGB, ISO 1600 1/6s f/5.6 18mm).
- Unrelated worktree changes were preserved and not staged. Pre-existing modified/untracked files observed before audit: `docs/PHOTOGRAPHY_STATE.md`, `engine/README.md`, `engine/cli.c`, `engine/src/denoise.c`, `engine/src/denoise.h`, `engine/src/expo.h`, `engine/src/film.c`, `engine/src/grain.c`, `engine/src/jpeg.c`, `engine/src/jpeg.h`, `engine/src/profile_io.c`, `engine/tests/RESULTS.md`, `engine/tests/gen_samples.sh` and several untracked docs/engine files. Audit did not revert or modify them.

## Evidence gathered

| Evidence | Result | Tag |
|---|---|---|
| `make test` in `engine/` with `SL_TEST_CR2=../artifacts/cr2_fixtures/IMG_9678.CR2` | **118 passed, 0 failed** | `[HOST]` |
| `make cross` (ARM `arm-none-eabi-gcc -march=armv5te -mfloat-abi=soft`) | **ARM build OK** for CROSS_SRC list including `cr2_meta.c, lj92.c, raw_dev.c, jpeg.c` | `[HOST]` cross-compile sanity only |
| ASan harness (`-fsanitize=address`, leak detection enabled) on EOS 30D fixture, happy path | Completed with no ASan error/leak report in captured output | `[HOST]` limited (happy path only, not full test suite) |
| Raw decode equivalence: `sl_cr2_decode_raw` vs `sl_cr2_decode_raw_tiled` on fixture | **diffs=0, maxd=0** over 8,486,560 samples | `[HOST]` measured |
| Tile boundary comparison: `sl_raw_develop_stream` (default tile_h=8) vs reference full-buffer demosaic with same WB/black/CCM on fixture | **2,138,943 diffs, maxd=155; boundary rows 1,961,459 diffs, interior 177,484 diffs (maxd 2, rounding)** | `[HOST]` measured |
| `sl_raw_demosaic` synthetic 2x2 (with `sl_color_init`) | Returns rc=0 but demonstrates base-offset bug by code; on real fixture mean 5.402650 vs develop 7.186285 with identity WB/CCM path differences | `[HOST]` measured/code |
| dcraw reference decode (`dcraw -D -4 -t 0`) | 3522x2348 (cropped visible) vs engine full 3596x2360; direct pixel compare not apples-to-apples without crop mapping | `[HOST]` reference only |

## Measured results (EOS 30D fixture, WSL Ubuntu 24.04, gcc 13.3.0, -O2)

Fixture metadata (engine parser): model `Canon EOS 30D`, 1798x2360 LJ92, 12-bit, 2 components, predictor 1, restart 0, slices 1,1798,1798, raw_off 559377, raw_len 6,425,493. Effective sample width `w = ljpeg.width * ljpeg.components = 3596`, height 2360. Output RGB = 25,459,680 B (24.28 MiB). Raw sample int array = 33,946,240 B (32.37 MiB).

| Path | Reported peak (`sl_raw_peak_memory` / `sl_jpeg_peak_memory`) | VmHWM before (kB) | VmHWM after (kB) | Delta (kB) | Notes |
|---|---:|---:|---:|---:|---|
| `sl_raw_develop_file` | 25,574,752 B (raw_dev) | 8,472 | 33,600 | 25,128 | Reported = out RGB + dev tile only; misses raw segment + decode tile + LJ92 rows + row RGB. |
| `sl_raw_develop_stream` | 115,072 B (raw_dev) | 33,428 | 33,428 | 0 | No new VmHWM because prior step already peaked process; reported peak is grossly undercounted. |
| `sl_raw_develop_to_jpeg` | jpeg 183,160 B, raw 115,072 B | 33,428 | 33,428 | 0 | Same HWM confound; JPEG file 133,819 B produced. |
| `sl_cr2_decode_raw` (full samples) | N/A (no peak API) | 33,428 | 42,068 | 8,640 | Total process HWM reached ~41.1 MiB, consistent with raw samples + compressed input coexisting. |
| `sl_cr2_decode_raw_tiled` collected (harness allocates full collect buf) | N/A | 41,904 | 42,068 | 164 | Confounded by pre-existing collect buffer/HWM. |

**Measurement caveat**: VmHWM is process high-water mark, not per-call allocation peak; deltas after first large allocation are confounded. I did not add allocator instrumentation to functional code. The reported-peak undercount is confirmed by code inspection and by the develop_file delta/HWM exceeding reported by ~8 MiB.

## Findings (severity-ranked)

### F1 — Critical: streaming/raw development peak memory is materially underreported

**Severity**: Critical (memory-budget decisions and "bounded-memory" claims can be wrong).  
**Evidence**: `engine/src/raw_dev.c:298-300,328` sets `g_peak = (out ? width*height*3 : 0) + tile_h*width*sizeof(int)` and returns it from `sl_raw_peak_memory()`. It omits compressed raw segment (`cr2_decode.c` mallocs `m.raw_length` in stream/tiled/raw paths), decode-side tile buffer (`cr2_decode.c:117`), LJ92 `prev_row+cur_row` (`lj92.c:378-379`), per-row RGB transient (`raw_dev.c:228`), metadata, structs, and JPEG band/output buffers.  
**Measured**: EOS 30D develop_file reports 25,574,752 B but process VmHWM reaches 33,600 kB (total). develop_stream reports 115,072 B while raw segment alone is 6,425,493 B.  
**Baseline status**: Same issue documented in PHOTO_MEMORY.md at 9584571; not fixed.  
**Corrective assignment**: Add component accounting in `raw_dev` (and/or a shared peak tracker) covering output image, dev tile, decode tile, compressed raw segment, LJ92 rows, per-row RGB scratch, JPEG band/outbuf when used. Expose component breakdown for tests. Add a negative-control test that fails if reported peak < output+tile when a raw segment is present. **Owner**: photo engine.

### F2 — Critical: compressed RAW input is not bounded

**Severity**: Critical for camera/RAM-constrained claims.  
**Evidence**: `cr2_decode.c:49-54`, `104-109`, `141-146` all `malloc(m.raw_length)` and `fread` the entire RAW segment before decode. This is present in streaming and tiled APIs.  
**Measured**: EOS 30D raw_len 6,425,493 B (~6.13 MiB) resident during decode.  
**Baseline status**: Same as baseline; not fixed.  
**Corrective assignment**: Replace full-segment buffer with a bounded streaming/windowed reader or mmap-on-host/flash-mapped-on-camera abstraction behind a platform/file interface; preserve JPEG byte-stuffing and restart handling. Define and test a max input-window contract. **Owner**: photo engine/platform interface.

### F3 — High: duplicate tile buffers and per-row allocations remain

**Severity**: High (unnecessary RAM and allocator churn; conflicts with PLATFORM_CONTRACT_V2 bounded-memory/ownership rules).  
**Evidence**: Decode side allocates `ctx.buf` (`cr2_decode.c:117`, 115,072 B at 30D default) and emits it to callback; dev side allocates `st.tile_buf` (`raw_dev.c:294`, 115,072 B) and copies every row in `dev_tile_cb` (`raw_dev.c:253-258`). Both live simultaneously. `flush_tile` allocates/frees `rgb = malloc(width*3)` per output row (`raw_dev.c:228,238`) — 2,360 malloc/free pairs for 30D.  
**Measured**: Code-level sizes confirmed; not separately instrumented by allocator hook.  
**Baseline status**: Same as baseline; not fixed.  
**Corrective assignment**: Provide a single tile owner (dev-owned buffer supplied to decode, or in-place decode into dev buffer) and reuse a per-row RGB scratch buffer in `dev_state_t`. Add tests that assert no per-row allocation in steady state (allocator hook on host). **Owner**: photo engine.

### F4 — High: tile boundary demosaicing is incorrect (missing apron rows)

**Severity**: High (image correctness).  
**Evidence**: `raw_dev.c:48-52,60-103` clamps `above_idx/below_idx` to the current tile when `row_in_tile` is at edge; tile buffer has no 1-row apron. Streaming develop uses tile_h=8 default.  
**Measured**: On EOS 30D fixture, streaming develop (tile_h=8) vs reference full-buffer demosaic: **2,138,943 differing byte components, max diff 155; 1,961,459 on tile-boundary rows, 177,484 interior with maxd 2**. Interior maxd 2 attributed to reference using single-pass `/4` average while engine uses two `/2` steps (rounding), not boundary error. Boundary rows (7/8,15/16,...) show ~3,700-3,900 differing components and maxd 20-35.  
**Baseline status**: Baseline noted `sl_raw_demosaic` tile base inconsistency; it did not quantify streaming tile-boundary seam. Not fixed.  
**Corrective assignment**: Add 1-row top/bottom apron (or 2-row overlap) to tile buffer and adjust tile stepping; alternatively demosaic with access to previous/next row outside tile. Add regression test comparing tile_h=8 streaming to full-buffer reference on synthetic gradient/bayer pattern with negative control (old behavior fails). **Owner**: photo engine.

### F5 — High: `sl_raw_demosaic` full-image path has row-base addressing bug

**Severity**: High (incorrect output / potential OOB read).  
**Evidence**: `raw_dev.c:126` calls `demosaic_row(raw + (size_t)(y + t) * w, w, th, t, y + t, w, h, ..., img->data + ...)`. Inside `demosaic_row` (`raw_dev.c:48-52`), `row_curr = tile + (size_t)row_in_tile * width`, so effective row becomes `raw + (y + 2*t)*w` for `t>0`. This skips rows and reads past intended tile / potentially past image.  
**Measured**: On EOS 30D fixture, `sl_raw_demosaic` mean 5.402650 vs `sl_raw_develop_file` mean 7.186285; center pixel 0,0,0 in debug sample. Synthetic 2x2 produces output but code path is wrong by inspection.  
**Baseline status**: Baseline flagged as "appears inconsistent"; not fixed.  
**Corrective assignment**: Pass tile base as `raw + (size_t)y * w` (or adjust row_in_tile convention) and add ASan/UBSan regression test over a multi-tile image. **Owner**: photo engine.

### F6 — Medium: regression tests do not detect all-black/incorrect develop output

**Severity**: Medium (false confidence).  
**Evidence**: `test_raw_dev` in `engine/tests/run.c:682-711` checks only rc, dims, and `sl_raw_peak_memory() > 0`. It does not validate pixel content. `test_jpeg` checks magic/size/quality ordering, not image content or bounds against memory budget. No test covers tile-boundary correctness, peak accounting components, error-path frees, or reference comparison.  
**Measured**: 118 tests pass while develop output correctness issues (F4/F5) and peak undercount (F1) exist.  
**Corrective assignment**: Add tests: (a) synthetic Bayer pattern with known expected pixels for demosaic; (b) tile_h=8 vs full-buffer equivalence (negative control: clamped-edge behavior fails); (c) peak component accounting >= raw_len + tile buffers + lj92 rows for streaming; (d) ASan run in CI/host gate for raw/jpeg paths; (e) optional real-CR2 fixture test gated by env var with pixel sanity (non-zero mean/max). **Owner**: photo engine.

### F7 — Medium: decoded RAW sample independent-reference comparison is incomplete

**Severity**: Medium (evidence gap).  
**Evidence**: Our decoder produced 3596x2360 samples, min 26 max 4071. Full decode vs tiled decode identical (diffs 0). dcraw -D -4 -t 0 produced 3522x2348 cropped visible image; direct comparison requires crop/offset mapping.  
**Measured**: Internal consistency verified; external reference not pixel-matched due to crop/layout.  
**Corrective assignment**: Add a documented crop-aware comparison against dcraw/libraw for the fixture, or store a golden raw sample hash/checksum for the specific fixture after one-time verified decode. **Owner**: photo engine.

### F8 — Low: JPEG encoder integration mutates callback RGB buffer in place

**Severity**: Low/Medium (API contract risk).  
**Evidence**: `jpeg.c:488-495` casts away const from `rgb_in` and applies film in place: `unsigned char *rgb = (unsigned char *)rgb_in; ... jpeg_dev_apply_film(rgb, width, &u->film);` `sl_raw_rgb_row_cb` provides `const unsigned char *rgb` (`raw_dev.h:37`).  
**Impact**: If caller reuses buffer or expects const, behavior is surprising; currently safe because flush_tile mallocs a fresh buffer per row.  
**Corrective assignment**: Either document mutation explicitly or copy to scratch buffer when film is enabled; add API note. **Owner**: photo engine.

## Platform Contract v0.2 incompatibilities (relevant sections)

| Contract expectation (PLATFORM_CONTRACT_V2.md) | Current state | Incompatibility |
|---|---|---|
| §5.2/5.5 bounded-memory operation; no full-frame RGB/raw unless proven camera buffer | Streaming develop avoids full RGB output, but reads full compressed raw segment; develop_file allocates full RGB | **Partial/Non-compliant** for input bound; output bound only in stream path |
| §5.4 single owner tile buffer; no redundant decode/dev tile copies | `cr2_decode` ctx.buf + `raw_dev` st.tile_buf both live | **Non-compliant** |
| §5.5 peak-byte formula and measured peak include all active buffers; no per-row malloc/free in steady-state hot paths | Peak underreports; per-row `malloc` in `flush_tile` | **Non-compliant** |
| §14 "No full compressed raw segment buffer unless platform guarantees..." "Single tile buffer owner..." "Peak memory reported as component breakdown" | All violated by current implementation | **Non-compliant** |
| §14 SlRawToJpegJob/SlPeakMemory API | Not present; ad-hoc functions exist | **Not implemented** (proposal gap, not a code bug) |

## Summary judgment

The latest photography/engine memory-optimization/streaming-input commits improve structure (row/tile decode callbacks, streaming develop path, streaming JPEG encoder) but do **not** meet the audit criteria for genuinely bounded compressed input, accurate peak accounting, elimination of duplicate tile/per-row allocations, or tile-boundary-correct demosaicing. Raw decode streaming/tiled equivalence is good (diffs 0), and host tests/ARM cross-compile pass, but existing regression tests are too weak to catch the correctness and accounting defects found here.

## Corrective assignment summary

1. **F1/F3/F4/F5 (P0/P1)**: Implement true bounded-memory accounting and fix demosaic correctness before any camera-memory claim. Owner: photo engine. Acceptance: component peak test, tile-boundary equivalence test, ASan clean.
2. **F2 (P1)**: Replace full raw-segment read with bounded windowed input. Owner: photo engine + platform file/window abstraction.
3. **F6/F7 (P1)**: Strengthen regression tests with negative controls and reference checks. Owner: photo engine.
4. **F8 (P2)**: Clarify/fix const mutation in JPEG film callback. Owner: photo engine.

*End of review.*
