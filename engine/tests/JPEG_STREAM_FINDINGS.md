# JPEG Streaming Encoder Test Findings

**Scope:** Independent [HOST] testing of the streaming JPEG encoder introduced at
`c9d35b2` (`Add bounded-memory streaming JPEG encoder for photography engine`) on
`photography/engine`.  
**Worktree:** isolated branch `test/jpeg-encoder-c9d35b2` created from `photography/engine`
(HEAD `da3b9ba`) at
`C:/Users/Ari/.t3/worktrees/silver-lantern/jpeg-test-c9d35b2`.  
**Date:** 2026-11-30.  
**Policy:** No encoder implementation files modified. Tests added in dedicated files.

## Build / environment notes

- Host: WSL Ubuntu 24.04, `cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0`, `make`, Python 3 with PIL.
- ARM cross: `arm-none-eabi-gcc` available; `make cross` passed including `src/jpeg.c`.
- The committed `photography/engine` tree at `da3b9ba`/`c9d35b2` is not self-contained for
  `make test`: `engine/Makefile` and `engine/tests/run.c` reference modules not present in
  the committed tree (`platform.h`, `platform_host.c/h`, `preview.c/h`, `simulator.c/h`,
  `tile.c/h`, `calib.c/h`, `lut3d.c/h`, `align.c/h`, `cr2_meta.c/h`, and denoise extended
  symbols). To run the complete regression suite, missing build-support files were copied
  from the sibling photography worktree
  `C:/Users/Ari/.t3/worktrees/silver-lantern/photography-engine-cc101d2fa3fe95b2`
  (uncommitted state). Provenance is recorded here; these copies are build support only and
  not encoder changes. The JPEG encoder sources under test (`jpeg.c`, `jpeg.h`,
  `jpeg_encode.h`, `jpeg_encoder.h`, `jpeg_writer.h`, `jpg.h`) were kept as committed.

## Commands run

```sh
# in engine/
make test        # runs tests/run and tests/test_jpeg_stream
make cross       # ARM armv5te soft-float sanity compile
```

## Results

| Suite | Result | Notes |
|---|---:|---|
| Existing regression `tests/run` | 105 passed, 0 failed | CR2-dependent checks skipped (no `SL_TEST_CR2`) |
| New JPEG stream `tests/test_jpeg_stream` | 587 passed, 0 failed | Dedicated file `engine/tests/test_jpeg_stream.c` |
| ARM cross `make cross` | OK | `src/jpeg.c` compiles for `armv5te` soft-float |

Total checks executed across both suites: **692 passed, 0 failed** (host, no CR2 fixture).

## New JPEG coverage (`engine/tests/test_jpeg_stream.c`)

- **Dimensions not divisible by 8/16:** 14 sizes including 1x1, odd, prime-ish, 100x1, 1x100,
  127x63, 255x257. Verified write, SOI/EOI, independent PIL decode, dims round-trip, PSNR
  threshold.
- **Very small images:** 1x1,1x2,2x1,2x2,3x1,1x3,4x4,8x1,1x8. Verified encode/decode/dims.
- **Quality 1..100:** every quality value encoded, decoded by PIL, dims checked, size > 0;
  boundary clamp behavior for q=0 and q=101 verified.
- **Patterns:** uniform colors (incl. black/white/primaries/near-extremes), horizontal/vertical
  gradient, checkerboards (block 1,2,4,8,16), high-frequency alternating pattern. Independent
  decode with PSNR/MAE/max-error checks.
- **Incremental row delivery:** chunk sizes 1,2,3,4,5,7,8,9,15,16,17,29,100 compared
  byte-for-byte against one-shot reference; also row-at-a-time delivery.
- **Invalid arguments / incomplete input:** w<=0/h<=0 begin/write, end(NULL), NULL feed,
  rows<=0, NULL row, incomplete input (fewer rows than height) returns 0, no-rows returns 0.
- **Output writer failures / allocation cleanup:** begin on directory/invalid path returns
  NULL; /dev/full write failure observed/documented (see defect); membuf mode begin/data/free;
  `sl_jpeg_data(NULL)` and `sl_jpeg_free(NULL)` no-crash. Malloc-failure smoke test with
  LD_PRELOAD showed early allocation failures return NULL gracefully (FAIL_AT 0-2 => BEGIN_NULL).
- **Deterministic encoding:** identical input/quality produces byte-identical files; identical
  streaming chunk pattern produces byte-identical files.
