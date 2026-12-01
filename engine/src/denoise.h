/* denoise.h — low-light processing (Phase 6).
 *
 * Single-frame: hot-pixel rejection, chroma noise reduction, edge-preserving luma
 * smoothing. Multi-frame merge (the real SNR win) is sl_expo_* AVG in expo.h.
 * Operates on 8-bit encoded sl_image; denoise strength from the active profile.
 *
 * Design stance (mission §10): prioritise detail/texture over aggressive smoothing;
 * never confuse digital gain with sensitivity. Extended ISO is honest digital push
 * done upstream (film push_pull) plus these calibrated steps, labelled as effective.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DENOISE_H
#define SL_DENOISE_H
#include <stdint.h>
#include "film.h"
struct sl_image;

/* Replace isolated hot/dead pixels (spikes vs 4-neighbour median) above `thresh`. */
void sl_denoise_hotpixel(struct sl_image *img, int thresh);

/* Chroma noise reduction: smooth the color-difference planes, keep luma sharp.
 * strength Q16 in [0,1]; radius grows with strength. */
void sl_denoise_chroma(struct sl_image *img, fx_t strength);

/* Edge-preserving luma smoothing: averages only neighbours within `edge` of centre
 * luma, so edges survive. strength Q16 scales the blend. */
void sl_denoise_luma(struct sl_image *img, fx_t strength, int edge);

/* Fixed-pattern noise (column/row) reduction. strength Q16. */
void sl_denoise_fpn(struct sl_image *img, fx_t strength);

/* Banding (low-frequency stripes) reduction. strength Q16. */
void sl_denoise_banding(struct sl_image *img, fx_t strength);

/* Noise-aware sharpening (unsharp mask, edge-gated). amount Q16, edge threshold. */
void sl_denoise_sharpen(struct sl_image *img, fx_t amount, int edge);

/* Apply profile NR plus FPN/banding/sharpen based on ISO (effective push). */
void sl_denoise_apply_ex(struct sl_image *img, const sl_profile_t *p, int iso);

/* Apply the profile's NR settings in order (hotpixel -> chroma -> luma). */
void sl_denoise_apply(struct sl_image *img, const sl_profile_t *p);

#endif
