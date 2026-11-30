/* fixed.h — Q16.16 fixed-point helpers for the DIGIC II (no hardware FPU).
 *
 * The camera-side hot paths use these; the host build uses the same code so the
 * numeric behaviour is identical between Live View preview and full-res output.
 * Floating point is allowed only in one-time LUT setup (profile load), never per pixel.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FIXED_H
#define SL_FIXED_H

#include <stdint.h>

typedef int32_t  fx_t;    /* Q16.16 signed */
#define FX_SHIFT 16
#define FX_ONE   (1 << FX_SHIFT)
#define FX_HALF  (1 << (FX_SHIFT - 1))

static inline fx_t fx_from_int(int32_t v)      { return v << FX_SHIFT; }
static inline int32_t fx_to_int(fx_t v)        { return v >> FX_SHIFT; }
static inline int32_t fx_round(fx_t v)         { return (v + FX_HALF) >> FX_SHIFT; }
static inline fx_t fx_from_num_den(int32_t n, int32_t d) { return (fx_t)(((int64_t)n << FX_SHIFT) / d); }

static inline fx_t fx_mul(fx_t a, fx_t b)      { return (fx_t)(((int64_t)a * b) >> FX_SHIFT); }
static inline fx_t fx_div(fx_t a, fx_t b)      { return b ? (fx_t)(((int64_t)a << FX_SHIFT) / b) : 0; }

static inline int32_t iclamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline fx_t fx_clamp01(fx_t v) { return iclamp(v, 0, FX_ONE); }

/* linear interpolation in an N-entry LUT of fx_t over input 0..FX_ONE */
static inline fx_t fx_lut_lookup(const fx_t *lut, int n, fx_t x) {
    fx_t pos, frac; int i;
    if (x <= 0) return lut[0];
    if (x >= FX_ONE) return lut[n - 1];
    pos  = fx_mul(x, fx_from_int(n - 1));   /* 0 .. (n-1) in Q16 */
    i    = fx_to_int(pos);
    frac = pos & (FX_ONE - 1);
    return lut[i] + fx_mul(lut[i + 1] - lut[i], frac);
}

#endif /* SL_FIXED_H */
