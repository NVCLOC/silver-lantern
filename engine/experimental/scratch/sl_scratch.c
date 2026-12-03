/* sl_scratch.c — see sl_scratch.h. GPLv2. Part of Silver Lantern. */
#include "sl_scratch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *data;
    int tile;        /* -1 when the frame is free */
    int pinned;
    int dirty;
    int prefetch;    /* filled by read-ahead, not yet used */
    uint64_t use;    /* LRU stamp */
} sl_frame;

typedef struct {
    int slot;        /* -1 when the tile has no scratch slot */
    int frame;       /* -1 when not resident */
    int dirty;       /* frame content differs from the stored tile */
} sl_tile;

struct sl_scratch {
    sl_store *store;
    sl_scratch_cfg cfg;
    int tiles_x, tiles_y, n_tiles;   /* one layer */
    int total_tiles;                 /* layers * n_tiles */
    size_t tile_bytes;
    int slots_n, slots_per_file, head;
    int *slot_tile;
    int file_live[SL_SCRATCH_MAX_FILES];
    int frames_n;
    sl_frame *frames;
    sl_tile *tiles;
    char names[SL_SCRATCH_MAX_FILES][SL_SCRATCH_NAME_MAX];
    uint64_t clock;
    uint64_t bytes_read, bytes_written, read_ops, write_ops;
    uint64_t seq_reads, seq_writes;
    uint64_t load_hits, load_misses;
    uint64_t evictions_clean, evictions_dirty;
    uint64_t prefetch_issued, prefetch_used;
    uint64_t flush_calls, flush_errors;
    uint64_t enospc_errors, busy_errors;
    int live_tiles;
    size_t ram_bytes;
    int last_read_file, last_write_file;
    uint64_t last_read_end, last_write_end;
};

const char *sl_scratch_status_name(int st) {
    switch (st) {
    case SL_SCR_OK:       return "ok";
    case SL_SCR_EINVAL:   return "invalid";
    case SL_SCR_EIO:      return "io";
    case SL_SCR_ENOSPC:   return "no-space";
    case SL_SCR_ENOENT:   return "not-found";
    case SL_SCR_ECANCEL:  return "cancelled";
    case SL_SCR_EBUSY:    return "busy";
    case SL_SCR_ECORRUPT: return "corrupt";
    default:          return "unknown";
    }
}

/* ------------------------------------------------------------------- crc32 */
static uint32_t g_crc_table[256];
static int g_crc_ready;

static void crc_init(void) {
    uint32_t i, j, v;
    for (i = 0; i < 256; i++) {
        v = i;
        for (j = 0; j < 8; j++)
            v = (v & 1u) ? (0xEDB88320u ^ (v >> 1)) : (v >> 1);
        g_crc_table[i] = v;
    }
    g_crc_ready = 1;
}

uint32_t sl_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t v = 0xFFFFFFFFu;
    size_t i;
    if (!g_crc_ready) crc_init();
    for (i = 0; i < len; i++)
        v = g_crc_table[(v ^ p[i]) & 0xFFu] ^ (v >> 8);
    return v ^ 0xFFFFFFFFu;
}

/* ------------------------------------------------------------------ helpers */
static int file_of_slot(const sl_scratch *c, int slot) {
    return slot / c->slots_per_file;
}

static uint64_t offset_of_slot(const sl_scratch *c, int slot) {
    return (uint64_t)(slot % c->slots_per_file) * (uint64_t)c->tile_bytes;
}

static void count_read(sl_scratch *c, int file, uint64_t off, size_t len) {
    if (c->read_ops > 0 && file == c->last_read_file &&
        off == c->last_read_end)
        c->seq_reads++;
    c->last_read_file = file;
    c->last_read_end = off + len;
    c->read_ops++;
    c->bytes_read += len;
}

static void count_write(sl_scratch *c, int file, uint64_t off, size_t len) {
    if (c->write_ops > 0 && file == c->last_write_file &&
        off == c->last_write_end)
        c->seq_writes++;
    c->last_write_file = file;
    c->last_write_end = off + len;
    c->write_ops++;
    c->bytes_written += len;
}

