/* sl_fx16.c — see sl_fx16.h. 16-bit precision and bounded-memory streaming
 * extensions for the experimental film look engine. GPLv2. Part of Silver Lantern.
 */
#include "sl_fx16.h"
#include "../../src/color.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SL_FX_STREAM_DEFAULT_BAND 64

/* ----------------------------------------------------- 16-bit sRGB tables */

static fx_t     g_srgb16_to_lin[65536];
static uint16_t g_lin_to_srgb16[65537];
static int      g_srgb16_ready = 0;

static void fx16_tables_init(void) {
    int i;
    if (g_srgb16_ready) return;
    for (i = 0; i < 65536; i++) {
        double x = (double)i / 65535.0;
        double lin = (x <= 0.04045) ? (x / 12.92) : pow((x + 0.055) / 1.055, 2.4);
        long v = (long)floor(lin * (double)FX_ONE + 0.5);
        if (v < 0) v = 0;
        if (v > FX_ONE) v = FX_ONE;
        g_srgb16_to_lin[i] = (fx_t)v;
    }
    for (i = 0; i <= FX_ONE; i++) {
        double c = (double)i / (double)FX_ONE;
        double enc = (c <= 0.0031308) ? (c * 12.92) : (1.055 * pow(c, 1.0 / 2.4) - 0.055);
        long v = (long)floor(enc * 65535.0 + 0.5);
        if (v < 0) v = 0;
        if (v > 65535) v = 65535;
        g_lin_to_srgb16[i] = (uint16_t)v;
    }
    g_srgb16_ready = 1;
}

fx_t sl_fx16_srgb16_to_linear(uint16_t s) {
    if (!g_srgb16_ready) fx16_tables_init();
    return g_srgb16_to_lin[s];
}

uint16_t sl_fx16_linear_to_srgb16(fx_t lin) {
    if (!g_srgb16_ready) fx16_tables_init();
    if (lin <= 0) return 0;
    if (lin >= FX_ONE) return 65535;
    return g_lin_to_srgb16[lin];
}

/* ----------------------------------------------------- shared primitives */

static uint32_t fx_hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16; return x;
}

static int fx_halo(const sl_fx_t *f) {
    int rmax = 0;
    if (f->has_hal && f->r_hal > rmax) rmax = f->r_hal;
    if (f->has_bloom && f->r_bloom > rmax) rmax = f->r_bloom;
    if (f->has_veil && f->r_veil > rmax) rmax = f->r_veil;
    return 3 * rmax;
}

static int fx_thresh16(fx_t threshold) {
    int64_t v = ((int64_t)threshold * 65535 + FX_HALF) >> FX_SHIFT;
    return (int)iclamp((int32_t)v, 0, 65535);
}

static int map_coord(int pos, int origin, int img_len, int buf_len) {
    int a = iclamp(origin + pos, 0, img_len - 1);
    int idx = a - origin;
    if (idx < 0) idx = 0;
    else if (idx >= buf_len) idx = buf_len - 1;
    return idx;
}

/* ------------------------------------------ O(1) exact separable box blur */

static void blur_h_u8(const uint8_t *src, uint8_t *dst, int sw, int sh,
                      int r, int imgw, int ox) {
    int j, i, k;
    uint32_t win = (uint32_t)(2 * r + 1);
    for (j = 0; j < sh; j++) {
        const uint8_t *srow = src + (size_t)j * (size_t)sw;
        uint8_t *drow = dst + (size_t)j * (size_t)sw;
        uint32_t sum = 0;
        for (k = -r; k <= r; k++) sum += srow[map_coord(k, ox, imgw, sw)];
        for (i = 0; i < sw; i++) {
            drow[i] = (uint8_t)(sum / win);
            if (i + 1 < sw) {
                sum -= srow[map_coord(i - r, ox, imgw, sw)];
                sum += srow[map_coord(i + 1 + r, ox, imgw, sw)];
            }
        }
    }
}

static void blur_v_u8(const uint8_t *src, uint8_t *dst, uint32_t *col_sum,
                      int sw, int sh, int r, int imgh, int oy) {
    int j, i, k;
    uint32_t win = (uint32_t)(2 * r + 1);
    memset(col_sum, 0, (size_t)sw * sizeof(uint32_t));
    for (k = -r; k <= r; k++) {
        const uint8_t *srow = src + (size_t)map_coord(k, oy, imgh, sh) * (size_t)sw;
        for (i = 0; i < sw; i++) col_sum[i] += srow[i];
    }
    for (j = 0; j < sh; j++) {
        uint8_t *drow = dst + (size_t)j * (size_t)sw;
        for (i = 0; i < sw; i++) drow[i] = (uint8_t)(col_sum[i] / win);
        if (j + 1 < sh) {
            int sub_idx = map_coord(j - r, oy, imgh, sh);
            int add_idx = map_coord(j + 1 + r, oy, imgh, sh);
            if (sub_idx != add_idx) {
                const uint8_t *s_sub = src + (size_t)sub_idx * (size_t)sw;
                const uint8_t *s_add = src + (size_t)add_idx * (size_t)sw;
                for (i = 0; i < sw; i++) col_sum[i] += (uint32_t)s_add[i] - (uint32_t)s_sub[i];
            }
        }
    }
}

