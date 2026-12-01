/* align.h — simple translation alignment for multi-frame stacking.
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_ALIGN_H
#define SL_ALIGN_H

#include <stdint.h>
#include "image.h"

/* Find (dx,dy) in [-search,search] minimizing SAD between src and ref.
 * Returns 0 on success. */
int sl_align_translation(const sl_image *src, const sl_image *ref, int search, int *dx, int *dy);

#endif /* SL_ALIGN_H */