static int frame_of_tile(const sl_scratch *c, int idx) {
    int fi = c->tiles[idx].frame;
    if (fi < 0 || fi >= c->frames_n) return -1;
    return fi;
}

static void account_error(sl_scratch *c, int st) {
    if (st == SL_SCR_ENOSPC) c->enospc_errors++;
    else if (st == SL_SCR_EBUSY) c->busy_errors++;
}

/* Reserve the next free slot in forward (append) order. This is the only
 * allocation order, so the scratch writes stay sequential. Returns SL_SCR_EBUSY
 * when every bounded slot holds a live tile: the caller must drop tiles it has
 * already consumed. */
static int reserve_slot(sl_scratch *c, int idx) {
    int i;
    for (i = 0; i < c->slots_n; i++) {
        int s = c->head;
        c->head = (c->head + 1) % c->slots_n;
        if (c->slot_tile[s] < 0) {
            int f = file_of_slot(c, s);
            c->slot_tile[s] = idx;
            c->tiles[idx].slot = s;
            c->file_live[f]++;
            c->live_tiles++;
            return SL_SCR_OK;
        }
    }
    c->busy_errors++;
    return SL_SCR_EBUSY;
}

/* Write one tile to its slot, assigning a forward slot if needed. A failed
 * write leaves the tile dirty so a retry rewrites the whole tile; the cache
 * files are scratch, so a torn tail is never trusted. */
static int write_tile(sl_scratch *c, int idx) {
    sl_tile *t = &c->tiles[idx];
    int st, f;
    uint64_t off;
    if (t->slot < 0) {
        st = reserve_slot(c, idx);
        if (st) return st;
    }
    f = file_of_slot(c, t->slot);
    off = offset_of_slot(c, t->slot);
    st = c->store->write(c->store->ctx, c->names[f], off,
                         c->frames[t->frame].data, c->tile_bytes);
    if (st) { account_error(c, st); return st; }
    count_write(c, f, off, c->tile_bytes);
    t->dirty = 0;
    c->frames[t->frame].dirty = 0;
    return SL_SCR_OK;
}

static int read_tile(sl_scratch *c, int idx, int fi) {
    sl_tile *t = &c->tiles[idx];
    int st, f;
    uint64_t off;
    if (t->slot < 0) return SL_SCR_ENOENT;
    f = file_of_slot(c, t->slot);
    off = offset_of_slot(c, t->slot);
    st = c->store->read(c->store->ctx, c->names[f], off,
                        c->frames[fi].data, c->tile_bytes);
    if (st) { account_error(c, st); return st; }
    count_read(c, f, off, c->tile_bytes);
    return SL_SCR_OK;
}

/* Free one unpinned frame, spilling its tile first when dirty. Dirty data is
 * never discarded by eviction; that is the invariant that makes spilling safe. */
static int evict_frame(sl_scratch *c, int *out_fi) {
    int i, victim = -1;
    for (i = 0; i < c->frames_n; i++) {
        if (c->frames[i].pinned) continue;
        if (victim < 0 || c->frames[i].use < c->frames[victim].use)
            victim = i;
    }
    if (victim < 0) { c->busy_errors++; return SL_SCR_EBUSY; }
    if (c->frames[victim].dirty) {
        int idx = c->frames[victim].tile;
        int st;
        if (idx < 0) return SL_SCR_ECORRUPT;
        st = write_tile(c, idx);
        if (st) return st;
        c->evictions_dirty++;
    } else if (c->frames[victim].tile >= 0) {
        c->evictions_clean++;
    }
    if (c->frames[victim].tile >= 0)
        c->tiles[c->frames[victim].tile].frame = -1;
    c->frames[victim].tile = -1;
    c->frames[victim].dirty = 0;
    c->frames[victim].prefetch = 0;
    c->frames[victim].pinned = 0;
    *out_fi = victim;
    return SL_SCR_OK;
}

