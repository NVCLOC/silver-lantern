# Platform Contract v0.2 — Silver Lantern (Proposed)

**Status:** `[DOC]` design proposal. No camera-side implementation of the v0.2 additions exists.
The **normative** v0.2 interface is `runtime/sl_contract.h` (a function table, major 0 minor 2);
this document supplies the rationale and the capability/property model, and the header wins
wherever the two differ in names, shapes or status. No hardware validation.  
**Date:** 2026-11-30  
**Supersedes:** `docs/PLATFORM_CONTRACT.md` (v0.1 draft)  
**Audience:** Platform (camera/firmware) and Photography (portable engine) workstreams.

## 1. Purpose and scope

This document specifies a proposed **platform contract v0.2** between the EOS 30D
camera/platform layer and the portable photography engine. The photography engine depends
only on this contract and host-side test doubles; it must never depend on Canon firmware
addresses, VxWorks symbols, or camera-specific memory layouts.

This revision addresses integration gaps identified by read-only review of:

- `docs/PLATFORM_CONTRACT.md` (v0.1)
- `docs/PLATFORM_RESOURCE_BUDGET.md`
- `docs/handover/INTEGRATION.md`
- `docs/handover/CF_STORAGE.md`
- `docs/handover/PHOTO_MEMORY.md` (photography engine worktree, `photography/engine`)
- Photography engine implementation at
  `C:/Users/Ari/.t3/worktrees/silver-lantern/photography-engine-cc101d2fa3fe95b2`,
  HEAD `c9d35b2` (inspected read-only)

## 2. Status taxonomy

Every interface and capability in this document carries one of these labels:

| Label | Meaning |
|---|---|
| **Implemented (host)** | Present in the reviewed photography engine and/or host test double. Host behavior is not camera evidence. |
| **Implemented (contract v0.1)** | Present in the v0.1 contract signature; no camera implementation verified. |
| **Proposed (v0.2)** | New or changed interface proposed by this document; not implemented. |
| **Unverified (camera)** | May exist on hardware/firmware, but no `[EXEC]`/`[RE]` evidence confirms it is available for Silver Lantern use in the relevant context. |
| **Unavailable / forbidden assumption** | Must not be assumed by engine or platform integration until separately verified. |

Evidence tags follow `PROJECT_STATE.md`: `[SRC]`, `[HOST]`, `[EMU]`, `[EXEC]`, `[FEAT]`, `[PHOTO]`, `[RE]`, `[DOC]`.

## 3. Versioning and compatibility

- **Contract version:** `0.2-proposed`.
- **Breaking changes from v0.1:** file I/O error model, seek/size/read-at extensions,
  display format negotiation, memory arena ownership, capability reporting fields, and
  config persistence rules. v0.2 is not wire/source compatible until adopted by both
  workstreams.
- **Version negotiation:** platform exposes `platform_contract_version()`; engine checks
  major/minor before using v0.2-only calls. A v0.1-only platform must be treated as v0.1.
- **Change control:** any signature, semantic, or budget change requires updating this
  document, recording the change in `VERIFICATION.md` as `[DOC]`, and coordinating both
  workstreams. No silent behavior substitution.

Proposed:

```c
typedef struct {
    uint16_t major; /* 0 */
    uint16_t minor; /* 2 */
} sl_contract_version_t;

sl_contract_version_t platform_contract_version(void);
```

## 4. Capability discovery and unavailable-feature behavior

### 4.1 Rule

Capabilities are discovered at runtime through `platform_get_capabilities()` and
feature-specific query calls. **Unavailable features must be reported as unavailable.**
The platform must not silently substitute simulated sensor data, fake Live View,
fake storage success, or fake memory availability.

Simulated inputs are permitted only in host/test doubles and must be explicitly labeled
`SIMULATED` in filenames, logs, UI overlays, and diagnostic output.

### 4.2 Capability set (proposed v0.2)

```c
typedef struct {
    uint32_t struct_size;           /* caller sets sizeof(SlCapabilitySet) */
    uint32_t flags;                 /* SL_CAP_* bitmask */

    /* Display */
    int display_width;              /* expected 320 */
    int display_height;             /* expected 240 */
    uint32_t display_formats;       /* SL_FMT_* bitmask; confirmed formats only */
    int display_can_present_partial;/* 0 until proven */

    /* Frame / capture */
    int has_live_view;              /* 0 until proven on hardware */
    int has_full_field_preview;     /* 0 until proven on hardware */
    int max_preview_fps;            /* 0 when unavailable */
    int raw_width, raw_height;      /* sensor nominal, e.g. 3504x2336; 0 if unknown */

    /* Storage */
    int has_cf;                     /* physical slot present is not enough; see fs flags */
    uint32_t storage_flags;         /* SL_STORAGE_* */
    size_t max_path_bytes;          /* including NUL; 0 if file API unavailable */

    /* Memory */
    size_t ram_budget_bytes;        /* bytes platform guarantees for SL scratch/arena; 0 = unknown */
    size_t ram_budget_largest_block;/* largest contiguous block guaranteed; 0 = unknown */
    int allocator_mode;             /* SL_ALLOC_NONE/STATIC_ARENA/PLATFORM_MALLOC */

    /* Input/timing */
    uint32_t input_flags;           /* SL_INPUT_* bitmask */
    int tick_ms_resolution;         /* nominal; 0 if unknown */
} SlCapabilitySet;

SlCapabilitySet platform_get_capabilities(void);
```