static void blur3_u8(uint8_t *mask, uint8_t *tmp, uint32_t *col_sum,
                     int sw, int sh, int r, int imgw, int imgh, int ox, int oy) {
    int pass;
    if (r < 1) return;
    for (pass = 0; pass < 3; pass++) {
        blur_h_u8(mask, tmp, sw, sh, r, imgw, ox);
        blur_v_u8(tmp, mask, col_sum, sw, sh, r, imgh, oy);
    }
}

static void build_mask_u8(uint8_t *mask, const uint8_t *s, int sw, int sh, int t8) {
    size_t i, n = (size_t)sw * (size_t)sh;
    int span = 255 - t8;
    for (i = 0; i < n; i++) {
        int l = (s[3 * i + 0] * 77 + s[3 * i + 1] * 150 + s[3 * i + 2] * 29) >> 8;
        mask[i] = (uint8_t)(l > t8 ? (l - t8) * 255 / span : 0);
    }
}

static void blur_h_u16(const uint16_t *src, uint16_t *dst, int sw, int sh,
                       int r, int imgw, int ox) {
    int j, i, k;
    uint32_t win = (uint32_t)(2 * r + 1);
    uint32_t half = win / 2u;
    for (j = 0; j < sh; j++) {
        const uint16_t *srow = src + (size_t)j * (size_t)sw;
        uint16_t *drow = dst + (size_t)j * (size_t)sw;
        uint32_t sum = 0;
        for (k = -r; k <= r; k++) sum += srow[map_coord(k, ox, imgw, sw)];
        for (i = 0; i < sw; i++) {
            drow[i] = (uint16_t)((sum + half) / win);
            if (i + 1 < sw) {
                sum -= srow[map_coord(i - r, ox, imgw, sw)];
                sum += srow[map_coord(i + 1 + r, ox, imgw, sw)];
            }
        }
    }
}

static void blur_v_u16(const uint16_t *src, uint16_t *dst, uint32_t *col_sum,
                       int sw, int sh, int r, int imgh, int oy) {
    int j, i, k;
    uint32_t win = (uint32_t)(2 * r + 1);
    uint32_t half = win / 2u;
    memset(col_sum, 0, (size_t)sw * sizeof(uint32_t));
    for (k = -r; k <= r; k++) {
        const uint16_t *srow = src + (size_t)map_coord(k, oy, imgh, sh) * (size_t)sw;
        for (i = 0; i < sw; i++) col_sum[i] += srow[i];
    }
    for (j = 0; j < sh; j++) {
        uint16_t *drow = dst + (size_t)j * (size_t)sw;
        for (i = 0; i < sw; i++) drow[i] = (uint16_t)((col_sum[i] + half) / win);
        if (j + 1 < sh) {
            int sub_idx = map_coord(j - r, oy, imgh, sh);
            int add_idx = map_coord(j + 1 + r, oy, imgh, sh);
            if (sub_idx != add_idx) {
                const uint16_t *s_sub = src + (size_t)sub_idx * (size_t)sw;
                const uint16_t *s_add = src + (size_t)add_idx * (size_t)sw;
                for (i = 0; i < sw; i++) col_sum[i] += (uint32_t)s_add[i] - (uint32_t)s_sub[i];
            }
        }
    }
}

static void blur3_u16(uint16_t *mask, uint16_t *tmp, uint32_t *col_sum,
                      int sw, int sh, int r, int imgw, int imgh, int ox, int oy) {
    int pass;
    if (r < 1) return;
    for (pass = 0; pass < 3; pass++) {
        blur_h_u16(mask, tmp, sw, sh, r, imgw, ox);
        blur_v_u16(tmp, mask, col_sum, sw, sh, r, imgh, oy);
    }
}

static void build_mask_u16(uint16_t *mask, const uint16_t *s, int sw, int sh, int t16) {
    size_t i, n = (size_t)sw * (size_t)sh;
    uint32_t span = (uint32_t)(65535 - t16);
    for (i = 0; i < n; i++) {
        uint32_t l = ((uint32_t)s[3 * i + 0] * 77u +
                      (uint32_t)s[3 * i + 1] * 150u +
                      (uint32_t)s[3 * i + 2] * 29u) >> 8;
        if ((int)l > t16) {
            uint64_t num = (uint64_t)(l - (uint32_t)t16) * 65535u;
            mask[i] = (uint16_t)(num / span);
        } else {
            mask[i] = 0;
        }
    }
}

/* ------------------------------------------- 16-bit rectangular renderer */