static int make_name(const sl_scratch_cfg *cfg, int index,
                     char *out, size_t cap) {
    int n = snprintf(out, cap, "slc%08x_%d.til", cfg->instance_id, index);
    return (n > 0 && (size_t)n < cap) ? SL_SCR_OK : SL_SCR_EINVAL;
}

int sl_scratch_open(sl_store *store, const sl_scratch_cfg *cfg,
                    sl_scratch **out) {
    sl_scratch *c;
    size_t base, tile_bytes;
    uint64_t spf64;
    int i, frames, slots_per_file, slots_n, layers, st;
    int64_t budget;

    if (!out) return SL_SCR_EINVAL;
    *out = NULL;
    if (!store || !cfg || !store->read || !store->write || !store->truncate ||
        !store->remove_file || !store->file_size)
        return SL_SCR_EINVAL;
    if (cfg->image_w <= 0 || cfg->image_h <= 0 ||
        cfg->tile_w <= 0 || cfg->tile_h <= 0)
        return SL_SCR_EINVAL;
    if (cfg->channels < 1 || cfg->channels > 4) return SL_SCR_EINVAL;
    if (cfg->max_files < 1 || cfg->max_files > SL_SCRATCH_MAX_FILES)
        return SL_SCR_EINVAL;
    layers = cfg->layers > 0 ? cfg->layers : 1;
    if (layers > SL_SCRATCH_MAX_LAYERS) return SL_SCR_EINVAL;

    tile_bytes = (size_t)cfg->tile_w * (size_t)cfg->tile_h *
                 (size_t)cfg->channels;
    if (tile_bytes == 0 || tile_bytes > (size_t)(64u * 1024u * 1024u))
        return SL_SCR_EINVAL;
    if (cfg->max_file_bytes < (uint64_t)tile_bytes) return SL_SCR_EINVAL;

    c = (sl_scratch *)calloc(1, sizeof(*c));
    if (!c) return SL_SCR_EINVAL;
    c->store = store;
    c->cfg = *cfg;
    c->cfg.layers = layers;
    c->tile_bytes = tile_bytes;
    c->tiles_x = (cfg->image_w + cfg->tile_w - 1) / cfg->tile_w;
    c->tiles_y = (cfg->image_h + cfg->tile_h - 1) / cfg->tile_h;
    if (c->tiles_x <= 0 || c->tiles_y <= 0) goto invalid;
    if (c->tiles_x > 65535 || c->tiles_y > 65535) goto invalid;
    if ((int64_t)c->tiles_x * c->tiles_y > (int64_t)(1 << 20)) goto invalid;
    c->n_tiles = c->tiles_x * c->tiles_y;
    c->total_tiles = c->n_tiles * layers;
    if (c->total_tiles / c->n_tiles != layers) goto invalid;

    spf64 = cfg->max_file_bytes / (uint64_t)tile_bytes;
    if (spf64 < 1 || spf64 > (uint64_t)(1 << 20)) goto invalid;
    slots_per_file = (int)spf64;
    slots_n = cfg->max_files * slots_per_file;
    if (slots_n > c->total_tiles) slots_n = c->total_tiles;
    if (slots_n < 1) goto invalid;
    c->slots_per_file = slots_per_file;
    c->slots_n = slots_n;

    /* Metadata is fixed; the rest of the budget buys tile frames. */
    base = sizeof(*c) +
           (size_t)c->total_tiles * sizeof(sl_tile) +
           (size_t)slots_n * sizeof(int);
    budget = (int64_t)cfg->ram_budget_bytes - (int64_t)base;
    if (budget <= 0) goto invalid;
    {
        uint64_t q = (uint64_t)budget / (uint64_t)tile_bytes;
        frames = q > (uint64_t)c->total_tiles ? c->total_tiles : (int)q;
    }
    if (frames > c->total_tiles) frames = c->total_tiles;
    while (frames > 0 &&
           base + (size_t)frames * (sizeof(sl_frame) + tile_bytes) >
               cfg->ram_budget_bytes)
        frames--;
    if (frames < (c->total_tiles >= 2 ? 2 : 1)) goto invalid;
    c->frames_n = frames;
    c->ram_bytes = base + (size_t)frames * (sizeof(sl_frame) + tile_bytes);

    c->frames = (sl_frame *)calloc((size_t)frames, sizeof(sl_frame));
    c->tiles = (sl_tile *)calloc((size_t)c->total_tiles, sizeof(sl_tile));
    c->slot_tile = (int *)malloc((size_t)slots_n * sizeof(int));
    if (!c->frames || !c->tiles || !c->slot_tile) goto invalid;
    for (i = 0; i < frames; i++) {
        c->frames[i].data = (uint8_t *)malloc(tile_bytes);
        if (!c->frames[i].data) goto invalid;
        c->frames[i].tile = -1;
    }
    for (i = 0; i < slots_n; i++) c->slot_tile[i] = -1;
    for (i = 0; i < c->total_tiles; i++) {
        c->tiles[i].slot = -1;
        c->tiles[i].frame = -1;
    }

    /* Trim stale scratch from an earlier run of this instance. Job files use a
     * different prefix and are deliberately left alone for resumption. */
    for (i = 0; i < cfg->max_files; i++) {
        if (make_name(&c->cfg, i, c->names[i],
                      sizeof(c->names[i])) != SL_SCR_OK)
            goto invalid;
        st = store->truncate(store->ctx, c->names[i], 0);
        if (st) goto failed;
    }
    c->last_read_file = -1;
    c->last_write_file = -1;
    *out = c;
    return SL_SCR_OK;

invalid:
    sl_scratch_close(c, 0);
    return SL_SCR_EINVAL;
failed:
    sl_scratch_close(c, 0);
    return st;
}

