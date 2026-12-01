# RAW Development Pipeline Memory Audit

**Scope**: `engine/src/cr2_decode.{c,h}`, `engine/src/raw_dev.{c,h}`, `engine/src/lj92.{c,h}`, `engine/src/cr2_meta.{c,h}`, `engine/src/image.{c,h}`, `engine/src/tile.{c,h}`, `engine/Makefile` at commit `9584571` (`photography/engine`).

**Status**: `[SRC]` static code audit. Byte figures below are computed from source formulas at `9584571` for a representative Canon EOS 30D frame (3504 x 2336, 12-bit, 1 component, RGGB). They are not DIGIC II measurements and not runtime-profiled on camera hardware. Runtime peak self-reporting was inspected via `sl_raw_peak_memory()` implementation; no CR2 fixture was executed in this audit session.

## Pipeline map

| Stage | Entry points | Implementation |
|---|---|---|
| CR2 metadata parse | `sl_cr2_parse_metadata` | `cr2_meta.c` parses TIFF/IFD tags, reads LJ92 header via `sl_lj92_parse_file` |
| Compressed raw read | `sl_cr2_decode_raw*` | `cr2_decode.c` reads full `raw_length` segment into heap buffer |
| LJ92 entropy decode | `sl_lj92_decode_stream` / `sl_lj92_decode_all` | `lj92.c` streams decoded rows through callback; bounded prev/cur row state |
| Tile accumulation (decode side) | `sl_cr2_decode_raw_tiled` | `cr2_decode.c` accumulates `tile_h` decoded rows into `ctx.buf`, emits tile callback |
| Tile accumulation (dev side) | `dev_tile_cb` in `raw_dev.c` | copies rows into `st.tile_buf`, flushes when full |
| Demosaic + WB + CCM + sRGB8 encode | `demosaic_row` / `flush_tile` | `raw_dev.c` produces one RGB row at a time into transient `malloc(width*3)` buffer |
| Output | `sl_raw_develop_file` / `sl_raw_develop_stream` | file path fills full `sl_image`; stream path emits rows via callback |

## Representative frame model (EOS 30D)

| Quantity | Formula | Bytes | MiB |
|---|---:|---:|---:|
| Sensor samples | `w*h*comp = 3504*2336*1` | 8,185,344 samples | - |
| Full RGB output image (`sl_image.data`) | `w*h*3` | 24,557,312 | 23.42 |
| Full raw sample buffer (`int`) | `w*h*comp*sizeof(int)` | 32,743,104 | 31.22 |
| Raw LJ92 segment (compressed, representative) | `m.raw_length` (file-dependent) | ~8,388,608 (8 MiB assumed) | 8.00 |
| Default tile buffer (`tile_h=8`, raw_dev) | `tile_h*w*comp*sizeof(int)` | 112,128 | 0.11 |
| Decode-side tile buffer (`tile_h=8`, cr2_decode tiled) | `tile_h*w*comp*sizeof(int)` | 112,128 | 0.11 |
| LJ92 prev+cur row state | `2*w*comp*sizeof(int)` | 28,032 | 0.03 |
| Per-row RGB transient (flush_tile) | `w*3` | 10,512 | 0.01 |
| `sl_image` struct | `sizeof(sl_image)` (host 64-bit) | ~16 | - |
| `sl_cr2_meta_t` | stack/local in `develop_impl` | ~200+ (struct) | - |

## Full-image / full-resolution allocations

| Location | Allocation | Lifetime | Full-resolution? | Notes |
|---|---|---|---|---|
| `cr2_decode.c:49,104,141` | `buf = malloc(m.raw_length)` | entire decode call | **Yes (compressed input)** | Whole CR2 RAW segment read into RAM before LJ92 decode. Present in stream, tiled, and full decode paths. |
| `cr2_decode.c:149` | `samples = malloc(total*sizeof(int))` | returned to caller | **Yes (raw samples)** | `sl_cr2_decode_raw` only. Full decoded sensor plane. |
| `raw_dev.c:289` | `sl_image_new(st.width, st.height)` -> `calloc(w*h*3,1)` | until caller frees / error | **Yes (RGB output)** | `sl_raw_develop_file` path (`out != NULL`). Not allocated by `sl_raw_develop_stream`. |
| `cr2_decode.c:11-20` | dcraw temp PPM + `sl_image_read_ppm` | decode call | **Yes (RGB output, host-only)** | `sl_cr2_decode_file` shells out to dcraw; not the portable streaming path. |

