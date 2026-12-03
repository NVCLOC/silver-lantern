/* sl_contract.h -- Platform Contract v0.2 (docs/handover/PLATFORM_CONTRACT_V2.md) as the
 * function table the portable runtime (sl_runtime.h) is linked against.
 *
 * Names and values follow the v0.2 proposal. A platform is a table of function pointers
 * plus an opaque ctx, so a camera adapter and the simulated platform (sl_simpf.h) are
 * interchangeable and the simulator can inject faults. Only the services the runtime
 * uses are in the table; frame acquisition, RAW capture, seek/tell/size, rename and exposure
 * info are not used yet and are left out rather than stubbed.
 *
 * Arena bookkeeping (sl_arena_alloc/reset) is portable code in sl_runtime.c; the platform
 * only grants and reclaims arena memory, which is where the RAM budget is enforced.
 *
 * Status: [SRC][HOST]. No camera implementation of this table exists.
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CONTRACT_H
#define SL_CONTRACT_H

#include <stddef.h>
#include <stdint.h>

#define SL_CONTRACT_MAJOR 0
#define SL_CONTRACT_MINOR 2

typedef struct { uint16_t major, minor; } sl_contract_version_t;

/* v0.2 S6.3 status codes. */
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
    /* A completed operation whose result cannot be trusted: the arbiter closed a write handle
     * whose bytes may have interleaved with a concurrent writer (SL-027). The handle is spent. */
    SL_ERR_UNTRUSTED   = -12
};

/* v0.2 S4.2 capability flags. Unknown or absent means unavailable. */
#define SL_CAP_DISPLAY       0x0001u
#define SL_CAP_INPUT         0x0002u
#define SL_CAP_TIMING        0x0004u
#define SL_CAP_LOGGING       0x0008u
#define SL_CAP_FILE_READ     0x0010u
#define SL_CAP_FILE_WRITE    0x0020u
#define SL_CAP_FILE_SEEK     0x0040u
#define SL_CAP_FILE_READ_AT  0x0080u
#define SL_CAP_FILE_SYNC     0x0100u
#define SL_CAP_FRAME_ACQUIRE 0x0200u
#define SL_CAP_RAW_CAPTURE   0x0400u
#define SL_CAP_EXPOSURE_INFO 0x0800u
/* Additive, capability-gated extension of v0.2 (SL-029): create-if-absent is atomic in the
 * platform's file service. A platform without it reports the bit clear and the runtime refuses
 * to create an output rather than checking existence and then truncating a winner's file. */
#define SL_CAP_FILE_CREATE_EXCL 0x1000u

#define SL_STORAGE_UPDATER_CONTEXT 0x0001u
#define SL_STORAGE_FS_MOUNTED      0x0002u
#define SL_STORAGE_FIO_AVAILABLE   0x0004u
/* Names are confined to the SL root: no traversal, no drive or directory syntax (SL-030). */
#define SL_STORAGE_NAMESPACE_SAFE     0x0020u
/* SL quiesces its own file calls on a capture signal. Modelled, not an interlock with Canon. */
#define SL_STORAGE_CAPTURE_ARBITRATED 0x0040u
/* Create-if-absent is atomic in the service (needs SL_CAP_FILE_CREATE_EXCL). */
#define SL_STORAGE_EXCLUSIVE_CREATE   0x0080u
/* A sync call reaches the media; clear when the interface has no sync (unproven durability). */
#define SL_STORAGE_DURABLE_SYNC       0x0100u
#define SL_STORAGE_ATOMIC_RENAME      0x0010u
/* Legacy composite (SL-030): "proven safe to write" used to hide namespace protection,
 * concurrency arbitration and durability in one bit. Kept as the conjunction of the two
 * properties the old bit actually stood for; durability was never part of it. */
#define SL_STORAGE_WRITE_SAFE (SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED)

#define SL_FMT_RGB888     0x0001u
#define SL_FMT_YUV422     0x0002u
#define SL_FMT_UYVY       0x0004u
#define SL_FMT_NATIVE_LCD 0x8000u

#define SL_ALLOC_NONE            0
#define SL_ALLOC_STATIC_ARENA    1
#define SL_ALLOC_PLATFORM_MALLOC 2

/* v0.2 S9.1 logical input events. UP/DOWN are logical: on the EOS 30D they come from the
 * Quick Control Dial, never from a physical UP/DOWN button. */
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

