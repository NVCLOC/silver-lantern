/* cr2_decode.h — CR2 decoding interface.
 * Host implementation shells out to dcraw; embedded implementation is pending
 * (M-Film portable decoder integration). GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CR2_DECODE_H
#define SL_CR2_DECODE_H

#include "image.h"

/* Decode a CR2 to an RGB sl_image. Returns 0 on success. */
int sl_cr2_decode_file(const char *path, sl_image **out);

/* Reconstruct the RAW pixel array from a CR2 using the portable lj92
 * decoder. On success, *out is a malloc'd array of *w * *h samples
 * (row-major), and the caller frees it. Returns 0 on success. */
int sl_cr2_decode_raw(const char *path, int **out, int *w, int *h);

#endif /* SL_CR2_DECODE_H */