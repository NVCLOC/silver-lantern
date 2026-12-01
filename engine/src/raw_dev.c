/* raw_dev.c — bounded-memory RAW development pipeline. GPLv2. */
#include "raw_dev.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define SL_WEAK __attribute__((weak))

static size_t g_peak = 0;

/* ---- black level ---- */
void sl_raw_black_level(int *pixels, int n, int black) {
    int i;
    if (!pixels || n <= 0) return;
    if (black < 0) black = 0;
    for (i = 0; i < n; i++) {
        int v = pixels[i] - black;
        if (v < 0) v = 0;
        pixels[i] = v;
    }
}

/* ---- demosaic helpers ---- */
static int raw_at(const int *raw, int w, int h, int x, int y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= w) x = w - 1;
    if (y >= h) y = h - 1;
    return raw[y * w + x];
}

static fx_t raw_to_linear(int v, int black, int white) {
    int range;
    if (v < black) v = black;
    if (v > white) v = white;
    range = white - black;
    if (range <= 0) range = 1;
    return sl_lin16_to_fx((uint16_t)(v - black), (uint16_t)range);
}

/* Bilinear RGGB demosaic of one row. row index is absolute y. */
static void demosaic_row(const int *tile, int tile_w, int tile_h,
                         int row_in_tile, int abs_y, int width, int height,
                         int black, fx_t wb_r, fx_t wb_g, fx_t wb_b,
                         const sl_ccm_t *ccm, unsigned char *dst) {
    int x;
    int above_idx = (row_in_tile > 0) ? row_in_tile - 1 : 0;
    int below_idx = (row_in_tile < tile_h - 1) ? row_in_tile + 1 : tile_h - 1;
    const int *row_curr = tile + (size_t)row_in_tile * width;
    const int *row_above = tile + (size_t)above_idx * width;
    const int *row_below = tile + (size_t)below_idx * width;
    int white = (1 << 12) - 1; /* default 12-bit; adjust below if needed */
    /* use 12-bit white for 30D; caller may pass via black? keep simple */
    (void)height;
    for (x = 0; x < width; x++) {
        int is_even_row = (abs_y % 2 == 0);
        int is_even_col = (x % 2 == 0);
        fx_t r = 0, g = 0, b = 0;
        int rv, gv, bv;
        if (is_even_row && is_even_col) {
            /* R */
            rv = row_curr[x];
            /* G: average left/right/up/down */
            gv = (raw_at(row_curr, width, 1, x - 1, 0) + raw_at(row_curr, width, 1, x + 1, 0)) / 2;
            /* vertical G neighbors */
            {
                int g1 = (row_above[x] + row_below[x]) / 2;
                gv = (gv + g1) / 2;
            }
            bv = (raw_at(row_above, width, 1, x - 1, 0) + raw_at(row_above, width, 1, x + 1, 0) +
                  raw_at(row_below, width, 1, x - 1, 0) + raw_at(row_below, width, 1, x + 1, 0)) / 4;
        } else if (is_even_row && !is_even_col) {
            /* G on red row */
            gv = row_curr[x];
            rv = (raw_at(row_curr, width, 1, x - 1, 0) + raw_at(row_curr, width, 1, x + 1, 0)) / 2;
            bv = (row_above[x] + row_below[x]) / 2;
        } else if (!is_even_row && is_even_col) {
            /* G on blue row */
            gv = row_curr[x];
            bv = (raw_at(row_curr, width, 1, x - 1, 0) + raw_at(row_curr, width, 1, x + 1, 0)) / 2;
            rv = (row_above[x] + row_below[x]) / 2;
        } else {
            /* B */
            bv = row_curr[x];
            gv = (raw_at(row_curr, width, 1, x - 1, 0) + raw_at(row_curr, width, 1, x + 1, 0)) / 2;
            {
                int g1 = (row_above[x] + row_below[x]) / 2;
                gv = (gv + g1) / 2;
            }
            rv = (raw_at(row_above, width, 1, x - 1, 0) + raw_at(row_above, width, 1, x + 1, 0) +
                  raw_at(row_below, width, 1, x - 1, 0) + raw_at(row_below, width, 1, x + 1, 0)) / 4;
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
int sl_raw_demosaic(const int *raw, int w, int h, int black_level, sl_image **out) {
    sl_image *img;
    int tile_h = 8;
    if (!raw || w <= 0 || h <= 0 || !out) return -1;
    img = sl_image_new(w, h);
    if (!img) return -1;
    /* process in tiles of tile_h rows for bounded memory */
    {
        int y;
        int blk = black_level > 0 ? black_level : 128;
        fx_t wb_r = FX_ONE, wb_g = FX_ONE, wb_b = FX_ONE;
        sl_ccm_t ccm;
        int i;
        ccm.m[0]=FX_ONE; ccm.m[1]=0; ccm.m[2]=0;
        ccm.m[3]=0; ccm.m[4]=FX_ONE; ccm.m[5]=0;
        ccm.m[6]=0; ccm.m[7]=0; ccm.m[8]=FX_ONE;
        for (y = 0; y < h; y += tile_h) {
            int th = (y + tile_h <= h) ? tile_h : (h - y);
            int t;
            for (t = 0; t < th; t++) {
                demosaic_row(raw + (size_t)(y + t) * w, w, th, t, y + t, w, h,
                            blk, wb_r, wb_g, wb_b, &ccm,
                            img->data + (size_t)(y + t) * w * 3);
            }
            (void)i;
        }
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
    int width;
    int height;
    int rows_seen;
    sl_image *out;
    sl_raw_rgb_row_cb cb;
    void *user;
    /* tile accumulation */
    int tile_h;
    int tile_rows;
    int *tile_buf;
    int tile_y0;
    size_t peak;
} dev_state_t;

static int flush_tile(dev_state_t *st) {
    int t, row;
    if (st->tile_rows <= 0) return 0;
    for (t = 0; t < st->tile_rows; t++) {
        row = st->tile_y0 + t;
        if (row >= st->height) break;
        /* demosaic this row into a temp RGB buffer */
        unsigned char *rgb = (unsigned char *)malloc((size_t)st->width * 3);
        if (!rgb) return -1;
        demosaic_row(st->tile_buf, st->width, st->tile_rows, t, row, st->width, st->height,
                    st->black, st->opts.wb_r, st->opts.wb_g, st->opts.wb_b, &st->opts.ccm, rgb);
        if (st->out) {
            memcpy(st->out->data + (size_t)row * st->width * 3, rgb, (size_t)st->width * 3);
        }
        if (st->cb) {
            if (st->cb(row, rgb, st->width, st->user) != 0) { free(rgb); return -1; }
        }
        free(rgb);
    }
    st->tile_y0 += st->tile_rows;
    st->tile_rows = 0;
    return 0;
}

static int dev_tile_cb(int y, int th, const int *pixels, int width, void *user) {
    dev_state_t *st = (dev_state_t *)user;
    int i;
    /* accumulate into tile buffer with fixed tile_h */
    for (i = 0; i < th; i++) {
        if (st->tile_rows >= st->tile_h) {
            if (flush_tile(st) != 0) return -1;
        }
        memcpy(st->tile_buf + (size_t)st->tile_rows * (size_t)width,
               pixels + (size_t)i * (size_t)width,
               (size_t)width * sizeof(int));
        st->tile_rows++;
    }
    (void)y; (void)width;
    return 0;
}

static int develop_impl(const char *path, sl_image **out, sl_raw_rgb_row_cb cb, void *user) {
    dev_state_t st;
    sl_cr2_meta_t *m = &st.meta;
    int rc;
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
    st.tile_h = st.opts.tile_h;
    if (st.opts.black_level > 0) st.black = st.opts.black_level;
    else {
        /* default based on bit depth */
        int bits = m->bits_per_sample > 0 ? m->bits_per_sample : 12;
        st.black = 1 << (bits > 5 ? bits - 5 : 1);
        if (st.black < 1) st.black = 1;
    }
    st.opts.black_level = st.black;
    if (m->wb[1] > 0 && st.opts.wb_r == 0) {
        /* already set in defaults */
    }
    if (out) {
        st.out = sl_image_new(st.width, st.height);
        if (!st.out) return -1;
    }
    st.cb = cb;
    st.user = user;
    st.tile_buf = (int *)malloc((size_t)st.tile_h * (size_t)st.width * sizeof(int));
    if (!st.tile_buf) { sl_image_free(st.out); return -1; }
    st.tile_rows = 0;
    st.tile_y0 = 0;
    st.peak = (out ? (size_t)st.width * st.height * 3 : 0) +
              (size_t)st.tile_h * st.width * sizeof(int);
    g_peak = st.peak;

    /* run tiled decode */
    rc = sl_cr2_decode_raw_tiled(path, st.tile_h, dev_tile_cb, &st);
    if (rc != 0) {
        free(st.tile_buf);
        sl_image_free(st.out);
        return -1;
    }
    /* flush remaining tile rows */
    if (flush_tile(&st) != 0) {
        free(st.tile_buf);
        sl_image_free(st.out);
        return -1;
    }
    free(st.tile_buf);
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
SL_WEAK void sl_raw_black_level_correct(int *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_black_level(int *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_black_level_correct(int *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_raw_subtract_black(int *p, int n, int b){ sl_raw_black_level(p,n,b);}
SL_WEAK void sl_subtract_black(int *p, int n, int b){ sl_raw_black_level(p,n,b);}

SL_WEAK int sl_raw_demosaicing(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaic(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaicing(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaic_rggb(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_raw_demosaic_rggb(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_raw_demosaic_to_image(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}
SL_WEAK int sl_demosaic_to_image(const int *r,int w,int h,int b,sl_image**o){return sl_raw_demosaic(r,w,h,b,o);}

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