void sl_scratch_close(sl_scratch *c, int cleanup_files) {
    int i;
    if (!c) return;
    if (cleanup_files) {
        for (i = 0; i < c->cfg.max_files; i++)
            if (c->names[i][0])
                c->store->remove_file(c->store->ctx, c->names[i]);
    }
    if (c->frames) {
        for (i = 0; i < c->frames_n; i++) free(c->frames[i].data);
        free(c->frames);
    }
    free(c->tiles);
    free(c->slot_tile);
    free(c);
}

int sl_scratch_tile(sl_scratch *c, int idx, int mode, uint8_t **pixels) {
    sl_tile *t;
    int fi, st;
    sl_frame *f;
    if (!c || !pixels || idx < 0 || idx >= c->total_tiles) return SL_SCR_EINVAL;
    if (mode != SL_TILE_READ && mode != SL_TILE_WRITE) return SL_SCR_EINVAL;
    t = &c->tiles[idx];
    fi = frame_of_tile(c, idx);
    if (fi >= 0) {
        f = &c->frames[fi];
        if (f->prefetch) {
            f->prefetch = 0;
            c->prefetch_used++;
        }
        f->use = ++c->clock;
        f->pinned++;
        if (mode == SL_TILE_WRITE) {
            t->dirty = 1;
            f->dirty = 1;
        }
        c->load_hits++;
        *pixels = f->data;
        return SL_SCR_OK;
    }
    if (mode == SL_TILE_READ && t->slot < 0) {
        c->load_misses++;
        return SL_SCR_ENOENT;
    }
    st = evict_frame(c, &fi);
    if (st) return st;
    f = &c->frames[fi];
    if (mode == SL_TILE_READ) {
        st = read_tile(c, idx, fi);
        if (st) return st;
    } else if (t->slot >= 0) {
        st = read_tile(c, idx, fi);
        if (st) return st;
    } else {
        memset(f->data, 0, c->tile_bytes);
    }
    f->tile = idx;
    f->pinned = 1;
    f->dirty = (mode == SL_TILE_WRITE);
    f->prefetch = 0;
    f->use = ++c->clock;
    t->frame = fi;
    if (mode == SL_TILE_WRITE) t->dirty = 1;
    c->load_misses++;
    *pixels = f->data;
    return SL_SCR_OK;
}

