/* sl_fx.h — experimental film look engine (host-side, outside the photography freeze).
 *
 * This module is deliberately separate from engine/src/film.c and grain.c, which are
 * frozen for the offline alpha (docs/PHOTOGRAPHY_FREEZE.sha256). It does not replace
 * them: it reads an existing .film profile (sl_profile_t) and adds a second, richer
 * render path with:
 *
 *   - a log-domain film characteristic curve (toe, contrast around mid-grey, smooth
 *     shoulder) instead of a linear Reinhard mix,
 *   - exposure-dependent grain (stronger in the shadows, tapering in the highlights,
 *     adjustable clumping/coarseness),
 *   - halation as a red-shifted glow around clipped highlights, with adjustable
 *     threshold, radius and green/blue leak,
 *   - two-scale bloom (tight glow + wide low-threshold veil),
 *   - shadow and highlight colour tints with independent strength and channel gains.
 *
 * Determinism / tile independence
 * -------------------------------
 * The rendered value of a pixel depends only on (src image, params, seed, x, y).
 * Spatial effects are evaluated against an immutable tone-mapped source plane with
 * clamping to the *image* bounds, and grain is hashed on absolute coordinates, so
 * rendering an image in any set of disjoint rectangles is byte-identical to
 * rendering it whole. The regression suite proves this for many tile grids,
 * including one-row and one-column tiles.
 *
 * Setup (sl_fx_compile) may use floating point and log/exp; the per-pixel path is
 * integer Q16.16 plus LUT lookups only, matching the engine's numeric discipline.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FX_H
#define SL_FX_H

#include <stdint.h>
#include <stddef.h>
#include "../../src/fixed.h"
#include "../../src/image.h"
#include "../../src/film.h"   /* sl_profile_t, read-only use */

#define SL_FX_TONE_N      1024   /* tone-curve LUT entries over linear [0,1] */
#define SL_FX_MAX_BLUR    12     /* largest supported blur radius, px */

/* All values are Q16.16 (FX_ONE = 1.0). */
typedef struct {
    /* --- exposure and tonal response --- */
    fx_t exposure;               /* stops; +FX_ONE = +1 stop (baked into the tone LUT) */
    fx_t contrast;               /* slope around the pivot; 1.0 = neutral */
    fx_t pivot;                  /* mid-grey linear exposure; default 0.18 */
    fx_t toe;                    /* 0..1 black-floor lift (film base + fog) */
    fx_t shoulder;               /* 0..1 highlight roll-off softness; 0 = hard clip */
    /* --- colour --- */
    fx_t saturation;             /* 1.0 = neutral */
    fx_t hue_shift;              /* turns; 1.0 = 360 degrees (same nudge as film.c) */
    fx_t shadow_tint[3];         /* per-channel gains applied to shadows; 1,1,1 neutral */
    fx_t shadow_strength;        /* 0..1 */
    fx_t highlight_tint[3];      /* per-channel gains applied to highlights */
    fx_t highlight_strength;     /* 0..1 */
    fx_t wb[3];                  /* profile WB gains, applied in linear light first */
    sl_ccm_t ccm;                /* profile colour matrix, linear light */
    int  is_bw;                  /* 1 = monochrome stock */
    /* --- halation (light reflected from the film base back into the red layer) --- */
    fx_t halation_intensity;     /* 0..1 */
    fx_t halation_radius;        /* px, clamped to SL_FX_MAX_BLUR */
    fx_t halation_threshold;     /* linear luma 0..1 above which highlights glow */
    fx_t halation_red_shift;     /* 0..1: green share of the red glow (blue is 1/8 of it) */
    /* --- bloom (lens/optics glow) --- */
    fx_t bloom_intensity;        /* 0..1 tight glow */
    fx_t bloom_radius;           /* px, clamped to SL_FX_MAX_BLUR */
    fx_t bloom_threshold;        /* linear luma 0..1 */
    fx_t bloom_veil;             /* 0..1 wide, low-threshold haze */
    fx_t bloom_veil_radius;      /* px, clamped to SL_FX_MAX_BLUR */
    fx_t bloom_veil_threshold;   /* linear luma 0..1; lower than the tight bloom */
    /* --- grain --- */
    fx_t grain_intensity;        /* 0..1 at the grain model's peak */
    fx_t grain_size;             /* >= 1.0 px; coarsens the grain grid */
    fx_t grain_shadow_boost;     /* 0..1 extra shadow grain (underexposed clumping) */
    fx_t grain_highlight_falloff;/* 0..1 grain clean-up as highlights saturate */
} sl_fx_params_t;

