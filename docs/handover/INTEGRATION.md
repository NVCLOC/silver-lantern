# Silver Lantern Integration Handover

**Status:** documentation only — no functional code changed.  
**Date:** 2026-11-30  

> **Historical snapshot (2026-11-30).** Superseded by the 2026-12-01 state: the contract is
> v0.2 (`docs/handover/PLATFORM_CONTRACT_V2.md`), the engine is in this tree and frozen,
> and milestone state is in `ROADMAP.md`. Do not treat §10–§11 as current assignments.

**Scope reviewed:**

- `docs/PLATFORM_CONTRACT.md` (master, v0.1 draft)
- `docs/PLATFORM_RESOURCE_BUDGET.md` (master, Thread A baseline `bd432e2`/`ce2d1c8`)
- `docs/INTEGRATION_QUEUE.md` (master)
- Photography engine implementation on `photography/engine` at
  `C:/Users/Ari/.t3/worktrees/silver-lantern/photography-engine-cc101d2fa3fe95b2`,
  HEAD `c9d35b2` (`Add bounded-memory streaming JPEG encoder for photography engine`)

This document defines the interfaces required to connect the **graphical menu**,
**CR2 decoder**, **RAW development engine**, **JPEG encoder**, and **configuration
storage**. It distinguishes what exists in the reviewed engine, what the platform
contract requires, and what remains to be implemented/integrated.

## 1. System boundary

```
+--------------------------- Camera / Platform (Thread A) ---------------------------+
| Canon firmware / VxWorks / hardware                                                |
| implements platform.h contract                                                     |
|   - display present (320x240)                                                      |
|   - input polling (logical UP/DOWN mapped from physical controls)                  |
|   - file I/O (CF card)                                                             |
|   - memory/timing/capabilities/exposure/logging                                    |
|   - frame acquisition / raw capture (availability is capability-gated)             |
+----------------------------------------+-------------------------------------------+
                                         | platform.h (C, no Canon addresses)
+----------------------------------------v-------------------------------------------+
|                 Portable Photography Engine (Thread B, photography/engine)          |
|  simulator/menu state  <->  preview renderer  <->  film/profile/denoise/expo       |
|  CR2 metadata/LJ92/raw decode  ->  RAW development  ->  JPEG encode / image out    |
|  profile_io / config storage (CF files through platform_file_*)                    |
+------------------------------------------------------------------------------------+
```

**Rule:** photography code depends on `platform.h` signatures only; never on Canon
firmware addresses. Platform reports unavailable capabilities as unavailable; no
simulated sensor data on camera.

## 2. Platform contract interfaces (required boundary)

Source: `docs/PLATFORM_CONTRACT.md`, `engine/src/platform.h` (identical v0.1 shape).

| Area | Contract | Integration note |
|---|---|---|
| Display | `platform_display_init/present/width/height` | Preview target is 320x240. `present` receives `Frame{pixels,width,height,stride,format}`; format `0=YUV422,1=RGB`. |
| Input | `platform_poll_input() -> InputEvent` | Logical events: `INPUT_UP/DOWN/LEFT/RIGHT/SET/MENU/INFO/NONE`. Physical EOS 30D controls map to these logical events; no physical UP/DOWN buttons. |
| Storage | `platform_file_open/write/read/close/exists` | Mode `0=read,1=write,2=append`. Used for `.film` profiles, config, RAW/JPEG files. |
| Memory | `platform_malloc/free/free_ram` | Engine currently uses host `malloc` in many places; camera integration must route through platform allocator/bounded arenas. |
| Timing | `platform_msleep`, `platform_ticks_ms` | UI refresh, debouncing, benchmarks/diagnostics. |
| Frame acquisition | `platform_acquire_frame/release/frame_available` | On 30D `frame_available()` must return 0 until proven. Do not fake Live View. |
| Still capture | `platform_capture_raw(path,out_w,out_h)` | Writes CR2; unavailable until platform implements. |
| Exposure/capabilities | `platform_get_exposure`, `platform_get_capabilities` | Drives UI overlays and capability-gated features. |
| Diagnostics | `platform_log`, `platform_report_error` | All errors surfaced through platform logging on camera. |

### Contract gaps / risks