int sl_scratch_release(sl_scratch *c, int idx) {
    int fi;
    if (!c || idx < 0 || idx >= c->total_tiles) return SL_SCR_EINVAL;
    fi = frame_of_tile(c, idx);
    if (fi < 0) return SL_SCR_EINVAL;
    if (c->frames[fi].pinned <= 0) return SL_SCR_EINVAL;
    c->frames[fi].pinned--;
    return SL_SCR_OK;
}

int sl_scratch_flush(sl_scratch *c) {
    int i, st, first = SL_SCR_OK;
    if (!c) return SL_SCR_EINVAL;
    c->flush_calls++;
    for (i = 0; i < c->total_tiles; i++) {
        if (!c->tiles[i].dirty) continue;
        st = write_tile(c, i);
        if (st) {
            if (first == SL_SCR_OK) first = st;
        }
    }
    if (first != SL_SCR_OK) c->flush_errors++;
    return first;
}

int sl_scratch_prefetch(sl_scratch *c, int idx) {
    int fi, st;
    sl_frame *f;
    if (!c || idx < 0 || idx >= c->total_tiles) return SL_SCR_EINVAL;
    if (frame_of_tile(c, idx) >= 0) return SL_SCR_OK;
    if (c->tiles[idx].slot < 0) return SL_SCR_OK;
    st = evict_frame(c, &fi);
    if (st == SL_SCR_EBUSY) return SL_SCR_OK;   /* read-ahead is best effort */
    if (st) return st;
    st = read_tile(c, idx, fi);
    if (st) return st;
    f = &c->frames[fi];
    f->tile = idx;
    f->pinned = 0;
    f->dirty = 0;
    f->prefetch = 1;
    f->use = ++c->clock;
    c->tiles[idx].frame = fi;
    c->prefetch_issued++;
    return SL_SCR_OK;
}

int sl_scratch_prefetch_next(sl_scratch *c, int from, int *issued) {
    int i, n, before;
    if (!c) return SL_SCR_EINVAL;
    before = (int)c->prefetch_issued;
    n = c->cfg.prefetch_depth;
    if (n < 0) n = 0;
    for (i = 0; i < n; i++) {
        int idx = from + i;
        int st;
        if (idx >= c->total_tiles) break;
        st = sl_scratch_prefetch(c, idx);
        if (st) {
            if (issued) *issued = (int)c->prefetch_issued - before;
            return st;
        }
    }
    if (issued) *issued = (int)c->prefetch_issued - before;
    return SL_SCR_OK;
}

int sl_scratch_drop(sl_scratch *c, int idx) {
    sl_tile *t;
    int fi, f;
    if (!c || idx < 0 || idx >= c->total_tiles) return SL_SCR_EINVAL;
    t = &c->tiles[idx];
    fi = frame_of_tile(c, idx);
    if (fi >= 0 && c->frames[fi].pinned > 0) {
        c->busy_errors++;
        return SL_SCR_EBUSY;
    }
    if (fi >= 0) {
        c->frames[fi].tile = -1;
        c->frames[fi].dirty = 0;
        c->frames[fi].prefetch = 0;
        t->frame = -1;
    }
    if (t->slot >= 0) {
        f = file_of_slot(c, t->slot);
        if (c->file_live[f] > 0) c->file_live[f]--;
        c->slot_tile[t->slot] = -1;
        t->slot = -1;
        if (c->live_tiles > 0) c->live_tiles--;
    }
    t->dirty = 0;
    return SL_SCR_OK;
}

