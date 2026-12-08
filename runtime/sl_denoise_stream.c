/* sl_denoise_stream.c -- see sl_denoise_stream.h. GPLv2. Part of Silver Lantern.
 *
 * The pipeline mirrors engine/src/denoise.c:
 *   hot-pixel (3-row median, threshold 48, interior only)
 *   -> chroma (clamped separable box blur of R-Y / B-Y, radius 1..4, edge-luma kept)
 *   -> luma   (edge-preserving 3x3 mean, edge 24)
 * Each stage keeps only the rows its own filter needs, so memory is O(width) with a small
 * radius-dependent constant.
 */
#include "sl_denoise_stream.h"

#include <string.h>

#define DN_ALIGN 8u
#define DN_HP_THRESH 48
#define DN_LUMA_EDGE 24

struct sl_denoise_stream {
    int w, h;
    int do_hp, do_ch, do_lu;
    int r;                 /* chroma box radius */
    int cap_hp;            /* hot-pixel retention ring (r + 1, <= h) */
    int cap_v;             /* chroma vertical ring (2r + 1, <= h) */
    int cap_l;             /* luma ring (3, <= h) */
    fx_t chroma, luma;
    int y_in;              /* next input row */
    int y_c;               /* next chroma output row */
    int out;               /* next emitted row */
    int finished, error;
    size_t rb;             /* width * 3 */
    uint8_t *orig;         /* 3 rows: hot-pixel source */
    uint8_t *hp_ring;      /* cap_hp rows: hot-pixel output / blend source */
#define CHROMA_BIAS 256

    uint16_t *hb_cr;       /* cap_v rows: horizontal-blurred cr */
    uint16_t *hb_cb;       /* cap_v rows: horizontal-blurred cb */
    uint16_t *scratch;     /* width u16s: cr/cb row before the horizontal blur */
    uint8_t *c_ring;       /* cap_l rows: chroma output (luma source) */
    uint8_t *out_row;      /* width*3: row handed to the emit callback */
    sl_denoise_stream_emit_fn emit;
    void *user;
};

static size_t align8(size_t n) { return (n + (DN_ALIGN - 1u)) & ~(size_t)(DN_ALIGN - 1u); }

static int chroma_radius(fx_t strength) {
    int r = 1 + fx_to_int(fx_mul(strength, fx_from_int(3)));
    return r < 1 ? 1 : r;
}

/* Geometry shared by the sizing and init paths so they cannot drift. */
static void geometry(int w, int h, int hotpixel, fx_t chroma, fx_t luma,
                     int *do_hp, int *do_ch, int *do_lu, int *r,
                     int *cap_hp, int *cap_v, int *cap_l) {
    *do_hp = hotpixel && w >= 3 && h >= 3;
    *do_ch = chroma > 0;
    *do_lu = luma > 0;
    *r = *do_ch ? chroma_radius(chroma) : 0;
    *cap_v = *do_ch ? ((2 * *r + 1) < h ? (2 * *r + 1) : h) : 0;
    *cap_hp = *do_ch ? ((*r + 1) < h ? (*r + 1) : h) : 0;
    *cap_l = *do_lu ? (3 < h ? 3 : h) : 0;
}

size_t sl_denoise_stream_workspace(int width, int height, int hotpixel, fx_t chroma, fx_t luma) {
    int do_hp, do_ch, do_lu, r, cap_hp, cap_v, cap_l;
    size_t n;
    if (width <= 0 || height <= 0) return 0;
    geometry(width, height, hotpixel, chroma, luma, &do_hp, &do_ch, &do_lu, &r, &cap_hp, &cap_v, &cap_l);
    if (!do_hp && !do_ch && !do_lu) return 0;
    n = align8(sizeof(struct sl_denoise_stream));
    if (do_hp) n += 3u * (size_t)width * 3u;
    if (do_ch) n += (size_t)cap_hp * (size_t)width * 3u + 1u + (2u * (size_t)cap_v * (size_t)width + (size_t)width) * sizeof(uint16_t);
    if (do_lu) n += (size_t)cap_l * (size_t)width * 3u;
    n += (size_t)width * 3u;
    return n;
}