Capability flags (proposed):

```c
#define SL_CAP_DISPLAY            0x0001u
#define SL_CAP_INPUT              0x0002u
#define SL_CAP_TIMING             0x0004u
#define SL_CAP_LOGGING            0x0008u
#define SL_CAP_FILE_READ          0x0010u
#define SL_CAP_FILE_WRITE         0x0020u
#define SL_CAP_FILE_SEEK          0x0040u
#define SL_CAP_FILE_READ_AT       0x0080u
#define SL_CAP_FILE_SYNC          0x0100u
#define SL_CAP_FRAME_ACQUIRE      0x0200u
#define SL_CAP_RAW_CAPTURE        0x0400u
#define SL_CAP_EXPOSURE_INFO      0x0800u
#define SL_CAP_FILE_CREATE_EXCL   0x1000u /* v0.2.x additive: atomic create-if-absent (SL-029) */

#define SL_STORAGE_UPDATER_CONTEXT      0x0001u /* current context is updater/FIR */
#define SL_STORAGE_FS_MOUNTED           0x0002u /* mounted filesystem proven */
#define SL_STORAGE_FIO_AVAILABLE        0x0004u /* Canon FIO/SL file wrappers proven */
#define SL_STORAGE_ATOMIC_RENAME        0x0010u /* atomic rename/replace proven */
/* v0.2.x additive (SL-030): one property per bit instead of one composite "write safe" flag. */
#define SL_STORAGE_NAMESPACE_SAFE       0x0020u /* names confined to the SL root */
#define SL_STORAGE_CAPTURE_ARBITRATED   0x0040u /* SL quiesces on a capture signal (modelled) */
#define SL_STORAGE_EXCLUSIVE_CREATE     0x0080u /* create-if-absent is atomic */
#define SL_STORAGE_DURABLE_SYNC         0x0100u /* sync reaches the media */
/* Legacy composite: the conjunction of the two properties the old bit stood for. Durability
 * was never part of it. Producers should set the individual bits. */
#define SL_STORAGE_WRITE_SAFE (SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED)

#define SL_FMT_RGB888             0x0001u
#define SL_FMT_YUV422             0x0002u
#define SL_FMT_UYVY               0x0004u
#define SL_FMT_NATIVE_LCD         0x8000u /* opaque; requires platform blit contract */

#define SL_ALLOC_NONE             0
#define SL_ALLOC_STATIC_ARENA     1
#define SL_ALLOC_PLATFORM_MALLOC  2
```

### 4.3 Unavailable-feature behavior

| Situation | Required behavior | Acceptance criterion |
|---|---|---|
| Live View / frame acquire unavailable | `has_live_view==0`, `platform_frame_available()==0`, `platform_acquire_frame` returns `SL_ERR_UNSUPPORTED`. | No UI path shows moving sensor preview; logs/UI label "No Live View". |
| File API unavailable in updater context | `SL_CAP_FILE_*` clear, `storage_flags` does not claim mounted/FIO/write-safe. | Engine skips file operations and reports "storage unavailable"; no FIO calls attempted. |
| Insufficient RAM budget | `ram_budget_bytes/largest_block` report 0 or actual guaranteed value; allocation returns NULL/`SL_ERR_NOMEM`. | Engine selects lower-memory mode or refuses operation with explicit error. |
| Display format unsupported | `display_formats` omits format; present returns `SL_ERR_UNSUPPORTED`. | No undefined pixel writes; engine converts only to advertised format. |
| Unknown capability | Treat as unavailable. | Default-off behavior. |

### 4.4 Camera capability status (current)

| Capability | Status | Evidence / note |
|---|---|---|
| 320x240 LCD present path in updater context | **Unverified (camera)** for this contract; separate hosted UI experiments exist | `docs/SL_TEXT.md`, `docs/CFW_DISPLAY_POC.md` show hosted LCD experiments; not yet wrapped as v0.2 `platform_display_present`. |
| Live View / full-field continuous preview | **Unverified (camera)**; contract must report unavailable until proven | `PLATFORM_CONTRACT.md` v0.1, `PROJECT_STATE.md`. |
| CF physical slot | **[DOC]** present on EOS 30D | `HARDWARE_MAP.md`, `CF_STORAGE.md`. |
| Mounted filesystem/FIO usable by SL in updater/FIR context | **Unavailable, `[RE]`** | `docs/CF_READONLY_ACCESS.md` (checked by `tools/cf_readonly_check.py`): the flasher installs only the tty driver and has no FS or CF driver code, so no `A:` device exists. Runtime tests also saw no FIO/capture files. |
| Canon FIO wrappers in main firmware | **[RE]** open/read/seek(lseek)/close/size; **unusable** from updater context | `docs/CF_READONLY_ACCESS.md` §2; the ROM FS globals overlap the flasher `.bss`. |
| General-purpose heap for large SL buffers | **Unverified (camera)** | `PLATFORM_RESOURCE_BUDGET.md`: 8 KB image reserve hard; 64 KB future heap target TBD, unmeasured. |