- `platform_file_*` has no seek/tell/size; CR2 parsing currently uses `fseek/fread`
  on `FILE*` in host implementation (`cr2_decode.c`, `cr2_meta.c`, `lj92` file parse).
  Camera integration needs either a seek extension or a read-at-offset abstraction.
- `Frame.format` is only YUV422/RGB. Camera display native format must be confirmed
  before wiring `preview` output to `platform_display_present`.
- `platform_malloc` is unimplemented on camera per resource budget; static/bounded
  allocation strategy is required before `[FEAT]`.

## 3. Graphical menu interface

The reviewed engine does not contain a camera-native GUI widget toolkit; it provides the
portable menu/state and preview-render interfaces that a graphical menu must drive.

### 3.1 Menu/state contract — `engine/src/simulator.h`

```c
#define SL_SIM_ITEM_COUNT 8
typedef struct {
    int screen;               /* 0 = live view, 1 = menu */
    int profile_index;
    int profile_count;
    sl_blend_t me_mode;
    int me_frames;
    int extended_iso_stops;   /* 0..3 push */
    fx_t nr_strength;         /* 0..1 Q16 */
    int raw_preserve;         /* 0/1 */
    int output_quality;       /* 0=jpeg,1=raw,2=raw+jpeg */
    int show_histogram;
    int menu_cursor;
    int menu_open;
} sl_simulator_t;

void sl_sim_init(sl_simulator_t *s, int profile_count);
void sl_sim_handle_input(sl_simulator_t *s, InputEvent ev);
/* getters/setters + sl_sim_render_status(sl_image *dst, const sl_simulator_t *s) */
```

**Role:** platform-independent menu state machine. Input arrives as `InputEvent` from
`platform_poll_input()`. The graphical menu layer can either:

1. Reuse `sl_simulator_t` as the canonical UI state and render a richer on-screen menu
   from it; or
2. Implement a camera-specific menu front-end that emits the same state changes through
   the setters/getters and preserves the same semantic fields.

**Menu items implied by state:** film profile, ME mode, ME frames, extended ISO push,
NR strength, RAW preserve, output quality, histogram toggle. These are the minimum
configuration surface the menu must expose.

### 3.2 Preview/render contract — `engine/src/preview.h`

```c
#define SL_PREVIEW_W 320
#define SL_PREVIEW_H 240

typedef struct {
    int show_histogram;
    int show_exposure;
    int show_profile;
    fx_t blend_intensity;
    int downscale_mode; /* 0=nearest,1=bilinear,2=area */
} sl_preview_opts_t;

int sl_preview_render(sl_image *dst, sl_image **frames, int nframes, sl_blend_t mode,
                      const sl_film_t *film, const sl_preview_opts_t *opts,
                      int iso, int shutter_us, int aperture_x10, int wb_kelvin,
                      uint32_t seed);
```

Supporting primitives: `sl_preview_downscale*`, `sl_preview_composite`,
`sl_preview_apply_film`, overlay helpers (`histogram`, `exposure`, `profile`, `text`).

**Integration contract:**

- `dst` is a preallocated `sl_image` (typically 320x240 RGB24).
- `frames` are source images (any size) downscaled to `dst` dimensions.
- `film` may be NULL to skip film simulation.
- Preview and final render share film/ME math; downscale is preview-specific.
- Output is RGB8 in `sl_image->data`; a display adapter must convert/present it via
  `platform_display_present`.

### 3.3 Graphical menu integration milestone contract

A camera graphical menu implementation should provide:

```c
/* proposed, not yet implemented */
typedef struct sl_menu_ui sl_menu_ui;
int  sl_menu_ui_init(sl_menu_ui *ui, sl_simulator_t *state, const sl_profile_t *profiles, int nprofiles);
void sl_menu_ui_handle_input(sl_menu_ui *ui, InputEvent ev);
int  sl_menu_ui_render(sl_menu_ui *ui, sl_image *preview_dst); /* draws menu overlay into preview */
int  sl_menu_ui_needs_redraw(const sl_menu_ui *ui);
```

This is a **required interface to define/implement**; it does not exist in the reviewed
engine. Until it exists, `slsim` + `sl_sim_render_status` are the host reference.

## 4. CR2 decoder interface

