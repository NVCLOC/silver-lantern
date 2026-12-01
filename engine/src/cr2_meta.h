/* cr2_meta.h — portable TIFF/CR2 metadata parser (first decoder component).
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CR2_META_H
#define SL_CR2_META_H

#include <stddef.h>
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

/* The TIFF/maker-note part of sl_cr2_parse_metadata over any random-access source, so a
 * platform file API can feed it (contract v0.2 read_at). rd returns 1 when all n bytes at
 * offset were read. Fills everything except ljpeg/width/height (and bits_per_sample from the
 * LJ92 header); valid stays 0. Returns 0, or -1 for an unreadable or non-CR2 header. */
typedef int (*sl_cr2_read_fn)(void *user, unsigned offset, void *buf, size_t n);
int sl_cr2_parse_tiff(sl_cr2_read_fn rd, void *user, sl_cr2_meta_t *out);

#endif /* SL_CR2_META_H */