/* film_jpeg.h — streaming film row adapter using the canonical JPEG API.
 *
 * Applies a compiled film profile to RGB rows emitted by sl_raw_develop_stream
 * and feeds them to a canonical sl_jpeg_encoder. The adapter owns its scratch
 * row buffer; it never mutates the input RGB buffer and never owns the encoder
 * or the compiled film.
 *
 * Per-pixel work is fixed-point only (Q16 via sl_film_pixel). Spatial effects
 * (grain, halation, bloom) are intentionally not applied here.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FILM_JPEG_H
#define SL_FILM_JPEG_H

#include <stddef.h>
#include "jpeg.h"
#include "film.h"
#include "raw_dev.h"

typedef struct {
    sl_jpeg_encoder_t *enc;
    const sl_film_t   *film;    /* NULL = pass-through, no film applied */
    unsigned char     *scratch; /* width * 3 bytes, adapter-owned */
    int                width;
} sl_film_row_adapter_t;

/* Initialize adapter. Allocates scratch buffer (width*3). Returns 0 on
 * success, -1 on invalid args or allocation failure. On failure the adapter
 * is zeroed and owns no resources. */
int sl_film_row_adapter_init(sl_film_row_adapter_t *a, sl_jpeg_encoder_t *enc,
                             const sl_film_t *film, int width);

/* sl_raw_rgb_row_cb-compatible callback. Copies rgb to adapter-owned scratch,
 * applies film per pixel (sRGB8 -> linear Q16 -> sl_film_pixel -> sRGB8) when
 * film is non-NULL, then feeds scratch to sl_jpeg_rows. Does NOT mutate rgb.
 * Returns 0 on success, -1 on error (including encoder write failure). */
int sl_film_row_adapter_cb(int row, const unsigned char *rgb, int width, void *user);

/* Free adapter-owned scratch buffer. Does NOT free enc or film. Safe on NULL
 * or zeroed adapter. Idempotent. */
void sl_film_row_adapter_free(sl_film_row_adapter_t *a);

/* Convenience: develop a CR2 through a compiled film and write a JPEG using
 * the canonical JPEG API. film may be NULL for no film application.
 * Returns 0 on complete success, -1 on any failure. */
int sl_raw_develop_film_to_jpeg(const char *raw_path, const char *jpeg_path,
                                int quality, const sl_film_t *film);

#endif /* SL_FILM_JPEG_H */
