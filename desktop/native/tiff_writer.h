/* tiff_writer.h - minimal uncompressed 8-bit RGB TIFF writer for the desktop
 * darkroom. This is an output-size capability, not an image-processing path:
 * input rows are the final RGB bytes produced by the Silver Lantern engine.
 *
 * The writer is deliberately small and bounded: the TIFF header is written
 * before the pixel rows, so no seek or full-image buffer is required.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_TIFF_WRITER_H
#define SL_DESKTOP_TIFF_WRITER_H

#include <stdint.h>

typedef struct sl_tiff_writer sl_tiff_writer_t;

/* Open `path` for writing and emit the TIFF header. Returns NULL on error. */
sl_tiff_writer_t *sl_tiff_begin(const char *path, int width, int height);

/* Append one tightly packed RGB row (width * 3 bytes). Returns 0 on success. */
int sl_tiff_row(sl_tiff_writer_t *w, const unsigned char *rgb);

/* Finish and close. Returns 1 only when every row was written and the file
 * closed cleanly. Does not free the writer. */
int sl_tiff_end(sl_tiff_writer_t *w);

/* Close and release without checking completeness. Safe on NULL. */
void sl_tiff_abort(sl_tiff_writer_t *w);

#endif /* SL_DESKTOP_TIFF_WRITER_H */
