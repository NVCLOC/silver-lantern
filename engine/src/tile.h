/* tile.h — memory-efficient tiled image processing (host + camera).
 *
 * Operates on sl_image buffers but processes a bounded number of rows at a
 * time, so peak memory stays O(tile_width * tile_height) rather than O(image).
 * Results are bit-identical to the whole-image paths for tiles that partition
 * the image exactly; partial final tiles are handled.
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_TILE_H
#define SL_TILE_H

#include <stdint.h>
#include <stddef.h>
#include "image.h"
#include "film.h"
#include "expo.h"
#include "fixed.h"

/* Recommended tile height (rows) for a free-RAM budget (bytes), image width and bytes per
 * pixel: free_ram / (w * bytes_per_pixel), clamped to [1, 256]. */
int sl_tile_height_for_ram(int w, size_t free_ram, int bytes_per_pixel);

/* Apply the per-pixel film stage to img in horizontal tiles. The spatial
 * (grain/halation) stage runs once on the full buffer afterwards, so this is
 * NOT a fully tile-bounded path; peak memory still includes the grain mask. */
int sl_film_render_image_tiled(const sl_film_t *f, sl_image *img, uint32_t seed, int tile_h);

/* Composite n input images into out in horizontal tiles (linear light). */
int sl_me_composite_tiled(sl_image *out, sl_image **ins, int n, sl_blend_t mode,
                          fx_t intensity, int tile_h);

#endif /* SL_TILE_H */