## 5. Memory budgets and allocation ownership

### 5.1 Principles

- **No speculative RAM claims.** Previous/related memory numbers are not verified available
  camera RAM unless measured on the target camera in the target execution context and
  recorded in `VERIFICATION.md`.
- **Ownership is explicit.** Every buffer is either platform-owned, engine-owned static,
  engine-owned arena, or caller-provided scratch.
- **Bounded-memory operation is required** for camera-target RAW/JPEG paths. Full-frame
  RGB24 and full raw sample buffers are host-only unless a proven camera buffer is provided.

### 5.2 Known budget facts (current)

| Item | Value | Status | Source |
|---|---:|---|---|
| Silver Lantern image reserve | 8 KB `[0x0017E000,0x00180000)` | **[RE]/build constraint**; hard size guard | `PLATFORM_RESOURCE_BUDGET.md` |
| VxWorks pool available after reserve | ~1.38 MB | **[RE]-derived estimate**; shared with Canon/VxWorks, not SL-owned | `PLATFORM_RESOURCE_BUDGET.md` |
| Canon heap/image buffer region | ~6 MB `[0x00200000,0x00800000)` | **[RE]-derived map**; not SL-allocated, not safe by default | `PLATFORM_RESOURCE_BUDGET.md` |
| Future Canon-heap allocation target | ≤ 64 KB | **Proposed/TBD, unmeasured**; not verified available camera RAM | `PLATFORM_RESOURCE_BUDGET.md` |
| 320x240 RGB888 preview buffer | 225 KB | **Calculated**; exceeds 8 KB image; placement unverified | `INTEGRATION.md`, `PHOTO_MEMORY.md` |
| 3504x2336 RGB24 full image | ~23.4 MB | **Calculated**; camera-infeasible as ordinary allocation | `PHOTO_MEMORY.md` |
| 3504x2336 raw `int` plane | ~31.2 MB | **Calculated**; camera-infeasible | `PHOTO_MEMORY.md` |

### 5.3 Allocation interfaces (proposed v0.2)

```c
typedef enum {
    SL_ALLOC_CLASS_STATIC = 0, /* in image/BSS; lifetime = program */
    SL_ALLOC_CLASS_ARENA  = 1, /* platform-provided arena; lifetime = session/explicit reset */
    SL_ALLOC_CLASS_SCRATCH= 2, /* caller-provided; lifetime = call */
    SL_ALLOC_CLASS_DMA    = 3  /* platform-owned aligned buffer; lifetime = explicit release */
} SlAllocClass;

typedef struct {
    void  *base;
    size_t size;
    size_t used;
    size_t high_water;
    SlAllocClass cls;
} SlArena;

int    platform_arena_init(SlArena *a, size_t bytes, SlAllocClass cls); /* may fail */
void  *platform_arena_alloc(SlArena *a, size_t bytes, size_t align);
void   platform_arena_reset(SlArena *a); /* invalidates all allocations from arena */
void   platform_arena_release(SlArena *a);

/* Legacy/simple allocation; only valid if allocator_mode != SL_ALLOC_NONE. */
void  *platform_malloc(size_t n);
void   platform_free(void *p);
size_t platform_free_ram(void); /* advisory; not a guarantee of contiguous allocatability */
```

### 5.4 Ownership rules

| Buffer | Owner | Camera rule |
|---|---|---|
| Preview RGB/YUV working buffer | Platform-provided display buffer or engine arena | Must not exceed negotiated budget; no hidden malloc in present path. |
| CR2 compressed input window | Engine scratch/arena | Must not assume full `raw_length` fits in RAM; chunked/read-at required for camera target. |
| RAW decode tile buffer | Engine scratch/arena | Single owner; no double-buffering unless budget explicitly allows. |
| JPEG band buffer | Engine scratch/arena | O(width), caller-visible peak. |
| Final full RGB image | Host/test only by default | Camera path uses streaming row/tile callbacks. |
| Config/profile parse buffer | Engine scratch/arena | Bounded max size; reject oversize files. |

### 5.5 Measurable memory acceptance criteria

- Every camera-target pipeline stage publishes a **peak-byte formula** and a **measured peak**
  (allocator instrumentation or arena high-water mark).
