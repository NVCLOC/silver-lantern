/* Q8 EOS 30D base rendering and stock tone. See render.h. GPLv2. Part of Silver Lantern. */
#include "render.h"
#include <math.h>
#include "base_tone.inc"

/* dcraw's EOS 30D rgb_cam, fitted by least squares from `dcraw -o 0` vs `-o 1` linear output
 * of three 30D CR2s (rms 1e-5, identical to 1e-4 across scenes; RESEARCH.md 4af).
 * Q16, rows normalised to exactly 1.0 so white stays white. */
const sl_ccm_t q8_cam_to_srgb = {{
    121228, -65286,   9594,
     -2510,  87648, -19602,
      3690, -22997,  84843
}};

#define Q8_KNOTS 256
static uint16_t g_knot[Q8_KNOTS + 1];  /* stock tone T(e) at e = k/256, encoded * 65535 */
static uint8_t g_job[4096];            /* linear (12-bit) -> T(base(x)) sRGB byte */
static uint8_t g_tone8[256];           /* sRGB byte -> T(byte) */
static int g_mode = Q8_ENC_JOB;

void q8_src_tune(sl_cr2src_t *s) {
    s->black = Q8_RAW_BLACK;
    s->white = Q8_RAW_WHITE;
    s->opts.ccm = q8_cam_to_srgb;
    /* Gains above 4.0 would overflow the folded fixed-point scale; no 30D WB reaches 2.6. */
    if (s->opts.wb_r <= 0 || s->opts.wb_r > 4 * FX_ONE) s->opts.wb_r = FX_ONE;
    if (s->opts.wb_g <= 0 || s->opts.wb_g > 4 * FX_ONE) s->opts.wb_g = FX_ONE;
    if (s->opts.wb_b <= 0 || s->opts.wb_b > 4 * FX_ONE) s->opts.wb_b = FX_ONE;
}

/* Stock tone in the sRGB-encoded domain, anchored at mid-grey (e_p = sRGB(0.18)):
 *   contrast c: power S-curve about e_p with fixed endpoints (c < 1 flatter, > 1 punchier);
 *   shadow lift: a matte floor of 0.15 * lift at black, fading to 0 at e_p;
 *   highlight softness h (0.5 = neutral, the engine default): above e_p,
 *     t' = t + (h - 0.5) * t * (1 - t), so white stays white and mid-grey stays put.
 * push_pull (pushed 3200 stocks) adds contrast instead of exposure: a pushed negative is
 * underexposed, then over-developed, so it does not render brighter. */
