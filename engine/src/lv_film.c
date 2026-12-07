/* lv_film.c - Live View film simulation on YUV 4:2:2 (see lv_film.h). GPLv2. */
#include "lv_film.h"

#define BAND_SHIFT (SL_LVF_BANDS == 32 ? 4 : SL_LVF_BANDS == 16 ? 5 : 6) /* (Y0 + Y1) is 0..510 */
typedef char lvf_band_check[(512 >> BAND_SHIFT) == SL_LVF_BANDS ? 1 : -1];

#define CLAMP_LO 256          /* tone + d is -128 .. 382 */
static uint8_t g_clamp[CLAMP_LO + 256 + 256];
static int g_clamp_ready;

static void clamp_init(void) {
    if (g_clamp_ready) return;
    for (int i = 0; i < (int)sizeof g_clamp; ++i) {
        int v = i - CLAMP_LO;
        g_clamp[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    g_clamp_ready = 1;
}

/* ---- colour conversion ---- */

static void yuv2rgb_d(double y, double u, double v, uint32_t flags, double rgb[3]) {
    u -= 128.0;
    v -= 128.0;
    if (flags & SL_LVF_VIDEO_RANGE) {
        y = (y - 16.0) * (255.0 / 219.0);
        u *= 255.0 / 224.0;
        v *= 255.0 / 224.0;
    }
    rgb[0] = y + 1.402 * v;
    rgb[1] = y - 0.344136 * u - 0.714136 * v;
    rgb[2] = y + 1.772 * u;
}

static void rgb2yuv_d(const uint8_t c[3], uint32_t flags, double yuv[3]) {
    double y = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
    double u = (c[2] - y) * 0.564, v = (c[0] - y) * 0.713;
    if (flags & SL_LVF_VIDEO_RANGE) {
        y = 16.0 + y * (219.0 / 255.0);
        u *= 224.0 / 255.0;
        v *= 224.0 / 255.0;
    }
    yuv[0] = y;
    yuv[1] = 128.0 + u;
    yuv[2] = 128.0 + v;
}

static int iround(double x) { return x < 0 ? -(int)(0.5 - x) : (int)(x + 0.5); }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void sl_lvf_yuv_to_rgb(int y, int u, int v, uint32_t flags, int rgb[3]) {
    double d[3];
    yuv2rgb_d(y, u, v, flags, d);
    for (int k = 0; k < 3; ++k) rgb[k] = iround(d[k]);
}

void sl_lvf_rgb_to_yuv(const uint8_t rgb[3], uint32_t flags, int yuv[3]) {
    double d[3];
    rgb2yuv_d(rgb, flags, d);
    for (int k = 0; k < 3; ++k) yuv[k] = iround(d[k]);
}

/* ---- tables ---- */

static unsigned grid_code(int i) { return i * 8 > 255 ? 255u : (unsigned)(i * 8); }

void sl_lvf_identity(sl_lvf_t *t, uint32_t flags) {
    clamp_init();
    for (int i = 0; i < 256; ++i) t->tone[i] = (uint8_t)i;
    for (int b = 0; b < SL_LVF_BANDS; ++b)
        for (int j = 0; j < SL_LVF_GRID; ++j)
            for (int i = 0; i < SL_LVF_GRID; ++i) {
                t->dy[b][j][i] = 0;
                t->uv[b][j][i] = grid_code(i) | grid_code(j) << 16;
            }
    t->flags = flags;
}

int sl_lvf_fit(sl_lvf_t *t, sl_lvf_render_fn render, void *ctx, uint32_t flags, uint8_t *scratch) {
    if (!t || !render || !scratch) return -1;
    sl_lvf_identity(t, flags);
    uint8_t *in = scratch, *out = scratch + SL_LVF_BATCH * 3u;
    double d[3];

    /* Neutral tone: every Y code at zero chroma, each an exact sRGB grey. */
    for (unsigned base = 0; base < 256u; base += SL_LVF_BATCH) {
        unsigned n = 256u - base < SL_LVF_BATCH ? 256u - base : SL_LVF_BATCH;
        for (unsigned i = 0; i < n; ++i) {
            yuv2rgb_d(base + i, 128, 128, flags, d);
            in[i * 3] = in[i * 3 + 1] = in[i * 3 + 2] = (uint8_t)clampi(iround(d[1]), 0, 255);
        }
        render(ctx, in, out, n);
        for (unsigned i = 0; i < n; ++i) {
            rgb2yuv_d(out + i * 3u, flags, d);
            t->tone[base + i] = (uint8_t)clampi(iround(d[0]), 0, 255);
        }
    }

    /* Each band: the stock's render of every chroma grid point at the band's centre luma.
     * A grid point is rendered as its nearest sRGB8 colour (clipped to the gamut, rounded);
     * the YUV offset from that colour back to the exact grid point is added to the result.
     * In gamut this cancels rounding; outside it, the table continues past the gamut edge
     * with unit slope instead of folding back, so interpolation next to the edge (where every
     * real pixel lies) stays faithful. */
    for (int b = 0; b < SL_LVF_BANDS; ++b) {
        double yc = (b << BAND_SHIFT) / 2.0 + ((1 << BAND_SHIFT) - 1) / 4.0;
        int y0 = (int)yc;
        double tc = t->tone[y0] + (yc - y0) * (t->tone[y0 < 255 ? y0 + 1 : 255] - t->tone[y0]);
        for (int j = 0; j < SL_LVF_GRID; ++j)
            for (int i = 0; i < SL_LVF_GRID; ++i) {
                uint8_t *p = in + (j * SL_LVF_GRID + i) * 3;
                yuv2rgb_d(yc, grid_code(i), grid_code(j), flags, d);
                for (int k = 0; k < 3; ++k) p[k] = (uint8_t)clampi(iround(d[k]), 0, 255);
            }
        render(ctx, in, out, SL_LVF_BATCH);
        for (int j = 0; j < SL_LVF_GRID; ++j)
            for (int i = 0; i < SL_LVF_GRID; ++i) {
                int s = j * SL_LVF_GRID + i;
                double yi[3], yo[3];
                rgb2yuv_d(in + s * 3, flags, yi);
                rgb2yuv_d(out + s * 3, flags, yo);
                yo[0] += yc - yi[0];
                yo[1] += grid_code(i) - yi[1];
                yo[2] += grid_code(j) - yi[2];
                t->dy[b][j][i] = (int8_t)clampi(iround(yo[0] - tc), -127, 127);
                t->uv[b][j][i] = (uint32_t)clampi(iround(yo[1]), 0, 255) |
                                 (uint32_t)clampi(iround(yo[2]), 0, 255) << 16;
            }
    }
    return 0;
}

/* ---- per-frame path ---- */

/* One pair: weights total 64, so each 16-bit field of the packed U/V sum stays below 2^14. */
#define LVF_PAIR(Y0, U, Y1, V, OY0, OU, OY1, OV)                                           \
    do {                                                                                    \
        unsigned b_ = ((Y0) + (Y1)) >> BAND_SHIFT, iu_ = (U) >> 3, iv_ = (V) >> 3;          \
        unsigned fu_ = (U) & 7u, fv_ = (V) & 7u;                                          \
        unsigned w11 = fu_ * fv_, w10 = (fu_ << 3) - w11, w01 = (fv_ << 3) - w11;           \
        unsigned w00 = 64u - w10 - w01 - w11;                                              \
        const uint32_t *q_ = &t->uv[b_][iv_][iu_];                                          \
        const int8_t *e_ = &t->dy[b_][iv_][iu_];                                            \
        uint32_t s_ = q_[0] * w00 + q_[1] * w10 + q_[SL_LVF_GRID] * w01 +                   \
                      q_[SL_LVF_GRID + 1] * w11 + 0x00200020u;                              \
        int d_ = (e_[0] * (int)w00 + e_[1] * (int)w10 + e_[SL_LVF_GRID] * (int)w01 +         \
                  e_[SL_LVF_GRID + 1] * (int)w11 + 32) >> 6;                               \
        OU = (s_ >> 6) & 255u;                                                              \
        OV = (s_ >> 22) & 255u;                                                                      \
        OY0 = c[t->tone[Y0] + d_];                                                          \
        OY1 = c[t->tone[Y1] + d_];                                                          \
    } while (0)

void sl_lvf_apply(const sl_lvf_t *t, uint8_t *frame, size_t pairs, int layout) {
    clamp_init();
    const uint8_t *c = g_clamp + CLAMP_LO;
    if (((uintptr_t)frame & 3u) == 0) {
        uint32_t *w = (uint32_t *)(void *)frame;
        if (layout == SL_LVF_UYVY) {
            for (size_t i = 0; i < pairs; ++i) {
                uint32_t x = w[i], y0 = (x >> 8) & 255u, y1 = x >> 24, u = x & 255u,
                         v = (x >> 16) & 255u, ou, oy0, ov, oy1;
                LVF_PAIR(y0, u, y1, v, oy0, ou, oy1, ov);
                w[i] = ou | oy0 << 8 | ov << 16 | oy1 << 24;
            }
        } else {
            for (size_t i = 0; i < pairs; ++i) {
                uint32_t x = w[i], y0 = x & 255u, y1 = (x >> 16) & 255u, u = (x >> 8) & 255u,
                         v = x >> 24, ou, oy0, ov, oy1;
                LVF_PAIR(y0, u, y1, v, oy0, ou, oy1, ov);
                w[i] = oy0 | ou << 8 | oy1 << 16 | ov << 24;
            }
        }
        return;
    }
    int iy0 = layout == SL_LVF_UYVY ? 1 : 0, iu = layout == SL_LVF_UYVY ? 0 : 1;
    for (size_t i = 0; i < pairs; ++i, frame += 4) {
        unsigned y0 = frame[iy0], y1 = frame[iy0 + 2], u = frame[iu], v = frame[iu + 2];
        unsigned oy0, ou, oy1, ov;
        LVF_PAIR(y0, u, y1, v, oy0, ou, oy1, ov);
        frame[iy0] = (uint8_t)oy0;
        frame[iu] = (uint8_t)ou;
        frame[iy0 + 2] = (uint8_t)oy1;
        frame[iu + 2] = (uint8_t)ov;
    }
}
