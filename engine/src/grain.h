/* grain.h — spatial film effects: grain, halation, bloom (Phase 3 spatial pass).
 * Operate on an 8-bit encoded sl_image in place. GPLv2. Part of Silver Lantern. */
#ifndef SL_GRAIN_H
#define SL_GRAIN_H
#include <stdint.h>
#include "film.h"
struct sl_image;

/* Add film grain. Noise is luminance-weighted (strongest in midtones, like real
 * film), optionally coarsened by grain_size. Deterministic given seed. */
void sl_grain_apply(struct sl_image *img, const sl_profile_t *p, uint32_t seed);

/* Halation (reddish glow bleeding from bright highlights) + optional bloom.
 * No-op when both intensities are zero. */
void sl_grain_halation(struct sl_image *img, const sl_profile_t *p);

/* separable box blur of a single 8-bit plane (utility, exposed for tests/denoise) */
void sl_box_blur_plane(uint8_t *plane, int w, int h, int radius);

#endif
