/* sl_scratch.h — storage-backed tile cache for the portable photography engine.
 *
 * EXPERIMENTAL. Host-only, portable C99. This is NOT operating-system swap and
 * it never touches camera storage: all persistence goes through the abstract
 * `sl_store` callbacks supplied by the caller (a host directory in the tests,
 * a simulated device in the benchmarks). Nothing here is part of the frozen
 * v0.1.0-alpha release.
 *
 * A cache owns a fixed RAM window of full-size tile frames and a bounded set of
 * scratch files. Tiles spill to storage and return on demand; a tile modified
 * while resident stays dirty until its frame is evicted or the cache is
 * flushed. The cache is transient: opening it trims its own previous scratch
 * files. Durable job state lives in sl_journal.h instead.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SCRATCH_H
#define SL_SCRATCH_H

#include <stdint.h>
#include <stddef.h>

#define SL_SCRATCH_MAX_FILES 8
#define SL_SCRATCH_NAME_MAX  64
/* One output layer plus the .SLN container maximum of 64 exposures. */
#define SL_SCRATCH_MAX_LAYERS 65

/* All status codes are <= 0, so `if (st) ...` is always an error. */
enum {
    SL_SCR_OK        =  0,
    SL_SCR_EINVAL    = -1,   /* bad argument or configuration */
    SL_SCR_EIO       = -2,   /* storage reported an I/O failure */
    SL_SCR_ENOSPC    = -3,   /* storage is full */
    SL_SCR_ENOENT    = -4,   /* tile/file does not exist */
    SL_SCR_ECANCEL   = -5,   /* caller cancelled the operation */
    SL_SCR_EBUSY     = -6,   /* all bounded scratch slots are occupied */
    SL_SCR_ECORRUPT  = -7    /* journal or stored record failed its checks */
};

const char *sl_scratch_status_name(int st);

/* ------------------------------------------------------------------ storage */
/* A flat, named byte store. Names are single path components ("a.til"); the
 * store chooses the directory and rejects path separators. Offsets are
 * absolute. Callbacks return SL_SCR_OK or a negative status. `capacity_bytes` is
 * 0 when the store does not report one. `list` is optional (needed only for
 * crash cleanup): it returns 1 and fills `name` for entry `index`, 0 at the
 * end, or a negative status.
 */
typedef struct sl_store sl_store;
struct sl_store {
    void *ctx;
    int (*read)(void *ctx, const char *name, uint64_t off, void *buf, size_t len);
    int (*write)(void *ctx, const char *name, uint64_t off, const void *buf, size_t len);
    int (*truncate)(void *ctx, const char *name, uint64_t size);
    int (*remove_file)(void *ctx, const char *name);
    int (*file_size)(void *ctx, const char *name, uint64_t *size);
    int (*list)(void *ctx, int index, char *name, size_t cap);
    uint64_t capacity_bytes;
};

/* --------------------------------------------------------------------- cache */
typedef struct {
    int image_w, image_h;     /* pixels */
    int tile_w, tile_h;       /* pixels; edge tiles are zero-padded to full size */
    int channels;             /* 1..4, normally 3 (RGB) */
    int layers;               /* 1..SL_SCRATCH_MAX_LAYERS aligned layers; 0 means 1.
                               * Layer 0 is the job output layer. */
    size_t ram_budget_bytes;  /* metadata + tile frames; at least two frames */
    int max_files;            /* bounded scratch files, 1..SL_SCRATCH_MAX_FILES */
    uint64_t max_file_bytes;  /* hard cap per scratch file (>= one tile) */
    int prefetch_depth;       /* advisory lookahead used by ..._prefetch_next */
    unsigned instance_id;     /* namespaces this cache's temp files */
} sl_scratch_cfg;

enum { SL_TILE_READ = 0, SL_TILE_WRITE = 1 };