int sl_fx16_render_rect(const sl_fx_t *f, const uint16_t *src, uint16_t *dst,
                        int imgw, int imgh, uint32_t seed,
                        int x0, int y0, int w, int h) {
    const sl_fx_params_t *p;
    int halo, sw, sh, i, j, x, y;
    int t_hal16, t_bloom16, t_veil16;
    int has_hal16, has_bloom16, has_veil16;
    size_t np;
    uint16_t *s_plane = NULL, *w_plane = NULL;
    uint16_t *m_hal = NULL, *m_bloom = NULL, *m_veil = NULL, *tmp = NULL;
    uint32_t *col_sum = NULL;
    int rc = -1;

    if (!f || !f->p || !src || !dst || src == dst) return -1;
    if (imgw <= 0 || imgh <= 0 || w < 0 || h < 0) return -1;
    if (w == 0 || h == 0) return 0;
    if (x0 < 0 || y0 < 0 || x0 + w > imgw || y0 + h > imgh) return -1;
    p = f->p;

    t_hal16 = fx_thresh16(p->halation_threshold);
    t_bloom16 = fx_thresh16(p->bloom_threshold);
    t_veil16 = fx_thresh16(p->bloom_veil_threshold);
    has_hal16 = p->halation_intensity > 0 && t_hal16 < 65535;
    has_bloom16 = p->bloom_intensity > 0 && t_bloom16 < 65535;
    has_veil16 = p->bloom_veil > 0 && t_veil16 < 65535;

    {
        int rmax = 0;
        if (has_hal16 && f->r_hal > rmax) rmax = f->r_hal;
        if (has_bloom16 && f->r_bloom > rmax) rmax = f->r_bloom;
        if (has_veil16 && f->r_veil > rmax) rmax = f->r_veil;
        halo = 3 * rmax;
    }
    sw = w + 2 * halo;
    sh = h + 2 * halo;
    np = (size_t)sw * (size_t)sh;

    s_plane = (uint16_t *)malloc(np * 3u * sizeof(uint16_t));
    w_plane = (uint16_t *)malloc(np * sizeof(uint16_t));
    if (!s_plane || !w_plane) goto done;
    if (has_hal16 || has_bloom16 || has_veil16) {
        tmp = (uint16_t *)malloc(np * sizeof(uint16_t));
        col_sum = (uint32_t *)malloc((size_t)sw * sizeof(uint32_t));
        if (!tmp || !col_sum) goto done;
    }
    if (has_hal16) { m_hal = (uint16_t *)malloc(np * sizeof(uint16_t)); if (!m_hal) goto done; }
    if (has_bloom16) { m_bloom = (uint16_t *)malloc(np * sizeof(uint16_t)); if (!m_bloom) goto done; }
    if (has_veil16) { m_veil = (uint16_t *)malloc(np * sizeof(uint16_t)); if (!m_veil) goto done; }

    for (j = 0; j < sh; j++) {
        int ay = iclamp(y0 - halo + j, 0, imgh - 1);
        for (i = 0; i < sw; i++) {
            int ax = iclamp(x0 - halo + i, 0, imgw - 1);
            const uint16_t *px = src + ((size_t)ay * (size_t)imgw + (size_t)ax) * 3u;
            uint16_t *so = s_plane + ((size_t)j * (size_t)sw + (size_t)i) * 3u;
            fx_t r = sl_fx16_srgb16_to_linear(px[0]);
            fx_t g = sl_fx16_srgb16_to_linear(px[1]);
            fx_t b = sl_fx16_srgb16_to_linear(px[2]);
            fx_t l;
            sl_fx_pixel(f, &r, &g, &b);
            l = sl_luma(r, g, b);
            so[0] = sl_fx16_linear_to_srgb16(r);
            so[1] = sl_fx16_linear_to_srgb16(g);
            so[2] = sl_fx16_linear_to_srgb16(b);
            w_plane[(size_t)j * (size_t)sw + (size_t)i] =
                (uint16_t)(((int64_t)sl_fx_grain_weight(p, l) * 65535 + FX_HALF) >> FX_SHIFT);
        }
    }

    if (has_hal16) {
        build_mask_u16(m_hal, s_plane, sw, sh, t_hal16);
        blur3_u16(m_hal, tmp, col_sum, sw, sh, f->r_hal, imgw, imgh, x0 - halo, y0 - halo);
    }
    if (has_bloom16) {
        build_mask_u16(m_bloom, s_plane, sw, sh, t_bloom16);
        blur3_u16(m_bloom, tmp, col_sum, sw, sh, f->r_bloom, imgw, imgh, x0 - halo, y0 - halo);
    }
    if (has_veil16) {
        build_mask_u16(m_veil, s_plane, sw, sh, t_veil16);
        blur3_u16(m_veil, tmp, col_sum, sw, sh, f->r_veil, imgw, imgh, x0 - halo, y0 - halo);
    }

    for (y = 0; y < h; y++) {
        int sy = y + halo;
        int ay = y0 + y;
        for (x = 0; x < w; x++) {
            int sx = x + halo;
            int ax = x0 + x;
            size_t si = (size_t)sy * (size_t)sw + (size_t)sx;
            size_t di = ((size_t)ay * (size_t)imgw + (size_t)ax) * 3u;
            int c0 = s_plane[si * 3u + 0];
            int c1 = s_plane[si * 3u + 1];
            int c2 = s_plane[si * 3u + 2];
            int add_r = 0, add_g = 0, add_b = 0;

            if (has_hal16) {
                int add = (int)(((int64_t)p->halation_intensity * m_hal[si]) >> FX_SHIFT);
                add_r += add;
                add_g += (int)(((int64_t)add * p->halation_red_shift) >> FX_SHIFT);
                add_b += add >> 4;
            }
            if (has_bloom16) {
                int add = (int)(((int64_t)p->bloom_intensity * m_bloom[si]) >> FX_SHIFT);
                add_r += add; add_g += add; add_b += add;
            }
            if (has_veil16) {
                int add = (int)(((int64_t)p->bloom_veil * m_veil[si]) >> FX_SHIFT);
                add_r += add; add_g += add; add_b += add;
            }
            c0 = iclamp(c0 + add_r, 0, 65535);
            c1 = iclamp(c1 + add_g, 0, 65535);
            c2 = iclamp(c2 + add_b, 0, 65535);

            if (f->has_grain) {
                uint32_t hh = (uint32_t)(ax / f->gs) * 73856093u ^
                              (uint32_t)(ay / f->gs) * 19349663u ^ seed;
                int nz = (int)(fx_hash32(hh) & 0xFFFFu) - 32768;
                int64_t iw = ((int64_t)p->grain_intensity * (int64_t)w_plane[si]) >> FX_SHIFT;
                int amt = (int)((iw * (int64_t)nz) / 65535);
                c0 = iclamp(c0 + amt, 0, 65535);
                c1 = iclamp(c1 + amt, 0, 65535);
                c2 = iclamp(c2 + amt, 0, 65535);
            }
            dst[di + 0] = (uint16_t)c0;
            dst[di + 1] = (uint16_t)c1;
            dst[di + 2] = (uint16_t)c2;
        }
    }
    rc = 0;

done:
    free(s_plane); free(w_plane); free(tmp); free(col_sum);
    free(m_hal); free(m_bloom); free(m_veil);
    return rc;
}