typedef struct {
    uint32_t struct_size;            /* caller sets sizeof(SlCapabilitySet) */
    uint32_t flags;                  /* SL_CAP_* */
    int display_width, display_height;
    uint32_t display_formats;        /* SL_FMT_* confirmed formats only */
    int display_can_present_partial;
    int has_live_view;               /* 0 until proven on hardware */
    int has_full_field_preview;
    int max_preview_fps;
    int raw_width, raw_height;
    int has_cf;
    uint32_t storage_flags;          /* SL_STORAGE_* */
    size_t max_path_bytes;           /* including NUL; 0 if no file API */
    size_t ram_budget_bytes;         /* guaranteed for SL arenas; 0 = unknown */
    size_t ram_budget_largest_block;
    int allocator_mode;              /* SL_ALLOC_* */
    uint32_t input_flags;            /* bit (1u << SlInputEvent) set = event can be emitted */
    int tick_ms_resolution;
} SlCapabilitySet;

typedef enum { SL_PIXEL_FMT_RGB888 = 1, SL_PIXEL_FMT_YUV422 = 2, SL_PIXEL_FMT_NATIVE_LCD = 0x8000 } SlPixelFormat;

typedef struct {
    void *pixels;
    int32_t width, height, stride_bytes;
    SlPixelFormat format;
} SlFrame;

typedef enum {
    SL_ALLOC_CLASS_STATIC = 0, SL_ALLOC_CLASS_ARENA = 1,
    SL_ALLOC_CLASS_SCRATCH = 2, SL_ALLOC_CLASS_DMA = 3
} SlAllocClass;

typedef struct {
    void  *base;
    size_t size, used, high_water;
    SlAllocClass cls;
} SlArena;

typedef int32_t sl_file_t;           /* < 0 = invalid / error status */
/* SL_FILE_WRITE creates or truncates (used for the alternate configuration slot).
 * SL_FILE_CREATE_EXCL creates only if absent and is refused when the platform has no
 * exclusive-create service (SL_CAP_FILE_CREATE_EXCL clear), never emulated by exists+create. */
typedef enum { SL_FILE_READ = 0, SL_FILE_WRITE = 1, SL_FILE_APPEND = 2, SL_FILE_RDWR = 3,
               SL_FILE_CREATE_EXCL = 4 } SlFileMode;

/* A platform. Every pointer is required; a service the platform lacks is reported through
 * the capability set and its functions return SL_ERR_UNSUPPORTED. */
typedef struct {
    void *ctx;
    sl_contract_version_t (*contract_version)(void *ctx);
    void (*get_capabilities)(void *ctx, SlCapabilitySet *out);

    /* Memory: the platform grants at most ram_budget_bytes across all live arenas. */
    sl_status_t (*arena_init)(void *ctx, SlArena *a, size_t bytes, SlAllocClass cls);
    void (*arena_release)(void *ctx, SlArena *a);

    /* Display: copy a w x h rect of f to (x, y). Bounds/format/stride are validated. */
    sl_status_t (*display_present_rect)(void *ctx, const SlFrame *f, int x, int y, int w, int h);

    /* Input: non-blocking; SL_OK with SL_INPUT_NONE when nothing is pending. */
    sl_status_t (*poll_input_event)(void *ctx, SlInputEvent *out, uint32_t *out_timestamp_ms);

    /* Storage: names are SL-owned and platform-scoped (S6.4); EOF is SL_OK with *out_read 0. */
    sl_file_t   (*file_open)(void *ctx, const char *path, SlFileMode mode);
    sl_status_t (*file_close)(void *ctx, sl_file_t fd);
    sl_status_t (*file_read)(void *ctx, sl_file_t fd, void *buf, size_t len, size_t *out_read);
    sl_status_t (*file_write)(void *ctx, sl_file_t fd, const void *buf, size_t len, size_t *out_written);
    /* Positional read (SL_CAP_FILE_READ_AT, v0.2 S6): bounded CR2 parsing needs random access.
     * Reading at or past EOF is SL_OK with *out_read 0. */
    sl_status_t (*file_read_at)(void *ctx, sl_file_t fd, uint64_t offset, void *buf, size_t len, size_t *out_read);
    /* The runtime syncs a job output only after the encoder completed, right before closing it:
     * a platform may treat that sync as the output's commit. SL_ERR_BUSY there is retried;
     * SL_ERR_UNSUPPORTED (no sync service) leaves the job successful. */
    sl_status_t (*file_sync)(void *ctx, sl_file_t fd);
    sl_status_t (*file_exists)(void *ctx, const char *path);
    sl_status_t (*file_remove)(void *ctx, const char *path);

    void (*log)(void *ctx, const char *msg);
} sl_platform_t;

#endif /* SL_CONTRACT_H */