static uint8_t *row3(uint8_t *base, int cap, int y, size_t rb) {
    return base + (size_t)(y % cap) * rb;
}
static uint16_t *row1(uint16_t *base, int cap, int y, int w) {
    return base + (size_t)(y % cap) * (size_t)w;
}

static int med5(int a, int b, int c, int d, int e) {
    int v[5] = {a, b, c, d, e}, i, j, t;
    for (i = 0; i < 5; i++)
        for (j = i + 1; j < 5; j++)
            if (v[j] < v[i]) { t = v[i]; v[i] = v[j]; v[j] = t; }
    return v[2];
}

static int luma_at(const uint8_t *p, int x) {
    int i = x * 3;
    return (p[i] * 77 + p[i + 1] * 150 + p[i + 2] * 29) >> 8;
}

static int emit_row(sl_denoise_stream_t *s, int y, uint8_t *row) {
    if (y != s->out) return -1;
    if (s->emit(s->user, y, row) != 0) { s->error = 1; return -1; }
    s->out++;
    return 0;
}

/* ---- hot-pixel stage ---- */

static void hp_make(sl_denoise_stream_t *s, int y, uint8_t *dst) {
    const uint8_t *cur = row3(s->orig, 3, y, s->rb);
    int x, ch;
    if (y == 0 || y == s->h - 1) {
        if (dst != cur) memcpy(dst, cur, s->rb);
        return;
    }
    {
        const uint8_t *prev = row3(s->orig, 3, y - 1, s->rb);
        const uint8_t *next = row3(s->orig, 3, y + 1, s->rb);
        memcpy(dst, cur, s->rb);
        for (x = 1; x < s->w - 1; x++) {
            for (ch = 0; ch < 3; ch++) {
                int i = x * 3 + ch;
                int c = cur[i];
                int m = med5(c, prev[i], next[i], cur[i - 3], cur[i + 3]);
                if (c - m > DN_HP_THRESH || m - c > DN_HP_THRESH) dst[i] = (uint8_t)m;
            }
        }
    }
}

/* ---- chroma stage ---- */

static void chroma_hblur(sl_denoise_stream_t *s, int y) {
    const uint8_t *hp = row3(s->hp_ring, s->cap_hp, y, s->rb);
    uint16_t *cr = row1(s->hb_cr, s->cap_v, y, s->w);
    uint16_t *cb = row1(s->hb_cb, s->cap_v, y, s->w);
    int x, i, r = s->r, w = s->w, win = 2 * r + 1;
    for (x = 0; x < w; x++) {
        int R = hp[3 * x], G = hp[3 * x + 1], B = hp[3 * x + 2];
        int Y = (R * 77 + G * 150 + B * 29) >> 8;
        s->scratch[x] = (uint16_t)(R - Y + CHROMA_BIAS);
    }
    for (x = 0; x < w; x++) {
        int sum = 0;
        for (i = -r; i <= r; i++) sum += s->scratch[iclamp(x + i, 0, w - 1)];
        cr[x] = (uint16_t)(sum / win);
    }
    for (x = 0; x < w; x++) {
        int R = hp[3 * x], G = hp[3 * x + 1], B = hp[3 * x + 2];
        int Y = (R * 77 + G * 150 + B * 29) >> 8;
        s->scratch[x] = (uint16_t)(B - Y + CHROMA_BIAS);
    }
    for (x = 0; x < w; x++) {
        int sum = 0;
        for (i = -r; i <= r; i++) sum += s->scratch[iclamp(x + i, 0, w - 1)];
        cb[x] = (uint16_t)(sum / win);
    }
}

