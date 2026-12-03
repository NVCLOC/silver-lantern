/* sl_fx16.h — 16-bit precision and bounded-memory streaming extensions for the
 * experimental film look engine (engine/experimental/film/sl_fx.h).
 *
 * Outside the frozen photography surface (docs/PHOTOGRAPHY_FREEZE.sha256).
 * Host-only; not linked into the offline ARM alpha.
 *
 * Colour-space contract (docs/DESKTOP_PIPELINE.md):
 *   - Input:  display sRGB (IEC 61966-2-1, C2), 8-bit [0..255] or 16-bit [0..65535].
 *   - Core:   decodes to Q16 linear light, runs the exact same sl_fx_pixel()
 *             (WB -> CCM -> log-domain tone curve -> monochrome/sat/hue ->
 *             shadow/highlight tints), encodes back to C2 sRGB at native bit depth,
 *             applies spatial halation/bloom/veil masks (3-pass separable box blur,
 *             clamped to image bounds), then adds deterministic exposure-dependent
 *             grain keyed on absolute (x, y, seed).
 *   - Output: display sRGB (C2) at the same bit depth (no 8-bit quantization in
 *             the 16-bit path).
 *
 * Memory & determinism:
 *   - sl_fx_stream_t (8-bit) and sl_fx16_stream_t (16-bit) buffer only
 *     (band_h + 2 * halo) tone-mapped rows (O(width * (band_h + halo)), never
 *     O(width * height)), with halo = 3 * max_radius <= 36 rows.
 *   - Streaming 8-bit output is bit-identical to sl_fx_render_image().
 *   - Streaming 16-bit output is bit-identical to sl_fx16_render_image() and to
 *     any disjoint rectangle tiling via sl_fx16_render_rect().
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FX16_H
#define SL_FX16_H

#include <stddef.h>
#include <stdint.h>

#include "sl_fx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exact IEC 61966-2-1 16-bit sRGB <-> Q16 linear [0, FX_ONE] conversions. */
fx_t     sl_fx16_srgb16_to_linear(uint16_t s);
uint16_t sl_fx16_linear_to_srgb16(fx_t lin);

/* ---- 16-bit rectangular / whole-image renderer -------------------------- */

/* Render rectangle (x0, y0, w, h) of `src` (imgw*imgh*3 uint16_t C2 sRGB) into
 * the same rectangle of `dst`. src and dst must be distinct buffers of the same
 * dimensions. Returns 0 on success, -1 on invalid arguments or OOM. */
int sl_fx16_render_rect(const sl_fx_t *f, const uint16_t *src, uint16_t *dst,
                        int imgw, int imgh, uint32_t seed,
                        int x0, int y0, int w, int h);

int sl_fx16_render_image(const sl_fx_t *f, const uint16_t *src, uint16_t *dst,
                         int imgw, int imgh, uint32_t seed);

/* ---- Bounded-memory row-streaming 8-bit renderer (bit-exact w/ sl_fx) --- */

typedef int (*sl_fx_emit8_fn)(int y, const uint8_t *rgb, int width, void *user);
typedef struct sl_fx_stream sl_fx_stream_t;

/* Exact heap footprint of an 8-bit stream with default band height (64 rows,
 * or 1 row when spatial blur is inactive). */
size_t sl_fx_stream_footprint(int width, int height, const sl_fx_t *f);

/* Create an 8-bit stream. `band_h` <= 0 selects the default (64 rows). */
sl_fx_stream_t *sl_fx_stream_new_band(int width, int height, int band_h,
                                      const sl_fx_t *f, uint32_t seed,
                                      sl_fx_emit8_fn emit, void *user);
sl_fx_stream_t *sl_fx_stream_new(int width, int height, const sl_fx_t *f,
                                 uint32_t seed, sl_fx_emit8_fn emit, void *user);
int    sl_fx_stream_push(sl_fx_stream_t *s, int y, const uint8_t *rgb, int width);
int    sl_fx_stream_finish(sl_fx_stream_t *s);
void   sl_fx_stream_free(sl_fx_stream_t *s);
size_t sl_fx_stream_peak_memory(const sl_fx_stream_t *s);

/* ---- Bounded-memory row-streaming 16-bit renderer ----------------------- */

typedef int (*sl_fx_emit16_fn)(int y, const uint16_t *rgb16, int width, void *user);
typedef struct sl_fx16_stream sl_fx16_stream_t;

size_t sl_fx16_stream_footprint(int width, int height, const sl_fx_t *f);

sl_fx16_stream_t *sl_fx16_stream_new_band(int width, int height, int band_h,
                                          const sl_fx_t *f, uint32_t seed,
                                          sl_fx_emit16_fn emit, void *user);
sl_fx16_stream_t *sl_fx16_stream_new(int width, int height, const sl_fx_t *f,
                                     uint32_t seed, sl_fx_emit16_fn emit, void *user);
int    sl_fx16_stream_push(sl_fx16_stream_t *s, int y, const uint16_t *rgb16, int width);
int    sl_fx16_stream_finish(sl_fx16_stream_t *s);
void   sl_fx16_stream_free(sl_fx16_stream_t *s);
size_t sl_fx16_stream_peak_memory(const sl_fx16_stream_t *s);

#ifdef __cplusplus
}
#endif

#endif /* SL_FX16_H */
