/* bench_scratch.c — storage/RAM benchmark for the experimental tile cache.
 *
 * [HOST] only. The cache, the RAM budget and all image compute are real; the
 * storage device is a byte-accounting model, so no multi-hundred-MB scratch
 * tree is written. Storage time is derived from the counted traffic at
 * 2, 3, 4, 5 and 7 MB/s (decimal), which brackets a slow CF card. The compute
 * time is measured on this host, so the totals are a model, not a camera
 * measurement. GPLv2. Part of Silver Lantern.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sl_scratch.h"

#define IMG_W 3504
#define IMG_H 2336
#define TILE  512
#define CH    3
#define TILE_BYTES ((size_t)TILE * TILE * CH)
#define TILES_X ((IMG_W + TILE - 1) / TILE)
#define TILES_Y ((IMG_H + TILE - 1) / TILE)
#define NTILES  (TILES_X * TILES_Y)

typedef struct {
    char name[SL_SCRATCH_NAME_MAX];
    uint64_t size;
} bs_file;

typedef struct {
    uint64_t capacity, used;
    uint64_t bytes_read, bytes_written, reads, writes;
    bs_file files[16];
    int nfiles;
} bench_store;

static volatile uint64_t g_sink;
static uint8_t g_lut[256];

static bs_file *bs_find(bench_store *s, const char *name, int create) {
    int i;
    for (i = 0; i < s->nfiles; i++)
        if (strcmp(s->files[i].name, name) == 0) return &s->files[i];
    if (!create || s->nfiles >= 16) return NULL;
    strncpy(s->files[s->nfiles].name, name, SL_SCRATCH_NAME_MAX - 1);
    s->files[s->nfiles].name[SL_SCRATCH_NAME_MAX - 1] = 0;
    s->files[s->nfiles].size = 0;
    return &s->files[s->nfiles++];
}

static int bs_read(void *ctx, const char *name, uint64_t off, void *buf,
                   size_t len) {
    bench_store *s = (bench_store *)ctx;
    if (!bs_find(s, name, 0)) return SL_SCR_ENOENT;
    if (off + len > bs_find(s, name, 0)->size) return SL_SCR_EIO;
    /* Uniform content is enough: the kernel cost, not the pixel values, is
     * what this benchmark measures. */
    memset(buf, (int)((off / (len ? len : 1)) & 0xFFu), len);
    s->reads++;
    s->bytes_read += len;
    return SL_SCR_OK;
}

static int bs_write(void *ctx, const char *name, uint64_t off,
                    const void *buf, size_t len) {
    bench_store *s = (bench_store *)ctx;
    bs_file *f = bs_find(s, name, 1);
    uint64_t end = off + len, delta;
    (void)buf;
    if (!f) return SL_SCR_EINVAL;
    delta = end > f->size ? end - f->size : 0;
    if (s->capacity && s->used + delta > s->capacity) return SL_SCR_ENOSPC;
    s->used += delta;
    f->size = end;
    s->writes++;
    s->bytes_written += len;
    return SL_SCR_OK;
}

static int bs_truncate(void *ctx, const char *name, uint64_t size) {
    bench_store *s = (bench_store *)ctx;
    bs_file *f = bs_find(s, name, 1);
    if (!f) return SL_SCR_EINVAL;
    if (size > f->size && s->capacity &&
        s->used + size - f->size > s->capacity)
        return SL_SCR_ENOSPC;
    if (size >= f->size) s->used += size - f->size;
    else s->used -= f->size - size;
    f->size = size;
    return SL_SCR_OK;
}

static int bs_remove(void *ctx, const char *name) {
    bench_store *s = (bench_store *)ctx;
    int i;
    for (i = 0; i < s->nfiles; i++) {
        if (strcmp(s->files[i].name, name) == 0) {
            s->used -= s->files[i].size;
            s->files[i] = s->files[--s->nfiles];
            return SL_SCR_OK;
        }
    }
    return SL_SCR_ENOENT;
}

static int bs_size(void *ctx, const char *name, uint64_t *size) {
    bench_store *s = (bench_store *)ctx;
    bs_file *f = bs_find(s, name, 0);
    if (!f) return SL_SCR_ENOENT;
    *size = f->size;
    return SL_SCR_OK;
}

typedef struct {
    const char *workload;
    double ram_mb;
    int frames, slots, tiles;
    uint64_t reads, writes, bytes, source_bytes;
    uint64_t evict_dirty, prefetch_issued, prefetch_used;
    double compute_s;
    uint64_t checksum;
} bench_result;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static sl_scratch_cfg bench_cfg(size_t budget, int layers) {
    sl_scratch_cfg c;
    memset(&c, 0, sizeof(c));
    c.image_w = IMG_W;
    c.image_h = IMG_H;
    c.tile_w = TILE;
    c.tile_h = TILE;
    c.channels = CH;
    c.layers = layers;
    c.ram_budget_bytes = budget;
    c.max_files = 8;
    c.max_file_bytes = 8u * 1024u * 1024u;
    c.prefetch_depth = 2;
    c.instance_id = 0xB0000000u + (unsigned)budget;
    return c;
}