static double stock_tone(double e, double c, double lift, double h) {
    const double ep = 0.46135612950044164; /* IEC 61966-2-1 encode of 0.18 */
    if (e <= 0) e = 0;
    if (e >= 1) e = 1;
    double v = e < ep ? ep * pow(e / ep, c) : 1.0 - (1.0 - ep) * pow((1.0 - e) / (1.0 - ep), c);
    if (v < ep) {
        double f = 1.0 - v / ep;
        v += 0.15 * lift * f * f;
    } else {
        double t = (v - ep) / (1.0 - ep), k = h - 0.5;
        if (k > 0.95) k = 0.95;
        if (k < -0.95) k = -0.95;
        v = ep + (1.0 - ep) * (t + k * t * (1.0 - t));
    }
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static unsigned knot_at(unsigned code16) {   /* code16: sRGB * 256 (0..65280) */
    unsigned k = code16 >> 8, f = code16 & 255u;
    if (k >= Q8_KNOTS) return g_knot[Q8_KNOTS];
    return (g_knot[k] * (256u - f) + g_knot[k + 1u] * f + 128u) >> 8;
}

void q8_tone_take(sl_profile_t *p) {
    double c = p->contrast / (double)FX_ONE + 0.10 * (p->push_pull / (double)FX_ONE);
    double lift = p->shadow_lift / (double)FX_ONE, h = p->highlight_soft / (double)FX_ONE;
    if (c < 0.3) c = 0.3;
    if (c > 3.0) c = 3.0;
    if (lift < 0) lift = 0;
    for (unsigned k = 0; k <= Q8_KNOTS; ++k) {
        double e = k / 255.0;                       /* knot k is sRGB code k */
        g_knot[k] = (uint16_t)(stock_tone(e, c, lift, h) * 65535.0 + 0.5);
    }
    for (unsigned i = 0; i < 4096u; ++i)
        g_job[i] = (uint8_t)((knot_at(q8_base16[i]) * 255u + 32767u) / 65535u);
    for (unsigned e = 0; e < 256u; ++e)
        g_tone8[e] = (uint8_t)((g_knot[e] * 255u + 32767u) / 65535u);
    p->contrast = FX_ONE;
    p->shadow_lift = 0;
    p->highlight_soft = 0;
    p->push_pull = 0;
}

void q8_encode_mode(int mode) { g_mode = mode; }

static inline uint8_t job_encode(fx_t lin) {
    if (lin <= 0) return g_job[0];
    if (lin >= FX_ONE) return g_job[4095];
    return g_job[((unsigned)lin * 4095u) >> FX_SHIFT];
}

uint8_t q8_job_encode(fx_t lin) { return job_encode(lin); }

uint8_t q8_stock_tone8(uint8_t e) { return g_tone8[e]; }

/* (v - black) * gain, Q16 clamped to [0, 1]; gain folds 1/(white - black) and the WB gain. */
static fx_t scale(int v, int black, int32_t gain) {
    if (v <= black) return 0;
    int32_t l = ((v - black) * gain) >> 12;
    return l >= FX_ONE ? FX_ONE : l;
}

void q8_demosaic_row(const uint16_t *prev_row, const uint16_t *curr_row, const uint16_t *next_row,
                     int abs_y, int width, const sl_cr2src_t *s, uint8_t *dst) {
    int black = s->black, range = s->white - s->black;
    if (range < 1) range = 1;
    int32_t inv = (int32_t)(((int64_t)FX_ONE << 12) / range);
    int32_t gr = (int32_t)(((int64_t)inv * s->opts.wb_r) >> 16);
    int32_t gg = (int32_t)(((int64_t)inv * s->opts.wb_g) >> 16);
    int32_t gb = (int32_t)(((int64_t)inv * s->opts.wb_b) >> 16);
    int even_row = (abs_y % 2 == 0), plain = g_mode == Q8_ENC_PLAIN;
    for (int x = 0; x < width; x++) {
        int xl = x > 0 ? x - 1 : 0;
        int xr = x < width - 1 ? x + 1 : width - 1;
        int rv, gv, bv;
        /* Same bilinear RGGB interpolation as sl_raw_demosaic_row (engine/src/raw_dev.c). */
        if (even_row && !(x & 1)) {
            rv = curr_row[x];
            gv = ((curr_row[xl] + curr_row[xr]) / 2 + (prev_row[x] + next_row[x]) / 2) / 2;
            bv = (prev_row[xl] + prev_row[xr] + next_row[xl] + next_row[xr]) / 4;
        } else if (even_row) {
            gv = curr_row[x];
            rv = (curr_row[xl] + curr_row[xr]) / 2;
            bv = (prev_row[x] + next_row[x]) / 2;
        } else if (!(x & 1)) {
            gv = curr_row[x];
            bv = (curr_row[xl] + curr_row[xr]) / 2;
            rv = (prev_row[x] + next_row[x]) / 2;
        } else {
            bv = curr_row[x];
            gv = ((curr_row[xl] + curr_row[xr]) / 2 + (prev_row[x] + next_row[x]) / 2) / 2;
            rv = (prev_row[xl] + prev_row[xr] + next_row[xl] + next_row[xr]) / 4;
        }
        fx_t r = scale(rv, black, gr), g = scale(gv, black, gg), b = scale(bv, black, gb);
        sl_ccm_apply(&s->opts.ccm, &r, &g, &b);
        if (plain) {
            dst[x * 3 + 0] = sl_linear_to_srgb8(r);
            dst[x * 3 + 1] = sl_linear_to_srgb8(g);
            dst[x * 3 + 2] = sl_linear_to_srgb8(b);
        } else {
            dst[x * 3 + 0] = job_encode(r);
            dst[x * 3 + 1] = job_encode(g);
            dst[x * 3 + 2] = job_encode(b);
        }
    }
}

sl_status_t q8_src_binned_row(sl_cr2src_t *s, uint8_t *rgb, int *produced) {
    int y = s->y + s->crop_y;
    *produced = 0;
    if (s->y + 1 >= s->height) return SL_ERR_INVALID_ARG;
    if (s->decoded < s->crop_y) {
        int ready;
        return sl_cr2src_raw_row(s, NULL, &ready);
    }
    while (s->decoded <= y + 1) {
        int ready;
        sl_status_t rc = sl_cr2src_raw_row(s, s->ring[s->decoded % 3], &ready);
        if (rc != SL_OK || !ready) return rc;
    }
    const uint16_t *top = s->ring[y % 3] + s->crop_x;
    const uint16_t *bottom = s->ring[(y + 1) % 3] + s->crop_x;
    int black = s->black;
    int range = s->white - black;
    if (range < 1) range = 1;
    int32_t inv = (int32_t)(((int64_t)FX_ONE << 12) / range);
    int32_t gr = (int32_t)(((int64_t)inv * s->opts.wb_r) >> 16);
    int32_t gg = (int32_t)(((int64_t)inv * s->opts.wb_g) >> 16);
    int32_t gb = (int32_t)(((int64_t)inv * s->opts.wb_b) >> 16);
    for (int x = 0; x + 1 < s->width; x += 2, rgb += 3) {
        fx_t r = scale(top[x], black, gr);
        fx_t g = scale((top[x + 1] + bottom[x] + 1) / 2, black, gg);
        fx_t b = scale(bottom[x + 1], black, gb);
#ifdef Q8_MUTANT_SWAP_BAYER
        fx_t tmp = r;
        r = b;
        b = tmp;
#endif
        sl_ccm_apply(&s->opts.ccm, &r, &g, &b);
        rgb[0] = job_encode(r);
        rgb[1] = job_encode(g);
        rgb[2] = job_encode(b);
    }
    s->y += 2;
    *produced = 1;
    return SL_OK;
}

sl_status_t q8_src_row(sl_cr2src_t *s, uint8_t *rgb, int *produced) {
    int y = s->y + s->crop_y, last = s->crop_y + s->height - 1;
    int prev = y > s->crop_y ? y - 1 : y;
    int next = y < last ? y + 1 : last;
    int raw_ready;
    *produced = 0;
    if (y > last) return SL_ERR_INVALID_ARG;
    if (s->decoded < s->crop_y || (y == last && s->decoded > last && s->decoded < s->meta.height))
        return sl_cr2src_raw_row(s, NULL, &raw_ready);
    while (s->decoded <= next) {
        sl_status_t st = sl_cr2src_raw_row(s, s->ring[s->decoded % 3], &raw_ready);
        if (st != SL_OK || !raw_ready) return st;
    }
    q8_demosaic_row(s->ring[prev % 3] + s->crop_x, s->ring[y % 3] + s->crop_x,
                    s->ring[next % 3] + s->crop_x, s->y, s->width, s, rgb);
    s->y++;
    *produced = 1;
    return SL_OK;
}