int sl_fx16_render_image(const sl_fx_t *f, const uint16_t *src, uint16_t *dst,
                         int imgw, int imgh, uint32_t seed) {
    return sl_fx16_render_rect(f, src, dst, imgw, imgh, seed, 0, 0, imgw, imgh);
}

/* ------------------------------------------- bounded-memory 8-bit stream */

struct sl_fx_stream {
    int width, height;
    int band_h, halo, sh_max;
    const sl_fx_t *f;
    uint32_t seed;
    sl_fx_emit8_fn emit;
    void *user;
    int i8;
    int next_push;
    int emit_y0, emit_y1;
    int filled;
    int failed;
    size_t footprint;
    uint8_t *s_plane;
    uint8_t *w_plane;
    uint8_t *tmp;
    uint8_t *m_hal, *m_bloom, *m_veil;
    uint8_t *out_row;
    uint32_t *col_sum;
};

static int stream_choose_band(int height, int halo, int req_band) {
    int bh;
    if (halo == 0) return 1;
    bh = req_band > 0 ? req_band : SL_FX_STREAM_DEFAULT_BAND;
    if (bh > height) bh = height;
    if (bh < 1) bh = 1;
    return bh;
}

size_t sl_fx_stream_footprint(int width, int height, const sl_fx_t *f) {
    int halo, bh, sh;
    size_t np, total;
    if (!f || !f->p || width <= 0 || height <= 0) return 0;
    halo = fx_halo(f);
    bh = stream_choose_band(height, halo, 0);
    sh = bh + 2 * halo;
    np = (size_t)width * (size_t)sh;
    total = sizeof(sl_fx_stream_t) + np * 3u + np + (size_t)width * 3u;
    if (f->has_hal || f->has_bloom || f->has_veil)
        total += np + (size_t)width * sizeof(uint32_t);
    if (f->has_hal) total += np;
    if (f->has_bloom) total += np;
    if (f->has_veil) total += np;
    return total;
}

static int fx8_emit_band(sl_fx_stream_t *s) {
    const sl_fx_t *f = s->f;
    const sl_fx_params_t *p = f->p;
    int W = s->width, H = s->height;
    int y0 = s->emit_y0, y1 = s->emit_y1;
    int h = y1 - y0;
    int halo = s->halo;
    int sh = h + 2 * halo;
    int y, x;

    if (f->has_hal) {
        build_mask_u8(s->m_hal, s->s_plane, W, sh, f->t_hal8);
        blur3_u8(s->m_hal, s->tmp, s->col_sum, W, sh, f->r_hal, W, H, 0, y0 - halo);
    }
    if (f->has_bloom) {
        build_mask_u8(s->m_bloom, s->s_plane, W, sh, f->t_bloom8);
        blur3_u8(s->m_bloom, s->tmp, s->col_sum, W, sh, f->r_bloom, W, H, 0, y0 - halo);
    }
    if (f->has_veil) {
        build_mask_u8(s->m_veil, s->s_plane, W, sh, f->t_veil8);
        blur3_u8(s->m_veil, s->tmp, s->col_sum, W, sh, f->r_veil, W, H, 0, y0 - halo);
    }

    for (y = 0; y < h; y++) {
        int sy = y + halo;
        int ay = y0 + y;
        for (x = 0; x < W; x++) {
            size_t si = (size_t)sy * (size_t)W + (size_t)x;
            int c0 = s->s_plane[si * 3u + 0];
            int c1 = s->s_plane[si * 3u + 1];
            int c2 = s->s_plane[si * 3u + 2];
            int add_r = 0, add_g = 0, add_b = 0;

            if (f->has_hal) {
                int add = (int)(((int64_t)p->halation_intensity * s->m_hal[si]) >> FX_SHIFT);
                add_r += add;
                add_g += (int)(((int64_t)add * p->halation_red_shift) >> FX_SHIFT);
                add_b += add >> 4;
            }
            if (f->has_bloom) {
                int add = (int)(((int64_t)p->bloom_intensity * s->m_bloom[si]) >> FX_SHIFT);
                add_r += add; add_g += add; add_b += add;
            }
            if (f->has_veil) {
                int add = (int)(((int64_t)p->bloom_veil * s->m_veil[si]) >> FX_SHIFT);
                add_r += add; add_g += add; add_b += add;
            }
            c0 = iclamp(c0 + add_r, 0, 255);
            c1 = iclamp(c1 + add_g, 0, 255);
            c2 = iclamp(c2 + add_b, 0, 255);

            if (f->has_grain) {
                uint32_t hh = (uint32_t)(x / f->gs) * 73856093u ^
                              (uint32_t)(ay / f->gs) * 19349663u ^ s->seed;
                int nz = (int)(fx_hash32(hh) & 0xFFu) - 128;
                int w8 = s->w_plane[si];
                int amt = (int)(((int64_t)s->i8 * w8 * nz) / 65025);
                c0 = iclamp(c0 + amt, 0, 255);
                c1 = iclamp(c1 + amt, 0, 255);
                c2 = iclamp(c2 + amt, 0, 255);
            }
            s->out_row[(size_t)x * 3u + 0] = (uint8_t)c0;
            s->out_row[(size_t)x * 3u + 1] = (uint8_t)c1;
            s->out_row[(size_t)x * 3u + 2] = (uint8_t)c2;
        }
        if (s->emit(ay, s->out_row, W, s->user) != 0) {
            s->failed = 1;
            return -1;
        }
    }
    return 0;
}

