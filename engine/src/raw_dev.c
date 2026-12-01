/* raw_dev.c — bounded-memory RAW development pipeline. GPLv2. */
#include "raw_dev.h"
#include "lj92.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define SL_WEAK __attribute__((weak))

static size_t g_peak = 0;

/* ---- black level ---- */
void sl_raw_black_level(uint16_t *pixels, int n, int black) {
    int i;
    if (!pixels || n <= 0) return;
    if (black < 0) black = 0;
    for (i = 0; i < n; i++) {
        int v = (int)pixels[i] - black;
        if (v < 0) v = 0;
        pixels[i] = (uint16_t)v;
    }
}

/* ---- demosaic helpers ---- */
static fx_t raw_to_linear(int v, int black, int white) {
    int range;
    if (v < black) v = black;
    if (v > white) v = white;
    range = white - black;
    if (range <= 0) range = 1;
    return sl_lin16_to_fx((uint16_t)(v - black), (uint16_t)range);
}

/* Bilinear RGGB demosaic of one row. prev/curr/next are full-width row pointers
 * (caller clamps edge rows by passing curr for prev/next at image boundaries). */
static void demosaic_row(const uint16_t *prev_row, const uint16_t *curr_row, const uint16_t *next_row,
                         int abs_y, int width, int height,
                         int black, int white,
                         fx_t wb_r, fx_t wb_g, fx_t wb_b,
                         const sl_ccm_t *ccm, unsigned char *dst) {
    int x;
    (void)height;
    for (x = 0; x < width; x++) {
        int is_even_row = (abs_y % 2 == 0);
        int is_even_col = (x % 2 == 0);
        int xl = x > 0 ? x - 1 : 0;
        int xr = x < width - 1 ? x + 1 : width - 1;
        fx_t r = 0, g = 0, b = 0;
        int rv, gv, bv;
        if (is_even_row && is_even_col) {
            /* R */
            rv = curr_row[x];
            gv = ((curr_row[xl] + curr_row[xr]) / 2 + (prev_row[x] + next_row[x]) / 2) / 2;
            bv = (prev_row[xl] + prev_row[xr] + next_row[xl] + next_row[xr]) / 4;
        } else if (is_even_row && !is_even_col) {
            /* G on red row */
            gv = curr_row[x];
            rv = (curr_row[xl] + curr_row[xr]) / 2;
            bv = (prev_row[x] + next_row[x]) / 2;
        } else if (!is_even_row && is_even_col) {
            /* G on blue row */
            gv = curr_row[x];
            bv = (curr_row[xl] + curr_row[xr]) / 2;
            rv = (prev_row[x] + next_row[x]) / 2;
        } else {
            /* B */
            bv = curr_row[x];
            gv = ((curr_row[xl] + curr_row[xr]) / 2 + (prev_row[x] + next_row[x]) / 2) / 2;
            rv = (prev_row[xl] + prev_row[xr] + next_row[xl] + next_row[xr]) / 4;
        }
        r = raw_to_linear(rv, black, white);
        g = raw_to_linear(gv, black, white);
        b = raw_to_linear(bv, black, white);
        sl_wb_apply(wb_r, wb_g, wb_b, &r, &g, &b);
        sl_ccm_apply(ccm, &r, &g, &b);
        dst[x * 3 + 0] = sl_linear_to_srgb8(r);
        dst[x * 3 + 1] = sl_linear_to_srgb8(g);
        dst[x * 3 + 2] = sl_linear_to_srgb8(b);
    }
}

/* ---- demosaic full image ---- */
int sl_raw_demosaic(const uint16_t *raw, int w, int h, int black_level, sl_image **out) {
    sl_image *img;
    int y;
    int blk;
    int white;
    fx_t wb_r = FX_ONE, wb_g = FX_ONE, wb_b = FX_ONE;
    sl_ccm_t ccm;
    if (!raw || w <= 0 || h <= 0 || !out) return -1;
    img = sl_image_new(w, h);
    if (!img) return -1;
    blk = black_level > 0 ? black_level : 128;
    white = (1 << 12) - 1;
    ccm.m[0]=FX_ONE; ccm.m[1]=0; ccm.m[2]=0;
    ccm.m[3]=0; ccm.m[4]=FX_ONE; ccm.m[5]=0;
    ccm.m[6]=0; ccm.m[7]=0; ccm.m[8]=FX_ONE;
    for (y = 0; y < h; y++) {
        const uint16_t *prev = raw + (size_t)(y > 0 ? y - 1 : y) * w;
        const uint16_t *curr = raw + (size_t)y * w;
        const uint16_t *next = raw + (size_t)(y < h - 1 ? y + 1 : y) * w;
        demosaic_row(prev, curr, next, y, w, h, blk, white,
                    wb_r, wb_g, wb_b, &ccm,
                    img->data + (size_t)y * w * 3);
    }
    *out = img;
    return 0;
}