### 4.1 Public interfaces

`engine/src/cr2_decode.h`:

```c
int sl_cr2_decode_file(const char *path, sl_image **out); /* host: dcraw shell-out */
int sl_cr2_decode_raw(const char *path, int **out, int *w, int *h); /* full raw */
typedef int (*sl_cr2_row_cb)(int row, const int *row_pixels, int width, void *user);
int sl_cr2_decode_raw_stream(const char *path, sl_cr2_row_cb cb, void *user);
typedef int (*sl_cr2_tile_cb)(int y, int tile_h, const int *tile_pixels, int width, void *user);
int sl_cr2_decode_raw_tiled(const char *path, int tile_h, sl_cr2_tile_cb cb, void *user);
```

`engine/src/cr2_meta.h`:

```c
typedef struct {
    char model[64]; int orientation; int width, height; int bits_per_sample;
    int compression; unsigned raw_offset, raw_length; int slices[3];
    int wb[3]; int crop_l,crop_t,crop_w,crop_h; int white_level;
    sl_lj92_header_t ljpeg; int valid;
} sl_cr2_meta_t;
int sl_cr2_parse_metadata(const char *path, sl_cr2_meta_t *out);
```

`engine/src/lj92.h` provides lossless JPEG header parse, Huffman table build, bitstream,
diff decode, and streaming row decode (`sl_lj92_decode_stream`).

### 4.2 Behavior and dependencies

| Path | Implementation | Camera suitability |
|---|---|---|
| `sl_cr2_decode_file` | `dcraw -w -c ...` to temp PPM, reads PPM (`cr2_decode.c`) | **Host only**. Not camera-safe. |
| `sl_cr2_decode_raw` | Reads CR2 raw segment into `malloc(raw_length)`, LJ92 decode to full `int` sample array | Bounded by raw segment + full raw image; too large for 30D RAM budget. |
| `sl_cr2_decode_raw_stream/tiled` | Reads CR2 raw segment into `malloc(raw_length)`, streams LJ92 rows; tiled accumulates `tile_h*width*int` | Portable decoder path; still allocates full compressed raw segment. |

Dependencies: `cr2_meta.c`, `lj92.c`, file I/O (`fopen/fseek/fread`). No dcraw dependency
for raw stream/tiled/full-raw-sample decode, but current file access is POSIX `FILE*`.

### 4.3 Memory requirements (from code)

For a 30D-class CR2 (3504x2336, 12-bit, ~8-10MB compressed raw segment typical; actual
varies):

- **Full raw decode (`decode_raw`)**: `raw_length` buffer + `width*height*components*sizeof(int)`
  samples. For 3504x2336x1x4 bytes = ~31.2 MB samples, plus compressed segment. Not camera-fit.
- **Streaming decode (`decode_raw_stream`)**: `raw_length` buffer + LJ92 decoder state +
  one-row callback overhead. No full sample image retained by decoder itself.
- **Tiled decode (`decode_raw_tiled`)**: `raw_length` buffer + `tile_h*width*sizeof(int)`.
  Example: tile_h=8, width=3504, 4 bytes = ~110 KB tile buffer, plus compressed segment.
- **Metadata parse**: small stack/struct; file reads.

**Key constraint:** current streaming/tiled paths still buffer the entire compressed RAW
segment in RAM (`malloc(m.raw_length)`). For on-camera bounded memory, CR2 raw segment
reading must be chunked or memory-mapped through platform storage.

## 5. RAW development engine interface

### 5.1 Public interfaces — `engine/src/raw_dev.h`

```c
typedef struct {
    int black_level;        /* 0 => auto */
    fx_t wb_r, wb_g, wb_b; /* Q16 gains, 0 => from metadata/identity */
    sl_ccm_t ccm;
    int tile_h;            /* >=1 */
} sl_raw_dev_opts_t;

void sl_raw_dev_defaults(sl_raw_dev_opts_t *o, const sl_cr2_meta_t *m);
void sl_raw_black_level(int *pixels, int n, int black);
int  sl_raw_demosaic(const int *raw, int w, int h, int black_level, sl_image **out);
void sl_raw_white_balance(sl_image *img, fx_t gr, fx_t gg, fx_t gb);
void sl_raw_color_convert(sl_image *img, const sl_ccm_t *ccm);

typedef int (*sl_raw_rgb_row_cb)(int row, const unsigned char *rgb, int width, void *user);
int  sl_raw_develop_file(const char *path, sl_image **out);
int  sl_raw_develop_stream(const char *path, sl_raw_rgb_row_cb cb, void *user);
size_t sl_raw_peak_memory(void);
```

