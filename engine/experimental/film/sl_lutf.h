/* sl_lutf.h - full-precision 3D LUT for the desktop 16-bit path.
 *
 * One float table in the engine's order ((r*n*n + g*n + b)*3, blue fastest),
 * loaded from a .cube (full precision, via sl_cube_parse_float) or an .sl3d
 * (8-bit entries / 255). Lookup is the engine's tetrahedral interpolation
 * (engine/src/lut3d.c: same tetrahedra and weights) in floating point, so a
 * 16-bit image keeps its precision through the LUT. Input and output are
 * display sRGB in [0,1] (C2 in docs/DESKTOP_PIPELINE.md).
 *
 * GPLv2. Part of Silver Lantern. Host-only; not linked into the camera alpha.
 */
#ifndef SL_LUTF_H
#define SL_LUTF_H

#include <stdint.h>

typedef struct {
    int n;
    float *data;
} sl_lutf_t;

/* Load by extension (.cube or .sl3d, case-insensitive). 0, or -1. */
int sl_lutf_load(sl_lutf_t *l, const char *path);
void sl_lutf_free(sl_lutf_t *l);

/* One RGB triple in [0,1] (clamped), in place. */
void sl_lutf_apply(const sl_lutf_t *l, float rgb[3]);

/* `count` interleaved RGB pixels in place: 16-bit (65535 = 1.0) or 8-bit. */
void sl_lutf_apply_u16(const sl_lutf_t *l, uint16_t *rgb, int count);
void sl_lutf_apply_u8(const sl_lutf_t *l, uint8_t *rgb, int count);

#endif /* SL_LUTF_H */
