/* test_scratch.c — host tests for the experimental storage-backed tile cache.
 *
 * [HOST] only: these tests exercise host files and a simulated device. They say
 * nothing about the EOS 30D, camera media or flash.
 *
 * GPLv2. Part of Silver Lantern.
 */
#define _POSIX_C_SOURCE 200809L
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>

#include "sl_scratch.h"
#include "sl_journal.h"
#include "sl_store_file.h"
#include "sl_store_sim.h"

#define IMAGE_W 37
#define IMAGE_H 29
#define TILE_W  8
#define TILE_H  8
#define CH      3
#define TILES_X ((IMAGE_W + TILE_W - 1) / TILE_W)
#define TILES_Y ((IMAGE_H + TILE_H - 1) / TILE_H)
#define NTILES  (TILES_X * TILES_Y)
#define TILE_BYTES (TILE_W * TILE_H * CH)

static int g_pass, g_fail;

#define CHECK(cond, msg) do { \
    if (cond) g_pass++; \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

static void section(const char *name) { printf("%s\n", name); }

static uint8_t pat(int tile, size_t i) {
    return (uint8_t)((tile * 37 + (int)i * 11 + 5) & 0xFF);
}

static sl_scratch_cfg mkcfg(size_t budget, unsigned instance, int layers) {
    sl_scratch_cfg c;
    memset(&c, 0, sizeof(c));
    c.image_w = IMAGE_W;
    c.image_h = IMAGE_H;
    c.tile_w = TILE_W;
    c.tile_h = TILE_H;
    c.channels = CH;
    c.layers = layers > 0 ? layers : 1;
    c.ram_budget_bytes = budget;
    c.max_files = 2;
    c.max_file_bytes = 16 * TILE_BYTES;
    c.prefetch_depth = 2;
    c.instance_id = instance;
    return c;
}

static sl_scratch *open_cache(sl_store *st, size_t budget, unsigned inst,
                              int layers) {
    sl_scratch_cfg cfg = mkcfg(budget, inst, layers);
    sl_scratch *c = NULL;
    int rc = sl_scratch_open(st, &cfg, &c);
    CHECK(rc == SL_SCR_OK, "cache opens");
    return c;
}

static int count_prefix(sl_store *st, const char *prefix, uint64_t *max_size) {
    char name[SL_SCRATCH_NAME_MAX];
    int i = 0, count = 0;
    uint64_t sz;
    if (max_size) *max_size = 0;
    while (st->list(st->ctx, i, name, sizeof(name)) == 1) {
        if (strncmp(name, prefix, strlen(prefix)) == 0) {
            count++;
            if (st->file_size(st->ctx, name, &sz) == SL_SCR_OK &&
                max_size && sz > *max_size)
                *max_size = sz;
        }
        i++;
    }
    return count;
}

static void fill_tile(sl_scratch *c, int idx) {
    uint8_t *px = NULL;
    int rc = sl_scratch_tile(c, idx, SL_TILE_WRITE, &px);
    CHECK(rc == SL_SCR_OK && px != NULL, "write tile acquired");
    if (rc == SL_SCR_OK) {
        size_t i;
        for (i = 0; i < TILE_BYTES; i++) px[i] = pat(idx, i);
        CHECK(sl_scratch_release(c, idx) == SL_SCR_OK, "write tile released");
    }
}

static int check_tile(sl_scratch *c, int idx) {
    uint8_t *px = NULL;
    size_t i;
    int rc = sl_scratch_tile(c, idx, SL_TILE_READ, &px);
    if (rc != SL_SCR_OK) return 0;
    for (i = 0; i < TILE_BYTES; i++)
        if (px[i] != pat(idx, i)) { sl_scratch_release(c, idx); return 0; }
    sl_scratch_release(c, idx);
    return 1;
}

/* ------------------------------------------------------------------- store */
static void test_file_store(const char *dir) {
    sl_file_store fs;
    sl_store st;
    uint64_t size = 0;
    char buf[8];
    section("host file store");
    CHECK(sl_file_store_init(&fs, dir) == SL_SCR_OK, "store init");
    st = sl_file_store_ops(&fs);
    CHECK(st.write(st.ctx, "a.bin", 0, "hello", 5) == SL_SCR_OK, "write");
    CHECK(st.file_size(st.ctx, "a.bin", &size) == SL_SCR_OK && size == 5, "size 5");
    memset(buf, 0, sizeof(buf));
    CHECK(st.read(st.ctx, "a.bin", 0, buf, 5) == SL_SCR_OK &&
          memcmp(buf, "hello", 5) == 0, "read back");
    CHECK(st.read(st.ctx, "a.bin", 3, buf, 4) == SL_SCR_EIO, "short read rejected");
    CHECK(st.truncate(st.ctx, "a.bin", 2) == SL_SCR_OK, "truncate");
    CHECK(st.file_size(st.ctx, "a.bin", &size) == SL_SCR_OK && size == 2, "size 2");
    CHECK(st.remove_file(st.ctx, "a.bin") == SL_SCR_OK, "remove");
    CHECK(st.file_size(st.ctx, "a.bin", &size) == SL_SCR_ENOENT, "removed");
    CHECK(st.write(st.ctx, "../evil", 0, "x", 1) == SL_SCR_EINVAL, "path rejected");
    CHECK(st.write(st.ctx, "a/b", 0, "x", 1) == SL_SCR_EINVAL, "separator rejected");
    CHECK(st.write(st.ctx, "one", 0, "1", 1) == SL_SCR_OK, "list entry one");
    CHECK(st.write(st.ctx, "two", 0, "2", 1) == SL_SCR_OK, "list entry two");
    CHECK(count_prefix(&st, "", NULL) >= 2, "list sees files");
    CHECK(st.remove_file(st.ctx, "one") == SL_SCR_OK, "remove one");
    CHECK(st.remove_file(st.ctx, "two") == SL_SCR_OK, "remove two");
}

