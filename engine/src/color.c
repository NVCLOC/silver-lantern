/* color.c — see color.h. GPLv2. Part of Silver Lantern. */
#include "color.h"
#include <math.h>

fx_t    sl_srgb_to_lin_lut[256];     /* 8-bit encoded -> Q16 linear */
uint8_t sl_lin_to_srgb_lut[4096];    /* Q16 linear (12-bit index) -> 8-bit encoded */
static int s_inited = 0;

/* host-side one-time setup may use float; camera uses the resulting tables only. */
static double srgb_decode(double c) {
    return (c <= 0.04045) ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
static double srgb_encode(double c) {
    return (c <= 0.0031308) ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

void sl_color_init(void) {
    int i;
    if (s_inited) return;
    for (i = 0; i < 256; i++) {
        double lin = srgb_decode(i / 255.0);
        sl_srgb_to_lin_lut[i] = (fx_t)(lin * FX_ONE + 0.5);
    }
    for (i = 0; i < 4096; i++) {
        double lin = i / 4095.0;
        double enc = srgb_encode(lin);
        int v = (int)(enc * 255.0 + 0.5);
        sl_lin_to_srgb_lut[i] = (uint8_t)iclamp(v, 0, 255);
    }
    s_inited = 1;
}

fx_t sl_srgb8_to_linear(uint8_t s) { return sl_srgb_to_lin_lut[s]; }

uint8_t sl_linear_to_srgb8(fx_t lin) {
    uint32_t u;
    if (lin < 0) lin = 0;
    if (lin > FX_ONE) lin = FX_ONE;
    u = (uint32_t)lin;
    return sl_lin_to_srgb_lut[((u << 12) - u) >> FX_SHIFT];
}

fx_t sl_lin16_to_fx(uint16_t v, uint16_t white) {
    if (white == 0) return 0;
    if (v >= white) return FX_ONE;
    return (fx_t)(((int64_t)v << FX_SHIFT) / white);
}

/* Rec.601: 0.299 R + 0.587 G + 0.114 B, coeffs in Q16. */
fx_t sl_luma(fx_t r, fx_t g, fx_t b) {
    if ((uint32_t)r <= (uint32_t)FX_ONE &&
        (uint32_t)g <= (uint32_t)FX_ONE &&
        (uint32_t)b <= (uint32_t)FX_ONE) {
        return (fx_t)(((uint32_t)r * 19595u) >> FX_SHIFT)
             + (fx_t)(((uint32_t)g * 38470u) >> FX_SHIFT)
             + (fx_t)(((uint32_t)b *  7471u) >> FX_SHIFT);
    }
    return fx_mul(r, 19595) + fx_mul(g, 38470) + fx_mul(b, 7471);
}

void sl_ccm_apply(const sl_ccm_t *m, fx_t *r, fx_t *g, fx_t *b) {
    fx_t R = *r, G = *g, B = *b;
    *r = fx_clamp01(fx_mul(m->m[0], R) + fx_mul(m->m[1], G) + fx_mul(m->m[2], B));
    *g = fx_clamp01(fx_mul(m->m[3], R) + fx_mul(m->m[4], G) + fx_mul(m->m[5], B));
    *b = fx_clamp01(fx_mul(m->m[6], R) + fx_mul(m->m[7], G) + fx_mul(m->m[8], B));
}

void sl_wb_apply(fx_t gr, fx_t gg, fx_t gb, fx_t *r, fx_t *g, fx_t *b) {
    *r = fx_clamp01(fx_mul(*r, gr));
    *g = fx_clamp01(fx_mul(*g, gg));
    *b = fx_clamp01(fx_mul(*b, gb));
}
