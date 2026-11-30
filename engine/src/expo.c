/* expo.c — see expo.h. GPLv2. Part of Silver Lantern. */
#include "expo.h"

void sl_expo_init(sl_expo_t *e, fx_t *acc, int count, sl_blend_t mode) {
    int i;
    e->acc = acc; e->count = count; e->frames = 0;
    e->mode = mode; e->weight = FX_HALF; e->gain = FX_ONE;
    for (i = 0; i < 3 * count; i++) acc[i] = 0;
    if (mode == SL_BLEND_DARKEN)
        for (i = 0; i < 3 * count; i++) acc[i] = FX_ONE; /* start high for min() */
}

void sl_expo_set_weight(sl_expo_t *e, fx_t w) { e->weight = fx_clamp01(w); }
void sl_expo_set_gain(sl_expo_t *e, fx_t g)   { e->gain = g; }

void sl_expo_add_frame(sl_expo_t *e, const fx_t *in) {
    int i, n = 3 * e->count;
    fx_t v;
    e->frames++;
    for (i = 0; i < n; i++) {
        v = e->gain == FX_ONE ? in[i] : fx_mul(in[i], e->gain);
        switch (e->mode) {
        case SL_BLEND_ADD:
            e->acc[i] += v;                 /* may exceed 1.0; clamped at finalize */
            break;
        case SL_BLEND_AVG:
            /* incremental mean: acc += (v - acc)/frames */
            e->acc[i] += fx_div(v - e->acc[i], fx_from_int(e->frames));
            break;
        case SL_BLEND_LIGHTEN:
            if (v > e->acc[i]) e->acc[i] = v;
            break;
        case SL_BLEND_DARKEN:
            if (v < e->acc[i]) e->acc[i] = v;
            break;
        case SL_BLEND_WEIGHTED:
            e->acc[i] = fx_mul(e->acc[i], FX_ONE - e->weight) + fx_mul(v, e->weight);
            break;
        }
    }
}

void sl_expo_finalize(sl_expo_t *e) {
    int i, n = 3 * e->count;
    for (i = 0; i < n; i++) e->acc[i] = fx_clamp01(e->acc[i]);
}