/* ------------------------------------------------------------------- cache */
static void test_cache_config(const char *dir) {
    sl_file_store fs;
    sl_store st;
    sl_scratch_cfg cfg;
    sl_scratch *c = NULL;
    sl_scratch_stats stats;
    section("cache configuration");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);

    memset(&cfg, 0, sizeof(cfg));
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_EINVAL, "reject empty cfg");
    cfg = mkcfg(64, 0xC0DE0001, 1);
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_EINVAL, "reject tiny budget");
    cfg = mkcfg(65536, 0xC0DE0001, 1);
    cfg.max_files = 0;
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_EINVAL, "reject no files");
    cfg = mkcfg(65536, 0xC0DE0001, 1);
    cfg.max_file_bytes = TILE_BYTES - 1;
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_EINVAL, "reject file < tile");
    cfg = mkcfg(65536, 0xC0DE0001, 1);
    cfg.channels = 9;
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_EINVAL, "reject channels");
    cfg = mkcfg(65536, 0xC0DE0001, 1);
    cfg.image_w = INT_MAX;
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_EINVAL, "reject INT_MAX width");

    c = open_cache(&st, 4096, 0xC0DE0001, 1);
    if (c) {
        CHECK(sl_scratch_tiles_x(c) == TILES_X, "tiles_x");
        CHECK(sl_scratch_tiles_y(c) == TILES_Y, "tiles_y");
        CHECK(sl_scratch_tile_count(c) == NTILES, "tile count");
        CHECK(sl_scratch_total_tiles(c) == NTILES, "total tiles");
        CHECK(sl_scratch_tile_bytes(c) == TILE_BYTES, "tile bytes");
        CHECK(sl_scratch_index(c, 0, TILES_X - 1, TILES_Y - 1) == NTILES - 1,
              "tile index");
        sl_scratch_get_stats(c, &stats);
        CHECK(stats.ram_bytes <= 4096, "ram within budget");
        CHECK(stats.frames >= 2, "at least two frames");
        CHECK(stats.frames < NTILES, "small budget forces spilling");
        CHECK(stats.slots <= NTILES, "slots bounded by tile count");
        sl_scratch_close(c, 1);
    }
}

static void test_cache_roundtrip(const char *dir) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_scratch_stats stats;
    int i;
    section("cache spill, dirty eviction and sequential I/O");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 4096, 0xC0DE0002, 1);
    if (!c) return;
    for (i = 0; i < NTILES; i++) fill_tile(c, i);
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "flush");
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.live_tiles == NTILES, "all tiles stored");
    CHECK(stats.bytes_written == (uint64_t)NTILES * TILE_BYTES,
          "each tile written once");
    CHECK(stats.write_ops == NTILES, "one write per tile");
    CHECK(stats.seq_writes + stats.files_used >= stats.write_ops,
          "writes are in forward order");
    CHECK(stats.evictions_dirty > 0, "dirty frames were evicted");
    CHECK(stats.bytes_read == 0, "no reads before load");
    for (i = 0; i < NTILES; i++)
        CHECK(check_tile(c, i), "tile content survives spilling");
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.bytes_read == (uint64_t)NTILES * TILE_BYTES,
          "one read per tile");
    CHECK(stats.files_used == 2, "both bounded files used");
    sl_scratch_close(c, 1);
}