- `sl_raw_peak_memory()`/equivalent must include all active buffers in scope (input window,
  decode tile, dev tile, LJ92 rows, per-row RGB scratch, output image if any). Underreported
  peaks are a failing test.
- A 3504x2336 development path intended for camera use must have a documented peak that fits
  within the platform's **guaranteed** `ram_budget_bytes`; the current 64 KB target is not
  sufficient evidence and must not be treated as available.
- No per-row `malloc/free` in steady-state camera hot paths.

## 6. File I/O: incremental reading, seeking, and error handling

### 6.1 Context constraint

**Updater-context filesystem access does not exist (`[RE]`).** `docs/CF_READONLY_ACCESS.md`
shows that the flasher installs no filesystem driver, adds no `A:` device and contains no CF
controller code. Its `A:/log%03d.log` string is dead DbgMgr library code. Updater runtime tests
also saw no FIO/capture files. In updater context every `SL_CAP_FILE_*` bit stays clear and
`SL_STORAGE_FS_MOUNTED`/`SL_STORAGE_FIO_AVAILABLE` are never set. A future SL-owned CF reader
would be a new, separately verified mechanism (blocker B2 there).

### 6.2 v0.1 gap

v0.1 provides `open/write/read/close/exists` only. The reviewed photography engine's CR2
path uses `fopen/fseek/fread` and currently reads the full compressed raw segment into RAM
(`[SRC]`, `PHOTO_MEMORY.md`). Camera integration needs either seek/tell or read-at, plus
size and explicit errors.

### 6.3 Proposed file interface (v0.2)

```c
typedef int32_t sl_file_t;      /* <0 = invalid */
typedef int32_t sl_status_t;

enum {
    SL_OK = 0,
    SL_ERR_UNSUPPORTED = -1,
    SL_ERR_INVALID_ARG = -2,
    SL_ERR_NOT_FOUND   = -3,
    SL_ERR_IO          = -4,
    SL_ERR_NOMEM       = -5,
    SL_ERR_NO_SPACE    = -6,
    SL_ERR_CORRUPT     = -7,
    SL_ERR_TIMEOUT     = -8,
    SL_ERR_BUSY        = -9,
    SL_ERR_READ_ONLY   = -10,
    SL_ERR_EXISTS      = -11,
    SL_ERR_UNTRUSTED   = -12  /* v0.2.x: a completed operation whose result cannot be trusted */
};

typedef enum {
    SL_FILE_READ        = 0,
    SL_FILE_WRITE       = 1, /* create/truncate */
    SL_FILE_APPEND      = 2,
    SL_FILE_RDWR        = 3, /* only if explicitly supported */
    SL_FILE_CREATE_EXCL = 4  /* v0.2.x: create-if-absent; refused without the service wrapper */
} SlFileMode;

sl_file_t  platform_file_open(const char *path, SlFileMode mode);
sl_status_t platform_file_close(sl_file_t fd);
sl_status_t platform_file_read(sl_file_t fd, void *buf, size_t len, size_t *out_read);
sl_status_t platform_file_write(sl_file_t fd, const void *buf, size_t len, size_t *out_written);
sl_status_t platform_file_seek(sl_file_t fd, int64_t offset, int whence); /* SEEK_SET/CUR/END */
sl_status_t platform_file_tell(sl_file_t fd, uint64_t *out_pos);
sl_status_t platform_file_size(sl_file_t fd, uint64_t *out_size);
sl_status_t platform_file_read_at(sl_file_t fd, uint64_t offset, void *buf, size_t len, size_t *out_read);
sl_status_t platform_file_sync(sl_file_t fd);
sl_status_t platform_file_exists(const char *path); /* SL_OK / SL_ERR_NOT_FOUND / SL_ERR_* */
sl_status_t platform_file_remove(const char *path); /* only for SL-owned temp files; capability-gated */
sl_status_t platform_file_rename(const char *old_path, const char *new_path); /* capability-gated */
```

### 6.4 Semantics and error handling

- **Partial reads/writes:** allowed; caller must check `out_read/out_written`. EOF is
  `SL_OK` with `out_read < len`.
- **Seek/read-at:** at least one of `seek/tell` or `read_at` is required for bounded CR2
  parsing. Platform advertises `SL_CAP_FILE_SEEK` / `SL_CAP_FILE_READ_AT`.
- **Path scope:** platform may restrict paths to an SL-owned directory/prefix. Paths outside
  scope return `SL_ERR_INVALID_ARG` or `SL_ERR_UNSUPPORTED`. Engine must never overwrite
  Canon files.
- **No hidden buffering assumptions:** callers may request fsync; platform returns
  `SL_ERR_UNSUPPORTED` if not possible.
- **Thread/context safety:** unless explicitly documented, file handles are not thread-safe.
  Updater guest callbacks must not perform blocking file I/O unless the platform proves it safe.