static void chroma_emit_row(sl_denoise_stream_t *s, int o, uint8_t *dst) {
    const uint8_t *hp = row3(s->hp_ring, s->cap_hp, o, s->rb);
    int x, i, r = s->r, win = 2 * r + 1;
    for (x = 0; x < s->w; x++) {
        int R0 = hp[3 * x], G0 = hp[3 * x + 1], B0 = hp[3 * x + 2];
        int Y = (R0 * 77 + G0 * 150 + B0 * 29) >> 8;
        int sum_cr = 0, sum_cb = 0;
        for (i = -r; i <= r; i++) {
            int yy = iclamp(o + i, 0, s->h - 1);
            sum_cr += row1(s->hb_cr, s->cap_v, yy, s->w)[x];
            sum_cb += row1(s->hb_cb, s->cap_v, yy, s->w)[x];
        }
        {
            int cr = sum_cr / win, cb = sum_cb / win;
            int R = Y + (cr - CHROMA_BIAS), B = Y + (cb - CHROMA_BIAS);
            int G = (int)((256 * Y - 77 * R - 29 * B) / 150);
            dst[3 * x + 0] = (uint8_t)iclamp(R0 + fx_to_int(fx_mul(s->chroma,
                                       fx_from_int(iclamp(R, 0, 255) - R0))), 0, 255);
            dst[3 * x + 1] = (uint8_t)iclamp(G0 + fx_to_int(fx_mul(s->chroma,
                                       fx_from_int(iclamp(G, 0, 255) - G0))), 0, 255);
            dst[3 * x + 2] = (uint8_t)iclamp(B0 + fx_to_int(fx_mul(s->chroma,
                                       fx_from_int(iclamp(B, 0, 255) - B0))), 0, 255);
        }
    }
}

static int luma_push(sl_denoise_stream_t *s, int y, const uint8_t *row);

static int chroma_feed(sl_denoise_stream_t *s, int y) {
    chroma_hblur(s, y);
    if (y >= s->r) {
        int o = y - s->r;
        uint8_t *dst = s->do_lu ? row3(s->c_ring, s->cap_l, o, s->rb) : s->out_row;
        chroma_emit_row(s, o, dst);
        s->y_c = o + 1;
        if (s->do_lu) return luma_push(s, o, dst);
        return emit_row(s, o, dst);
    }
    return 0;
}

/* ---- luma stage ---- */

static void luma_emit_row(sl_denoise_stream_t *s, int o, uint8_t *dst) {
    int x, ch, j, i;
    const uint8_t *cur = row3(s->c_ring, s->cap_l, o, s->rb);
    for (x = 0; x < s->w; x++) {
        int cl = luma_at(cur, x);
        for (ch = 0; ch < 3; ch++) {
            int sum = 0, cnt = 0, c = cur[x * 3 + ch];
            for (j = -1; j <= 1; j++) {
                const uint8_t *row = row3(s->c_ring, s->cap_l, iclamp(o + j, 0, s->h - 1), s->rb);
                for (i = -1; i <= 1; i++) {
                    int xx = iclamp(x + i, 0, s->w - 1);
                    int nl = luma_at(row, xx);
                    if (nl - cl <= DN_LUMA_EDGE && cl - nl <= DN_LUMA_EDGE) {
                        sum += row[xx * 3 + ch];
                        cnt++;
                    }
                }
            }
            if (cnt > 0) {
                int avg = sum / cnt;
                dst[x * 3 + ch] = (uint8_t)iclamp(
                    c + fx_to_int(fx_mul(s->luma, fx_from_int(avg - c))), 0, 255);
            } else {
                dst[x * 3 + ch] = (uint8_t)c;
            }
        }
    }
}

static int luma_push(sl_denoise_stream_t *s, int y, const uint8_t *row) {
    if (!s->do_lu) return emit_row(s, y, (uint8_t *)row);
    {
        uint8_t *slot = row3(s->c_ring, s->cap_l, y, s->rb);
        if (row != slot) memcpy(slot, row, s->rb);
    }
    if (y >= 1) {
        luma_emit_row(s, y - 1, s->out_row);
        return emit_row(s, y - 1, s->out_row);
    }
    return 0;
}

/* ---- pipeline ---- */

static int push_hp(sl_denoise_stream_t *s, int y, const uint8_t *src) {
    uint8_t *hp;
    if (s->do_ch) hp = row3(s->hp_ring, s->cap_hp, y, s->rb);
    else hp = s->out_row;
    if (s->do_hp) {
        hp_make(s, y, hp);
    } else if (hp != src) {
        memcpy(hp, src, s->rb);
    }
    if (s->do_ch) return chroma_feed(s, y);
    return luma_push(s, y, hp);
}