/* Compiled form: tone LUT and clamped spatial parameters. */
typedef struct {
    const sl_fx_params_t *p;
    fx_t tone[SL_FX_TONE_N];     /* linear exposure [0,1] -> linear display [0,1] */
    int  r_hal, r_bloom, r_veil; /* integer radii after clamping */
    int  t_hal8, t_bloom8, t_veil8;
    int  has_hal, has_bloom, has_veil, has_grain;
    int  gs;                     /* grain grid size in px */
} sl_fx_t;

/* Named look presets layered on top of a profile (uncalibrated approximations). */
typedef enum {
    SL_FX_LOOK_NEUTRAL = 0,
    SL_FX_LOOK_WARM_PRINT,       /* warm highlights, slightly cool lifted shadows */
    SL_FX_LOOK_TUNGSTEN_NIGHT,   /* tungsten balance, red halation bloom, cool shadows */
    SL_FX_LOOK_SLIDE,            /* punchy contrast and saturation, tight highlights */
    SL_FX_LOOK_PRESS_MONO        /* monochrome, coarse grain, gentle shoulder */
} sl_fx_look_t;

void sl_fx_defaults(sl_fx_params_t *p);
/* Map an existing .film profile onto this engine: WB, CCM, tone, colour, grain,
 * halation and bloom. The profile files themselves are not modified. Returns 0. */
int  sl_fx_from_profile(sl_fx_params_t *p, const sl_profile_t *prof);
/* Apply a named look on top of the current parameters. Returns 0, or -1 if the
 * look name is unknown. */
int  sl_fx_apply_look(sl_fx_params_t *p, sl_fx_look_t look);
/* Apply "key value..." lines (one per line, '#' comments) onto *p, leaving keys
 * that are absent unchanged. Unknown keys are ignored. Returns 0 on success, -1
 * on a malformed recognised line. */
int  sl_fx_parse(sl_fx_params_t *p, const char *text);
/* Clamp every parameter into its supported range (radii, intensities, sizes). */
void sl_fx_sanitize(sl_fx_params_t *p);

/* Bake the tone LUT and spatial parameters. Floating point is allowed here. */
void sl_fx_compile(sl_fx_t *f, const sl_fx_params_t *p);

/* One linear-RGB pixel through WB -> CCM -> tone -> colour/tints, in place.
 * Spatial effects (halation/bloom/grain) are not part of this call. */
void sl_fx_pixel(const sl_fx_t *f, fx_t *r, fx_t *g, fx_t *b);

/* Render the rectangle (x0,y0,w,h) of `src` into the same rectangle of `dst`.
 * Both images must have the same dimensions. Every output pixel depends only on
 * src, params and seed, so disjoint rectangles compose to the whole image. */
int sl_fx_render_rect(const sl_fx_t *f, const sl_image *src, sl_image *dst,
                      uint32_t seed, int x0, int y0, int w, int h);

/* Render the whole image. src and dst may be different buffers of equal size. */
int sl_fx_render_image(const sl_fx_t *f, const sl_image *src, sl_image *dst, uint32_t seed);

/* Convenience: compile `p` and render in place (allocates one source copy). */
int sl_fx_render_inplace(sl_image *img, const sl_fx_params_t *p, uint32_t seed);

/* Grain weight for a tone-mapped linear luma in [0,FX_ONE], exposed for tests:
 * the amplitude curve behind the exposure-dependent grain model. */
fx_t sl_fx_grain_weight(const sl_fx_params_t *p, fx_t luma);

#endif /* SL_FX_H */