## Temporary / bounded buffers

| Location | Allocation | Size (30D default) | Lifetime | Notes |
|---|---:|---:|---|---|
| `cr2_decode.c:117` | `ctx.buf = malloc(tile_h*width*sizeof(int))` | 112,128 B | tiled decode call | Decode-side tile accumulator. |
| `raw_dev.c:294` | `st.tile_buf = malloc(tile_h*width*sizeof(int))` | 112,128 B | develop call | Dev-side tile accumulator; receives copies from decode-side tiles. |
| `lj92.c:378` | `prev_row = calloc(out_width,sizeof(int))` | 14,016 B | LJ92 stream decode | Bounded row state. |
| `lj92.c:379` | `cur_row = malloc(out_width*sizeof(int))` | 14,016 B | LJ92 stream decode | Bounded row state. |
| `raw_dev.c:228` | `rgb = malloc(width*3)` | 10,512 B | per output row in `flush_tile` | Alloc/free churn per row; not a peak contributor but unnecessary allocator pressure. |
| `cr2_meta.c:92` / `lj92.c:92` | parse buffers | <= raw segment / small | parse scope | Metadata parse reads LJ92 header segment; transient. |

## Peak memory analysis

### `sl_raw_develop_file` (full RGB output)

Components simultaneously live during `sl_cr2_decode_raw_tiled` callback execution:

| Component | Bytes (30D, tile_h=8, raw=8 MiB) |
|---|---:|
| Output `sl_image.data` | 24,557,312 |
| Dev tile buffer `st.tile_buf` | 112,128 |
| Decode tile buffer `ctx.buf` | 112,128 |
| Compressed raw segment `buf` | 8,388,608 |
| LJ92 `prev_row + cur_row` | 28,032 |
| Per-row RGB transient | 10,512 |
| Struct/stack overhead | small (<4 KiB est.) |
| **Estimated actual peak** | **~33,208,720 B (~31.67 MiB)** |

**Code-reported peak** (`raw_dev.c:298-300,328`): `g_peak = (out ? width*height*3 : 0) + tile_h*width*sizeof(int)` = **24,669,440 B (~23.53 MiB)**.

**Undercount**: ~8,539,280 B (~8.14 MiB) for the representative case. The reporter omits the compressed raw input buffer, decode-side tile buffer, LJ92 row buffers, per-row RGB buffer, and metadata/struct overhead.

### `sl_raw_develop_stream` (row callback, no full RGB output)

| Component | Bytes (30D, tile_h=8, raw=8 MiB) |
|---|---:|
| Output `sl_image.data` | 0 |
| Dev tile buffer `st.tile_buf` | 112,128 |
| Decode tile buffer `ctx.buf` | 112,128 |
| Compressed raw segment `buf` | 8,388,608 |
| LJ92 `prev_row + cur_row` | 28,032 |
| Per-row RGB transient | 10,512 |
| **Estimated actual peak** | **~8,651,408 B (~8.25 MiB)** |

**Code-reported peak**: **112,128 B (~0.11 MiB)**. Severely underreported because the dominant compressed-input buffer and decode-side buffers are not counted.

### `sl_cr2_decode_raw` (full raw samples, non-streaming)

| Component | Bytes (30D, raw=8 MiB) |
|---|---:|
| Compressed raw segment `buf` | 8,388,608 |
| Full decoded samples `int[w*h]` | 32,743,104 |
| LJ92 prev/cur rows during decode | 28,032 |
| **Estimated peak before `free(buf)`** | **~41,159,744 B (~39.25 MiB)** |