/* ---- white balance image ---- */
void sl_raw_white_balance(sl_image *img, fx_t gr, fx_t gg, fx_t gb) {
    int i, n;
    if (!img) return;
    if (gr == 0) gr = FX_ONE;
    if (gg == 0) gg = FX_ONE;
    if (gb == 0) gb = FX_ONE;
    n = img->w * img->h;
    for (i = 0; i < n; i++) {
        fx_t r = sl_srgb8_to_linear(img->data[i*3+0]);
        fx_t g = sl_srgb8_to_linear(img->data[i*3+1]);
        fx_t b = sl_srgb8_to_linear(img->data[i*3+2]);
        sl_wb_apply(gr, gg, gb, &r, &g, &b);
        img->data[i*3+0] = sl_linear_to_srgb8(r);
        img->data[i*3+1] = sl_linear_to_srgb8(g);
        img->data[i*3+2] = sl_linear_to_srgb8(b);
    }
}

/* ---- color convert image ---- */
void sl_raw_color_convert(sl_image *img, const sl_ccm_t *ccm) {
    int i, n;
    sl_ccm_t m;
    if (!img) return;
    if (!ccm) {
        m.m[0]=FX_ONE; m.m[1]=0; m.m[2]=0;
        m.m[3]=0; m.m[4]=FX_ONE; m.m[5]=0;
        m.m[6]=0; m.m[7]=0; m.m[8]=FX_ONE;
        ccm = &m;
    }
    n = img->w * img->h;
    for (i = 0; i < n; i++) {
        fx_t r = sl_srgb8_to_linear(img->data[i*3+0]);
        fx_t g = sl_srgb8_to_linear(img->data[i*3+1]);
        fx_t b = sl_srgb8_to_linear(img->data[i*3+2]);
        sl_ccm_apply(ccm, &r, &g, &b);
        img->data[i*3+0] = sl_linear_to_srgb8(r);
        img->data[i*3+1] = sl_linear_to_srgb8(g);
        img->data[i*3+2] = sl_linear_to_srgb8(b);
    }
}

/* ---- defaults ---- */
void sl_raw_dev_defaults(sl_raw_dev_opts_t *o, const sl_cr2_meta_t *m) {
    int bits;
    if (!o) return;
    memset(o, 0, sizeof *o);
    bits = m ? m->bits_per_sample : 12;
    if (bits <= 0) bits = 12;
    o->black_level = 0; /* auto */
    if (m && m->wb[1] > 0) {
        int g = m->wb[1];
        o->wb_r = (fx_t)(((long)m->wb[0] << 16) / g);
        o->wb_g = FX_ONE;
        o->wb_b = (fx_t)(((long)m->wb[2] << 16) / g);
    } else {
        o->wb_r = FX_ONE; o->wb_g = FX_ONE; o->wb_b = FX_ONE;
    }
    o->ccm.m[0]=FX_ONE; o->ccm.m[1]=0; o->ccm.m[2]=0;
    o->ccm.m[3]=0; o->ccm.m[4]=FX_ONE; o->ccm.m[5]=0;
    o->ccm.m[6]=0; o->ccm.m[7]=0; o->ccm.m[8]=FX_ONE;
    o->tile_h = 8;
    (void)bits;
}

/* ---- streaming develop internals ---- */
typedef struct {
    sl_raw_dev_opts_t opts;
    sl_cr2_meta_t meta;
    int black;
    int white;
    int width;
    int height;
    int rows_received;
    sl_image *out;
    sl_raw_rgb_row_cb cb;
    void *user;
    /* 3-row sliding window for demosaic (no tile double-buffering) */
    uint16_t *rowbuf[3];
    unsigned char *rgb_scratch;
    size_t peak;
} dev_state_t;

static int dev_emit_row(dev_state_t *st, int y, const uint16_t *prev, const uint16_t *curr, const uint16_t *next) {
    if (y < 0 || y >= st->height) return 0;
    demosaic_row(prev, curr, next, y, st->width, st->height,
                st->black, st->white,
                st->opts.wb_r, st->opts.wb_g, st->opts.wb_b, &st->opts.ccm,
                st->rgb_scratch);
    if (st->out) {
        memcpy(st->out->data + (size_t)y * st->width * 3, st->rgb_scratch, (size_t)st->width * 3);
    }
    if (st->cb) {
        if (st->cb(y, st->rgb_scratch, st->width, st->user) != 0) return -1;
    }
    return 0;
}

