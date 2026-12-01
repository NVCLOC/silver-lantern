/* film.h — the film-simulation profile and the shared render pipeline (Phase 3/4).
 *
 * One pipeline serves both the low-res Live View preview and the full-res final
 * render; the preview simply runs it on a smaller buffer. Per-pixel work is
 * integer/LUT only. Profile setup (sl_film_compile) runs once and may use float.
 *
 * Pipeline order (per pixel, linear domain unless noted):
 *   black-level subtract -> WB -> CCM -> push/pull gain -> tone curve (+highlight
 *   roll-off, shadow) -> saturation -> hue-vs-hue / luma-vs-sat tweaks -> encode.
 * Grain / halation / bloom are spatial and run in a separate pass (grain.h).
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FILM_H
#define SL_FILM_H

#include <stdint.h>
#include <stddef.h>
#include "fixed.h"
#include "color.h"

#define SL_TONE_LUT_N 64
#define SL_PROFILE_NAME_MAX 32

/* User-facing, CF-loadable profile parameters (mission §7 "Profile configuration"). */
typedef struct {
    char   name[SL_PROFILE_NAME_MAX];
    /* white balance bias as per-channel linear gains (Q16) */
    fx_t   wb_r, wb_g, wb_b;
    /* 3x3 color response matrix (Q16, linear) */
    sl_ccm_t ccm;
    /* tone: contrast (Q16, 1.0=neutral), black lift, highlight softness (0..1 Q16) */
    fx_t   contrast;
    fx_t   shadow_lift;      /* raises deep shadows (Q16, 0=none) */
    fx_t   highlight_soft;   /* 0=hard clip, FX_ONE=very soft roll-off */
    fx_t   push_pull;        /* exposure gain in stops*FX_ONE; +FX_ONE = +1 stop */
    /* color */
    fx_t   saturation;       /* Q16, 1.0 = neutral */
    fx_t   hue_shift;        /* global hue rotation, Q16 turns (1.0 = 360deg) */
    /* grain / halation (consumed by grain.h) */
    fx_t   grain_intensity;  /* 0..1 Q16 */
    fx_t   grain_size;       /* Q16, >=1.0 = coarser */
    fx_t   halation_intensity; /* 0..1 Q16 */
    fx_t   halation_radius;  /* pixels, Q16 */
    fx_t   bloom;            /* 0..1 Q16 */
    /* noise handling */
    fx_t   chroma_nr;        /* 0..1 Q16 */
    fx_t   luma_nr;          /* 0..1 Q16 */
    int    is_bw;            /* 1 = monochrome stock */
    uint16_t black_level;    /* sensor black level in 16-bit linear scene units */
} sl_profile_t;

/* Compiled form: tone LUT baked from contrast/shadow/highlight. */
typedef struct {
    const sl_profile_t *p;
    fx_t tone[SL_TONE_LUT_N];   /* maps linear [0,1] -> linear [0,1] */
    fx_t push_gain;             /* 2^(push_pull stops), Q16 */
} sl_film_t;

void sl_profile_defaults(sl_profile_t *p);      /* neutral identity profile */
void sl_film_compile(sl_film_t *f, const sl_profile_t *p); /* bake LUTs (float ok) */

/* Render one linear-RGB pixel (Q16) in place through the tone/color pipeline.
 * Input and output are LINEAR Q16; spatial effects are applied separately. */
void sl_film_pixel(const sl_film_t *f, fx_t *r, fx_t *g, fx_t *b);

/* Convenience: render an 8-bit sRGB image buffer in place (host / JPEG path).
 * w*h pixels, 3 bytes each. Applies the full pipeline incl. grain/halation. */
struct sl_image; /* fwd */
void sl_film_render_image(const sl_film_t *f, struct sl_image *img, uint32_t seed);

/* Grain for one encoded sRGB row (width*3 bytes) in place, deterministic from (x, y, seed):
 * the grain stage of the streaming renderer, usable without its buffers. */
void sl_film_grain_row(const sl_profile_t *p, int y, unsigned char *px, int width, uint32_t seed);

/* ---- Bounded-memory streaming film renderer ----
 * Applies the same film pipeline as sl_film_render_image to a row stream:
 *   per-pixel film -> halation -> bloom -> grain.
 * Spatial effects use bounded row buffers (radius-dependent halos); no full-image
 * allocation. Grain is deterministic from absolute (x,y,seed).
 *
 * Rows must be pushed in order y=0..height-1. push() may emit zero or more rows
 * via the emit callback. finish() emits all remaining rows. free() releases all
 * resources (safe on NULL). */
typedef int (*sl_film_stream_emit_fn)(int y, const unsigned char *rgb, int width, void *user);
typedef struct sl_film_stream sl_film_stream_t;

sl_film_stream_t *sl_film_stream_new(int width, int height, const sl_film_t *film,
                                     uint32_t seed, sl_film_stream_emit_fn emit, void *user);
/* Push one RGB row (width*3 bytes). Returns 0 on success, -1 on emit failure. */
int sl_film_stream_push(sl_film_stream_t *s, int y, const unsigned char *rgb, int width);
/* Flush delayed rows after the last push. Returns 0 on success, -1 on emit failure. */
int sl_film_stream_finish(sl_film_stream_t *s);
void sl_film_stream_free(sl_film_stream_t *s);
/* Peak heap bytes allocated by this stream (includes internal buffers). */
size_t sl_film_stream_peak_memory(const sl_film_stream_t *s);

#endif /* SL_FILM_H */