Peak occurs while both compressed input and full decoded output coexist (`cr2_decode.c:141-155`).

## Streaming interface assessment

`sl_raw_develop_stream(const char *path, sl_raw_rgb_row_cb cb, void *user)` and the underlying `sl_cr2_decode_raw_stream` / `sl_cr2_decode_raw_tiled` interfaces **do avoid the full-resolution RGB output image** when `out == NULL` (`raw_dev.c:288-293,320-326`). This is real and useful.

They **do not avoid full-resolution input coverage** in memory:

1. **Full compressed raw segment is read into a heap buffer** before decode begins (`cr2_decode.c:49-54`, `104-109`, `141-146`). For EOS 30D CR2 files this is typically several MiB. The buffer is retained until decode completes.
2. **Tile data is double-buffered**. `sl_cr2_decode_raw_tiled` accumulates into `ctx.buf` and emits it; `dev_tile_cb` copies every row into `st.tile_buf` (`raw_dev.c:245-263`, `cr2_decode.c:76-89,117`). Both tile buffers are live concurrently.
3. **Peak reporting is materially wrong** for streaming. `sl_raw_peak_memory()` reports only output image + dev tile buffer, so streaming appears ~112 KiB when it is actually dominated by the compressed input buffer.
4. **Per-row RGB output is heap-churned** in `flush_tile` (`raw_dev.c:228,238`) instead of reused.

**Conclusion**: the streaming interface is **output-bounded but input-unbounded** (relative to compressed RAW size) and has redundant tile copies. It is a meaningful improvement over full raw sample decode, but it does not yet meet a strict "bounded-memory streaming" claim for the whole pipeline.

## Additional audit observations

- **`sl_raw_demosaic` tile base appears inconsistent** (`raw_dev.c:126`): passes `raw + (y+t)*w` as tile base while also passing `t` as `row_in_tile`; `demosaic_row` computes `row_curr = tile + row_in_tile*width`, which would address past the intended tile for `t>0`. `flush_tile` uses the correct convention (`st.tile_buf`, `t`). This is a correctness/risk observation from static audit; confirm with a targeted test before changing behavior.
- **`demosaic_row` uses fixed 12-bit white level** (`raw_dev.c:53`): hardcodes `white = (1<<12)-1` and ignores metadata white level / bit depth. Not a memory issue, but affects RAW development correctness.
- **`sl_cr2_decode_file` is host-only** (`cr2_decode.c:10-21`): shells out to `dcraw`, writes `/tmp` PPM, reads full image. Not portable/camera-safe; excluded from streaming/bounded-memory claims.
- **Alias/wrapper surface is large** (`raw_dev.h:48-93`, `raw_dev.c:330-372`): many weak aliases increase symbol surface but not peak memory.
- **Tile default is small (`tile_h=8`)** (`raw_dev.c:108,198,275`): good for memory, but increases callback/flush overhead; tile sizing is not derived from `platform_free_ram()` in this path.

## Prioritized optimization tasks