void sl_scratch_get_stats(const sl_scratch *c, sl_scratch_stats *out) {
    int i;
    if (!c || !out) return;
    memset(out, 0, sizeof(*out));
    out->bytes_read = c->bytes_read;
    out->bytes_written = c->bytes_written;
    out->read_ops = c->read_ops;
    out->write_ops = c->write_ops;
    out->seq_reads = c->seq_reads;
    out->seq_writes = c->seq_writes;
    out->load_hits = c->load_hits;
    out->load_misses = c->load_misses;
    out->evictions_clean = c->evictions_clean;
    out->evictions_dirty = c->evictions_dirty;
    out->prefetch_issued = c->prefetch_issued;
    out->prefetch_used = c->prefetch_used;
    out->flush_calls = c->flush_calls;
    out->flush_errors = c->flush_errors;
    out->enospc_errors = c->enospc_errors;
    out->busy_errors = c->busy_errors;
    out->live_tiles = c->live_tiles;
    out->frames = c->frames_n;
    out->slots = c->slots_n;
    out->tile_bytes = c->tile_bytes;
    out->ram_bytes = c->ram_bytes;
    for (i = 0; i < c->frames_n; i++) {
        if (c->frames[i].tile >= 0) out->resident_frames++;
        if (c->frames[i].pinned > 0) out->pinned_tiles++;
    }
    for (i = 0; i < c->cfg.max_files; i++)
        if (c->file_live[i] > 0) out->files_used++;
}

int sl_scratch_tiles_x(const sl_scratch *c) { return c ? c->tiles_x : 0; }
int sl_scratch_tiles_y(const sl_scratch *c) { return c ? c->tiles_y : 0; }
int sl_scratch_tile_count(const sl_scratch *c) { return c ? c->n_tiles : 0; }
int sl_scratch_total_tiles(const sl_scratch *c) {
    return c ? c->total_tiles : 0;
}
int sl_scratch_layer_count(const sl_scratch *c) {
    return c ? c->cfg.layers : 0;
}
int sl_scratch_instance(const sl_scratch *c) {
    return c ? (int)c->cfg.instance_id : 0;
}
int sl_scratch_prefetch_depth(const sl_scratch *c) {
    return c ? c->cfg.prefetch_depth : 0;
}
size_t sl_scratch_tile_bytes(const sl_scratch *c) {
    return c ? c->tile_bytes : 0;
}
int sl_scratch_image_w(const sl_scratch *c) { return c ? c->cfg.image_w : 0; }
int sl_scratch_image_h(const sl_scratch *c) { return c ? c->cfg.image_h : 0; }

int sl_scratch_index(const sl_scratch *c, int layer, int tx, int ty) {
    if (!c || layer < 0 || layer >= c->cfg.layers) return -1;
    if (tx < 0 || tx >= c->tiles_x || ty < 0 || ty >= c->tiles_y) return -1;
    return layer * c->n_tiles + ty * c->tiles_x + tx;
}

int sl_scratch_cleanup(sl_store *store, unsigned instance_id) {
    char prefix_c[16], prefix_j[16], *names = NULL, *name;
    int cap = 0, count = 0, i, st;
    if (!store || !store->list || !store->remove_file) return SL_SCR_EINVAL;
    snprintf(prefix_c, sizeof(prefix_c), "slc%08x_", instance_id);
    snprintf(prefix_j, sizeof(prefix_j), "slj%08x_", instance_id);

    for (;;) {
        int r = store->list(store->ctx, count, NULL, 0);
        if (r < 0) return r;
        if (r == 0) break;
        count++;
    }
    if (count == 0) return SL_SCR_OK;
    names = (char *)malloc((size_t)count * SL_SCRATCH_NAME_MAX);
    if (!names) return SL_SCR_EINVAL;
    cap = 0;
    for (i = 0; i < count; i++) {
        name = names + (size_t)cap * SL_SCRATCH_NAME_MAX;
        if (store->list(store->ctx, i, name, SL_SCRATCH_NAME_MAX) != 1) break;
        cap++;
    }
    st = SL_SCR_OK;
    for (i = 0; i < cap; i++) {
        name = names + (size_t)i * SL_SCRATCH_NAME_MAX;
        if (strncmp(name, prefix_c, strlen(prefix_c)) == 0 ||
            strncmp(name, prefix_j, strlen(prefix_j)) == 0) {
            int r = store->remove_file(store->ctx, name);
            if (r && r != SL_SCR_ENOENT) { st = r; break; }
        }
    }
    free(names);
    return st;
}