Aliases exist for historical naming; new code should use the canonical names above.

### 5.2 Pipeline

`develop_impl` (`raw_dev.c`):

1. Parse CR2 metadata (`sl_cr2_parse_metadata`).
2. Compute defaults: auto black level from bit depth, WB gains from metadata `wb[3]`
   normalized by green, identity CCM, `tile_h=8`.
3. Allocate output RGB image only for `sl_raw_develop_file`; stream mode has no full
   output image.
4. Allocate tile buffer: `tile_h * width * sizeof(int)`.
5. Decode CR2 raw as tiled rows via `sl_cr2_decode_raw_tiled`.
6. For each accumulated tile, demosaic row-by-row with bilinear RGGB, WB, CCM, sRGB8
   encode. Emit to output image and/or `sl_raw_rgb_row_cb`.
7. Track peak memory (`g_peak`).

### 5.3 Dependencies

- `cr2_decode.h` / `cr2_meta.h` for raw decode and metadata.
- `color.h` / `fixed.h` for linear math, WB, CCM, sRGB LUT.
- `image.h` for output image allocation.
- Platform implication: uses `malloc/free/memset/memcpy`; camera path needs bounded
  allocator or static arena.

### 5.4 Memory requirements (from code)

| Mode | Allocations | Peak accounting in code |
|---|---:|---|
| `sl_raw_develop_file` | output `w*h*3` + tile `tile_h*w*sizeof(int)` | `g_peak = out_bytes + tile_h*width*sizeof(int)` |
| `sl_raw_develop_stream` | tile `tile_h*w*sizeof(int)` + per-row RGB temp `w*3` during flush | `g_peak = tile_h*width*sizeof(int)` (output excluded) |

Notes:

- `sl_raw_demosaic` currently processes rows in tiles but writes into a full output image;
  it is not a streaming-out API.
- Per-row temporary RGB buffer in `flush_tile` is `malloc/free` per row (`width*3`).
- CR2 decode layer's compressed-segment buffer is not included in `raw_dev`'s `g_peak`;
  total end-to-end memory is higher.
- Demosaic uses a simple bilinear RGGB with 3-row neighborhood; tile buffer must include
  adjacent-row context. Current implementation copies decoded rows into a fixed tile
  buffer and uses edge-clamped local rows; boundary quality across tile flushes must be
  validated for production.

## 6. JPEG encoder interface

### 6.1 Public interfaces — `engine/src/jpeg.h`

```c
typedef struct {
    const char *when;
    const char *desc;
    const char *fstop;
} sl_jpeg_meta_t;

sl_jpeg_encoder_t *sl_jpeg_begin(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta);
void sl_jpeg_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_row(sl_jpeg_encoder_t *j, const unsigned char *row);
int  sl_jpeg_end(sl_jpeg_encoder_t *j); /* returns 1 on success, frees encoder */

int sl_jpeg_write(const char *path, const unsigned char *rgb, int stride, int width, int height,
                  int quality, const sl_jpeg_meta_t *meta);
int sl_raw_develop_to_jpeg(const char *raw_path, const char *jpeg_path, int quality);

size_t sl_jpeg_peak_memory(void);
```

Many naming aliases exist; canonical streaming path is `begin/rows|row/end`.

### 6.2 Behavior and dependencies

- Baseline JPEG, 4:2:0, standard Huffman tables, integer DCT, adjustable quality.
- Incremental row input; no full RGB image retained by encoder.
- `path==NULL` supports memory-buffer mode (`sl_jpeg_data`, `sl_jpeg_free`).
- Metadata is written as EXIF/comment-oriented fields (`when/desc/fstop`) per implementation.
- `sl_raw_develop_to_jpeg` is an integration helper connecting RAW development output to JPEG.

### 6.3 Memory requirements (from code)