| Priority | Task | Rationale | Expected impact | Risk/notes |
|---|---|---|---|---|
| P0 | **Count real peak memory** in `raw_dev`/decode paths | `sl_raw_peak_memory()` underreports by ~8 MiB (30D streaming) / ~8.5 MiB (file). Current metric can falsely pass memory budgets. | Correct observability; no runtime reduction by itself | Add accounting for raw segment, decode ctx tile, LJ92 rows, per-row RGB, metadata buffers; expose component breakdown for tests. |
| P0 | **Eliminate double tile buffering** | `ctx.buf` (cr2_decode) and `st.tile_buf` (raw_dev) duplicate same tile data. | -112,128 B at 30D default; scales with tile_h | Refactor tiled decode to emit rows directly into dev-owned buffer, or let dev provide tile storage / consume decode buffer in-place. |
| P1 | **Avoid full compressed raw segment `malloc+fread`** | Dominant peak contributor in streaming path. | Up to ~raw_length reduction (often several MiB) | Options: stream file reads into LJ92 bitstream window, `mmap` on host, or chunked buffered reader with refill. Must preserve JPEG byte-stuffing and restart handling. |
| P1 | **Reuse per-row RGB buffer in `flush_tile`** | Per-row malloc/free in hot path. | Removes allocator churn; small steady-state reduction | Pass a stack/heap scratch buffer owned by `dev_state_t`. |
| P1 | **Make tile height budget-aware** | Default `tile_h=8` is arbitrary; no `platform_free_ram()` integration. | Better memory/throughput tradeoff on camera | Use `sl_tile_height_for_ram` or RAW-specific budget function; clamp for demosaic neighborhood requirements. |
| P2 | **Provide true bounded streaming decode API** | Current stream still reads full compressed input. | Enables predictable RAM cap for camera integration | Define contract: max input window, max tile rows, max output rows in flight; document exact peak formula and enforce in tests. |
| P2 | **Fix/confirm `sl_raw_demosaic` tile addressing** | Possible out-of-bounds read / wrong pixels in full-image demosaic path. | Correctness; prevents UB in tests/tools | Add regression test with address-sanitizer/valgrind; fix base pointer to tile start. Keep documentation-only here. |
| P2 | **Plumb bit depth / white level through demosaic** | Hardcoded 12-bit white level can clip/scale incorrectly. | Correctness for 14-bit and non-30D bodies | Pass white/bit depth from metadata/options. |
| P3 | **Reduce alias/wrapper surface** | Large weak alias set obscures real API. | Maintainability; smaller symbol table | Keep a narrow canonical API and compatibility aliases only where required. |

## Suggested validation (follow-up, not performed here)

1. Add a host test that asserts `sl_raw_peak_memory()` accounts for all active buffers (or exposes component breakdown). `[HOST]`
2. Run ASan/Valgrind on `sl_raw_demosaic` and streaming develop paths with a synthetic CR2 fixture. `[HOST]`
3. Measure real RSS/heap high-water mark on Linux host while developing a 30D CR2 and compare to reported peak. `[HOST]`
4. Re-evaluate on camera with `platform_free_ram()` and real buffer placement before any `[EXEC]/[PHOTO]` claim.

## Post-fix measurements (2026-11-30, branch `photo/memory-fix`)

Scope of this fix: corrected whole-pipeline peak accounting, eliminated redundant tile buffering in the raw-dev path, reused RGB row scratch, and fixed tile-boundary demosaic addressing. Compressed input streaming was **not** implemented (still deferred).

### Implementation notes

- `raw_dev.c` now demosaics via a 3-row sliding window fed by `sl_cr2_decode_raw_stream` (row callback), removing both the dev-side tile buffer and the decode-side tile accumulation from the develop pipeline. One RGB scratch row is allocated once and reused.
- `sl_raw_demosaic` now indexes prev/curr/next rows directly (fixes the tile-base addressing defect noted in the audit).
- `sl_raw_peak_memory()` now reports whole-pipeline heap peak: output image (if any) + 3 raw row buffers + 1 RGB scratch row + compressed CR2 raw segment + 2 LJ92 row buffers. All are live simultaneously during the decode callback.

### Genuine EOS 30D CR2 fixture measurements (`[HOST]`)

Fixtures copied read-only from `ari@darmok:/DATA/CannonRAW/` (native Windows SCP). Both identified as Canon EOS 30D by TIFF model tag.

| Fixture | Dims (meta) | Out dims | Raw segment | Before reported file peak | After reported file peak | Before reported stream peak | After reported stream peak |
|---|---:|---:|---:|---:|---:|---:|---:|
| IMG_0001.CR2 | 1798x2360, 12-bit | 3596x2360 | 7,160,103 B | 25,574,752 B (wrong) | 32,702,491 B (correct) | 115,072 B (wrong) | 7,242,811 B (correct) |
| IMG_0002.CR2 | 1798x2360, 12-bit | 3596x2360 | 7,110,877 B | 25,574,752 B (wrong) | 32,653,265 B (correct) | 115,072 B (wrong) | 7,193,585 B (correct) |

