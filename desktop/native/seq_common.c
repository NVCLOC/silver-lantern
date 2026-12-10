#include "seq_common.h"
#include <string.h>

int sl_seq_store_open(sl_seq_store_t *s, const char *dir, int w, int h, int n,
                      int rows, int px_bytes, int instance_id, size_t window) {
    sl_scratch_cfg cfg;
    size_t tile_bytes;
    int tiles_per_frame, total;
    memset(s, 0, sizeof *s);
    if (sl_file_store_init(&s->fs, dir) != SL_SCR_OK) return -1;
    s->st = sl_file_store_ops(&s->fs);
    s->w = w;
    s->h = h;
    s->n = n;
    s->rows = rows;
    s->px_bytes = px_bytes;
    s->row_bytes = (size_t)w * (size_t)px_bytes;
    tile_bytes = s->row_bytes * (size_t)s->rows;
    tiles_per_frame = (h + s->rows - 1) / s->rows;
    total = tiles_per_frame * n;
    memset(&cfg, 0, sizeof cfg);
    cfg.image_w = w;
    cfg.image_h = h;
    cfg.tile_w = w;
    cfg.tile_h = s->rows;
    cfg.channels = px_bytes;
    cfg.layers = n;
    cfg.ram_budget_bytes = window;
    cfg.max_files = SL_SCRATCH_MAX_FILES;
    cfg.max_file_bytes = (uint64_t)((total + SL_SCRATCH_MAX_FILES - 1) / SL_SCRATCH_MAX_FILES) *
                         (uint64_t)tile_bytes;
    cfg.prefetch_depth = 0;
    cfg.instance_id = instance_id;
    return sl_scratch_open(&s->st, &cfg, &s->c) == SL_SCR_OK ? 0 : -1;
}

void sl_seq_store_close(sl_seq_store_t *s) {
    if (s->c) sl_scratch_close(s->c, 1);
    s->c = NULL;
}

int sl_seq_store_put_row(sl_seq_store_t *s, int frame, int y, const void *row) {
    int idx;
    uint8_t *px = NULL;
    if (frame < 0 || y < 0 || y >= s->h) return -1;
    idx = sl_scratch_index(s->c, frame, 0, y / s->rows);
    if (idx < 0 || sl_scratch_tile(s->c, idx, SL_TILE_WRITE, &px) != SL_SCR_OK) return -1;
    memcpy(px + (size_t)(y % s->rows) * s->row_bytes, row, s->row_bytes);
    return sl_scratch_release(s->c, idx) == SL_SCR_OK ? 0 : -1;
}

int sl_seq_store_get(sl_seq_store_t *s, int frame, int y, int x0, int count, void *dst) {
    int idx;
    uint8_t *px = NULL;
    if (y < 0 || y >= s->h || x0 < 0 || count < 0 || x0 > s->w || count > s->w - x0) return -1;
    idx = sl_scratch_index(s->c, frame, 0, y / s->rows);
    if (idx < 0 || sl_scratch_tile(s->c, idx, SL_TILE_READ, &px) != SL_SCR_OK) {
        s->io_error = 1;
        return -1;
    }
    memcpy(dst, px + (size_t)(y % s->rows) * s->row_bytes + (size_t)x0 * (size_t)s->px_bytes,
           (size_t)count * (size_t)s->px_bytes);
    return sl_scratch_release(s->c, idx) == SL_SCR_OK ? 0 : -1;
}

uint64_t sl_seq_fnv1a(uint64_t h, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

uint64_t sl_seq_fnv_int(uint64_t h, long long v) {
    return sl_seq_fnv1a(h, &v, sizeof v);
}