- **Close ownership (v0.2.x, SL-031):** close releases the handle on `SL_OK`, or when the
  platform reports it already gone (`SL_ERR_NOT_FOUND`/`SL_ERR_INVALID_ARG`). Any other failure
  leaves the handle owned by the caller so it can be retried; a leak is bounded and visible,
  whereas a double close of a reused platform fd could release another caller's handle.
- **Exclusive output (v0.2.x, SL-029):** `SL_FILE_CREATE_EXCL` must be atomic in the platform.
  A platform without an atomic create-if-absent leaves `SL_CAP_FILE_CREATE_EXCL` clear; callers
  must refuse to create an output rather than emulate it with exists+create/truncate.
- **Untrusted results (v0.2.x, SL-027):** `SL_ERR_UNTRUSTED` means the operation completed but
  its result cannot be trusted (for example a write whose exclusion from a concurrent writer
  was lost). The handle is spent; the caller must discard the output.
- **Capability split (v0.2.x, SL-030):** namespace confinement, capture arbitration, atomic
  create and durability are separate storage bits. `SL_STORAGE_WRITE_SAFE` is a legacy
  conjunction of namespace confinement and capture arbitration; it is not a durability claim.
- **Error reporting:** all failures return negative `sl_status_t`; platform also logs via
  `platform_log`/`platform_report_error` with a stable error code.

### 6.5 Measurable acceptance criteria

- Host test double implements the same error semantics, including partial read, EOF,
  invalid fd, seek past EOF behavior (defined by contract), and read-only/write-failure injection.
- CR2 metadata parse and chunked raw decode can operate using `read_at` or `seek+read`
  without reading the full compressed raw segment into RAM.
- Negative tests: missing file, permission denied/read-only, short read, IO error mid-read,
  invalid seek, rename unsupported, and updater-context storage unavailable all produce
  deterministic errors.

## 7. CF configuration persistence and interrupted-save handling

### 7.1 Constraint

CF configuration persistence is **Proposed (v0.2)**. It depends on file capabilities that
are **Unverified (camera)** in updater context and may be unavailable. No NVRAM/bootflag
writes. No Canon file overwrites.

### 7.2 Config data model (proposed)

```c
#define SL_CONFIG_MAGIC   0x534C4346u /* 'SLCF' */
#define SL_CONFIG_VERSION 1u

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t checksum;        /* CRC32 of bytes after checksum field */

    uint8_t  profile_name[32];/* NUL-terminated preferred; fallback to index */
    int32_t  profile_index;
    int32_t  me_mode;
    int32_t  me_frames;
    int32_t  extended_iso_stops;
    int32_t  nr_strength_q16;
    int32_t  raw_preserve;
    int32_t  output_quality;
    int32_t  show_histogram;
    int32_t  downscale_mode;
    uint32_t reserved[8];
} SlConfig;
```

The reviewed engine currently has in-memory simulator state (`sl_simulator_t`) and
text `.film` profile loading (`sl_profile_parse/load_file`) but **no `sl_config` load/save
implementation** (`[SRC]`, engine grep; `INTEGRATION.md`).

### 7.3 Save protocol (proposed)

Writes must tolerate power loss/interruption:

1. Serialize config to a bounded buffer and compute checksum.
2. Write to temp file in SL-owned path, e.g. `A:/SL/CONFIG.TMP`.
3. `platform_file_sync` temp file if supported; if unsupported, record degraded durability.
4. Write a small commit record or use atomic rename to final path, e.g. `A:/SL/CONFIG.BIN`,
   only if `SL_STORAGE_ATOMIC_RENAME` is advertised.
5. If atomic rename is unavailable, use dual-slot versioned files (`CONFIG.A`, `CONFIG.B`)
   with sequence number and checksum; load highest valid sequence.

### 7.4 Load protocol (proposed)

- Validate magic, version, size, checksum, and value ranges.
- On any validation failure, fall back to compiled-in defaults and log `SL_ERR_CORRUPT`.
- Unknown newer minor fields are ignored if size/version rules allow; unknown major version
  falls back to defaults.
- Missing file is not an error; defaults are used.

### 7.5 Measurable acceptance criteria

- Fault-injection tests: crash/power-loss simulated before temp write complete, after temp
  write before sync, after sync before rename/commit, after commit. Result is either old
  valid config or new valid config, never corrupted active config.
- Invalid magic/version/checksum/range returns defaults; no partial apply.
- Config writes never target Canon-owned paths and never write NVRAM/bootflag.
- If storage capability flags are absent, `sl_config_save/load` returns `SL_ERR_UNSUPPORTED`
  or "defaults only" as documented, without attempting file I/O.

## 8. Display formats and rendering interfaces

### 8.1 Current state

v0.1 defines `Frame.format` as `0=YUV422,1=RGB` and `platform_display_present(const Frame*)`.
The photography engine preview renderer produces RGB24 `sl_image` buffers (`[SRC]`,
`preview.h`, `image.h`). Camera native LCD format is **Unverified (camera)** for this contract.