static void test_cache_update_and_busy(const char *dir) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_scratch_cfg cfg;
    sl_scratch_stats stats;
    uint8_t *px = NULL;
    int i;
    section("in-place update and bounded-slot exhaustion");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);

    /* One slot: a second undropped tile cannot be stored. */
    cfg = mkcfg(65536, 0xC0DE0003, 1);
    cfg.max_files = 1;
    cfg.max_file_bytes = TILE_BYTES;
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_OK, "tiny slot cache opens");
    if (c) {
        fill_tile(c, 0);
        CHECK(sl_scratch_flush(c) == SL_SCR_OK, "tile 0 stored");
        fill_tile(c, 1);
        CHECK(sl_scratch_flush(c) == SL_SCR_EBUSY, "scratch full reported");
        sl_scratch_get_stats(c, &stats);
        CHECK(stats.busy_errors > 0, "busy counted");
        CHECK(stats.flush_errors > 0, "flush error counted");
        CHECK(sl_scratch_drop(c, 0) == SL_SCR_OK, "consumed tile dropped");
        CHECK(sl_scratch_flush(c) == SL_SCR_OK, "space reused");
        CHECK(check_tile(c, 1), "second tile intact");
        sl_scratch_close(c, 1);
    }

    /* Update a spilled tile through WRITE, then read the new content back. */
    c = open_cache(&st, 2048, 0xC0DE0004, 1);
    if (!c) return;
    for (i = 0; i < NTILES; i++) fill_tile(c, i);
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "seed flush");
    CHECK(sl_scratch_tile(c, 7, SL_TILE_WRITE, &px) == SL_SCR_OK, "update acquired");
    for (i = 0; i < 32; i++) px[i] = (uint8_t)(0xEE + i);
    CHECK(sl_scratch_release(c, 7) == SL_SCR_OK, "update released");
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "update flushed");
    CHECK(sl_scratch_tile(c, 7, SL_TILE_READ, &px) == SL_SCR_OK, "update read");
    CHECK(px[0] == 0xEE && px[31] == (uint8_t)(0xEE + 31), "update visible");
    CHECK(px[100] == pat(7, 100), "unmodified bytes preserved");
    sl_scratch_release(c, 7);
    CHECK(sl_scratch_drop(c, 7) == SL_SCR_OK, "drop updated tile");
    sl_scratch_close(c, 1);
}

static void test_cache_enospc(const char *dir) {
    sl_file_store fs;
    sl_store real;
    sl_sim_store sim;
    sl_store st;
    sl_scratch *c;
    sl_scratch_stats stats;
    int i, rc;
    section("cache storage exhaustion");
    sl_file_store_init(&fs, dir);
    real = sl_file_store_ops(&fs);
    sl_sim_init(&sim, &real, 10 * TILE_BYTES, 0);
    st = sl_sim_ops(&sim);
    c = open_cache(&st, 4096, 0xC0DE0005, 1);
    if (!c) return;
    for (i = 0; i < NTILES; i++) fill_tile(c, i);
    rc = sl_scratch_flush(c);
    CHECK(rc == SL_SCR_ENOSPC, "flush reports no-space");
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.enospc_errors > 0, "no-space counted");
    CHECK(stats.write_ops < NTILES && stats.write_ops > 0,
          "the wall stopped some writes");
    sl_sim_set_capacity(&sim, 65536);
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "flush retries after space is freed");
    for (i = 0; i < NTILES; i++)
        CHECK(check_tile(c, i), "every tile intact after exhaustion");
    sl_scratch_close(c, 1);
}

static void test_cache_interrupted(const char *dir) {
    sl_file_store fs;
    sl_store real, st;
    sl_sim_store sim;
    sl_scratch *c;
    sl_scratch_stats stats;
    uint8_t *px = NULL;
    int i;
    section("cache interrupted write");
    sl_file_store_init(&fs, dir);
    real = sl_file_store_ops(&fs);
    sl_sim_init(&sim, &real, 0, 0);
    st = sl_sim_ops(&sim);
    c = open_cache(&st, 4096, 0xC0DE0009, 1);
    if (!c) return;
    for (i = 0; i < NTILES; i++) fill_tile(c, i);
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "initial flush");

    CHECK(sl_scratch_tile(c, 3, SL_TILE_WRITE, &px) == SL_SCR_OK, "update acquired");
    for (i = 0; i < (int)TILE_BYTES; i++) px[i] = 0xA5;
    CHECK(sl_scratch_release(c, 3) == SL_SCR_OK, "update released");

    /* 50 bytes of the tile reach the device, then the write fails. */
    sl_sim_fail_next_write(&sim, ".til", SL_SCR_EIO, 50);
    CHECK(sl_scratch_flush(c) == SL_SCR_EIO, "torn tile write reported");
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.flush_errors > 0, "torn flush counted");
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "retry rewrites the whole tile");
    CHECK(sl_scratch_tile(c, 3, SL_TILE_READ, &px) == SL_SCR_OK, "retry read");
    {
        int intact = 1;
        for (i = 0; i < (int)TILE_BYTES; i++)
            if (px[i] != 0xA5) { intact = 0; break; }
        CHECK(intact, "no torn bytes remain");
    }
    sl_scratch_release(c, 3);
    CHECK(check_tile(c, 4), "neighbouring tile untouched");
    sl_scratch_close(c, 1);
}

