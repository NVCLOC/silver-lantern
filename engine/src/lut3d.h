/* lut3d.h — portable 3D LUT (tetrahedral interpolation), M-Film style.
 * Operates on 8-bit sRGB buffers. On-demand loading from storage supported via
 * sl_lut3d_load_file. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_LUT3D_H
#define SL_LUT3D_H

#include <stdint.h>
#include <stddef.h>
#include "image.h"

typedef struct {
    int n;            /* points per axis */
    uint8_t *data;    /* n*n*n*3, RGB triples, b fastest */
} sl_lut3d_t;

/* Prepared coordinates for an sRGB8 row. Borrows the full, b-fastest SL3D table. */
typedef struct {
    const uint8_t *data;
    uint32_t offset[3][256];
    uint8_t weight[256];
    unsigned step[3];
} sl_lut3d_rows;

int sl_lut3d_prepare_rows(sl_lut3d_rows *rows, const uint8_t *data, unsigned n);
void sl_lut3d_apply_row(const sl_lut3d_rows *rows, uint8_t *rgb, size_t pixels);

sl_lut3d_t *sl_lut3d_new(int n);
void sl_lut3d_free(sl_lut3d_t *l);
int sl_lut3d_load_file(sl_lut3d_t **out, const char *path);
int sl_lut3d_save_file(const sl_lut3d_t *l, const char *path);

/* Identity LUT (output == input). */
void sl_lut3d_identity(sl_lut3d_t *l);

/* Apply in place with tetrahedral interpolation. */
void sl_lut3d_apply_image(const sl_lut3d_t *l, sl_image *img);

#endif /* SL_LUT3D_H */