### 8.2 Proposed display interface (v0.2)

```c
typedef enum {
    SL_PIXEL_FMT_RGB888 = 1,
    SL_PIXEL_FMT_YUV422 = 2, /* packed; byte order negotiated via capability/detail */
    SL_PIXEL_FMT_NATIVE_LCD = 0x8000
} SlPixelFormat;

typedef struct {
    void  *pixels;
    int32_t width;
    int32_t height;
    int32_t stride_bytes;
    SlPixelFormat format;
} SlFrame;

sl_status_t platform_display_init(void);
sl_status_t platform_display_get_format(SlPixelFormat *out_fmt, int32_t *out_w, int32_t *out_h);
sl_status_t platform_display_present(const SlFrame *f); /* full frame */
sl_status_t platform_display_present_rect(const SlFrame *f, int x, int y, int w, int h); /* optional */
int32_t     platform_display_width(void);
int32_t     platform_display_height(void);
```

### 8.3 Rendering rules

- Platform advertises supported present formats. Engine converts only to advertised formats.
- If `SL_PIXEL_FMT_NATIVE_LCD` is used, platform must provide a documented blit/packing
  contract before camera use; opaque formats are not guessable.
- Present must not write outside the confirmed framebuffer/target bounds.
- Preview target is 320x240 unless capability reports otherwise.
- Engine preview pipeline remains portable: `sl_preview_render` produces an `sl_image`
  (RGB24) or a platform-adapted buffer; a thin display adapter handles conversion/present.

### 8.4 Measurable acceptance criteria

- Host double validates format, dimensions, stride, and bounds; negative tests reject
  unsupported format, null pixels, oversized rect, and stride underflow.
- Camera adapter test proves no out-of-bounds writes by buffer canary or emulator tracing
  before any `[EXEC]` display claim.
- Pixel format conversion has golden-image tests for supported formats (`[HOST]`).

## 9. Logical input events and physical control mappings

### 9.1 Logical events

The logical input set remains the platform contract surface:

```c
typedef enum {
    SL_INPUT_NONE = 0,
    SL_INPUT_UP,
    SL_INPUT_DOWN,
    SL_INPUT_LEFT,
    SL_INPUT_RIGHT,
    SL_INPUT_SET,
    SL_INPUT_MENU,
    SL_INPUT_INFO,
    SL_INPUT_PLAY,
    SL_INPUT_DELETE,
    SL_INPUT_SHUTTER_HALF,
    SL_INPUT_SHUTTER_FULL
} SlInputEvent;

SlInputEvent platform_poll_input(void);
sl_status_t  platform_poll_input_event(SlInputEvent *out, uint32_t *out_timestamp_ms); /* proposed */
```

`platform_poll_input_event` is proposed to allow timestamped/debounced queues; `platform_poll_input`
remains for v0.1 compatibility.

### 9.2 EOS 30D physical control mapping

Per `AGENTS.md` and camera constraints:

- **Physical controls only:** rear Quick Control Dial, SET, MENU, top Main Dial, and existing
  buttons.
- **UP/DOWN are logical navigation events**, not physical buttons. The platform input layer
  maps physical controls to logical events; engine/UI consumes logical events only.
- Any mapping must be documented and tested on hardware before `[FEAT]` input claims.

Proposed default mapping (unverified until hardware-confirmed):

| Physical control | Logical event(s) | Status |
|---|---|---|
| Rear Quick Control Dial clockwise | `SL_INPUT_DOWN` or `SL_INPUT_RIGHT` (context-defined) | **Unverified (camera)** mapping; must be configurable/documented |
| Rear Quick Control Dial counter-clockwise | `SL_INPUT_UP` or `SL_INPUT_LEFT` | **Unverified (camera)** |
| SET | `SL_INPUT_SET` | **[RE]/hosted experiments** suggest usable; camera mapping still needs contract-level confirmation |
| MENU | `SL_INPUT_MENU` | **[RE]/hosted experiments** suggest usable; confirm in final adapter |
| Top Main Dial | context-specific increment/decrement | **Unverified (camera)** |
| INFO/JUMP/PLAY/DELETE | corresponding logical events if available | **Unverified (camera)** |

### 9.3 Input behavior rules

- Polling is non-blocking unless a blocking variant is explicitly added.
- Platform reports capability for available physical mappings; unavailable controls never emit
  spurious events.
- Long-press/repeat is platform policy but must be deterministic and documented.
- Input events must not be synthesized from simulated sensor data.

### 9.4 Measurable acceptance criteria

- Host test double injects deterministic event queues; simulator/menu state tests cover all
  logical events.
- Hardware mapping table is verified by photographed/recorded button-to-event traces before
  `[EXEC]/[FEAT]`.
- Negative test: unmapped/unsupported physical control produces `SL_INPUT_NONE`, not random
  navigation.