Observed in `jpeg.c`:

- Encoder struct allocated with `calloc(1, sizeof(*j))`.
- Band is a 16-row **planar YCbCr 4:2:0** buffer of `27*mcu_w` bytes, where
  `mcu_w = (width + 15) & ~15` and `cw = mcu_w/2`: Y `16*mcu_w` (u8), Cb and Cr
  `8*cw` each (u8, value +127 so the full centered range −127..128 is kept), and an
  even-row RGB scratch of `3*mcu_w` used to form exact 4:2:0 pairs and to pad a
  partial band from the last pixel row.
- Peak tracked as `sizeof(*j) + 27*mcu_w` (1 KB output buffer); global `g_jpeg_peak`
  updated on begin.
- Output/file buffers and Huffman/DCT temporaries also exist; confirm full peak with
  allocator instrumentation on target.

Rule of thumb from code shape: **O(width)**, not O(width*height). The band was
previously 16 RGB rows (`48*width`); the planar form is 43.7% smaller at 3596 wide
(172,608 → 97,200 B; footprint 183,184 → 100,624 B) and byte-identical in output
(`engine/tests/test_jpeg_golden.c`, odd widths and partial bands included).

## 7. Configuration storage interface

### 7.1 Existing interfaces

**Film/profile storage — `engine/src/profile_io.h`:**

```c
int sl_profile_parse(sl_profile_t *p, const char *text);
int sl_profile_load_file(sl_profile_t *p, const char *path);
```

- Text `.film` format: one `key value` per line, `#` comments.
- Unknown keys ignored (forward compatible).
- Floats parsed to Q16 so camera needs no runtime FPU beyond load.
- Compiled by `sl_film_compile` after load.

**Platform file abstraction — `platform.h`:** `open/write/read/close/exists`.

**Simulator state — `simulator.h`:** in-memory config only; no persistence API.

### 7.2 Required configuration storage contract

For camera integration, add a small config layer over platform file ops:

```c
/* proposed, not yet implemented */
typedef struct {
    uint32_t magic, version;
    int profile_index;
    int me_mode;
    int me_frames;
    int extended_iso_stops;
    fx_t nr_strength;
    int raw_preserve;
    int output_quality;
    int show_histogram;
    int downscale_mode;
} sl_config_t;

int sl_config_defaults(sl_config_t *c);
int sl_config_load(sl_config_t *c, const char *path);   /* uses platform_file_* */
int sl_config_save(const sl_config_t *c, const char *path);
int sl_config_apply(const sl_config_t *c, sl_simulator_t *sim, sl_preview_opts_t *opts);
```

Storage rules:

- Store on CF card under a dedicated Silver Lantern path (e.g. `A:/SL_CONFIG.BIN` or text).
- Writes must be atomic enough for power loss tolerance: write temp + rename/flag, or
  versioned dual-slot; never overwrite Canon files.
- Validate magic/version/ranges; fall back to defaults on corruption.
- No NVRAM/bootflag writes.

### 7.3 Configuration items to persist

| Key | Source | Default | Notes |
|---|---|---:|---|
| Active film profile | `sl_simulator_t.profile_index` / profile name | 0 | Persist name/path for robustness against profile reordering. |
| ME mode/frames | `sl_simulator_t.me_mode/me_frames` | AVG/1 | Clamp to supported enum/range. |
| Extended ISO stops | `extended_iso_stops` | 0 | Digital push only; label as effective ISO. |
| NR strength | `nr_strength` | profile/default | Q16 fixed point. |
| RAW preserve | `raw_preserve` | 1 recommended | Raw preservation is a safety expectation. |
| Output quality | `output_quality` | JPEG/RAW+JPEG TBD | Map to JPEG quality and file outputs. |
| Histogram/profile/exposure overlay | preview/sim flags | on | UI preference. |
| Downscale mode | `sl_preview_opts_t.downscale_mode` | 2 (area) on host | Camera choice depends on CPU budget. |

## 8. Dependencies

### 8.1 Build/runtime dependencies