static void test_prefetch(const char *dir) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_scratch_stats stats;
    sl_scratch_cfg cfg;
    int i, issued = -1;
    uint8_t *px = NULL;
    section("prefetching");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 2048, 0xC0DE0006, 1);
    if (!c) return;
    for (i = 0; i < NTILES; i++) fill_tile(c, i);
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "seed flush");
    /* Only the last few tiles stay resident; the rest are on the device. */
    CHECK(sl_scratch_prefetch(c, 0) == SL_SCR_OK, "prefetch issued");
    CHECK(sl_scratch_tile(c, 0, SL_TILE_READ, &px) == SL_SCR_OK, "prefetched read");
    sl_scratch_release(c, 0);
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.prefetch_issued == 1, "one prefetch issued");
    CHECK(stats.prefetch_used == 1, "prefetch was consumed");
    CHECK(stats.load_hits == 1, "prefetch counted as a hit");

    /* Control: an ordinary load does not count as a prefetch hit. */
    CHECK(sl_scratch_tile(c, 1, SL_TILE_READ, &px) == SL_SCR_OK, "plain read");
    sl_scratch_release(c, 1);
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.prefetch_used == 1, "plain load is not a prefetch hit");

    CHECK(sl_scratch_prefetch_next(c, 5, &issued) == SL_SCR_OK, "prefetch_next");
    CHECK(issued == 2, "lookahead depth honoured");
    sl_scratch_get_stats(c, &stats);
    CHECK(stats.prefetch_issued == 3, "three prefetches total");
    sl_scratch_close(c, 1);

    /* Control: depth 0 issues nothing. */
    cfg = mkcfg(4096, 0xC0DE0007, 1);
    cfg.prefetch_depth = 0;
    CHECK(sl_scratch_open(&st, &cfg, &c) == SL_SCR_OK, "depth-0 cache opens");
    if (c) {
        issued = -1;
        CHECK(sl_scratch_prefetch_next(c, 0, &issued) == SL_SCR_OK, "no lookahead");
        CHECK(issued == 0, "depth 0 issues zero");
        sl_scratch_get_stats(c, &stats);
        CHECK(stats.prefetch_issued == 0, "no prefetch at depth 0");
        sl_scratch_close(c, 1);
    }
}

static void test_layers(const char *dir) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    uint8_t *px = NULL;
    int idx;
    section("multi-layer tile addressing");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 65536, 0xC0DE0008, 4);
    if (!c) return;
    CHECK(sl_scratch_layer_count(c) == 4, "four layers");
    CHECK(sl_scratch_total_tiles(c) == 4 * NTILES, "flat tile count");
    idx = sl_scratch_index(c, 2, 3, 1);
    CHECK(idx == 2 * NTILES + TILES_X + 3, "layer-major index");
    CHECK(sl_scratch_index(c, 4, 0, 0) == -1, "layer bound");
    CHECK(sl_scratch_index(c, 0, TILES_X, 0) == -1, "x bound");
    CHECK(sl_scratch_tile(c, idx, SL_TILE_WRITE, &px) == SL_SCR_OK, "layer write");
    if (px) { int i; for (i = 0; i < TILE_BYTES; i++) px[i] = (uint8_t)(i + 9); }
    CHECK(sl_scratch_release(c, idx) == SL_SCR_OK, "layer release");
    CHECK(sl_scratch_flush(c) == SL_SCR_OK, "layer flush");
    CHECK(sl_scratch_tile(c, idx, SL_TILE_READ, &px) == SL_SCR_OK, "layer read");
    CHECK(px && px[0] == 9 && px[10] == 19, "layer data");
    sl_scratch_release(c, idx);
    {
        /* One output layer plus the .SLN maximum of 64 frames fits; one more does not. */
        sl_scratch_cfg big = mkcfg(65536, 0xC0DE0009, SL_SCRATCH_MAX_LAYERS);
        sl_scratch *cb = NULL;
        CHECK(SL_SCRATCH_MAX_LAYERS == 65, "layer cap is 1 + 64");
        CHECK(sl_scratch_open(&st, &big, &cb) == SL_SCR_OK, "65 layers accepted");
        if (cb) sl_scratch_close(cb, 1);
        big.layers = SL_SCRATCH_MAX_LAYERS + 1;
        cb = NULL;
        CHECK(sl_scratch_open(&st, &big, &cb) == SL_SCR_EINVAL && cb == NULL,
              "66 layers rejected");
    }
    sl_scratch_close(c, 1);
}

/* --------------------------------------------------------------------- job */
typedef struct {
    const uint8_t *src;
    int w, h, tw, th, tiles_x;
    int cancel_after;   /* <0 disables; cancel when calls >= this */
    int calls;
} render_ctx;