sl_denoise_stream_t *sl_denoise_stream_init(void *workspace, size_t bytes,
                                            int width, int height,
                                            int hotpixel, fx_t chroma, fx_t luma,
                                            sl_denoise_stream_emit_fn emit, void *user) {
    sl_denoise_stream_t *s;
    uint8_t *base = (uint8_t *)workspace;
    size_t off;
    int do_hp, do_ch, do_lu, r, cap_hp, cap_v, cap_l;

    if (!workspace || !emit || width <= 0 || height <= 0) return NULL;
    geometry(width, height, hotpixel, chroma, luma, &do_hp, &do_ch, &do_lu, &r, &cap_hp, &cap_v, &cap_l);
    if (!do_hp && !do_ch && !do_lu) return NULL;
    if (bytes < sl_denoise_stream_workspace(width, height, hotpixel, chroma, luma)) return NULL;

    s = (sl_denoise_stream_t *)(void *)base;
    memset(s, 0, sizeof(*s));
    s->w = width; s->h = height;
    s->do_hp = do_hp; s->do_ch = do_ch; s->do_lu = do_lu;
    s->r = r; s->cap_hp = cap_hp; s->cap_v = cap_v; s->cap_l = cap_l;
    s->chroma = chroma; s->luma = luma;
    s->rb = (size_t)width * 3u;
    s->emit = emit; s->user = user;

    off = align8(sizeof(*s));
    if (do_hp) { s->orig = base + off; off += 3u * s->rb; }
    if (do_ch) {
        s->hp_ring = base + off; off += (size_t)cap_hp * s->rb;
        off = (off + 1u) & ~(size_t)1u;
        s->hb_cr = (uint16_t *)(base + off);   off += (size_t)cap_v * (size_t)width * sizeof(uint16_t);
        s->hb_cb = (uint16_t *)(base + off);   off += (size_t)cap_v * (size_t)width * sizeof(uint16_t);
        s->scratch = (uint16_t *)(base + off); off += (size_t)width * sizeof(uint16_t);
    }
    if (do_lu) { s->c_ring = base + off; off += (size_t)cap_l * s->rb; }
    s->out_row = base + off; off += s->rb;
    if (off > bytes) return NULL;
    return s;
}

int sl_denoise_stream_push(sl_denoise_stream_t *s, int y, const uint8_t *rgb) {
    if (!s || !rgb || s->finished || s->error) return -1;
    if (y != s->y_in || y < 0 || y >= s->h) return -1;
    if (s->do_hp) {
        memcpy(row3(s->orig, 3, y, s->rb), rgb, s->rb);
        if (y >= 1 && push_hp(s, y - 1, row3(s->orig, 3, y - 1, s->rb)) != 0) {
            s->error = 1;
            return -1;
        }
    } else if (push_hp(s, y, rgb) != 0) {
        s->error = 1;
        return -1;
    }
    s->y_in++;
    return 0;
}

int sl_denoise_stream_finish(sl_denoise_stream_t *s) {
    if (!s) return -1;
    if (s->finished) return s->error ? -1 : 0;
    s->finished = 1;
    if (s->error || s->y_in != s->h) { s->error = 1; return -1; }
    if (s->do_hp) {
        int last = s->h - 1;
        if (push_hp(s, last, row3(s->orig, 3, last, s->rb)) != 0) { s->error = 1; return -1; }
    }
    if (s->do_ch) {
        while (s->y_c < s->h) {
            int o = s->y_c;
            uint8_t *dst = s->do_lu ? row3(s->c_ring, s->cap_l, o, s->rb) : s->out_row;
            chroma_emit_row(s, o, dst);
            if (s->do_lu) {
                if (luma_push(s, o, dst) != 0) { s->error = 1; return -1; }
            } else if (emit_row(s, o, dst) != 0) {
                s->error = 1;
                return -1;
            }
            s->y_c++;
        }
    }
    if (s->do_lu && s->out < s->h) {
        int o = s->out;
        luma_emit_row(s, o, s->out_row);
        if (emit_row(s, o, s->out_row) != 0) { s->error = 1; return -1; }
    }
    if (s->out != s->h) { s->error = 1; return -1; }
    return 0;
}

int sl_denoise_stream_out_rows(const sl_denoise_stream_t *s) { return s ? s->out : 0; }
int sl_denoise_stream_active(const sl_denoise_stream_t *s) {
    return s && (s->do_hp || s->do_ch || s->do_lu);
}