"Before reported" values are the old `sl_raw_peak_memory()` formula: `output + tile_h*w*sizeof(int)` with `tile_h=8`, measured before this change on the same fixtures. They undercounted compressed input, LJ92 rows, decode tile buffer, and RGB scratch.

"After reported" values are the corrected whole-pipeline formula. The increase in *reported* peak is expected: the old reporter was wrong. True peak improved slightly because two tile buffers (decode+dev, 2 * 8 * 3596 * 4 = 230,144 B) were replaced by 3 row buffers + 1 RGB scratch (3 * 3596 * 4 + 3596 * 3 = 53,940 B), a ~176 KB true reduction in active heap buffers, plus elimination of per-row `malloc/free` in `flush_tile`.

### Verification

- Host regression tests: `./tests/run` => **112 passed, 0 failed** (no CR2 env); **126 passed, 0 failed** with `SL_TEST_CR2=IMG_0001.CR2`. New checks include tile-boundary demosaic regression and peak-accounting sanity (`peak >= raw_length` for stream, `peak >= raw_length + output` for file).
- ARM cross-compilation: `make cross` => **ARM build OK** (includes `src/raw_dev.c`).
- Negative control: the new peak-accounting tests fail against the old underreporting formula (old stream reported 115,072 B < 7,160,103 B raw_length). Tile-boundary test fails when below-neighbor is clamped to tile edge (expected 0, observed >30).

### Remaining limitations

- Compressed raw segment is still fully read into heap (`m.raw_length`) before decode; streaming peak is dominated by this buffer. **Do not claim bounded-memory streaming for the whole pipeline on camera until chunked input/windowed decode is implemented.**
- `sl_cr2_decode_raw_tiled` still allocates a decode-side tile buffer; raw_dev no longer uses it, but the API remains for compatibility.
- Demosaic uses fixed 12-bit white fallback in `sl_raw_demosaic`; the develop path uses metadata bit depth. Full white-level/black-level metadata plumbing remains a follow-up.
- No on-camera `[EXEC]/[PHOTO]` evidence. Host results are `[HOST]` only.

## Bounded compressed RAW input (2026-12-01, branch `photo/bounded-compressed-raw-input`)

### What changed

- Replaced full-segment `malloc(m.raw_length)+fread` in `cr2_decode.c` with incremental file-backed LJ92 decoding (`sl_lj92_decoder_init_file` + refillable bitstream). Compressed input is read through a configurable bounded buffer (`sl_cr2_set_input_buf_size`, default `SL_LJ92_DEFAULT_INPUT_BUF=65536`, min 4096). `[SRC][HOST]`
- LJ92 bitstream supports memory mode (existing API preserved) and file-backed refill mode. Byte stuffing, restart-marker skip, predictor behavior, and Huffman decode are preserved. `[SRC][HOST]`
- `sl_lj92_parse_file` reads header progressively (not full segment). `[SRC]`
- `raw_dev.c` peak accounting now includes bounded compressed input buffer (`min(configured, raw_length)`) instead of full `raw_length`. `[SRC][HOST]`
- Multi-slice CR2s (`slices[0] > 1`) are rejected cleanly to avoid silent corruption; all available fixtures are single-slice and decode identically. `[SRC]`

### Required platform file capabilities

Portable bounded decode requires only sequential/read-at style file access:

- `open(path, read)`, `read`, `seek` (used for header read and sequential refill seeks), `close`.
- No mmap requirement. No write requirement for decode.
- Partial reads must be reported (fread short read / error); truncated input must fail decode, not produce uninitialized samples.
- `ftell`/file size is used only when length is unknown; callers should provide known segment offset/length when possible.
- For Platform Contract v0.2, this maps to `SL_CAP_FILE_READ` + `SL_CAP_FILE_SEEK` or `SL_CAP_FILE_READ_AT` (read_at preferred; current host implementation uses seek+read).

