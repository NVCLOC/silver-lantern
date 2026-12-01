/* expo.h — multiple-exposure compositor (Phase 5) and multi-frame merge (Phase 6).
 *
 * All blending is done in LINEAR light. Additive mode approximates stacking real
 * exposures of film: linear radiance adds, then the film tone curve handles
 * highlight roll-off downstream. Averaging in linear light is also how multi-frame
 * noise reduction gains SNR (averaging N frames cuts read-noise stddev by sqrt(N)).
 *
 * Buffers are planar-interleaved RGB in Q16 linear. The compositor works on a
 * caller-provided tile count; full-resolution compositing requires all input
 * frames to be available to the caller unless a streaming reader is used.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_EXPO_H
#define SL_EXPO_H

#include "fixed.h"

typedef enum {
    SL_BLEND_ADD = 0,   /* acc += in            (linear radiance stacking) */
    SL_BLEND_AVG,       /* running mean of frames */
    SL_BLEND_LIGHTEN,   /* acc = max(acc, in)   (per channel) */
    SL_BLEND_DARKEN,    /* acc = min(acc, in) */
    SL_BLEND_WEIGHTED   /* acc = acc*(1-w) + in*w */
} sl_blend_t;

/* An accumulator over one tile of `count` Q16-linear RGB samples (3*count fx_t). */
typedef struct {
    fx_t   *acc;        /* 3*count, caller-owned */
    int     count;      /* samples (pixels) */
    int     frames;     /* frames merged so far (for AVG) */
    sl_blend_t mode;
    fx_t    weight;     /* for SL_BLEND_WEIGHTED, Q16 in [0,1] */
    fx_t    gain;       /* applied to each incoming frame before blend (push/pull), Q16 */
} sl_expo_t;

void sl_expo_init(sl_expo_t *e, fx_t *acc, int count, sl_blend_t mode);
void sl_expo_set_weight(sl_expo_t *e, fx_t weight);
void sl_expo_set_gain(sl_expo_t *e, fx_t gain);

/* Fold one incoming tile (3*count Q16-linear) into the accumulator. */
void sl_expo_add_frame(sl_expo_t *e, const fx_t *in);

/* Finalize: for ADD, optionally normalize by 1/frames-ish is NOT applied (true add);
 * for AVG the accumulator already holds the mean. Clamps to [0,1]. */
void sl_expo_finalize(sl_expo_t *e);

#endif /* SL_EXPO_H */