static void fx8_advance_band(sl_fx_stream_t *s) {
    int shift = s->emit_y1 - s->emit_y0;
    size_t row3 = (size_t)s->width * 3u;
    size_t row1 = (size_t)s->width;
    s->filled -= shift;
    if (s->filled > 0 && s->emit_y1 < s->height) {
        memmove(s->s_plane, s->s_plane + (size_t)shift * row3, (size_t)s->filled * row3);
        memmove(s->w_plane, s->w_plane + (size_t)shift * row1, (size_t)s->filled * row1);
    }
    s->emit_y0 = s->emit_y1;
    s->emit_y1 = s->emit_y0 + s->band_h;
    if (s->emit_y1 > s->height) s->emit_y1 = s->height;
}

sl_fx_stream_t *sl_fx_stream_new_band(int width, int height, int band_h,
                                      const sl_fx_t *f, uint32_t seed,
                                      sl_fx_emit8_fn emit, void *user) {
    sl_fx_stream_t *s;
    int halo, bh, sh;
    size_t np;
    if (!f || !f->p || !emit || width <= 0 || height <= 0) return NULL;
    s = (sl_fx_stream_t *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    halo = fx_halo(f);
    bh = stream_choose_band(height, halo, band_h);
    sh = bh + 2 * halo;
    np = (size_t)width * (size_t)sh;

    s->width = width;
    s->height = height;
    s->band_h = bh;
    s->halo = halo;
    s->sh_max = sh;
    s->f = f;
    s->seed = seed;
    s->emit = emit;
    s->user = user;
    s->i8 = iclamp((int)(((int64_t)f->p->grain_intensity * 255) >> FX_SHIFT), 0, 255);
    s->emit_y0 = 0;
    s->emit_y1 = bh < height ? bh : height;

    s->s_plane = (uint8_t *)malloc(np * 3u);
    s->w_plane = (uint8_t *)malloc(np);
    s->out_row = (uint8_t *)malloc((size_t)width * 3u);
    if (!s->s_plane || !s->w_plane || !s->out_row) { sl_fx_stream_free(s); return NULL; }
    s->footprint = sizeof(*s) + np * 3u + np + (size_t)width * 3u;

    if (f->has_hal || f->has_bloom || f->has_veil) {
        s->tmp = (uint8_t *)malloc(np);
        s->col_sum = (uint32_t *)malloc((size_t)width * sizeof(uint32_t));
        if (!s->tmp || !s->col_sum) { sl_fx_stream_free(s); return NULL; }
        s->footprint += np + (size_t)width * sizeof(uint32_t);
    }
    if (f->has_hal) {
        s->m_hal = (uint8_t *)malloc(np);
        if (!s->m_hal) { sl_fx_stream_free(s); return NULL; }
        s->footprint += np;
    }
    if (f->has_bloom) {
        s->m_bloom = (uint8_t *)malloc(np);
        if (!s->m_bloom) { sl_fx_stream_free(s); return NULL; }
        s->footprint += np;
    }
    if (f->has_veil) {
        s->m_veil = (uint8_t *)malloc(np);
        if (!s->m_veil) { sl_fx_stream_free(s); return NULL; }
        s->footprint += np;
    }
    return s;
}

sl_fx_stream_t *sl_fx_stream_new(int width, int height, const sl_fx_t *f,
                                 uint32_t seed, sl_fx_emit8_fn emit, void *user) {
    return sl_fx_stream_new_band(width, height, 0, f, seed, emit, user);
}

int sl_fx_stream_push(sl_fx_stream_t *s, int y, const uint8_t *rgb, int width) {
    int x, slot;
    uint8_t *so;
    uint8_t *wo;
    if (!s || !rgb || s->failed || width != s->width || y != s->next_push || y >= s->height)
        return -1;
    slot = (y == 0) ? s->halo : s->filled;
    so = s->s_plane + (size_t)slot * (size_t)width * 3u;
    wo = s->w_plane + (size_t)slot * (size_t)width;
    for (x = 0; x < width; x++) {
        fx_t r = sl_srgb8_to_linear(rgb[(size_t)x * 3u + 0]);
        fx_t g = sl_srgb8_to_linear(rgb[(size_t)x * 3u + 1]);
        fx_t b = sl_srgb8_to_linear(rgb[(size_t)x * 3u + 2]);
        fx_t l;
        sl_fx_pixel(s->f, &r, &g, &b);
        l = sl_luma(r, g, b);
        so[(size_t)x * 3u + 0] = sl_linear_to_srgb8(r);
        so[(size_t)x * 3u + 1] = sl_linear_to_srgb8(g);
        so[(size_t)x * 3u + 2] = sl_linear_to_srgb8(b);
        wo[x] = (uint8_t)(((int64_t)sl_fx_grain_weight(s->f->p, l) * 255) >> FX_SHIFT);
    }
    if (y == 0) {
        int j;
        for (j = 0; j < s->halo; j++) {
            memcpy(s->s_plane + (size_t)j * (size_t)width * 3u, so, (size_t)width * 3u);
            memcpy(s->w_plane + (size_t)j * (size_t)width, wo, (size_t)width);
        }
        s->filled = s->halo + 1;
    } else {
        s->filled++;
    }
    s->next_push++;

    while (s->emit_y0 < s->height &&
           s->filled >= (s->emit_y1 - s->emit_y0) + 2 * s->halo) {
        if (fx8_emit_band(s) != 0) return -1;
        fx8_advance_band(s);
    }
    return 0;
}

int sl_fx_stream_finish(sl_fx_stream_t *s) {
    if (!s || s->failed || s->next_push != s->height) return -1;
    while (s->emit_y0 < s->height) {
        int need = (s->emit_y1 - s->emit_y0) + 2 * s->halo;
        int last = s->filled - 1;
        size_t row3 = (size_t)s->width * 3u;
        size_t row1 = (size_t)s->width;
        while (s->filled < need) {
            memcpy(s->s_plane + (size_t)s->filled * row3,
                   s->s_plane + (size_t)last * row3, row3);
            memcpy(s->w_plane + (size_t)s->filled * row1,
                   s->w_plane + (size_t)last * row1, row1);
            s->filled++;
        }
        if (fx8_emit_band(s) != 0) return -1;
        fx8_advance_band(s);
    }
    return 0;
}

void sl_fx_stream_free(sl_fx_stream_t *s) {
    if (!s) return;
    free(s->s_plane); free(s->w_plane); free(s->tmp);
    free(s->m_hal); free(s->m_bloom); free(s->m_veil);
    free(s->out_row); free(s->col_sum);
    free(s);
}

size_t sl_fx_stream_peak_memory(const sl_fx_stream_t *s) {
    return s ? s->footprint : 0;
}

/* ------------------------------------------ bounded-memory 16-bit stream */

struct sl_fx16_stream {
    int width, height;
    int band_h, halo, sh_max;
    const sl_fx_t *f;
    uint32_t seed;
    sl_fx_emit16_fn emit;
    void *user;
    int t_hal16, t_bloom16, t_veil16;
    int has_hal16, has_bloom16, has_veil16;
    int next_push;
    int emit_y0, emit_y1;
    int filled;
    int failed;
    size_t footprint;
    uint16_t *s_plane;
    uint16_t *w_plane;
    uint16_t *tmp;
    uint16_t *m_hal, *m_bloom, *m_veil;
    uint16_t *out_row;
    uint32_t *col_sum;
};

static int fx16_halo(const sl_fx_t *f, int *has_hal, int *has_bloom, int *has_veil,
                     int *t_hal, int *t_bloom, int *t_veil) {
    const sl_fx_params_t *p = f->p;
    int th = fx_thresh16(p->halation_threshold);
    int tb = fx_thresh16(p->bloom_threshold);
    int tv = fx_thresh16(p->bloom_veil_threshold);
    int hh = p->halation_intensity > 0 && th < 65535;
    int hb = p->bloom_intensity > 0 && tb < 65535;
    int hv = p->bloom_veil > 0 && tv < 65535;
    int rmax = 0;
    if (hh && f->r_hal > rmax) rmax = f->r_hal;
    if (hb && f->r_bloom > rmax) rmax = f->r_bloom;
    if (hv && f->r_veil > rmax) rmax = f->r_veil;
    if (has_hal) *has_hal = hh;
    if (has_bloom) *has_bloom = hb;
    if (has_veil) *has_veil = hv;
    if (t_hal) *t_hal = th;
    if (t_bloom) *t_bloom = tb;
    if (t_veil) *t_veil = tv;
    return 3 * rmax;
}

size_t sl_fx16_stream_footprint(int width, int height, const sl_fx_t *f) {
    int halo, bh, sh, hh, hb, hv;
    size_t np, total;
    if (!f || !f->p || width <= 0 || height <= 0) return 0;
    halo = fx16_halo(f, &hh, &hb, &hv, NULL, NULL, NULL);
    bh = stream_choose_band(height, halo, 0);
    sh = bh + 2 * halo;
    np = (size_t)width * (size_t)sh;
    total = sizeof(sl_fx16_stream_t) +
            np * 3u * sizeof(uint16_t) +
            np * sizeof(uint16_t) +
            (size_t)width * 3u * sizeof(uint16_t);
    if (hh || hb || hv)
        total += np * sizeof(uint16_t) + (size_t)width * sizeof(uint32_t);
    if (hh) total += np * sizeof(uint16_t);
    if (hb) total += np * sizeof(uint16_t);
    if (hv) total += np * sizeof(uint16_t);
    return total;
}

static int fx16_emit_band(sl_fx16_stream_t *s) {
    const sl_fx_t *f = s->f;
    const sl_fx_params_t *p = f->p;
    int W = s->width, H = s->height;
    int y0 = s->emit_y0, y1 = s->emit_y1;
    int h = y1 - y0;
    int halo = s->halo;
    int sh = h + 2 * halo;
    int y, x;

    if (s->has_hal16) {
        build_mask_u16(s->m_hal, s->s_plane, W, sh, s->t_hal16);
        blur3_u16(s->m_hal, s->tmp, s->col_sum, W, sh, f->r_hal, W, H, 0, y0 - halo);
    }
    if (s->has_bloom16) {
        build_mask_u16(s->m_bloom, s->s_plane, W, sh, s->t_bloom16);
        blur3_u16(s->m_bloom, s->tmp, s->col_sum, W, sh, f->r_bloom, W, H, 0, y0 - halo);
    }
    if (s->has_veil16) {
        build_mask_u16(s->m_veil, s->s_plane, W, sh, s->t_veil16);
        blur3_u16(s->m_veil, s->tmp, s->col_sum, W, sh, f->r_veil, W, H, 0, y0 - halo);
    }

    for (y = 0; y < h; y++) {
        int sy = y + halo;
        int ay = y0 + y;
        for (x = 0; x < W; x++) {
            size_t si = (size_t)sy * (size_t)W + (size_t)x;
            int c0 = s->s_plane[si * 3u + 0];
            int c1 = s->s_plane[si * 3u + 1];
            int c2 = s->s_plane[si * 3u + 2];
            int add_r = 0, add_g = 0, add_b = 0;

            if (s->has_hal16) {
                int add = (int)(((int64_t)p->halation_intensity * s->m_hal[si]) >> FX_SHIFT);
                add_r += add;
                add_g += (int)(((int64_t)add * p->halation_red_shift) >> FX_SHIFT);
                add_b += add >> 4;
            }
            if (s->has_bloom16) {
                int add = (int)(((int64_t)p->bloom_intensity * s->m_bloom[si]) >> FX_SHIFT);
                add_r += add; add_g += add; add_b += add;
            }
            if (s->has_veil16) {
                int add = (int)(((int64_t)p->bloom_veil * s->m_veil[si]) >> FX_SHIFT);
                add_r += add; add_g += add; add_b += add;
            }
            c0 = iclamp(c0 + add_r, 0, 65535);
            c1 = iclamp(c1 + add_g, 0, 65535);
            c2 = iclamp(c2 + add_b, 0, 65535);

            if (f->has_grain) {
                uint32_t hh = (uint32_t)(x / f->gs) * 73856093u ^
                              (uint32_t)(ay / f->gs) * 19349663u ^ s->seed;
                int nz = (int)(fx_hash32(hh) & 0xFFFFu) - 32768;
                int64_t iw = ((int64_t)p->grain_intensity * (int64_t)s->w_plane[si]) >> FX_SHIFT;
                int amt = (int)((iw * (int64_t)nz) / 65535);
                c0 = iclamp(c0 + amt, 0, 65535);
                c1 = iclamp(c1 + amt, 0, 65535);
                c2 = iclamp(c2 + amt, 0, 65535);
            }
            s->out_row[(size_t)x * 3u + 0] = (uint16_t)c0;
            s->out_row[(size_t)x * 3u + 1] = (uint16_t)c1;
            s->out_row[(size_t)x * 3u + 2] = (uint16_t)c2;
        }
        if (s->emit(ay, s->out_row, W, s->user) != 0) {
            s->failed = 1;
            return -1;
        }
    }
    return 0;
}

static void fx16_advance_band(sl_fx16_stream_t *s) {
    int shift = s->emit_y1 - s->emit_y0;
    size_t row3 = (size_t)s->width * 3u * sizeof(uint16_t);
    size_t row1 = (size_t)s->width * sizeof(uint16_t);
    s->filled -= shift;
    if (s->filled > 0 && s->emit_y1 < s->height) {
        memmove(s->s_plane, (uint8_t *)s->s_plane + (size_t)shift * row3,
                (size_t)s->filled * row3);
        memmove(s->w_plane, (uint8_t *)s->w_plane + (size_t)shift * row1,
                (size_t)s->filled * row1);
    }
    s->emit_y0 = s->emit_y1;
    s->emit_y1 = s->emit_y0 + s->band_h;
    if (s->emit_y1 > s->height) s->emit_y1 = s->height;
}

sl_fx16_stream_t *sl_fx16_stream_new_band(int width, int height, int band_h,
                                          const sl_fx_t *f, uint32_t seed,
                                          sl_fx_emit16_fn emit, void *user) {
    sl_fx16_stream_t *s;
    int halo, bh, sh;
    size_t np;
    if (!f || !f->p || !emit || width <= 0 || height <= 0) return NULL;
    s = (sl_fx16_stream_t *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    halo = fx16_halo(f, &s->has_hal16, &s->has_bloom16, &s->has_veil16,
                     &s->t_hal16, &s->t_bloom16, &s->t_veil16);
    bh = stream_choose_band(height, halo, band_h);
    sh = bh + 2 * halo;
    np = (size_t)width * (size_t)sh;

    s->width = width;
    s->height = height;
    s->band_h = bh;
    s->halo = halo;
    s->sh_max = sh;
    s->f = f;
    s->seed = seed;
    s->emit = emit;
    s->user = user;
    s->emit_y0 = 0;
    s->emit_y1 = bh < height ? bh : height;

    s->s_plane = (uint16_t *)malloc(np * 3u * sizeof(uint16_t));
    s->w_plane = (uint16_t *)malloc(np * sizeof(uint16_t));
    s->out_row = (uint16_t *)malloc((size_t)width * 3u * sizeof(uint16_t));
    if (!s->s_plane || !s->w_plane || !s->out_row) { sl_fx16_stream_free(s); return NULL; }
    s->footprint = sizeof(*s) + np * 3u * sizeof(uint16_t) +
                   np * sizeof(uint16_t) + (size_t)width * 3u * sizeof(uint16_t);

    if (s->has_hal16 || s->has_bloom16 || s->has_veil16) {
        s->tmp = (uint16_t *)malloc(np * sizeof(uint16_t));
        s->col_sum = (uint32_t *)malloc((size_t)width * sizeof(uint32_t));
        if (!s->tmp || !s->col_sum) { sl_fx16_stream_free(s); return NULL; }
        s->footprint += np * sizeof(uint16_t) + (size_t)width * sizeof(uint32_t);
    }
    if (s->has_hal16) {
        s->m_hal = (uint16_t *)malloc(np * sizeof(uint16_t));
        if (!s->m_hal) { sl_fx16_stream_free(s); return NULL; }
        s->footprint += np * sizeof(uint16_t);
    }
    if (s->has_bloom16) {
        s->m_bloom = (uint16_t *)malloc(np * sizeof(uint16_t));
        if (!s->m_bloom) { sl_fx16_stream_free(s); return NULL; }
        s->footprint += np * sizeof(uint16_t);
    }
    if (s->has_veil16) {
        s->m_veil = (uint16_t *)malloc(np * sizeof(uint16_t));
        if (!s->m_veil) { sl_fx16_stream_free(s); return NULL; }
        s->footprint += np * sizeof(uint16_t);
    }
    return s;
}

sl_fx16_stream_t *sl_fx16_stream_new(int width, int height, const sl_fx_t *f,
                                     uint32_t seed, sl_fx_emit16_fn emit, void *user) {
    return sl_fx16_stream_new_band(width, height, 0, f, seed, emit, user);
}

int sl_fx16_stream_push(sl_fx16_stream_t *s, int y, const uint16_t *rgb16, int width) {
    int x, slot;
    uint16_t *so;
    uint16_t *wo;
    if (!s || !rgb16 || s->failed || width != s->width || y != s->next_push || y >= s->height)
        return -1;
    slot = (y == 0) ? s->halo : s->filled;
    so = s->s_plane + (size_t)slot * (size_t)width * 3u;
    wo = s->w_plane + (size_t)slot * (size_t)width;
    for (x = 0; x < width; x++) {
        fx_t r = sl_fx16_srgb16_to_linear(rgb16[(size_t)x * 3u + 0]);
        fx_t g = sl_fx16_srgb16_to_linear(rgb16[(size_t)x * 3u + 1]);
        fx_t b = sl_fx16_srgb16_to_linear(rgb16[(size_t)x * 3u + 2]);
        fx_t l;
        sl_fx_pixel(s->f, &r, &g, &b);
        l = sl_luma(r, g, b);
        so[(size_t)x * 3u + 0] = sl_fx16_linear_to_srgb16(r);
        so[(size_t)x * 3u + 1] = sl_fx16_linear_to_srgb16(g);
        so[(size_t)x * 3u + 2] = sl_fx16_linear_to_srgb16(b);
        wo[x] = (uint16_t)(((int64_t)sl_fx_grain_weight(s->f->p, l) * 65535 + FX_HALF) >> FX_SHIFT);
    }
    if (y == 0) {
        int j;
        for (j = 0; j < s->halo; j++) {
            memcpy(s->s_plane + (size_t)j * (size_t)width * 3u, so,
                   (size_t)width * 3u * sizeof(uint16_t));
            memcpy(s->w_plane + (size_t)j * (size_t)width, wo,
                   (size_t)width * sizeof(uint16_t));
        }
        s->filled = s->halo + 1;
    } else {
        s->filled++;
    }
    s->next_push++;

    while (s->emit_y0 < s->height &&
           s->filled >= (s->emit_y1 - s->emit_y0) + 2 * s->halo) {
        if (fx16_emit_band(s) != 0) return -1;
        fx16_advance_band(s);
    }
    return 0;
}

int sl_fx16_stream_finish(sl_fx16_stream_t *s) {
    if (!s || s->failed || s->next_push != s->height) return -1;
    while (s->emit_y0 < s->height) {
        int need = (s->emit_y1 - s->emit_y0) + 2 * s->halo;
        int last = s->filled - 1;
        size_t row3 = (size_t)s->width * 3u * sizeof(uint16_t);
        size_t row1 = (size_t)s->width * sizeof(uint16_t);
        while (s->filled < need) {
            memcpy((uint8_t *)s->s_plane + (size_t)s->filled * row3,
                   (uint8_t *)s->s_plane + (size_t)last * row3, row3);
            memcpy((uint8_t *)s->w_plane + (size_t)s->filled * row1,
                   (uint8_t *)s->w_plane + (size_t)last * row1, row1);
            s->filled++;
        }
        if (fx16_emit_band(s) != 0) return -1;
        fx16_advance_band(s);
    }
    return 0;
}

void sl_fx16_stream_free(sl_fx16_stream_t *s) {
    if (!s) return;
    free(s->s_plane); free(s->w_plane); free(s->tmp);
    free(s->m_hal); free(s->m_bloom); free(s->m_veil);
    free(s->out_row); free(s->col_sum);
    free(s);
}

size_t sl_fx16_stream_peak_memory(const sl_fx16_stream_t *s) {
    return s ? s->footprint : 0;
}