static void fill_pattern(uint8_t *p, int tile, int layer) {
    size_t i;
    uint8_t v = (uint8_t)(tile * 13 + layer * 29 + 7);
    for (i = 0; i < TILE_BYTES; i++) p[i] = (uint8_t)(v + (uint8_t)(i * 3));
}

static int run_single(size_t budget, bench_result *r) {
    sl_store store;
    bench_store bs;
    sl_scratch_cfg cfg;
    sl_scratch *c = NULL;
    uint8_t *px = NULL;
    double t0;
    int t, i, issued = 0, rc;

    memset(&bs, 0, sizeof(bs));
    bs.capacity = 96u * 1024u * 1024u;
    memset(&store, 0, sizeof(store));
    store.ctx = &bs;
    store.read = bs_read;
    store.write = bs_write;
    store.truncate = bs_truncate;
    store.remove_file = bs_remove;
    store.file_size = bs_size;

    cfg = bench_cfg(budget, 2);
    rc = sl_scratch_open(&store, &cfg, &c);
    if (rc) { printf("open failed %s\n", sl_scratch_status_name(rc)); return 0; }

    t0 = now_s();
    /* Stage: the decoder writes one full frame into scratch (layer 0). */
    for (t = 0; t < NTILES; t++) {
        int idx = sl_scratch_index(c, 0, t % TILES_X, t / TILES_X);
        if (sl_scratch_tile(c, idx, SL_TILE_WRITE, &px)) return 0;
        fill_pattern(px, t, 0);
        sl_scratch_release(c, idx);
    }
    if (sl_scratch_flush(c)) return 0;

    /* Develop: read the stored tile, apply a per-pixel LUT, write layer 1. */
    for (t = 0; t < NTILES; t++) {
        int in = sl_scratch_index(c, 0, t % TILES_X, t / TILES_X);
        int out = sl_scratch_index(c, 1, t % TILES_X, t / TILES_X);
        uint8_t *ip = NULL, *op = NULL;
        sl_scratch_prefetch_next(c, t + 1, &issued);
        if (sl_scratch_tile(c, in, SL_TILE_READ, &ip)) return 0;
        if (sl_scratch_tile(c, out, SL_TILE_WRITE, &op)) return 0;
        for (i = 0; i < (int)TILE_BYTES; i++) op[i] = g_lut[ip[i]];
        sl_scratch_release(c, in);
        sl_scratch_release(c, out);
        sl_scratch_drop(c, in);
    }

    /* Assemble: read every output tile once. */
    for (t = 0; t < NTILES; t++) {
        int out = sl_scratch_index(c, 1, t % TILES_X, t / TILES_X);
        if (sl_scratch_tile(c, out, SL_TILE_READ, &px)) return 0;
        for (i = 0; i < (int)TILE_BYTES; i++) g_sink += px[i];
        sl_scratch_release(c, out);
        sl_scratch_drop(c, out);
    }
    r->compute_s = now_s() - t0;

    {
        sl_scratch_stats st;
        sl_scratch_get_stats(c, &st);
        r->workload = "single";
        r->ram_mb = (double)budget / (1024.0 * 1024.0);
        r->frames = st.frames;
        r->slots = st.slots;
        r->tiles = NTILES;
        r->reads = st.read_ops;
        r->writes = st.write_ops;
        r->bytes = st.bytes_read + st.bytes_written;
        r->source_bytes = (uint64_t)IMG_W * IMG_H * CH;
        r->evict_dirty = st.evictions_dirty;
        r->prefetch_issued = st.prefetch_issued;
        r->prefetch_used = st.prefetch_used;
        r->checksum = g_sink;
    }
    sl_scratch_close(c, 1);
    return 1;
}