static int render_tile(void *vctx, sl_job *job, sl_scratch *cache, int tile,
                       int *cancel) {
    render_ctx *ctx = (render_ctx *)vctx;
    int tx = tile % ctx->tiles_x;
    int ty = tile / ctx->tiles_x;
    int x, y, c;
    uint8_t *dst = NULL;
    int st;
    (void)job;
    if (cancel && *cancel) return SL_SCR_ECANCEL;
    if (ctx->cancel_after >= 0 && ctx->calls >= ctx->cancel_after)
        return SL_SCR_ECANCEL;
    st = sl_scratch_tile(cache, tile, SL_TILE_WRITE, &dst);
    if (st) return st;
    for (y = 0; y < ctx->th; y++) {
        int gy = ty * ctx->th + y;
        for (x = 0; x < ctx->tw; x++) {
            int gx = tx * ctx->tw + x;
            if (gx >= ctx->w || gy >= ctx->h) continue;
            for (c = 0; c < CH; c++) {
                int di = (y * ctx->tw + x) * CH + c;
                int si = (gy * ctx->w + gx) * CH + c;
                dst[di] = (uint8_t)(255 - ctx->src[si]);
            }
        }
    }
    sl_scratch_release(cache, tile);
    ctx->calls++;
    return SL_SCR_OK;
}

static uint8_t *make_source(const char *path) {
    uint8_t *src = (uint8_t *)malloc((size_t)IMAGE_W * IMAGE_H * CH);
    FILE *f;
    int i;
    if (!src) return NULL;
    for (i = 0; i < IMAGE_W * IMAGE_H * CH; i++)
        src[i] = (uint8_t)((i * 29 + 7) & 0xFF);
    f = fopen(path, "wb");
    if (!f) { free(src); return NULL; }
    fprintf(f, "P6\n%d %d\n255\n", IMAGE_W, IMAGE_H);
    fwrite(src, 1, (size_t)IMAGE_W * IMAGE_H * CH, f);
    fclose(f);
    return src;
}

static uint32_t file_crc(const char *path) {
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long n;
    uint32_t crc;
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    n = ftell(f);
    if (n < 0) { fclose(f); return 0; }
    rewind(f);
    buf = (uint8_t *)malloc((size_t)n ? (size_t)n : 1);
    if (!buf) { fclose(f); return 0; }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return 0;
    }
    crc = sl_crc32(buf, (size_t)n);
    free(buf);
    fclose(f);
    return crc;
}

static int assemble(sl_job *job, uint8_t *out, size_t out_size) {
    uint8_t *tile = (uint8_t *)malloc(sl_job_tile_bytes(job));
    int t, x, y, c;
    if (!tile) return 0;
    memset(out, 0, out_size);
    for (t = 0; t < sl_job_total(job); t++) {
        int tx = t % TILES_X, ty = t / TILES_X;
        if (sl_job_read_output(job, t, tile, sl_job_tile_bytes(job), NULL)) {
            free(tile);
            return 0;
        }
        for (y = 0; y < TILE_H; y++) {
            int gy = ty * TILE_H + y;
            for (x = 0; x < TILE_W; x++) {
                int gx = tx * TILE_W + x;
                if (gx >= IMAGE_W || gy >= IMAGE_H) continue;
                for (c = 0; c < CH; c++) {
                    out[((size_t)gy * IMAGE_W + gx) * CH + c] =
                        tile[((size_t)y * TILE_W + x) * CH + c];
                }
            }
        }
    }
    free(tile);
    return 1;
}

static int output_matches(sl_job *job, const uint8_t *src) {
    size_t n = (size_t)IMAGE_W * IMAGE_H * CH;
    uint8_t *out = (uint8_t *)malloc(n);
    int i, ok = 0;
    if (!out) return 0;
    if (assemble(job, out, n)) {
        ok = 1;
        for (i = 0; i < (int)n; i++)
            if (out[i] != (uint8_t)(255 - src[i])) { ok = 0; break; }
    }
    free(out);
    return ok;
}

static void test_job_complete(const char *dir, const char *src_path,
                              const uint8_t *src, uint32_t src_crc) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1, rc;
    section("resumable job: complete run");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 4096, 0xC0DE0010, 1);
    if (!c) return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = -1;
    ops.ctx = &ctx;
    ops.render = render_tile;

    rc = sl_job_open(&st, c, 1, 0x1122334455667788ULL, &ops, &job, &resumed);
    CHECK(rc == SL_SCR_OK, "job opens");
    CHECK(resumed == 0, "new job resumes zero tiles");
    CHECK(job && sl_job_total(job) == NTILES, "job tile total");
    rc = sl_job_run(job, NULL);
    CHECK(rc == SL_SCR_OK, "job completes");
    CHECK(sl_job_done(job) == NTILES, "all tiles done");
    CHECK(ctx.calls == NTILES, "every tile rendered once");
    CHECK(output_matches(job, src), "tiled output equals whole-image reference");
    CHECK(file_crc(src_path) == src_crc, "source image unchanged");

    resumed = -1;
    {
        sl_job *again = NULL;
        rc = sl_job_open(&st, c, 1, 0x1122334455667788ULL, &ops, &again, &resumed);
        CHECK(rc == SL_SCR_OK && resumed == NTILES, "reopen sees all tiles done");
        if (again) {
            rc = sl_job_run(again, NULL);
            CHECK(rc == SL_SCR_OK, "run on a complete job is a no-op");
            CHECK(ctx.calls == NTILES, "no tile rendered twice");
            sl_job_close(again);
        }
    }

    /* A different job may not adopt this journal. */
    {
        sl_job *other = NULL;
        int r2 = -1;
        rc = sl_job_open(&st, c, 1, 0xDEADBEEFULL, &ops, &other, &r2);
        CHECK(rc == SL_SCR_ECORRUPT, "signature mismatch rejected");
        if (other) sl_job_close(other);
    }

    sl_job_close(job);
    sl_scratch_close(c, 1);
}

