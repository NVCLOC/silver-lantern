/* cr2_decode.h — CR2 decoding interface.
 * Host implementation shells out to dcraw; portable raw decoding streams
 * rows/tiles with bounded compressed input. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CR2_DECODE_H
#define SL_CR2_DECODE_H

#include <stddef.h>
#include "image.h"

/* Configurable bounded compressed-input buffer (default 64 KiB). */
void   sl_cr2_set_input_buf_size(size_t bytes);
size_t sl_cr2_get_input_buf_size(void);

/* Decode a CR2 to an RGB sl_image. Returns 0 on success. */
int sl_cr2_decode_file(const char *path, sl_image **out);

/* Reconstruct the RAW pixel array from a CR2 using the portable lj92
 * decoder. On success, *out is a malloc'd array of *w * *h samples
 * (row-major), and the caller frees it. Returns 0 on success. */
int sl_cr2_decode_raw(const char *path, uint16_t **out, int *w, int *h);

/* Streaming raw decode: emits one full row at a time (width samples). */
typedef int (*sl_cr2_row_cb)(int row, const uint16_t *row_pixels, int width, void *user);
int sl_cr2_decode_raw_stream(const char *path, sl_cr2_row_cb cb, void *user);

/* Tiled raw decode: emits tile_h rows at a time (last tile may be smaller). */
typedef int (*sl_cr2_tile_cb)(int y, int tile_h, const uint16_t *tile_pixels, int width, void *user);
int sl_cr2_decode_raw_tiled(const char *path, int tile_h, sl_cr2_tile_cb cb, void *user);

/* Naming aliases. */
int sl_cr2_decode_raw_rows(const char *path, sl_cr2_row_cb cb, void *user);
int sl_cr2_decode_stream(const char *path, sl_cr2_row_cb cb, void *user);
int sl_cr2_stream_decode(const char *path, sl_cr2_row_cb cb, void *user);
int sl_cr2_decode_rows(const char *path, sl_cr2_row_cb cb, void *user);

#endif /* SL_CR2_DECODE_H */