## 10. Portable photography pipeline integration

### 10.1 Current engine surfaces (inspected, `[SRC]`)

| Component | Status | Key interfaces | Notes |
|---|---|---|---|
| Platform contract header | **Implemented (host/contract)** | `platform.h` v0.1 signatures | Identical shape to docs v0.1. |
| Host platform double | **Implemented (host)** | `platform_host.c` | File ops via stdio; no seek/tell/size; `frame_available==0`; `capture_raw` fails. |
| Image buffer | **Implemented (host)** | `sl_image_new/free/read_ppm/write_ppm` | RGB24; PPM host-only. |
| Simulator/menu state | **Implemented (host)** | `sl_simulator_t`, `sl_sim_handle_input`, getters/setters, `sl_sim_render_status` | Logical-event driven; no camera GUI toolkit. |
| Preview renderer | **Implemented (host)** | `sl_preview_render`, downscale/composite/film/overlay helpers | 320x240 target, RGB24 output. |
| CR2 metadata/LJ92/raw decode | **Implemented (host)** | `sl_cr2_parse_metadata`, `sl_cr2_decode_raw_stream/tiled`, `sl_cr2_decode_raw` | Streaming/tiled exists; current implementation reads full compressed raw segment into RAM. |
| RAW development | **Implemented (host)** | `sl_raw_develop_file/stream`, `sl_raw_peak_memory` | Stream emits RGB rows; peak reporting undercounts active buffers per `PHOTO_MEMORY.md`. |
| JPEG encoder | **Implemented (host)** | `sl_jpeg_begin/rows/end`, `sl_raw_develop_to_jpeg*` | Bounded band buffer; streaming row input. |
| Film/profile I/O | **Implemented (host)** | `sl_profile_parse`, `sl_profile_load_file` | Text `.film`; unknown keys ignored. |
| Config persistence | **Proposed (v0.2)** | `sl_config_load/save/apply` | No implementation found in engine. |
| Camera display/input adapter | **Proposed (v0.2)** | `sl_menu_ui_*`, `sl_display_adapter_*` | No implementation found in engine. |

### 10.2 Integration pipeline (target)

```text
[CF/host file] --read_at/seek--> [CR2 metadata]
      |                               |
      |                         [bounded LJ92 window]
      |                               |
      +--> [tiled/raw rows] --> [RAW dev tile/row] --> [RGB rows]
                                                          |
                                                +---------+---------+
                                                |                   |
                                          [JPEG encoder]      [Preview downscale]
                                                |                   |
                                          [CF temp file]      [Display adapter]
                                                |                   |
                                          [atomic commit]     [platform_display_present]
```

### 10.3 Required integration contracts

#### A. Streaming RAW-to-JPEG (camera target)

```c
typedef struct {
    SlArena *arena;
    int tile_h;
    int quality;
    const char *raw_path;
    const char *jpeg_tmp_path;
    const char *jpeg_final_path;
} SlRawToJpegJob;

sl_status_t sl_raw_to_jpeg_streaming(const SlRawToJpegJob *job, SlPeakMemory *out_peak);
```

Proposed constraints:

- No full compressed raw segment buffer unless platform guarantees it inside budget.
- No full RGB24 output image.
- Single tile buffer owner; no redundant decode/dev tile copies.
- Per-row RGB scratch reused from arena.
- Peak memory reported as component breakdown.

#### B. Preview adapter

```c
sl_status_t sl_preview_adapter_present(sl_image *rgb_preview,
                                       const SlCapabilitySet *caps);
```

- Converts RGB24 preview to an advertised display format.
- Uses platform-provided buffer or engine arena.
- Fails cleanly when format unsupported.

#### C. Config/profile storage

```c
sl_status_t sl_config_defaults(SlConfig *c);
sl_status_t sl_config_load(SlConfig *c, const SlCapabilitySet *caps);
sl_status_t sl_config_save(const SlConfig *c, const SlCapabilitySet *caps);
sl_status_t sl_config_apply(const SlConfig *c, sl_simulator_t *sim, sl_preview_opts_t *opts);
```

- Must check `SL_CAP_FILE_READ/WRITE` and storage flags before file I/O.
- In updater context without proven storage, load returns defaults, save returns
  `SL_ERR_UNSUPPORTED`.

### 10.4 Measurable acceptance criteria

- Host integration test: deterministic CR2 fixture -> preview RGB24 + JPEG output; golden
  hashes/SSIM threshold as defined by test fixtures.
- Bounded-memory test: 3504x2336 fixture development reports component peak <= configured
  budget; over-budget allocation fails with `SL_ERR_NOMEM` (negative control).
- Streaming correctness: row-stream output matches tiled/full reference within defined numeric
  tolerance.
- No-camera-filesystem test: with storage caps clear, config save/load does not call file I/O
  and returns documented status.

## 11. Proposed interface summary