static void test_job_cancel(const char *dir, const char *src_path,
                            const uint8_t *src) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1, rc;
    section("resumable job: cancellation and resume");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 4096, 0xC0DE0011, 1);
    if (!c) return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = 7;
    ops.ctx = &ctx;
    ops.render = render_tile;

    CHECK(sl_job_open(&st, c, 2, 0xABCDEF01ULL, &ops, &job, &resumed) == SL_SCR_OK,
          "cancellable job opens");
    rc = sl_job_run(job, NULL);
    CHECK(rc == SL_SCR_ECANCEL, "run reports cancellation");
    CHECK(sl_job_done(job) == 7, "seven tiles committed before cancel");
    CHECK(ctx.calls == 7, "no extra render");
    sl_job_close(job);

    ctx.cancel_after = -1;
    job = NULL;
    CHECK(sl_job_open(&st, c, 2, 0xABCDEF01ULL, &ops, &job, &resumed) == SL_SCR_OK,
          "job reopens after cancel");
    CHECK(resumed == 7, "resume starts at the first unfinished tile");
    rc = sl_job_run(job, NULL);
    CHECK(rc == SL_SCR_OK, "resumed job completes");
    CHECK(ctx.calls == NTILES, "only unfinished tiles rendered");
    CHECK(output_matches(job, src), "resumed output matches reference");
    CHECK(file_crc(src_path) != 0, "source still readable");
    sl_job_discard(job);
    sl_scratch_close(c, 1);
}

static void test_job_interrupted(const char *dir, const char *src_path,
                                 const uint8_t *src) {
    sl_file_store fs;
    sl_store real, st;
    sl_sim_store sim;
    sl_scratch *c;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1, rc;
    section("resumable job: interrupted journal write");
    sl_file_store_init(&fs, dir);
    real = sl_file_store_ops(&fs);
    sl_sim_init(&sim, &real, 0, 0);
    st = sl_sim_ops(&sim);
    c = open_cache(&st, 4096, 0xC0DE0012, 1);
    if (!c) return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = -1;
    ops.ctx = &ctx;
    ops.render = render_tile;

    CHECK(sl_job_open(&st, c, 3, 0xFEEDFACECAFEBEEFULL, &ops, &job, &resumed)
              == SL_SCR_OK, "job opens");
    /* Tear the first journal record after seven bytes reach the device. */
    sl_sim_fail_next_write(&sim, ".jnl", SL_SCR_EIO, 7);
    rc = sl_job_run(job, NULL);
    CHECK(rc == SL_SCR_EIO, "torn journal write reported");
    CHECK(sl_job_done(job) == 0, "torn record not counted");
    sl_job_close(job);

    job = NULL;
    rc = sl_job_open(&st, c, 3, 0xFEEDFACECAFEBEEFULL, &ops, &job, &resumed);
    CHECK(rc == SL_SCR_OK && resumed == 0, "torn tail truncated on resume");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "resume completes");
    CHECK(output_matches(job, src), "output intact after torn write");
    sl_job_discard(job);
    sl_scratch_close(c, 1);
}

static void test_job_enospc(const char *dir, const char *src_path,
                            const uint8_t *src) {
    sl_file_store fs;
    sl_store real, st;
    sl_sim_store sim;
    sl_scratch *c;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1, rc, done_at_stop;
    uint64_t needed = (uint64_t)NTILES * TILE_BYTES + 32;
    section("resumable job: storage exhaustion and resume");
    sl_file_store_init(&fs, dir);
    real = sl_file_store_ops(&fs);
    sl_sim_init(&sim, &real, needed + 2 * (TILE_BYTES + 32), 0);
    st = sl_sim_ops(&sim);
    c = open_cache(&st, 4096, 0xC0DE0013, 1);
    if (!c) return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = -1;
    ops.ctx = &ctx;
    ops.render = render_tile;

    CHECK(sl_job_open(&st, c, 4, 0x0F0F0F0FULL, &ops, &job, &resumed) == SL_SCR_OK,
          "job opens");
    rc = sl_job_run(job, NULL);
    CHECK(rc == SL_SCR_ENOSPC, "run stops on no-space");
    done_at_stop = sl_job_done(job);
    CHECK(done_at_stop > 0 && done_at_stop < NTILES, "partial prefix durable");
    sl_job_close(job);
    sl_scratch_close(c, 1);   /* transient scratch is abandoned */

    sl_sim_set_capacity(&sim, 1u << 20);
    c = open_cache(&st, 4096, 0xC0DE0013, 1);
    if (!c) return;
    job = NULL;
    rc = sl_job_open(&st, c, 4, 0x0F0F0F0FULL, &ops, &job, &resumed);
    CHECK(rc == SL_SCR_OK && resumed == done_at_stop,
          "resume keeps the committed prefix");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "job completes after space returns");
    CHECK(output_matches(job, src), "output matches after exhaustion");
    CHECK(file_crc(src_path) != 0, "source untouched by exhaustion test");
    sl_job_discard(job);
    sl_scratch_close(c, 1);
}