64 KiB default buffer is an engineering default, **not** a verified DIGIC II/camera heap measurement. Camera integration must set buffer size from measured `ram_budget_bytes/largest_block`.

### Narrower sample type investigation

Decoded LJ92 samples are currently `int` in row callbacks, decode buffers, and LJ92 prev/cur rows. For 12/14-bit RAW, sample values are in `[0, 2^bits)`, so `uint16_t`/`int16_t` is mathematically sufficient for stored samples and prediction state. Converting would reduce:

- LJ92 prev/cur rows: `2*w*sizeof(int)` -> `2*w*sizeof(uint16_t)` (30D 3596-wide: 28,032 B -> 14,016 B).
- raw_dev 3-row window: `3*w*sizeof(int)` -> `3*w*sizeof(uint16_t)` (43,152 B -> 21,576 B).
- cr2_decode tiled buffer and full raw decode output similarly halve.

Not changed in this commit because it is a public API/type change (`sl_cr2_row_cb`, `sl_cr2_decode_raw`, raw_dev buffers) across engine/tests; requires coordinated update and careful sign/width audit. Documented as safe follow-up reduction. `[DOC]`

### Verification (`[HOST]`)

- Byte-for-byte decoded sample equality (old integration decoder vs new bounded decoder): IMG_0001.CR2, IMG_0002.CR2, IMG_9678.CR2 (Canon EOS 30D, 12-bit, 1 slice) and SAMPLE.CR2 (Canon EOS M, 14-bit, 1 slice) - IDENTICAL.
- Bounded buffer sizes tested in regression: 4096, 8192, 16384, 65536, 131072 - byte-identical to reference for 30D and 14-bit fixtures.
- Malformed/truncated/invalid-offset/corrupted-segment inputs fail safely (no success return). Null args fail.
- `make test` with `SL_TEST_CR2=IMG_0001.CR2 SL_TEST_CR2_14BIT=SAMPLE.CR2`: **149 passed, 0 failed**. `./tests/test_jpeg_stream`: **587 passed, 0 failed**.
- `make cross`: **ARM build OK** (armv5te soft-float).
- Peak accounting: stream/file peak now uses bounded input buffer, not `raw_length`; tests assert peak < full compressed segment for large fixtures.

### Remaining limitations

- Multi-slice CR2 reconstruction not implemented; multi-slice files are rejected cleanly. No multi-slice fixture verified.
- 64 KiB default is not a camera-measured budget.
- Narrower sample types (uint16_t) identified but not applied due API surface.
- No on-camera `[EXEC]/[PHOTO]` evidence.

## uint16_t RAW sample storage and GUI scratch reduction (2026-12-01, master)

### RAW sample storage ([SRC][HOST])

- LJ92 row callbacks, decoded row buffers, CR2 decode/tile buffers, and raw-dev 3-row sliding window now store samples as uint16_t (12/14-bit RAW values fit exactly). Diffs/prediction math remain int.
- Public API changed: sl_lj92_row_cb, sl_lj92_decode_all, sl_cr2_row_cb, sl_cr2_tile_cb, sl_cr2_decode_raw, sl_raw_demosaic, sl_raw_black_level and aliases now use uint16_t.
- Peak accounting updated to sizeof(uint16_t): raw-dev 3-row window 3*w*2, LJ92 prev/cur 2*w*2, CR2 tile buffer 	ile_h*w*2.
- Representative 30D 3596-wide row: LJ92 rows 28,032 B -> 14,016 B; raw-dev 3-row window 43,152 B -> 21,576 B; per-tile decode buffer halves. Whole-pipeline file peak drops by ~43 KB raw-row/LJ92 contribution (plus smaller tile buffers where used).

### GUI rendering scratch buffers ([SRC][HOST])