static int run_composite(size_t budget, bench_result *r) {
    sl_store store;
    bench_store bs;
    sl_scratch_cfg cfg;
    sl_scratch *c = NULL;
    uint8_t *px = NULL;
    double t0;
    int t, f, i, rc;

    memset(&bs, 0, sizeof(bs));
    bs.capacity = 96u * 1024u * 1024u;
    memset(&store, 0, sizeof(store));
    store.ctx = &bs;
    store.read = bs_read;
    store.write = bs_write;
    store.truncate = bs_truncate;
    store.remove_file = bs_remove;
    store.file_size = bs_size;

    cfg = bench_cfg(budget, 5);   /* 4 input layers + 1 output layer */
    rc = sl_scratch_open(&store, &cfg, &c);
    if (rc) { printf("open failed %s\n", sl_scratch_status_name(rc)); return 0; }

    t0 = now_s();
    for (t = 0; t < NTILES; t++) {
        int out = sl_scratch_index(c, 4, t % TILES_X, t / TILES_X);
        uint8_t *op = NULL;
        if (sl_scratch_tile(c, out, SL_TILE_WRITE, &op)) return 0;
        memset(op, 0, TILE_BYTES);
        for (f = 0; f < 4; f++) {
            int in = sl_scratch_index(c, f, t % TILES_X, t / TILES_X);
            uint8_t *ip = NULL;
            /* Decode lands in scratch, then is read back for the blend. */
            if (sl_scratch_tile(c, in, SL_TILE_WRITE, &ip)) return 0;
            fill_pattern(ip, t, f);
            sl_scratch_release(c, in);
            if (sl_scratch_tile(c, in, SL_TILE_READ, &ip)) return 0;
            for (i = 0; i < (int)TILE_BYTES; i++)
                op[i] = (uint8_t)((op[i] * 3u + ip[i]) / 4u);
            sl_scratch_release(c, in);
            sl_scratch_drop(c, in);
        }
        sl_scratch_release(c, out);
    }

    /* Assemble four blended frames into the output read-out. */
    for (t = 0; t < NTILES; t++) {
        int out = sl_scratch_index(c, 4, t % TILES_X, t / TILES_X);
        if (sl_scratch_tile(c, out, SL_TILE_READ, &px)) return 0;
        for (i = 0; i < (int)TILE_BYTES; i++) g_sink += px[i];
        sl_scratch_release(c, out);
        sl_scratch_drop(c, out);
    }
    r->compute_s = now_s() - t0;

    {
        sl_scratch_stats st;
        sl_scratch_get_stats(c, &st);
        r->workload = "composite-4";
        r->ram_mb = (double)budget / (1024.0 * 1024.0);
        r->frames = st.frames;
        r->slots = st.slots;
        r->tiles = NTILES;
        r->reads = st.read_ops;
        r->writes = st.write_ops;
        r->bytes = st.bytes_read + st.bytes_written;
        r->source_bytes = 4u * (uint64_t)IMG_W * IMG_H * CH;
        r->evict_dirty = st.evictions_dirty;
        r->prefetch_issued = st.prefetch_issued;
        r->prefetch_used = st.prefetch_used;
        r->checksum = g_sink;
    }
    sl_scratch_close(c, 1);
    return 1;
}

int main(void) {
    static const double rates[] = { 2.0, 3.0, 4.0, 5.0, 7.0 };
    static const size_t budgets[] = {
        3584u * 1024u, 4u * 1024u * 1024u, 8u * 1024u * 1024u,
        16u * 1024u * 1024u, 32u * 1024u * 1024u
    };
    bench_result results[10];
    int n = 0, b, k, i;

    for (i = 0; i < 256; i++)
        g_lut[i] = (uint8_t)((i * 181u + 37u) & 0xFFu);

    printf("image 3504x2336 (%.2f MP), tile 512, RGB8, %d tiles\n",
           (double)IMG_W * IMG_H / 1e6, NTILES);
    printf("whole-image baseline: single layer %.1f MB, 4+1 layers %.1f MB\n\n",
           (double)IMG_W * IMG_H * CH / 1e6,
           5.0 * IMG_W * IMG_H * CH / 1e6);

    for (b = 0; b < (int)(sizeof(budgets) / sizeof(budgets[0])); b++) {
        if (run_single(budgets[b], &results[n])) n++;
        if (run_composite(budgets[b], &results[n])) n++;
    }

    printf("TRAFFIC\n");
    for (i = 0; i < n; i++) {
        bench_result *r = &results[i];
        printf("  %-12s ram=%5.1fMB frames=%2d slots=%2d ops=%4llu/%4llu "
               "cache=%7.1fMB source=%6.1fMB dirty_evict=%3llu "
               "prefetch=%3llu/%3llu compute=%.3fs\n",
               r->workload, r->ram_mb, r->frames, r->slots,
               (unsigned long long)r->reads, (unsigned long long)r->writes,
               (double)r->bytes / 1e6, (double)r->source_bytes / 1e6,
               (unsigned long long)r->evict_dirty,
               (unsigned long long)r->prefetch_used,
               (unsigned long long)r->prefetch_issued,
               r->compute_s);
    }

    printf("\nMODELED TOTAL SECONDS (measured compute + cache traffic + a "
           "read-only source pass, at rate)\n");
    for (k = 0; k < (int)(sizeof(rates) / sizeof(rates[0])); k++) {
        printf("  %4.1f MB/s\n", rates[k]);
        for (i = 0; i < n; i++) {
            bench_result *r = &results[i];
            double io = (double)(r->bytes + r->source_bytes) /
                        (rates[k] * 1e6);
            double total = io + r->compute_s;
            double mpx = (double)IMG_W * IMG_H / 1e6 / total;
            printf("    %-12s ram=%5.1fMB  io=%7.2fs  total=%7.2fs  "
                   "throughput=%5.3f MP/s\n",
                   r->workload, r->ram_mb, io, total, mpx);
        }
    }
    printf("\nchecksum=%llu (sink)\n", (unsigned long long)g_sink);
    return 0;
}
