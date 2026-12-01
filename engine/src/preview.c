/* preview.c — see preview.h. GPLv2. Part of Silver Lantern. */
#include "preview.h"
#include "color.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ---------- tiny 5x7 font (ASCII 32..127) ---------- */
static const uint8_t font5x7[96][7] = {
    [' ' - 32] = {0,0,0,0,0,0,0},
    ['!' - 32] = {0x04,0x04,0x04,0x04,0x04,0x00,0x04},
    ['?' - 32] = {0x0E,0x11,0x01,0x02,0x04,0x00,0x04},
    ['.' - 32] = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C},
    ['-' - 32] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    [':' - 32] = {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00},
    ['=' - 32] = {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
    ['/' - 32] = {0x01,0x02,0x04,0x08,0x10,0x00,0x00},
    ['0' - 32] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    ['1' - 32] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    ['2' - 32] = {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
    ['3' - 32] = {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E},
    ['4' - 32] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    ['5' - 32] = {0x1F,0x10,0x10,0x1E,0x01,0x01,0x1E},
    ['6' - 32] = {0x0E,0x10,0x10,0x1E,0x11,0x11,0x0E},
    ['7' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    ['8' - 32] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    ['9' - 32] = {0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E},
    ['A' - 32] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['B' - 32] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    ['C' - 32] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    ['D' - 32] = {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},
    ['E' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    ['F' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    ['G' - 32] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0E},
    ['H' - 32] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['I' - 32] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['J' - 32] = {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    ['K' - 32] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    ['L' - 32] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    ['M' - 32] = {0x11,0x1B,0x15,0x11,0x11,0x11,0x11},
    ['N' - 32] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    ['O' - 32] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['P' - 32] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    ['Q' - 32] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    ['R' - 32] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    ['S' - 32] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    ['T' - 32] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    ['U' - 32] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['V' - 32] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    ['W' - 32] = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    ['X' - 32] = {0x11,0x0A,0x04,0x04,0x04,0x0A,0x11},
    ['Y' - 32] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    ['Z' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
};

static const uint8_t *glyph_for(unsigned char c) {
    if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
    if (c < 32 || c > 127) c = '?';
    if (font5x7[c - 32][0] == 0 && font5x7[c - 32][1] == 0 && font5x7[c - 32][2] == 0 &&
        font5x7[c - 32][3] == 0 && font5x7[c - 32][4] == 0 && font5x7[c - 32][5] == 0 &&
        font5x7[c - 32][6] == 0 && c != ' ') {
        /* unsupported glyph -> '?' */
        c = '?';
    }
    return font5x7[c - 32];
}

void sl_preview_draw_text(sl_image *img, int x, int y, const char *s) {
    int cx = x;
    if (!img || !s) return;
    while (*s) {
        const uint8_t *g = glyph_for(*s);
        int r, c;
        if (cx + 5 > img->w) break;
        for (r = 0; r < 7; r++) {
            for (c = 0; c < 5; c++) {
                if (g[r] & (1 << (4 - c))) {
                    int xx = cx + c, yy = y + r;
                    if (xx >= 0 && xx < img->w && yy >= 0 && yy < img->h) {
                        int idx = (yy * img->w + xx) * 3;
                        img->data[idx+0] = 255;
                        img->data[idx+1] = 255;
                        img->data[idx+2] = 255;
                    }
                }
            }
        }
        cx += 6;
        s++;
    }
}

/* ---------- implementation ---------- */

void sl_preview_downscale(const sl_image *src, sl_image *dst) {
    int x, y;
    if (!src || !dst || !src->data || !dst->data) return;
    for (y = 0; y < dst->h; y++) {
        for (x = 0; x < dst->w; x++) {
            int sx = (x * src->w) / dst->w;
            int sy = (y * src->h) / dst->h;
            if (sx >= src->w) sx = src->w - 1;
            if (sy >= src->h) sy = src->h - 1;
            {
                int si = (sy * src->w + sx) * 3;
                int di = (y * dst->w + x) * 3;
                dst->data[di+0] = src->data[si+0];
                dst->data[di+1] = src->data[si+1];
                dst->data[di+2] = src->data[si+2];
            }
        }
    }
}

void sl_preview_downscale_bilinear(const sl_image *src, sl_image *dst) {
    int x, y, c;
    if (!src || !dst || !src->data || !dst->data) return;
    for (y = 0; y < dst->h; y++) {
        for (x = 0; x < dst->w; x++) {
            int x0 = (x * src->w) / dst->w;
            int y0 = (y * src->h) / dst->h;
            int x1 = x0 + 1; if (x1 >= src->w) x1 = src->w - 1;
            int y1 = y0 + 1; if (y1 >= src->h) y1 = src->h - 1;
            int rx = (x * src->w) % dst->w;
            int ry = (y * src->h) % dst->h;
            int wxx = (rx * FX_ONE) / (dst->w > 0 ? dst->w : 1);
            int wyy = (ry * FX_ONE) / (dst->h > 0 ? dst->h : 1);
            if (wxx < 0) wxx = 0; if (wxx > FX_ONE) wxx = FX_ONE;
            if (wyy < 0) wyy = 0; if (wyy > FX_ONE) wyy = FX_ONE;
            for (c = 0; c < 3; c++) {
                int v00 = src->data[(y0*src->w+x0)*3+c];
                int v10 = src->data[(y0*src->w+x1)*3+c];
                int v01 = src->data[(y1*src->w+x0)*3+c];
                int v11 = src->data[(y1*src->w+x1)*3+c];
                int v = v00 + (int)(((int64_t)(v10-v00)*wxx >> FX_SHIFT));
                int v2 = v01 + (int)(((int64_t)(v11-v01)*wxx >> FX_SHIFT));
                int vv = v + (int)(((int64_t)(v2-v)*wyy >> FX_SHIFT));
                if (vv < 0) vv = 0; if (vv > 255) vv = 255;
                dst->data[(y*dst->w+x)*3+c] = (uint8_t)vv;
            }
        }
    }
}

void sl_preview_downscale_area(const sl_image *src, sl_image *dst) {
    int x, y, c, sx, sy;
    if (!src || !dst || !src->data || !dst->data) return;
    for (y = 0; y < dst->h; y++) {
        for (x = 0; x < dst->w; x++) {
            int x0 = x * src->w / dst->w;
            int y0 = y * src->h / dst->h;
            int x1 = (x + 1) * src->w / dst->w;
            int y1 = (y + 1) * src->h / dst->h;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            if (x1 > src->w) x1 = src->w;
            if (y1 > src->h) y1 = src->h;
            for (c = 0; c < 3; c++) {
                long sum = 0; int cnt = 0;
                for (sy = y0; sy < y1; sy++)
                    for (sx = x0; sx < x1; sx++) {
                        sum += src->data[(sy*src->w+sx)*3+c];
                        cnt++;
                    }
                dst->data[(y*dst->w+x)*3+c] = (uint8_t)(cnt > 0 ? (sum / cnt) : 0);
            }
        }
    }
}

int sl_preview_composite(sl_image *dst, sl_image **frames, int n, sl_blend_t mode, fx_t intensity) {
    int npix, i, px;
    fx_t *acc, *buf;
    sl_expo_t e;
    if (!dst || !frames || n < 1) return -1;
    npix = dst->w * dst->h;
    for (i = 0; i < n; i++) {
        if (!frames[i] || frames[i]->w != dst->w || frames[i]->h != dst->h) return -1;
    }
    acc = (fx_t *)malloc(sizeof(fx_t) * 3 * npix);
    if (!acc) return -1;
    sl_expo_init(&e, acc, npix, mode);
    if (mode == SL_BLEND_WEIGHTED) sl_expo_set_weight(&e, intensity);
    if (mode == SL_BLEND_ADD) sl_expo_set_gain(&e, intensity);
    else sl_expo_set_gain(&e, FX_ONE);
    buf = (fx_t *)malloc(sizeof(fx_t) * 3 * npix);
    if (!buf) { free(acc); return -1; }
    for (i = 0; i < n; i++) {
        for (px = 0; px < 3 * npix; px++)
            buf[px] = sl_srgb8_to_linear(frames[i]->data[px]);
        sl_expo_add_frame(&e, buf);
    }
    sl_expo_finalize(&e);
    for (px = 0; px < 3 * npix; px++)
        dst->data[px] = sl_linear_to_srgb8(acc[px]);
    free(buf);
    free(acc);
    return 0;
}

void sl_preview_apply_film(sl_image *dst, const sl_film_t *film, uint32_t seed) {
    if (!dst || !film) return;
    sl_film_render_image(film, dst, seed);
}

void sl_preview_draw_histogram(sl_image *dst, const sl_image *src) {
    int hist[256];
    int i, n, maxh = 1;
    int x0, y0, bw = 64, bh = 32;
    if (!dst) return;
    for (i = 0; i < 256; i++) hist[i] = 0;
    if (src && src->data) {
        n = src->w * src->h;
        for (i = 0; i < n; i++) {
            int l = (src->data[3*i]*77 + src->data[3*i+1]*150 + src->data[3*i+2]*29) >> 8;
            hist[l]++;
        }
    }
    for (i = 0; i < 256; i++) if (hist[i] > maxh) maxh = hist[i];
    x0 = dst->w - bw - 2;
    y0 = dst->h - bh - 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    /* background */
    for (i = 0; i < bh; i++) {
        int x;
        for (x = 0; x < bw; x++) {
            int idx = ((y0 + i) * dst->w + (x0 + x)) * 3;
            if ((y0+i) < dst->h && (x0+x) < dst->w) {
                dst->data[idx+0] = 20; dst->data[idx+1] = 20; dst->data[idx+2] = 20;
            }
        }
    }
    /* bars: aggregate 4 bins per column */
    for (i = 0; i < bw; i++) {
        int bin = i * 4;
        int hgt = 0, k;
        for (k = 0; k < 4; k++) hgt += hist[bin + k];
        hgt = (hgt * bh) / (maxh * 4);
        if (hgt > bh) hgt = bh;
        for (k = 0; k < hgt; k++) {
            int xx = x0 + i, yy = y0 + (bh - 1 - k);
            if (xx >= 0 && xx < dst->w && yy >= 0 && yy < dst->h) {
                int idx = (yy * dst->w + xx) * 3;
                dst->data[idx+0] = 200; dst->data[idx+1] = 200; dst->data[idx+2] = 200;
            }
        }
    }
}

void sl_preview_draw_exposure(sl_image *dst, int iso, int shutter_us, int aperture_x10, int wb_kelvin) {
    char buf[96];
    if (!dst) return;
    snprintf(buf, sizeof(buf), "ISO %d T=%dUS F=%d.%d WB=%dK",
             iso, shutter_us, aperture_x10 / 10, aperture_x10 % 10, wb_kelvin);
    sl_preview_draw_text(dst, 4, 4, buf);
}

void sl_preview_draw_profile(sl_image *dst, const char *name) {
    char buf[64];
    if (!dst) return;
    snprintf(buf, sizeof(buf), "PROFILE: %s", name ? name : "?");
    sl_preview_draw_text(dst, 4, dst->h - 12, buf);
}

int sl_preview_render(sl_image *dst, sl_image **frames, int nframes, sl_blend_t mode,
                       const sl_film_t *film, const sl_preview_opts_t *opts,
                       int iso, int shutter_us, int aperture_x10, int wb_kelvin,
                       uint32_t seed) {
    sl_image **pf;
    fx_t intensity = FX_ONE;
    int i, rc, free_pf = 0;
    if (!dst || !frames || nframes < 1) return -1;
    if (opts) {
        if (opts->blend_intensity > 0) intensity = opts->blend_intensity;
    }
    pf = (sl_image **)malloc(sizeof(sl_image *) * nframes);
    if (!pf) return -1;
    for (i = 0; i < nframes; i++) {
        if (!frames[i]) {
            free(pf);
            return -1;
        }
        if (frames[i]->w == dst->w && frames[i]->h == dst->h) {
            pf[i] = frames[i];
        } else {
            pf[i] = sl_image_new(dst->w, dst->h);
            if (!pf[i]) { 
                for (i--; i >= 0; i++) if (pf[i] != frames[i]) sl_image_free(pf[i]);
                free(pf); return -1;
            }
            if (opts && opts->downscale_mode == 1) sl_preview_downscale_bilinear(frames[i], pf[i]);
            else if (opts && opts->downscale_mode == 2) sl_preview_downscale_area(frames[i], pf[i]);
            else sl_preview_downscale(frames[i], pf[i]);
            free_pf = 1;
        }
    }
    rc = sl_preview_composite(dst, pf, nframes, mode, intensity);
    if (rc != 0) {
        if (free_pf) for (i = 0; i < nframes; i++) if (pf[i] != frames[i]) sl_image_free(pf[i]);
        free(pf);
        return rc;
    }
    if (film) sl_preview_apply_film(dst, film, seed);
    if (opts) {
        if (opts->show_histogram)
            sl_preview_draw_histogram(dst, pf[0]);
        if (opts->show_exposure)
            sl_preview_draw_exposure(dst, iso, shutter_us, aperture_x10, wb_kelvin);
        if (opts->show_profile && film && film->p)
            sl_preview_draw_profile(dst, film->p->name);
    }
    if (free_pf) for (i = 0; i < nframes; i++) if (pf[i] != frames[i]) sl_image_free(pf[i]);
    free(pf);
    return 0;
}