- **Independent decoding / quantitative error:** PIL decode with PSNR/MAE/MaxErr reported for
  gradient at q95/75/50/10, checkerboard q90, high-frequency q90, 1x1 q90. Example: gradient
  q95 PSNR 48.86 dB MAE 0.62 MaxErr 5; gradient q10 PSNR 30.70 dB MAE 5.94 MaxErr 25.
- **Memory consumption across heights:** for fixed width (64), encoding heights
  1,2,7,8,15,16,17,31,32,64,128,256 produced stable `sl_jpeg_peak_memory()` (no height scaling).
  A larger width (512) increased peak to >=16*512*3, confirming width-dependent band buffer.

## Discovered defects (encoder implementation unchanged)

### D1 — Write failures at fclose/stdio-buffer flush not detected

**Severity:** correctness/error-reporting.  
**Observed:** `sl_jpeg_begin(..., "/dev/full", ...)` + normal feed + `sl_jpeg_end()` returns 1
(success) and one-shot `sl_jpeg_write` to `/dev/full` returns 1 when output is smaller than the
stdio buffer.  
**Repro (host Linux/WSL):**

```c
uint8_t rgb[16*16*3]; memset(rgb,0x80,sizeof(rgb));
sl_jpeg_encoder_t *e = sl_jpeg_begin("/dev/full",16,16,80,NULL);
sl_jpeg_rows(e,rgb,16*3,16);
int ok = sl_jpeg_end(e); /* observed: ok==1, expected: ok==0 */
```

**Root-cause evidence:** `jpeg_flush()` writes through `fwrite` to a buffered `FILE*`; small
outputs (< stdio BUFSIZ) are copied into stdio buffer and `fwrite` returns full count. The data
reaches `/dev/full` only at `fclose()`. `jpeg_end_common()` ignores `fclose()` return value and
returns `j->ok && (j->y >= j->height)`. Debug trace showed `fwrite` returning full count,
`fclose` returning -1, and encoder returning success. `ferror()` is not checked.  
**Impact:** callers may believe JPEG was written successfully on disk-full/IO-error conditions.  
**Suggested fix (not applied):** check `ferror(f)`/`fflush`/`fclose` return and set `j->ok=0`.

### D2 — `sl_jpeg_data()` exposes only membuf, not pending outbuf

**Severity:** API clarity/minor.  
**Observed:** in membuf mode, before `sl_jpeg_end()`/flush, `sl_jpeg_data()` can return
size 0/NULL while headers are buffered in `outbuf`. Data becomes available only after
flush/end.  
**Repro:** begin with `path=NULL`, feed rows, call `sl_jpeg_data()` before end; size may be 0.  
**Impact:** callers expecting incremental access to buffered bytes before end may misinterpret
empty result. `sl_jpeg_end()` frees membuf/encoder, so there is no post-end access path either.
Documented as behavior to confirm against intended API.

## Regression count investigation (109 -> 108)

The task requested investigation of "regression count changing from 109 to 108". Findings:

- No "109/108 regression" string found in committed git history on `photography/engine`.
- `engine/tests/run.c` at `c9d35b2` contains 124 `CHECK(...)` invocations total.
- Current baseline run in this isolated worktree: **105 passed, 0 failed** (CR2-dependent checks
  skipped; no `SL_TEST_CR2`). No failures observed.
- Sibling worktree `engine/tests/RESULTS.md` (uncommitted) reports `86 passed, 0 failed (91 with
  SL_TEST_CR2)`. Different counts are explained by different test/module sets and copied
  build-support files.
- Possible explanations for a 109->108 observation: a previously-passing check now skipped due to
  missing env/fixture (`SL_TEST_CR2`), a test removed/merged, or different build deps. I could
  not reproduce a 109->108 change in this isolated run; the observed baseline is stable at
  105/0. This should be rechecked with the exact command/env that produced 109/108.

## Files added/changed in this test pass

- Added: `engine/tests/test_jpeg_stream.c` (dedicated JPEG encoder tests).
- Added: `engine/tests/JPEG_STREAM_FINDINGS.md` (this document).
- Modified: `engine/Makefile` (added `tests/test_jpeg_stream` build/run/clean targets).
- Build-support copies from sibling uncommitted worktree (not encoder changes): see Build notes.

No changes to `engine/src/jpeg.c`, `engine/src/jpeg.h`, or other encoder implementation files.