| Component | Host build deps | Camera/cross deps | Notes |
|---|---|---|---|
| Core engine | C99 compiler, `libm` for one-time/profile setup paths | armv5te soft-float C compiler, no host libc assumptions | `fixed.h`/integer hot path intended for DIGIC II. |
| Image I/O | `image.c` PPM | Replace with Canon FIO/YUV/RGB buffers | PPM is host-only. |
| CR2 decode (full RGB) | `dcraw` in PATH, `/tmp` | Not suitable; use raw stream/tiled + raw_dev | Host convenience path. |
| CR2 raw decode | file I/O, `lj92`, `cr2_meta` | platform file/read-at abstraction needed | Compressed segment currently fully buffered. |
| RAW dev | `color`, `fixed`, `image`, CR2 decode | same + bounded allocator | Peak memory must include CR2 segment buffer. |
| JPEG encoder | file I/O or memory buffer | platform file I/O or memory buffer | Streaming, width-dependent band buffer. |
| Menu/simulator | `platform.h` input events | platform input/display/timers | No Canon addresses. |
| Config/profile | file read | platform file read/write on CF | `.film` parser is text; config binary/text TBD. |

### 8.2 Inter-module dependency graph

```
platform.h
  -> simulator.h (InputEvent)
  -> platform_host.c (host double)

fixed.h/color.h/image.h
  -> film/grain/denoise/expo/tile/preview/raw_dev/jpeg helpers

cr2_meta.h + lj92.h
  -> cr2_decode.h
      -> raw_dev.h
          -> sl_raw_develop_to_jpeg (jpeg.h)
              -> storage/output

profile_io.h + .film files
  -> film.h (sl_profile_t/sl_film_t)
      -> preview/simulator/render

simulator.h + preview.h + platform display/input
  -> graphical menu integration
```

## 9. Memory requirements

### 9.1 Platform budget (from `docs/PLATFORM_RESOURCE_BUDGET.md`)

| Budget | Value | Status |
|---|---:|---|
| Silver Lantern image reserve | 8 KB `[0x0017E000,0x00180000)` | Hard constraint, build size guard. |
| Future Canon-heap allocation | ≤ 64 KB target | TBD, unmeasured. |
| VxWorks pool available after reserve | ~1.38 MB | Shared with Canon/VxWorks; do not exhaust. |
| Display preview | 320x240 | Native display target. |

### 9.2 Engine-side memory observations

| Component | Observed allocation shape | 3504-wide example | Camera implication |
|---|---|---:|---|
| `sl_image` RGB24 | `w*h*3` | 320x240 preview = 225 KB; 3504x2336 full = ~23.4 MB | Full-res RGB image does not fit camera RAM. |
| JPEG encoder | `sizeof(encoder) + 27*mcu_w` (planar 4:2:0 band: Y 16*mcu_w + Cb 8*cw + Cr 8*cw + even-row RGB 3*mcu_w; 1 KB output) | mcu_w=3504: 27*3504 = ~92 KB + ~3.4 KB header | Streams one 16-row MCU band; output byte-identical to the earlier RGB band. |
| RAW dev stream | `tile_h*width*sizeof(int)` + per-row `width*3` temp | tile_h=8: 8*3504*4 = ~110 KB + 10.3 KB row | Plausible if CR2 segment buffering is redesigned. |
| RAW dev file | output `w*h*3` + tile buffer | ~23.4 MB + ~110 KB | Host-only/full-image path unsuitable on camera. |
| CR2 tiled decode | `raw_length` compressed segment + `tile_h*width*sizeof(int)` | raw segment often several MB + ~110 KB | **Main blocker** for bounded on-camera decode. |
| CR2 full raw decode | `raw_length` + full raw `w*h*sizeof(int)` | several MB + ~31.2 MB | Not camera-fit. |
| Preview RGB24 | `320*240*3` | 225 KB | Too large for 8 KB image; needs careful placement in allowed heap/buffer. |
| Film LUTs/profile | small fixed/Q16 tables | small | Fits easily if statically allocated. |

### 9.3 Memory integration rules

- No full-frame RGB24 buffers on camera unless a proven Canon buffer is reused safely.
- RAW-to-JPEG pipeline must be end-to-end streaming: CR2 rows/tiles -> RAW dev rows -> JPEG rows.
- Avoid per-row `malloc/free` in hot paths; use caller-provided scratch/arena.
- All peak memory claims for camera must be measured on hardware or a faithful memory model;
  host RSS numbers are not camera evidence.