static int dev_row_cb(int row, const uint16_t *row_pixels, int width, void *user) {
    dev_state_t *st = (dev_state_t *)user;
    int slot = row % 3;
    int prev_slot, curr_slot, next_slot;
    const uint16_t *prev, *curr, *next;
    if (row < 0 || row >= st->height) return 0;
    if (width != st->width) return -1;
    memcpy(st->rowbuf[slot], row_pixels, (size_t)st->width * sizeof(uint16_t));
    st->rows_received = row + 1;

    if (row == 0) return 0; /* need row 1 to demosaic row 0 */

    if (row == 1) {
        /* demosaic row 0: clamp above to row 0 */
        prev = st->rowbuf[0];
        curr = st->rowbuf[0];
        next = st->rowbuf[1];
        if (dev_emit_row(st, 0, prev, curr, next) != 0) return -1;
        if (st->height == 2) {
            /* only 2 rows total: demosaic row 1 now */
            prev = st->rowbuf[0];
            curr = st->rowbuf[1];
            next = st->rowbuf[1];
            if (dev_emit_row(st, 1, prev, curr, next) != 0) return -1;
        }
        return 0;
    }

    /* row >= 2: demosaic row-1 with (row-2,row-1,row) */
    prev_slot = (row - 2) % 3;
    curr_slot = (row - 1) % 3;
    next_slot = row % 3;
    prev = st->rowbuf[prev_slot];
    curr = st->rowbuf[curr_slot];
    next = st->rowbuf[next_slot];
    if (dev_emit_row(st, row - 1, prev, curr, next) != 0) return -1;

    /* if this is the last row, also demosaic it (clamp below) */
    if (row == st->height - 1) {
        prev = st->rowbuf[curr_slot];
        curr = st->rowbuf[next_slot];
        next = st->rowbuf[next_slot];
        if (dev_emit_row(st, row, prev, curr, next) != 0) return -1;
    }
    return 0;
}

static size_t dev_compute_peak(const dev_state_t *st) {
    size_t peak = 0;
    size_t out_bytes = st->out ? (size_t)st->width * (size_t)st->height * 3 : 0;
    size_t rowbuf_bytes = 3u * (size_t)st->width * sizeof(uint16_t);
    size_t rgb_bytes = (size_t)st->width * 3u;
    size_t lj92_rows = 2u * (size_t)st->width * sizeof(uint16_t);
    size_t in_buf = sl_cr2_get_input_buf_size();
    size_t raw_len = (size_t)st->meta.raw_length;
    size_t lj92_peak;
    /* Bounded compressed input: actual buffer is min(configured, entropy/raw len). */
    if (raw_len > 0 && in_buf > raw_len) in_buf = raw_len;
    /* Whole pipeline: output + dev 3-row window + RGB scratch + bounded
     * compressed input buffer + LJ92 prev/cur rows (uint16_t samples). All live
     * simultaneously during decode callback. */
    peak = out_bytes + rowbuf_bytes + rgb_bytes + in_buf + lj92_rows;
    /* Include LJ92 metadata parsing / decoder-init overlap / entropy buffers. */
    lj92_peak = sl_lj92_peak_memory();
    if (lj92_peak > peak) peak = lj92_peak;
    return peak;
}

static int develop_impl(const char *path, sl_image **out, sl_raw_rgb_row_cb cb, void *user) {
    dev_state_t st;
    sl_cr2_meta_t *m = &st.meta;
    int rc;
    int i;
    memset(&st, 0, sizeof st);
    if (!path) return -1;
    if (sl_cr2_parse_metadata(path, m) != 0) return -1;
    if (m->width <= 0 || m->height <= 0) return -1;
    st.width = m->width * m->ljpeg.components;
    if (st.width <= 0) st.width = m->width;
    if (st.width <= 0) st.width = 1;
    st.height = m->height;
    sl_raw_dev_defaults(&st.opts, m);
    if (st.opts.tile_h < 1) st.opts.tile_h = 8;
    if (st.opts.black_level > 0) st.black = st.opts.black_level;
    else {
        int bits = m->bits_per_sample > 0 ? m->bits_per_sample : 12;
        st.black = 1 << (bits > 5 ? bits - 5 : 1);
        if (st.black < 1) st.black = 1;
    }
    st.white = (1 << (m->bits_per_sample > 0 ? m->bits_per_sample : 12)) - 1;
    if (st.white <= st.black) st.white = st.black + 1;
    st.opts.black_level = st.black;

    if (out) {
        st.out = sl_image_new(st.width, st.height);
        if (!st.out) return -1;
    }
    st.cb = cb;
    st.user = user;
    st.rgb_scratch = (unsigned char *)malloc((size_t)st.width * 3u);
    if (!st.rgb_scratch) { sl_image_free(st.out); return -1; }
    for (i = 0; i < 3; i++) {
        st.rowbuf[i] = (uint16_t *)malloc((size_t)st.width * sizeof(uint16_t));
        if (!st.rowbuf[i]) {
            for (i--; i >= 0; i--) free(st.rowbuf[i]);
            free(st.rgb_scratch);
            sl_image_free(st.out);
            return -1;
        }
    }
    st.rows_received = 0;
    st.peak = dev_compute_peak(&st);
    g_peak = st.peak;

    rc = sl_cr2_decode_raw_stream(path, dev_row_cb, &st);
    if (rc != 0) {
        st.peak = dev_compute_peak(&st);
        if (st.peak > g_peak) g_peak = st.peak;
        for (i = 0; i < 3; i++) free(st.rowbuf[i]);
        free(st.rgb_scratch);
        sl_image_free(st.out);
        return -1;
    }
    /* Handle single-row images (row 0 never demosaiced by callback). */
    if (st.rows_received == 1) {
        const uint16_t *r0 = st.rowbuf[0];
        if (dev_emit_row(&st, 0, r0, r0, r0) != 0) {
            st.peak = dev_compute_peak(&st);
            if (st.peak > g_peak) g_peak = st.peak;
            for (i = 0; i < 3; i++) free(st.rowbuf[i]);
            free(st.rgb_scratch);
            sl_image_free(st.out);
            return -1;
        }
    }

    st.peak = dev_compute_peak(&st);
    if (st.peak > g_peak) g_peak = st.peak;
    for (i = 0; i < 3; i++) free(st.rowbuf[i]);
    free(st.rgb_scratch);
    if (out) *out = st.out;
    return 0;
}

