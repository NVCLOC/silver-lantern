/* color.h — color space + light-linearity primitives shared by all stages.
 *
 * The central invariant of Silver Lantern: physically meaningful operations
 * (exposure, additive multiple-exposure, denoise averaging, resampling) happen
 * in LINEAR light, never on gamma-encoded 8-bit values. These helpers are the
 * only sanctioned bridge between the two domains.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_COLOR_H
#define SL_COLOR_H

#include <stdint.h>
#include "fixed.h"

/* 8-bit sRGB <-> Q16 linear [0,FX_ONE], via precomputed LUTs (IEC 61966-2-1). */
void  sl_color_init(void);                 /* build LUTs once at startup */

/* Tables built by sl_color_init; the accessors are inline so the per-pixel
 * hot loops fold the lookups without a call. */
extern fx_t    sl_srgb_to_lin[256];        /* encoded byte -> Q16 linear */
extern uint8_t sl_lin_to_srgb[4096];       /* Q16 linear (12-bit idx) -> encoded byte */

static inline fx_t sl_srgb8_to_linear(uint8_t s) { return sl_srgb_to_lin[s]; }
static inline uint8_t sl_linear_to_srgb8(fx_t lin) {
    int idx = (int)(((int64_t)fx_clamp01(lin) * 4095) >> FX_SHIFT);
    return sl_lin_to_srgb[iclamp(idx, 0, 4095)];
}

/* 16-bit linear scene value (e.g. from RAW) <-> Q16 linear [0,1]. */
fx_t  sl_lin16_to_fx(uint16_t v, uint16_t white);

/* Rec.601 luma of a linear-or-encoded RGB triple (coeffs are unitless). */
static inline fx_t sl_luma(fx_t r, fx_t g, fx_t b) {
    return fx_mul(r, 19595) + fx_mul(g, 38470) + fx_mul(b, 7471);
}

/* 3x3 color correction matrix in Q16, applied to linear RGB, clamped to [0,1]. */
typedef struct { fx_t m[9]; } sl_ccm_t;
static inline void sl_ccm_apply(const sl_ccm_t *m, fx_t *r, fx_t *g, fx_t *b) {
    fx_t R = *r, G = *g, B = *b;
    *r = fx_clamp01(fx_mul(m->m[0], R) + fx_mul(m->m[1], G) + fx_mul(m->m[2], B));
    *g = fx_clamp01(fx_mul(m->m[3], R) + fx_mul(m->m[4], G) + fx_mul(m->m[5], B));
    *b = fx_clamp01(fx_mul(m->m[6], R) + fx_mul(m->m[7], G) + fx_mul(m->m[8], B));
}

/* Per-channel white-balance gains in Q16, applied to linear RGB. */
static inline void sl_wb_apply(fx_t gr, fx_t gg, fx_t gb, fx_t *r, fx_t *g, fx_t *b) {
    *r = fx_clamp01(fx_mul(*r, gr));
    *g = fx_clamp01(fx_mul(*g, gg));
    *b = fx_clamp01(fx_mul(*b, gb));
}

#endif /* SL_COLOR_H */
