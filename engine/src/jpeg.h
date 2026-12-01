/* jpeg.h — bounded-memory streaming baseline JPEG encoder for Silver Lantern.
 * 4:2:0, standard Huffman tables, integer DCT, adjustable quality.
 * Incremental row input: never retains the full RGB image. GPLv2.
 *
 * Ownership/lifetime:
 *  - sl_jpeg_begin() allocates an encoder. Caller owns it until sl_jpeg_free().
 *  - sl_jpeg_rows()/sl_jpeg_row() feed image rows in order. After an input or
 *    write error the encoder records the failure; feeding becomes a no-op.
 *  - sl_jpeg_end() finalizes the JPEG (pads, writes EOI, flushes output) and
 *    reports success. It closes file output but does NOT free the encoder.
 *  - sl_jpeg_free() releases all encoder resources. Safe on NULL. Must be
 *    called exactly once for every encoder returned by sl_jpeg_begin().
 *
 * Memory output (path == NULL):
 *  - The encoder owns an internal growable buffer during encoding.
 *  - sl_jpeg_data() is valid only after sl_jpeg_end(). It returns the complete
 *    finalized JPEG bytes and writes their size to *size. The returned pointer
 *    is owned by the encoder and remains valid until sl_jpeg_free().
 *  - Before sl_jpeg_end(), sl_jpeg_data() returns NULL and sets *size to 0.
 *
 * Error reporting:
 *  - sl_jpeg_begin() returns NULL on invalid arguments or allocation/open failure.
 *  - sl_jpeg_end() returns 1 only when the image is complete and every buffered
 *    write, flush, and close succeeded. It returns 0 on any failure.
 *  - sl_jpeg_write() returns 1 on complete success, 0 on any failure.
 */
#ifndef SL_JPEG_H
#define SL_JPEG_H

#include <stddef.h>
#include <stdint.h>
#include "film.h"

typedef struct {
    const char *when;   /* optional timestamp metadata */
    const char *desc;   /* optional description */
    const char *fstop;  /* optional aperture string */
} sl_jpeg_meta_t;

typedef struct sl_jpeg_encoder sl_jpeg_encoder_t;

/* Begin a streaming JPEG. path==NULL creates an in-memory JPEG. */
sl_jpeg_encoder_t *sl_jpeg_begin(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta);

/* Feed RGB rows (stride bytes per row). rows<=0 or NULL inputs are ignored. */
void sl_jpeg_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);

/* Single-row helper (row points to width*3 RGB bytes). */
void sl_jpeg_row(sl_jpeg_encoder_t *j, const unsigned char *row);

/* Finalize. Returns 1 on complete success, 0 on any failure. Does not free. */
int sl_jpeg_end(sl_jpeg_encoder_t *j);

/* One-shot encode of a full RGB image. Returns 1 on complete success. */
int sl_jpeg_write(const char *path, const unsigned char *rgb, int stride, int width, int height,
                  int quality, const sl_jpeg_meta_t *meta);

/* Peak memory (bytes) observed by JPEG encoders in this process. */
size_t sl_jpeg_peak_memory(void);
/* Peak memory (bytes) observed by raw->jpeg pipeline (raw_dev + film stream + jpeg). */
size_t sl_jpeg_pipeline_peak_memory(void);

/* Memory-buffer access for path==NULL encoders. Valid only after sl_jpeg_end(). */
const unsigned char *sl_jpeg_data(sl_jpeg_encoder_t *j, size_t *size);

/* Free encoder and owned buffers. Safe on NULL. */
void sl_jpeg_free(sl_jpeg_encoder_t *j);

/* Integration helper: develop a CR2 into a JPEG. */
int sl_raw_develop_to_jpeg(const char *raw_path, const char *jpeg_path, int quality);
int sl_raw_develop_to_jpeg_profile(const char *raw_path, const char *jpeg_path, int quality,
                                   const char *profile_path);
int sl_raw_develop_to_jpeg_with_profile(const char *raw_path, const char *jpeg_path, int quality,
                                        const char *profile_path);
int sl_raw_develop_to_jpeg_film(const char *raw_path, const char *jpeg_path, int quality,
                                const char *profile_path);
int sl_raw_develop_to_jpeg_with_film_path(const char *raw_path, const char *jpeg_path, int quality,
                                          const char *profile_path);
int sl_raw_to_jpeg_profile(const char *raw_path, const char *jpeg_path, int quality,
                           const char *profile_path);
int sl_raw_to_jpeg_film(const char *raw_path, const char *jpeg_path, int quality,
                        const char *profile_path);
int sl_raw_develop_to_jpeg_profile_ptr(const char *raw_path, const char *jpeg_path, int quality,
                                       const sl_profile_t *profile);
int sl_raw_develop_to_jpeg_with_profile_ptr(const char *raw_path, const char *jpeg_path, int quality,
                                            const sl_profile_t *profile);
int sl_raw_develop_to_jpeg_with_profile_obj(const char *raw_path, const char *jpeg_path, int quality,
                                            const sl_profile_t *profile);
int sl_raw_develop_film_to_jpeg(const char *raw_path, const char *jpeg_path, int quality,
                                const sl_profile_t *profile);
int sl_raw_develop_profile_to_jpeg(const char *raw_path, const char *jpeg_path, int quality,
                                   const sl_profile_t *profile);
int sl_raw_develop_to_jpeg_with_film(const char *raw_path, const char *jpeg_path, int quality,
                                     const sl_film_t *film);
int sl_raw_develop_to_jpeg_with_compiled_film(const char *raw_path, const char *jpeg_path, int quality,
                                              const sl_film_t *film);
int sl_raw_develop_film_to_jpeg_compiled(const char *raw_path, const char *jpeg_path, int quality,
                                         const sl_film_t *film);
int sl_raw_develop_to_jpeg_profile_seed(const char *raw_path, const char *jpeg_path, int quality,
                                        const char *profile_path, uint32_t seed);
int sl_raw_develop_to_jpeg_with_profile_seed(const char *raw_path, const char *jpeg_path, int quality,
                                             const sl_profile_t *profile, uint32_t seed);
int sl_raw_develop_to_jpeg_with_film_seed(const char *raw_path, const char *jpeg_path, int quality,
                                          const sl_film_t *film, uint32_t seed);

#endif /* SL_JPEG_H */