static void test_journal_corruption(const char *dir, const uint8_t *src) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1, rc;
    uint8_t bad = 0x00;
    section("journal verification: damaged tail and damaged output");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 4096, 0xC0DE0014, 1);
    if (!c) return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = -1;
    ops.ctx = &ctx;
    ops.render = render_tile;

    CHECK(sl_job_open(&st, c, 5, 0x5555AAAAULL, &ops, &job, &resumed) == SL_SCR_OK,
          "job opens");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "job completes");
    sl_job_close(job);

    /* Damage the last journal record's checksum. */
    CHECK(st.write(st.ctx, "sljc0de0014_j5.jnl",
                   32u * 20 + 28, &bad, 1) == SL_SCR_OK, "journal damaged");
    job = NULL;
    rc = sl_job_open(&st, c, 5, 0x5555AAAAULL, &ops, &job, &resumed);
    CHECK(rc == SL_SCR_OK && resumed == NTILES - 1,
          "damaged record rolls the resume point back one tile");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "damaged tail repaired");
    CHECK(output_matches(job, src), "output rebuilt after journal damage");
    sl_job_close(job);

    /* Damage an output tile: its journal record must not be trusted. */
    CHECK(st.write(st.ctx, "sljc0de0014_j5.out",
                   5u * TILE_BYTES + 3, &bad, 1) == SL_SCR_OK, "output damaged");
    job = NULL;
    rc = sl_job_open(&st, c, 5, 0x5555AAAAULL, &ops, &job, &resumed);
    CHECK(rc == SL_SCR_OK && resumed == 5,
          "output checksum rolls the resume point back");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "job repairs from tile 5");
    CHECK(output_matches(job, src), "repaired output matches reference");
    sl_job_discard(job);
    sl_scratch_close(c, 1);
}

static void test_cleanup(const char *dir, const uint8_t *src) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *a, *b;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1;
    uint64_t maxs = 0;
    section("temporary-file cleanup and bounds");
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    CHECK(st.write(st.ctx, "keep.bin", 0, "keep", 4) == SL_SCR_OK, "unrelated file");
    a = open_cache(&st, 4096, 0xAAA1, 1);
    b = open_cache(&st, 4096, 0xBBB2, 1);
    if (!a || !b) return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = -1;
    ops.ctx = &ctx;
    ops.render = render_tile;
    CHECK(sl_job_open(&st, a, 9, 0x1234ULL, &ops, &job, &resumed) == SL_SCR_OK,
          "job for cleanup opens");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "job for cleanup completes");

    CHECK(count_prefix(&st, "slc0000aaa1_", NULL) == 2, "bounded file count");
    CHECK(count_prefix(&st, "slc0000aaa1_", &maxs) == 2, "count with sizes");
    CHECK(maxs <= 16 * TILE_BYTES, "each scratch file within its cap");
    CHECK(count_prefix(&st, "slj0000aaa1_", NULL) == 2, "output and journal");
    CHECK(count_prefix(&st, "slc0000bbb2_", NULL) == 2, "instance B files");

    /* Simulated crash: close without cleanup leaves the temp files. */
    sl_scratch_close(a, 0);
    sl_job_close(job);
    sl_scratch_close(b, 0);
    CHECK(count_prefix(&st, "slc0000aaa1_", NULL) == 2,
          "instance A scratch left after a crash");
    CHECK(count_prefix(&st, "slc0000bbb2_", NULL) == 2,
          "instance B scratch left after a crash");

    CHECK(sl_scratch_cleanup(&st, 0xAAA1) == SL_SCR_OK, "cleanup A");
    CHECK(count_prefix(&st, "slc0000aaa1_", NULL) == 0,
          "A cache files removed");
    CHECK(count_prefix(&st, "slj0000aaa1_", NULL) == 0,
          "A job files removed");
    CHECK(count_prefix(&st, "slc0000bbb2_", NULL) == 2,
          "other instance preserved");
    CHECK(count_prefix(&st, "keep.bin", NULL) == 1, "unrelated file preserved");
    CHECK(sl_scratch_cleanup(&st, 0xDEAD) == SL_SCR_OK, "cleanup of nothing");
    CHECK(count_prefix(&st, "slc0000bbb2_", NULL) == 2,
          "cleanup of nothing changes nothing");
    CHECK(count_prefix(&st, "slj0000aaa1_", NULL) == 0, "A job files still gone");
}