typedef struct {
    uint64_t bytes_read, bytes_written;
    uint64_t read_ops, write_ops;
    uint64_t seq_reads, seq_writes;      /* contiguous runs from the previous op */
    uint64_t load_hits, load_misses;
    uint64_t evictions_clean, evictions_dirty;
    uint64_t prefetch_issued, prefetch_used;
    uint64_t flush_calls, flush_errors;
    uint64_t enospc_errors, busy_errors;
    int resident_frames, pinned_tiles, live_tiles;
    int frames, slots, files_used;
    size_t tile_bytes, ram_bytes;
} sl_scratch_stats;

typedef struct sl_scratch sl_scratch;

/* Validate cfg, allocate the RAM window, and trim this instance's stale
 * scratch files. The store must provide the five mandatory callbacks. Requires
 * ram_budget_bytes to hold the metadata and at least two tile frames (one for a
 * single-tile image). Tile indices are layer-major: use sl_scratch_index().
 */
int  sl_scratch_open(sl_store *store, const sl_scratch_cfg *cfg, sl_scratch **out);

/* Free RAM. With cleanup_files != 0 also remove this cache's scratch files.
 * Dirty tiles are not written on close: the cache is transient. */
void sl_scratch_close(sl_scratch *c, int cleanup_files);

/* Pin a tile for the caller. READ requires a resident or stored tile (SL_SCR_ENOENT
 * otherwise). WRITE creates a zeroed tile when absent, or loads the stored tile
 * so it can be updated in place, and marks it dirty. Pair every success with
 * one sl_scratch_release(). No pointer stays valid across a release that leaves
 * the tile unpinned and a later cache call.
 */
int  sl_scratch_tile(sl_scratch *c, int tile_index, int mode, uint8_t **pixels);
int  sl_scratch_release(sl_scratch *c, int tile_index);

/* Write every dirty tile to its scratch slot (forward allocation order). */
int  sl_scratch_flush(sl_scratch *c);

/* Best-effort read-ahead of one stored tile into an evictable frame. Returns
 * SL_SCR_OK when issued or skipped because the tile is already resident or absent. */
int  sl_scratch_prefetch(sl_scratch *c, int tile_index);

/* Prefetch up to cfg.prefetch_depth tiles starting at `from` (ascending, so the
 * storage reads stay in one direction). *issued receives the count. */
int  sl_scratch_prefetch_next(sl_scratch *c, int from, int *issued);

/* Forget a tile and free its slot for reuse. A dirty tile is dropped, not
 * written: callers drop tiles only after consuming them. Fails SL_SCR_EBUSY while
 * the tile is pinned. */
int  sl_scratch_drop(sl_scratch *c, int tile_index);

void sl_scratch_get_stats(const sl_scratch *c, sl_scratch_stats *out);

int sl_scratch_tiles_x(const sl_scratch *c);
int sl_scratch_tiles_y(const sl_scratch *c);
int sl_scratch_tile_count(const sl_scratch *c);   /* one layer (job outputs) */
int sl_scratch_total_tiles(const sl_scratch *c);  /* layers * tile_count */
int sl_scratch_layer_count(const sl_scratch *c);
/* Flat index for (layer, tx, ty), or -1 when out of range. */
int sl_scratch_index(const sl_scratch *c, int layer, int tx, int ty);
int sl_scratch_instance(const sl_scratch *c);
int sl_scratch_prefetch_depth(const sl_scratch *c);
size_t sl_scratch_tile_bytes(const sl_scratch *c);
int sl_scratch_image_w(const sl_scratch *c);
int sl_scratch_image_h(const sl_scratch *c);

/* Remove every "slc<instance>_*" and "slj<instance>_*" file through `store`.
 * Used after an interrupted run; other names and other instances are kept. */
int sl_scratch_cleanup(sl_store *store, unsigned instance_id);

/* CRC-32 (reflected, polynomial 0xEDB88320), used for tile records. */
uint32_t sl_crc32(const void *data, size_t len);

#endif /* SL_SCRATCH_H */
