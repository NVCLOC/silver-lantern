/* cr2_meta.h — portable TIFF/CR2 metadata parser (first decoder component).
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CR2_META_H
#define SL_CR2_META_H

#include <stdint.h>
#include "lj92.h"

typedef struct {
    char model[64];
    int orientation;
    int width;
    int height;
    int bits_per_sample;
    int compression;
    unsigned raw_offset;
    unsigned raw_length;
    int slices[3];
    int wb[3];          /* red, green, blue from Canon maker note (0 if absent) */
    int crop_l, crop_t, crop_w, crop_h;
    int white_level;
    sl_lj92_header_t ljpeg;
    int valid;
} sl_cr2_meta_t;

int sl_cr2_parse_metadata(const char *path, sl_cr2_meta_t *out);

#endif /* SL_CR2_META_H */