int sl_raw_develop_file(const char *path, sl_image **out) {
    return develop_impl(path, out, NULL, NULL);
}

int sl_raw_develop_stream(const char *path, sl_raw_rgb_row_cb cb, void *user) {
    return develop_impl(path, NULL, cb, user);
}

size_t sl_raw_peak_memory(void) { return g_peak; }

/* ---- alias wrappers ---- */
SL_WEAK void sl_raw_black_level_correct(uint16_t *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_black_level(uint16_t *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_black_level_correct(uint16_t *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_raw_subtract_black(uint16_t *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_subtract_black(uint16_t *p, int n, int b){ sl_raw_black_level(p,n,b);}

SL_WEAK int sl_raw_demosaicing(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaic(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaicing(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaic_rggb(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_raw_demosaic_rggb(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_raw_demosaic_to_image(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaic_to_image(const uint16_t *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}

SL_WEAK void sl_raw_wb(sl_image*i,fx_t a,fx_t b,fx_t c){sl_raw_white_balance(i,a,b,c);}
SL_WEAK void sl_raw_apply_wb(sl_image*i,fx_t a,fx_t b,fx_t c){sl_raw_white_balance(i,a,b,c);}
SL_WEAK void sl_white_balance(sl_image*i,fx_t a,fx_t b,fx_t c){sl_raw_white_balance(i,a,b,c);}
SL_WEAK void sl_wb_correct(sl_image*i,fx_t a,fx_t b,fx_t c){sl_raw_white_balance(i,a,b,c);}
SL_WEAK void sl_apply_white_balance(sl_image*i,fx_t a,fx_t b,fx_t c){sl_raw_white_balance(i,a,b,c);}

SL_WEAK void sl_raw_color_conversion(sl_image*i,const sl_ccm_t*c){sl_raw_color_convert(i,c);}
SL_WEAK void sl_color_convert(sl_image*i,const sl_ccm_t*c){sl_raw_color_convert(i,c);}
SL_WEAK void sl_color_conversion(sl_image*i,const sl_ccm_t*c){sl_raw_color_convert(i,c);}
SL_WEAK void sl_raw_ccm_apply(sl_image*i,const sl_ccm_t*c){sl_raw_color_convert(i,c);}

SL_WEAK int sl_raw_develop(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_raw_develop_cr2(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_raw_pipeline(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_raw_pipeline_run(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_raw_process(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_cr2_develop(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_develop_raw(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_develop_cr2(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}
SL_WEAK int sl_raw_dev_develop_file(const char*p,sl_image**o){return sl_raw_develop_file(p,o);}

SL_WEAK int sl_raw_stream(const char*p,sl_raw_rgb_row_cb c,void*u){return sl_raw_develop_stream(p,c,u);}
SL_WEAK int sl_raw_develop_streaming(const char*p,sl_raw_rgb_row_cb c,void*u){return sl_raw_develop_stream(p,c,u);}
SL_WEAK int sl_stream_develop(const char*p,sl_raw_rgb_row_cb c,void*u){return sl_raw_develop_stream(p,c,u);}

SL_WEAK size_t sl_raw_memory_usage(void){return sl_raw_peak_memory();}
SL_WEAK size_t sl_raw_peak_bytes(void){return sl_raw_peak_memory();}
SL_WEAK size_t sl_peak_memory(void){return sl_raw_peak_memory();}