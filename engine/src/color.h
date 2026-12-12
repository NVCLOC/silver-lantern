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
fx_t  sl_srgb8_to_linear(uint8_t s);       /* exact table lookup */
uint8_t sl_linear_to_srgb8(fx_t lin);      /* rounded, clamped */

/* Direct LUT access for hot inner loops (populated by sl_color_init). */
extern fx_t    sl_srgb_to_lin_lut[256];
extern uint8_t sl_lin_to_srgb_lut[4096];

static inline fx_t sl_srgb8_to_linear_fast(uint8_t s) {
    return sl_srgb_to_lin_lut[s];
}

/* Encode a linear Q16 value already clamped to [0, FX_ONE]. */
static inline uint8_t sl_linear_to_srgb8_01(fx_t lin) {
    uint32_t u = (uint32_t)lin;
    return sl_lin_to_srgb_lut[((u << 12) - u) >> FX_SHIFT];
}

/* 16-bit linear scene value (e.g. from RAW) <-> Q16 linear [0,1]. */
fx_t  sl_lin16_to_fx(uint16_t v, uint16_t white);

/* Rec.601 luma of a linear-or-encoded RGB triple (coeffs are unitless). */
fx_t  sl_luma(fx_t r, fx_t g, fx_t b);

/* 3x3 color correction matrix in Q16, applied to linear RGB, clamped to [0,1]. */
typedef struct { fx_t m[9]; } sl_ccm_t;
void  sl_ccm_apply(const sl_ccm_t *m, fx_t *r, fx_t *g, fx_t *b);

/* Per-channel white-balance gains in Q16, applied to linear RGB. */
void  sl_wb_apply(fx_t gr, fx_t gg, fx_t gb, fx_t *r, fx_t *g, fx_t *b);

#endif /* SL_COLOR_H */