| Interface | Status | Notes |
|---|---|---|
| `platform_contract_version` | Proposed (v0.2) | Version negotiation. |
| `platform_get_capabilities` v0.2 struct | Proposed (v0.2) | Extends v0.1; struct-size/versioned. |
| `platform_acquire/release/frame_available` | Implemented (contract v0.1) | Camera unavailable until proven. |
| `platform_capture_raw` | Implemented (contract v0.1) | Camera unavailable. |
| `platform_display_*` RGB/YUV present | Implemented (contract v0.1) | Format details unverified on camera. |
| `platform_display_get_format/present_rect` | Proposed (v0.2) | Capability/partial update. |
| `platform_poll_input` | Implemented (contract v0.1), host implemented | Logical events only. |
| `platform_poll_input_event` | Proposed (v0.2) | Timestamped queue option. |
| `platform_file_*` open/read/write/close/exists | Implemented (contract v0.1), host implemented | No seek/size; updater context unavailable. |
| `platform_file_seek/tell/size/read_at/sync/remove/rename` | Proposed (v0.2) | Required for bounded CR2/config safety. |
| `platform_malloc/free/free_ram` | Implemented (contract v0.1), host implemented | Camera allocator unverified. |
| `platform_arena_*` | Proposed (v0.2) | Explicit ownership/bounded budgets. |
| `platform_msleep/ticks_ms` | Implemented (contract v0.1), host implemented | - |
| `platform_get_exposure` | Implemented (contract v0.1), host implemented | Camera source unverified. |
| `platform_log/report_error` | Implemented (contract v0.1), host implemented | - |
| `sl_config_*` | Proposed (v0.2) | No engine implementation found. |
| `sl_menu_ui_*` / display adapter | Proposed (v0.2) | No engine implementation found. |
| `sl_raw_to_jpeg_streaming` bounded job API | Proposed (v0.2) | Wraps existing stream pieces with budget/ownership. |

## 12. Consolidated measurable acceptance criteria

| Area | Acceptance criteria | Evidence level required |
|---|---|---|
| Capability reporting | All unavailable features reported as unavailable; no simulated sensor data on camera; host simulations labeled `SIMULATED`. | `[HOST]` tests; `[EXEC]` for camera claims. |
| Memory | Peak formulas published; measured peak includes all active buffers; no per-row malloc in camera hot path; no claim that 64 KB/1.38 MB is SL-available RAM without measurement. | `[HOST]` instrumentation; `[EXEC]` before camera RAM claim. |
| File I/O | Deterministic error codes; partial read/write handled; seek/read-at capability-gated; no updater-context FS assumption. | `[HOST]` fault injection; `[RE]/[EXEC]` before camera FS claim. |
| Config persistence | Atomic/dual-slot power-loss safety; checksum/range validation; defaults on corruption; no Canon/NVRAM/bootflag writes. | `[HOST]` fault injection; `[EXEC]` only after storage proven. |
| Display | Only advertised formats presented; bounds checked; RGB conversion golden-tested. | `[HOST]` + emulator/canary; `[EXEC]` on camera. |
| Input | Logical events only; physical mapping documented; UP/DOWN not physical buttons. | `[HOST]` deterministic queue tests; `[EXEC]` mapping trace. |
| Pipeline | Bounded RAW->JPEG streaming path fits guaranteed budget; output correctness vs reference; storage-disabled behavior clean. | `[HOST]` golden + budget tests; `[PHOTO]/[FEAT]` only with hardware evidence. |

## 13. Open decisions and verification gates

1. **File access shape:** choose `seek/tell/size` vs `read_at` vs both; require at least
   `read_at` for bounded CR2 access.
2. **Updater storage proof:** done as `[RE]` (`docs/CF_READONLY_ACCESS.md`,
   `tools/cf_readonly_check.py`): no mounted filesystem in the updater. Open: a storage-capable
   SL context (blockers B1, B2, B4 there).
3. **Camera RAM guarantee:** replace the 64 KB TBD target with a measured, context-specific,
   reproducible budget before camera RAW/JPEG claims.
4. **Display native format:** confirm EOS 30D LCD present format/stride/addressing through a
   dedicated, bounded, reversible test.
5. **Input mapping:** confirm physical-to-logical mapping table on hardware; document dial
   direction and long-press behavior.
6. **CR2 input windowing:** implement chunked/raw-segment windowing; current full-segment
   read is a camera-memory blocker per `PHOTO_MEMORY.md`.
7. **Peak-memory accounting:** fix `sl_raw_peak_memory` to report real active peak before
   using it as a gate.

## 14. Non-goals / prohibitions

- Do not assume updater-context filesystem access exists.
- Do not treat previous speculative memory budgets as verified available camera RAM.
- Do not claim camera compatibility from host/emulator success.
- Do not add bootflag, NVRAM, or Canon file writes as part of this contract.
- Do not silently simulate Live View, storage, or memory. Unavailable means unavailable.
