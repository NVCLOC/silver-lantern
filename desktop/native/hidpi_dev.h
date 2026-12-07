/* hidpi_dev.h - 16-bit linear development for the desktop high-precision export.
 *
 * This is a desktop output path, not a replacement for the frozen engine
 * developer. It reuses the engine's CR2 decoder, black/white levels, white
 * balance defaults and colour primitives, but keeps every intermediate sample
 * in Q16 linear light. The engine's 8-bit developer is never involved, so no
 * 8-bit result is expanded to 16 bits.
 *
 * The bilinear RGGB reconstruction matches engine/src/raw_dev.c exactly (same
 * neighbour averages and the same `sl_lin16_to_fx` conversion) so a
 * single-exposure export can be checked sample for sample against the engine's
 * 8-bit output.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_HIDPI_DEV_H
#define SL_DESKTOP_HIDPI_DEV_H

#include <stdint.h>

#include "color.h"
#include "cr2_meta.h"

typedef struct {
    int width;
    int height;
    int black;
    int white;
    fx_t wb_r, wb_g, wb_b;
    sl_ccm_t ccm;
} sl_hidpi_dev_t;

/* Black/white levels, as-shot white balance and the engine's default CCM. */
void sl_hidpi_dev_init(sl_hidpi_dev_t *d, const sl_cr2_meta_t *m);

/* Reconstruct one row exactly as the engine's bilinear RGGB developer does,
 * but keep the result in Q16 linear scene light (no white balance, no colour
 * matrix, no sRGB encoding). prev/next are the neighbouring RAW rows; clamp
 * them to curr at the image edges. `out` holds 3*width samples. */
void sl_hidpi_demosaic_row(const uint16_t *prev, const uint16_t *curr, const uint16_t *next,
                           int y, const sl_hidpi_dev_t *d, fx_t *out);

/* Convert one Q16 linear scene row to the file's output encoding:
 *   srgb != 0 -> as-shot white balance, colour matrix, 16-bit sRGB
 *   srgb == 0 -> 16-bit linear camera RGB (linear DNG)
 * `out` holds 3*width samples. */
void sl_hidpi_render_row(const sl_hidpi_dev_t *d, const fx_t *linear, int width,
                         uint16_t *out, int srgb);

/* Q16 linear [0,1] -> 16-bit linear. Rounded, clamped. */
uint16_t sl_hidpi_fx_to_linear16(fx_t v);

/* 16-bit linear -> 16-bit sRGB-encoded (IEC 61966-2-1), rounded. The table is
 * built once; values are exact to the 16-bit output resolution. */
uint16_t sl_hidpi_linear16_to_srgb16(uint16_t linear16);

/* Q16 linear -> 16-bit sRGB-encoded. */
uint16_t sl_hidpi_fx_to_srgb16(fx_t v);

#endif /* SL_DESKTOP_HIDPI_DEV_H */