- Reduced detail wrap scratch: WRAP_MAX_LINES 16->8, WRAP_LINE_CAP 128->64, wrap input buffer 1024->512. Trial measurement uses a small temporary buffer only for width checks.
- ARM armv5te -O2 -fstack-usage (gui cross): draw_detail_screen 2640->1104 B, wrap_text_lines 1448->744 B, sl_gui_render 312 B; worst render->detail->wrap chain < 2304 B (excluding host-only sl_gui_render_ppm 320x240 stack buffer). sl_gui_memory_report().render_scratch_bytes updated.
- 23 reference GUI screenshots regenerated with identical SHA-256 hashes (screenshot parity preserved).

### Verification

- engine: make clean && make test => 654 + 317 + 154 passed, 0 failed. make cross ARM build OK with -fstack-usage.
- gui: make clean && make test => 279 passed, 0 failed. make screenshots => 23 screenshots, hashes identical to baseline.
- ARM stack (engine cross, -fstack-usage): lj92.c:sl_lj92_decode_stream 240 B, scan_jpeg_file 592 B; aw_dev.c:develop_impl 336 B, sl_raw_demosaic 144 B, demosaic_row 88 B.

## Planar 4:2:0 JPEG band and runtime memory reduction (2026-12-01, `perf/raw-jpeg-memory-232k`)

### What changed

- `engine/src/jpeg.c` previously held a 16-row interleaved RGB band: `16 * width * 3`
  bytes (172,608 B at width 3596). It now holds a planar YCbCr 4:2:0 band:
  `Y[16*mcu_w]` + `Cb[8*cw]` + `Cr[8*cw]` as `uint8_t` with a +127 bias, plus a
  `mcu_w*3` even-row RGB scratch. `mcu_w = (width+15)&~15`, `cw = mcu_w/2`, total
  `27*mcu_w` = 97,200 B at 3596.
- The bias is removed in `process_band` before the DCT. The luma formula, chroma
  coefficients, chroma summation order, DCT, quantization and Huffman coding are
  unchanged, so the JPEG bytes are unchanged. The even-row RGB scratch is needed only
  because the chroma pair uses the even row's 2-pixel sums; storing the 8-bit RGB is
  smaller (3*mcu_w) than storing the 25-bit sums (4*mcu_w).
- The encoder output buffer is 1 KB (was 8 KB), the CR2 compressed-input window is 1 KB
  (was 4 KB), and the runtime profile text cap is 512 B (was 2 KB).

### Measured result

| Case | Before | After | Delta |
|---|---:|---:|---:|
| 30D job arena, host 64-bit | 224,112 B | 136,944 B | -87,168 B (-38.9%) |
| Platform peak, host 64-bit | 233,776 B | 146,608 B | -87,168 B |
| Job arena, ARM qemu | 224,032 B | 136,864 B | -87,168 B |
| Platform peak, ARM qemu | 231,816 B | 144,648 B | -87,168 B |
| `sl_jpeg_footprint(3596)` | 183,184 B | 100,624 B | -82,560 B |

All four genuine 30D fixtures (`IMG_8676`, `IMG_9013`, `IMG_9955`, `IMG_9963`) produce the
same `RAW_S2.JPG` SHA-256 before and after. The old-vs-new encoder harness is byte-identical
for widths 1, 16, 17, 37, 64, 100, 3596 and heights 1, 8, 16, 17, 21, 24, 48, 2360,
including partial final bands and non-multiple-of-16 right edges.

### Remaining floor

The MCU is 16x16, so a row-streaming 4:2:0 encoder must retain 16 luma rows and 8 chroma
rows for the full width. The byte-identical planar floor is `24*mcu_w` (86,400 B) before the
even-row scratch, the 3-row RAW ring (21,576 B), encoder state (~3.4 KB), one RGB row
(10,792 B) and profile state, or about 125 KB. Reaching the 64 KB target needs a changed
JPEG stream (4:2:2 or multiple scans) or a storage-backed band. `[SRC][HOST][EMU]`; no camera
measurement.
