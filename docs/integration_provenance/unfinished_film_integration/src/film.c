/* film.c — see film.h. GPLv2. Part of Silver Lantern. */
#include "film.h"
#include "grain.h"
#include "image.h"
#include <math.h>

void sl_profile_defaults(sl_profile_t *p) {
    int i;
    for (i = 0; i < SL_PROFILE_NAME_MAX; i++) p->name[i] = 0;
    p->name[0] = 'N'; p->name[1] = 'e'; p->name[2] = 'u'; p->name[3] = 't';
    p->wb_r = p->wb_g = p->wb_b = FX_ONE;
    p->ccm.m[0]=FX_ONE; p->ccm.m[1]=0; p->ccm.m[2]=0;
    p->ccm.m[3]=0; p->ccm.m[4]=FX_ONE; p->ccm.m[5]=0;
    p->ccm.m[6]=0; p->ccm.m[7]=0; p->ccm.m[8]=FX_ONE;
    p->contrast = FX_ONE;
    p->shadow_lift = 0;
    p->highlight_soft = FX_HALF;
    p->push_pull = 0;
    p->saturation = FX_ONE;
    p->hue_shift = 0;
    p->grain_intensity = 0;
    p->grain_size = FX_ONE;
    p->halation_intensity = 0;
    p->halation_radius = fx_from_int(3);
    p->bloom = 0;
    p->chroma_nr = 0;
    p->luma_nr = 0;
    p->is_bw = 0;
    p->black_level = 0;
}

/* Filmic tone transfer baked into a LUT. Combines:
 *  - shadow lift (raises toe),
 *  - contrast around 0.18 mid-grey (pivot, in log-ish linear),
 *  - highlight soft roll-off (Reinhard-like shoulder scaled by highlight_soft).
 * Built once in float; applied per pixel as an integer LUT lookup. */
static fx_t tone_eval(const sl_profile_t *p, double x) {
    double c  = p->contrast       / (double)FX_ONE;
    double sl = p->shadow_lift    / (double)FX_ONE;
    double hs = p->highlight_soft / (double)FX_ONE;
    double y, pivot = 0.18, shoulder;
    if (x < 0) x = 0;
    if (x > 1) x = 1;
    /* shadow lift: blend toward a gentle gamma<1 toe */
    y = x + sl * (pow(x, 0.45) - x);
    /* contrast around pivot in linear domain */
    y = pivot * pow(y / pivot, c);
    if (y < 0) y = 0;
    /* highlight soft shoulder: mix hard value with Reinhard shoulder */
    shoulder = y / (1.0 + y);                 /* compresses highs, max 0.5 at y=1 */
    shoulder *= 2.0;                          /* renormalize so y=1 -> 1.0 */
    y = y * (1.0 - hs) + shoulder * hs;
    if (y < 0) y = 0;
    if (y > 1) y = 1;
    return (fx_t)(y * FX_ONE + 0.5);
}

void sl_film_compile(sl_film_t *f, const sl_profile_t *p) {
    int i;
    f->p = p;
    for (i = 0; i < SL_TONE_LUT_N; i++) {
        double x = (double)i / (SL_TONE_LUT_N - 1);
        f->tone[i] = tone_eval(p, x);
    }
    /* push/pull: gain = 2^stops, stops = push_pull/FX_ONE */
    f->push_gain = (fx_t)(pow(2.0, p->push_pull / (double)FX_ONE) * FX_ONE + 0.5);
}

/* saturation + optional global hue shift, operating via luma + chroma scaling. */
static void apply_sat_hue(const sl_profile_t *p, fx_t *r, fx_t *g, fx_t *b) {
    fx_t y = sl_luma(*r, *g, *b);
    if (p->is_bw) { *r = *g = *b = y; return; }
    /* saturation: push each channel away from/toward luma */
    *r = fx_clamp01(y + fx_mul(*r - y, p->saturation));
    *g = fx_clamp01(y + fx_mul(*g - y, p->saturation));
    *b = fx_clamp01(y + fx_mul(*b - y, p->saturation));
    /* cheap hue rotation: small cyclic channel mix proportional to hue_shift.
     * (full HSV rotation is avoided per-pixel; this is a perceptual nudge.) */
    if (p->hue_shift != 0) {
        fx_t h = p->hue_shift;                 /* turns */
        fx_t rr = *r, gg = *g, bb = *b;
        *r = fx_clamp01(rr + fx_mul(gg - rr, h));
        *g = fx_clamp01(gg + fx_mul(bb - gg, h));
        *b = fx_clamp01(bb + fx_mul(rr - bb, h));
    }
}

void sl_film_pixel(const sl_film_t *f, fx_t *r, fx_t *g, fx_t *b) {
    const sl_profile_t *p = f->p;
    if (p->black_level > 0) {
        fx_t bl = sl_lin16_to_fx(p->black_level, 65535);
        *r = fx_clamp01(*r - bl);
        *g = fx_clamp01(*g - bl);
        *b = fx_clamp01(*b - bl);
    }
    /* WB */
    sl_wb_apply(p->wb_r, p->wb_g, p->wb_b, r, g, b);
    /* CCM (linear color response) */
    sl_ccm_apply(&p->ccm, r, g, b);
    /* push/pull exposure gain */
    if (f->push_gain != FX_ONE) {
        *r = fx_clamp01(fx_mul(*r, f->push_gain));
        *g = fx_clamp01(fx_mul(*g, f->push_gain));
        *b = fx_clamp01(fx_mul(*b, f->push_gain));
    }
    /* tone curve (per channel keeps film-like crosstalk minimal but saturated rolls) */
    *r = fx_lut_lookup(f->tone, SL_TONE_LUT_N, *r);
    *g = fx_lut_lookup(f->tone, SL_TONE_LUT_N, *g);
    *b = fx_lut_lookup(f->tone, SL_TONE_LUT_N, *b);
    /* color */
    apply_sat_hue(p, r, g, b);
}

void sl_film_render_image(const sl_film_t *f, struct sl_image *img, uint32_t seed) {
    int i, n = img->w * img->h;
    uint8_t *px = img->data;
    for (i = 0; i < n; i++) {
        fx_t r = sl_srgb8_to_linear(px[3*i+0]);
        fx_t g = sl_srgb8_to_linear(px[3*i+1]);
        fx_t b = sl_srgb8_to_linear(px[3*i+2]);
        sl_film_pixel(f, &r, &g, &b);
        px[3*i+0] = sl_linear_to_srgb8(r);
        px[3*i+1] = sl_linear_to_srgb8(g);
        px[3*i+2] = sl_linear_to_srgb8(b);
    }
    /* spatial stage: halation/bloom then grain (operate on encoded buffer) */
    sl_grain_halation(img, f->p);
    sl_grain_apply(img, f->p, seed);
}