static void test_journal_resume_geometry(const char *dir) {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    sl_job *job = NULL;
    sl_job_ops ops;
    render_ctx ctx;
    int resumed = -1;
    uint8_t *src = (uint8_t *)calloc((size_t)IMAGE_W * IMAGE_H * CH, 1);
    section("job geometry and empty-run edge");
    if (!src) return;
    sl_file_store_init(&fs, dir);
    st = sl_file_store_ops(&fs);
    c = open_cache(&st, 4096, 0xC0DE0015, 1);
    if (!c) { free(src); return; }
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = src; ctx.w = IMAGE_W; ctx.h = IMAGE_H;
    ctx.tw = TILE_W; ctx.th = TILE_H; ctx.tiles_x = TILES_X;
    ctx.cancel_after = -1;
    ops.ctx = &ctx;
    ops.render = render_tile;
    CHECK(sl_job_open(&st, c, 6, 0x42ULL, &ops, &job, &resumed) == SL_SCR_OK,
          "geometry job opens");
    CHECK(job && sl_job_total(job) == NTILES && sl_job_done(job) == 0,
          "job reports geometry");
    CHECK(sl_job_read_output(job, 0, src, TILE_BYTES, NULL) == SL_SCR_EINVAL,
          "unfinished output tile rejected");
    CHECK(sl_job_run(job, NULL) == SL_SCR_OK, "geometry job completes");
    CHECK(sl_job_done(job) == NTILES, "geometry job done");
    CHECK(sl_job_read_output(job, 0, src, TILE_BYTES, NULL) == SL_SCR_OK,
          "finished output tile readable");
    CHECK(sl_job_read_output(job, NTILES, src, TILE_BYTES, NULL) == SL_SCR_EINVAL,
          "output bound checked");
    sl_job_discard(job);
    sl_scratch_close(c, 1);
    free(src);
}

/* -------------------------------------------------------------------- main */
static void rm_rf(const char *root) {
    DIR *d = opendir(root);
    struct dirent *e;
    char path[4096];
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s", root, e->d_name);
        remove(path);
    }
    closedir(d);
    rmdir(root);
}

int main(void) {
    char tmpl[] = "/tmp/sl_scratch_XXXXXX";
    char *root = mkdtemp(tmpl);
    char sub[2048], src_path[4096];
    uint8_t *src;
    uint32_t src_crc;

    if (!root) { printf("cannot create temp dir\n"); return 1; }

    snprintf(sub, sizeof(sub), "%s/store", root);
    test_file_store(sub);

    snprintf(sub, sizeof(sub), "%s/config", root);
    test_cache_config(sub);

    snprintf(sub, sizeof(sub), "%s/roundtrip", root);
    test_cache_roundtrip(sub);

    snprintf(sub, sizeof(sub), "%s/update", root);
    test_cache_update_and_busy(sub);

    snprintf(sub, sizeof(sub), "%s/enospc", root);
    test_cache_enospc(sub);

    snprintf(sub, sizeof(sub), "%s/interrupted", root);
    test_cache_interrupted(sub);

    snprintf(sub, sizeof(sub), "%s/prefetch", root);
    test_prefetch(sub);

    snprintf(sub, sizeof(sub), "%s/layers", root);
    test_layers(sub);

    snprintf(sub, sizeof(sub), "%s/src", root);
    {
        sl_file_store fs;
        if (sl_file_store_init(&fs, sub) != SL_SCR_OK) return 1;
    }
    snprintf(src_path, sizeof(src_path), "%s/source.ppm", sub);
    src = make_source(src_path);
    if (!src) { printf("cannot create source\n"); return 1; }
    src_crc = file_crc(src_path);

    snprintf(sub, sizeof(sub), "%s/job1", root);
    test_job_complete(sub, src_path, src, src_crc);
    snprintf(sub, sizeof(sub), "%s/job2", root);
    test_job_cancel(sub, src_path, src);
    snprintf(sub, sizeof(sub), "%s/job3", root);
    test_job_interrupted(sub, src_path, src);
    snprintf(sub, sizeof(sub), "%s/job4", root);
    test_job_enospc(sub, src_path, src);
    snprintf(sub, sizeof(sub), "%s/job5", root);
    test_journal_corruption(sub, src);
    snprintf(sub, sizeof(sub), "%s/job6", root);
    test_cleanup(sub, src);
    snprintf(sub, sizeof(sub), "%s/job7", root);
    test_journal_resume_geometry(sub);

    CHECK(file_crc(src_path) == src_crc, "source image preserved end to end");
    free(src);

    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    rm_rf(root);
    return g_fail ? 1 : 0;
}
