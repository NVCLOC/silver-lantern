/* preview.h — 320x240 preview renderer (portable, host/camera shared).
 *
 * Reuses the engine pipeline so preview and final renders stay consistent:
 * downsampling is the only preview-specific step; film/ME math is shared.
 * Overlays (histogram, exposure info, profile name) are drawn on the encoded
 * preview buffer. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_PREVIEW_RENDERER_H
#define SL_PREVIEW_RENDERER_H

#include <stdint.h>
#include "fixed.h"
#include "image.h"
#include "film.h"
#include "expo.h"

#define SL_PREVIEW_W 320
#define SL_PREVIEW_H 240

typedef struct {
    int show_histogram;
    int show_exposure;
    int show_profile;
    fx_t blend_intensity;   /* gain/weight for ME compositing */
    int downscale_mode;     /* 0=nearest,1=bilinear,2=area */
} sl_preview_opts_t;

/* Nearest-neighbour downscale src -> dst (dst already allocated). */
void sl_preview_downscale(const sl_image *src, sl_image *dst);

/* Bilinear downscale (smoother, moderate cost). */
void sl_preview_downscale_bilinear(const sl_image *src, sl_image *dst);

/* Area-average downscale (best quality for downscale, higher cost). */
void sl_preview_downscale_area(const sl_image *src, sl_image *dst);

/* Composite n frames into dst (linear light, shared expo path). */
int  sl_preview_composite(sl_image *dst, sl_image **frames, int n, sl_blend_t mode, fx_t intensity);

/* Apply a compiled film profile to dst in place (full pipeline incl. grain). */
void sl_preview_apply_film(sl_image *dst, const sl_film_t *film, uint32_t seed);

/* Overlay helpers (drawn on encoded 8-bit buffer). */
void sl_preview_draw_histogram(sl_image *dst, const sl_image *src);
void sl_preview_draw_exposure(sl_image *dst, int iso, int shutter_us, int aperture_x10, int wb_kelvin);
void sl_preview_draw_profile(sl_image *dst, const char *name);

/* Public text overlay helper (5x7 font). */
void sl_preview_draw_text(sl_image *dst, int x, int y, const char *s);

/* Full preview pipeline. Returns 0 on success. Frames may be any size; they are
 * downscaled to dst dimensions. film may be NULL to skip film sim. */
int  sl_preview_render(sl_image *dst, sl_image **frames, int nframes, sl_blend_t mode,
                       const sl_film_t *film, const sl_preview_opts_t *opts,
                       int iso, int shutter_us, int aperture_x10, int wb_kelvin,
                       uint32_t seed);

#endif /* SL_PREVIEW_RENDERER_H */