## 10. Narrow implementation milestones

Milestones are ordered to produce verifiable, narrow increments. Each milestone should be
backed by automated tests/negative controls where possible and tagged per `VERIFICATION.md`
vocabulary; camera claims require appropriate evidence.

### M1 — Contract freeze for integration surface

- **Deliverable:** versioned interface spec for menu state, preview adapter, config
  storage, and streaming RAW->JPEG path; update `PLATFORM_CONTRACT.md` only by coordinated
  version bump.
- **Deps:** this document, platform contract owners.
- **Acceptance:** no ambiguous ownership for display/input/file/memory; explicit
  read-at/seek requirement decision for CR2 access.
- **Evidence:** `[DOC]` + review checklist.

### M2 — Host integration harness

- **Deliverable:** host test harness wiring `simulator` + `preview` + `profile_io` +
  `raw_dev_stream` + `jpeg_begin/rows/end` through `platform_host` doubles.
- **Deps:** existing engine modules; no camera hardware.
- **Acceptance:** deterministic test renders a CR2 fixture to preview and JPEG; profile
  selection/config round-trip works; negative controls for missing file/bad profile/bad
  CR2.
- **Evidence:** `[HOST]` automated tests.

### M3 — Bounded-memory streaming CR2/RAW/JPEG

- **Deliverable:** remove full compressed-segment buffering from camera-target decode path;
  introduce chunked/read-at storage access; add fixed scratch buffer API for RAW dev/JPEG.
- **Deps:** platform file seek/read-at decision, allocator strategy.
- **Acceptance:** peak memory budget reported and enforced for 3504x2336 development;
  no per-row heap alloc in steady-state path; output JPEG identical/acceptable per golden
  tests.
- **Evidence:** `[HOST]` memory tests + negative budget overrun test.

### M4 — Camera display/input adapter

- **Deliverable:** platform implementation of display present and logical input mapping
  for EOS 30D physical controls; graphical menu overlay renderer using `simulator` state.
- **Deps:** platform display buffer format, input mapping, timer.
- **Acceptance:** menu navigable with physical controls; preview updates in 320x240;
  no writes outside confirmed framebuffer; no bootflag/NVRAM writes.
- **Evidence:** `[HOST]` adapter tests, then `[EXEC]/[FEAT]` only with hardware proof.

### M5 — Configuration persistence on CF

- **Deliverable:** `sl_config_load/save/apply` over `platform_file_*`; profile discovery
  under CF path; safe defaulting.
- **Deps:** platform file I/O reliability; config format decision.
- **Acceptance:** power-loss-safe write strategy; invalid config falls back to defaults;
  does not overwrite Canon files.
- **Evidence:** `[HOST]` fault-injection tests; hardware validation before claiming camera
  persistence.

### M6 — On-camera RAW/JPEG capture workflow

- **Deliverable:** integrate capture -> CR2/raw source -> RAW dev -> film profile -> JPEG
  encode -> CF write, with RAW preservation policy.
- **Deps:** M3-M5, `platform_capture_raw` or existing CR2 source, storage budget.
- **Acceptance:** bounded memory, no Canon file overwrite, error paths leave camera usable,
  RAW preserved when configured.
- **Evidence:** `[FEAT]/[PHOTO]` only after real hardware capture/output verification.

## 11. Immediate integration decisions needed

1. **File seek/read-at extension:** required for efficient CR2 metadata and chunked raw
   segment access. Decide whether to extend `platform_file_*` or add `platform_file_read_at`.
2. **Display pixel format:** confirm RGB vs YUV422 conversion path for 320x240 preview.
3. **Allocator model:** static arena vs platform_malloc; define max scratch sizes for
   preview, RAW tile, JPEG band.
4. **Canonical RAW pipeline:** standardize on `raw_dev.c` streaming/tiled path; treat other
   `raw_*`/`cr2_dev` files as legacy unless explicitly selected.
5. **Configuration format:** text (human-editable) vs binary (compact/safe parse) with
   versioning and validation.
6. **Menu ownership:** whether `sl_simulator_t` remains canonical state or is wrapped by a
   camera-specific UI state with an explicit adapter.
