/* cr2_decode.c -- host-side CR2 decoding via dcraw + portable streaming raw. */
#include "cr2_decode.h"
#include "cr2_meta.h"
#include "lj92.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

int sl_cr2_decode_file(const char *path, sl_image **out) {
    char cmd[1024];
    char tmp[] = "/tmp/_sl_cr2.ppm";
    sl_image *img;
    if (!path || !out) return -1;
    snprintf(cmd, sizeof(cmd), "dcraw -w -c '%s' > %s 2>/dev/null", path, tmp);
    if (system(cmd) != 0) return -1;
    img = sl_image_read_ppm(tmp);
    if (!img) return -1;
    *out = img;
    remove(tmp);
    return 0;
}

/* ---- streaming raw decoding ---- */

typedef struct {
    sl_cr2_row_cb cb;
    void *user;
    int width;
} sl_cr2_stream_ctx_t;

static int sl_cr2_forward_row(int row, const int *row_pixels, int width, void *user) {
    sl_cr2_stream_ctx_t *ctx = (sl_cr2_stream_ctx_t *)user;
    if (!ctx || !ctx->cb) return -1;
    return ctx->cb(row, row_pixels, width, ctx->user);
}

int sl_cr2_decode_raw_stream(const char *path, sl_cr2_row_cb cb, void *user) {
    sl_cr2_meta_t m;
    FILE *f;
    unsigned char *buf;
    sl_lj92_decoder_t dec;
    size_t ndiff;
    int rc;
    if (!path || !cb) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (!m.raw_offset || !m.raw_length) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    buf = (unsigned char *)malloc(m.raw_length);
    if (!buf) { fclose(f); return -1; }
    if (fseek(f, (long)m.raw_offset, SEEK_SET) != 0 || fread(buf, 1, m.raw_length, f) != m.raw_length) {
        free(buf); fclose(f); return -1;
    }
    fclose(f);
    if (sl_lj92_decoder_init(&dec, buf, m.raw_length) != 0) { free(buf); return -1; }
    sl_cr2_stream_ctx_t ctx;
    ctx.cb = cb;
    ctx.user = user;
    ctx.width = dec.header.width * dec.header.components;
    rc = sl_lj92_decode_stream(&dec, sl_cr2_forward_row, &ctx, &ndiff);
    free(buf);
    return rc;
}

/* Tiled variant: accumulates tile_h rows then emits. */
typedef struct {
    sl_cr2_tile_cb cb;
    void *user;
    int width;
    int tile_h;
    int tile_rows;
    int *buf;
    int y0;
} sl_cr2_tile_ctx_t;

static int sl_cr2_tile_accumulate(int row, const int *row_pixels, int width, void *user) {
    sl_cr2_tile_ctx_t *ctx = (sl_cr2_tile_ctx_t *)user;
    if (!ctx) return -1;
    memcpy(ctx->buf + (size_t)ctx->tile_rows * (size_t)width, row_pixels, (size_t)width * sizeof(int));
    ctx->tile_rows++;
    if (ctx->tile_rows >= ctx->tile_h) {
        int rc = ctx->cb(ctx->y0, ctx->tile_rows, ctx->buf, width, ctx->user);
        ctx->y0 += ctx->tile_rows;
        ctx->tile_rows = 0;
        return rc;
    }
    return 0;
}

int sl_cr2_decode_raw_tiled(const char *path, int tile_h, sl_cr2_tile_cb cb, void *user) {
    sl_cr2_meta_t m;
    FILE *f;
    unsigned char *buf;
    sl_lj92_decoder_t dec;
    size_t ndiff;
    int rc;
    sl_cr2_tile_ctx_t ctx;
    if (!path || !cb) return -1;
    if (tile_h < 1) tile_h = 1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (!m.raw_offset || !m.raw_length) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    buf = (unsigned char *)malloc(m.raw_length);
    if (!buf) { fclose(f); return -1; }
    if (fseek(f, (long)m.raw_offset, SEEK_SET) != 0 || fread(buf, 1, m.raw_length, f) != m.raw_length) {
        free(buf); fclose(f); return -1;
    }
    fclose(f);
    if (sl_lj92_decoder_init(&dec, buf, m.raw_length) != 0) { free(buf); return -1; }
    ctx.cb = cb;
    ctx.user = user;
    ctx.width = dec.header.width * dec.header.components;
    ctx.tile_h = tile_h;
    ctx.tile_rows = 0;
    ctx.y0 = 0;
    ctx.buf = (int *)malloc((size_t)tile_h * (size_t)ctx.width * sizeof(int));
    if (!ctx.buf) { free(buf); return -1; }
    rc = sl_lj92_decode_stream(&dec, sl_cr2_tile_accumulate, &ctx, &ndiff);
    if (rc == 0 && ctx.tile_rows > 0) {
        rc = ctx.cb(ctx.y0, ctx.tile_rows, ctx.buf, ctx.width, ctx.user);
    }
    free(ctx.buf);
    free(buf);
    return rc;
}

int sl_cr2_decode_raw(const char *path, int **out, int *w, int *h) {
    sl_cr2_meta_t m;
    FILE *f;
    unsigned char *buf;
    sl_lj92_decoder_t dec;
    size_t ndiff;
    int *samples;
    size_t total;
    if (!path || !out || !w || !h) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (!m.raw_offset || !m.raw_length) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    buf = (unsigned char *)malloc(m.raw_length);
    if (!buf) { fclose(f); return -1; }
    if (fseek(f, (long)m.raw_offset, SEEK_SET) != 0 || fread(buf, 1, m.raw_length, f) != m.raw_length) {
        free(buf); fclose(f); return -1;
    }
    fclose(f);
    if (sl_lj92_decoder_init(&dec, buf, m.raw_length) != 0) { free(buf); return -1; }
    total = (size_t)dec.header.width * (size_t)dec.header.height * (size_t)dec.header.components;
    samples = (int *)malloc(total * sizeof(int));
    if (!samples) { free(buf); return -1; }
    if (sl_lj92_decode_all(&dec, samples, total, &ndiff) != 0) {
        free(samples); free(buf); return -1;
    }
    free(buf);
    *out = samples;
    *w = dec.header.width * dec.header.components;
    *h = dec.header.height;
    return 0;
}

/* ---- aliases for common naming variants ---- */
int sl_cr2_decode_raw_rows(const char *path, sl_cr2_row_cb cb, void *user) { return sl_cr2_decode_raw_stream(path, cb, user); }
int sl_cr2_decode_stream(const char *path, sl_cr2_row_cb cb, void *user) { return sl_cr2_decode_raw_stream(path, cb, user); }
int sl_cr2_stream_decode(const char *path, sl_cr2_row_cb cb, void *user) { return sl_cr2_decode_raw_stream(path, cb, user); }
int sl_cr2_decode_rows(const char *path, sl_cr2_row_cb cb, void *user) { return sl_cr2_decode_raw_stream(path, cb, user); }