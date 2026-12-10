/* cr2_decode.c -- host-side CR2 decoding via dcraw + portable streaming raw. */
#include "cr2_decode.h"
#include "cr2_meta.h"
#include "lj92.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static size_t g_input_buf_size = SL_LJ92_DEFAULT_INPUT_BUF;

void sl_cr2_set_input_buf_size(size_t bytes) {
    if (bytes == 0) g_input_buf_size = SL_LJ92_DEFAULT_INPUT_BUF;
    else if (bytes < SL_LJ92_MIN_INPUT_BUF) g_input_buf_size = SL_LJ92_MIN_INPUT_BUF;
    else g_input_buf_size = bytes;
}

size_t sl_cr2_get_input_buf_size(void) { return g_input_buf_size; }

static int sl_cr2_validate_meta(const sl_cr2_meta_t *m) {
    if (!m) return -1;
    if (!m->raw_offset || !m->raw_length) return -1;
    /* Multi-slice CR2 reconstruction not implemented; reject to avoid silent corruption. */
    if (m->slices[0] > 1) return -1;
    return 0;
}

/* Paths are placed inside single quotes in a shell command; reject what could end the quoting. */
static int shell_unsafe(const char *s) {
    for (; *s; s++) if (*s == '\'' || *s == '\n' || *s == '\r') return 1;
    return 0;
}

static const char *sl_tmp_dir(void) {
    const char *d = getenv("TMPDIR");
    if (!d || !*d) d = getenv("TEMP");
    if (!d || !*d) d = getenv("TMP");
    return (d && *d) ? d : "/tmp";
}

int sl_cr2_decode_file(const char *path, sl_image **out) {
    static unsigned seq;
    char cmd[1024], tmp[512];
    const char *dir;
    sl_image *img;
    if (!path || !out) return -1;
    dir = sl_tmp_dir();
    if (shell_unsafe(path) || shell_unsafe(dir)) return -1;
    /* Per-call name: time, this call's stack address (differs per thread/process) and a
     * counter. No pid call, because this file also builds with MSVC and freestanding. */
    if (snprintf(tmp, sizeof(tmp), "%s/_sl_cr2_%lx_%lx_%u.ppm", dir, (unsigned long)time(NULL),
                 (unsigned long)(uintptr_t)&img, seq++) >= (int)sizeof(tmp)) return -1;
    if (snprintf(cmd, sizeof(cmd), "dcraw -w -c '%s' > '%s' 2>/dev/null", path, tmp) >= (int)sizeof(cmd)) return -1;
    if (system(cmd) != 0) { remove(tmp); return -1; }
    img = sl_image_read_ppm(tmp);
    remove(tmp);
    if (!img) return -1;
    *out = img;
    return 0;
}

/* ---- streaming raw decoding ---- */

typedef struct {
    sl_cr2_row_cb cb;
    void *user;
    int width;
} sl_cr2_stream_ctx_t;

static int sl_cr2_forward_row(int row, const uint16_t *row_pixels, int width, void *user) {
    sl_cr2_stream_ctx_t *ctx = (sl_cr2_stream_ctx_t *)user;
    if (!ctx || !ctx->cb) return -1;
    return ctx->cb(row, row_pixels, width, ctx->user);
}

int sl_cr2_decode_raw_stream(const char *path, sl_cr2_row_cb cb, void *user) {
    sl_cr2_meta_t m;
    sl_lj92_decoder_t dec;
    size_t ndiff = 0;
    int rc;
    sl_cr2_stream_ctx_t ctx;
    if (!path || !cb) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (sl_cr2_validate_meta(&m) != 0) return -1;
    if (sl_lj92_decoder_init_file(&dec, path, m.raw_offset, m.raw_length, g_input_buf_size) != 0) return -1;
    ctx.cb = cb;
    ctx.user = user;
    ctx.width = dec.header.width * dec.header.components;
    rc = sl_lj92_decode_stream(&dec, sl_cr2_forward_row, &ctx, &ndiff);
    sl_lj92_decoder_close(&dec);
    return rc;
}

/* Tiled variant: accumulates tile_h rows then emits. */
typedef struct {
    sl_cr2_tile_cb cb;
    void *user;
    int width;
    int tile_h;
    int tile_rows;
    uint16_t *buf;
    int y0;
} sl_cr2_tile_ctx_t;

static int sl_cr2_tile_accumulate(int row, const uint16_t *row_pixels, int width, void *user) {
    sl_cr2_tile_ctx_t *ctx = (sl_cr2_tile_ctx_t *)user;
    if (!ctx) return -1;
    memcpy(ctx->buf + (size_t)ctx->tile_rows * (size_t)width, row_pixels, (size_t)width * sizeof(uint16_t));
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
    sl_lj92_decoder_t dec;
    size_t ndiff = 0;
    int rc;
    sl_cr2_tile_ctx_t ctx;
    if (!path || !cb) return -1;
    if (tile_h < 1) tile_h = 1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (sl_cr2_validate_meta(&m) != 0) return -1;
    if (sl_lj92_decoder_init_file(&dec, path, m.raw_offset, m.raw_length, g_input_buf_size) != 0) return -1;
    ctx.cb = cb;
    ctx.user = user;
    ctx.width = dec.header.width * dec.header.components;
    ctx.tile_h = tile_h;
    ctx.tile_rows = 0;
    ctx.y0 = 0;
    if (ctx.width <= 0 || (size_t)tile_h > SIZE_MAX / sizeof(uint16_t) / (size_t)ctx.width) {
        sl_lj92_decoder_close(&dec); return -1;
    }
    ctx.buf = (uint16_t *)malloc((size_t)tile_h * (size_t)ctx.width * sizeof(uint16_t));
    if (!ctx.buf) { sl_lj92_decoder_close(&dec); return -1; }
    rc = sl_lj92_decode_stream(&dec, sl_cr2_tile_accumulate, &ctx, &ndiff);
    if (rc == 0 && ctx.tile_rows > 0) {
        rc = ctx.cb(ctx.y0, ctx.tile_rows, ctx.buf, ctx.width, ctx.user);
    }
    free(ctx.buf);
    sl_lj92_decoder_close(&dec);
    return rc;
}

int sl_cr2_decode_raw(const char *path, uint16_t **out, int *w, int *h) {
    sl_cr2_meta_t m;
    sl_lj92_decoder_t dec;
    size_t ndiff = 0;
    uint16_t *samples;
    size_t total;
    if (!path || !out || !w || !h) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (sl_cr2_validate_meta(&m) != 0) return -1;
    if (sl_lj92_decoder_init_file(&dec, path, m.raw_offset, m.raw_length, g_input_buf_size) != 0) return -1;
    if (dec.header.width <= 0 || dec.header.height <= 0 || dec.header.components <= 0 ||
        (size_t)dec.header.height > SIZE_MAX / sizeof(uint16_t) / (size_t)dec.header.width /
                                    (size_t)dec.header.components) {
        sl_lj92_decoder_close(&dec); return -1;
    }
    total = (size_t)dec.header.width * (size_t)dec.header.height * (size_t)dec.header.components;
    samples = (uint16_t *)malloc(total * sizeof(uint16_t));
    if (!samples) { sl_lj92_decoder_close(&dec); return -1; }
    if (sl_lj92_decode_all(&dec, samples, total, &ndiff) != 0) {
        free(samples); sl_lj92_decoder_close(&dec); return -1;
    }
    sl_lj92_decoder_close(&dec);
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