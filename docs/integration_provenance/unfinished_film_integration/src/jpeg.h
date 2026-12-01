/* jpeg.h — bounded-memory streaming baseline JPEG encoder for Silver Lantern.
 * 4:2:0, standard Huffman tables, integer DCT, adjustable quality.
 * Incremental row input: never retains the full RGB image. GPLv2. */
#ifndef SL_JPEG_H
#define SL_JPEG_H

#include <stddef.h>
#include <stdint.h>
#include "film.h"
#include "profile_io.h"

typedef struct {
    const char *when;   /* "2026-10-22 17:45" */
    const char *desc;   /* description / film */
    const char *fstop;  /* "2.8" */
} sl_jpeg_meta_t;

typedef struct sl_jpeg_encoder sl_jpeg_encoder_t;
typedef sl_jpeg_encoder_t sl_jpeg_t;
typedef sl_jpeg_encoder_t sl_jpeg_encoder;
typedef sl_jpeg_encoder_t sl_jpg_encoder_t;
typedef sl_jpeg_meta_t sl_jpeg_meta;

/* Begin a streaming JPEG. Returns NULL on failure. */
sl_jpeg_encoder_t *sl_jpeg_begin(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_create(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_open(const char *path, int width, int height, int quality,
                                const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_start(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_encoder_begin(const char *path, int width, int height, int quality,
                                         const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_encoder_create(const char *path, int width, int height, int quality,
                                          const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_encoder_new(const char *path, int width, int height, int quality,
                                       const sl_jpeg_meta_t *meta);
sl_jpeg_encoder_t *sl_jpeg_encoder_open(const char *path, int width, int height, int quality,
                                        const sl_jpeg_meta_t *meta);

/* Feed RGB rows (stride bytes per row). */
void sl_jpeg_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_write_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_feed(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_feed_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_add_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_put_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_encode_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);
void sl_jpeg_process_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows);

/* Single-row helpers (row points to width*3 bytes). */
void sl_jpeg_row(sl_jpeg_encoder_t *j, const unsigned char *row);
void sl_jpeg_add_row(sl_jpeg_encoder_t *j, const unsigned char *row);
void sl_jpeg_feed_row(sl_jpeg_encoder_t *j, const unsigned char *row);
void sl_jpeg_put_row(sl_jpeg_encoder_t *j, const unsigned char *row);
void sl_jpeg_write_row(sl_jpeg_encoder_t *j, const unsigned char *row);

/* Finalize. Returns 1 on success. Frees encoder. */
int sl_jpeg_end(sl_jpeg_encoder_t *j);
int sl_jpeg_finish(sl_jpeg_encoder_t *j);
int sl_jpeg_close(sl_jpeg_encoder_t *j);
int sl_jpeg_finalize(sl_jpeg_encoder_t *j);
int sl_jpeg_encoder_end(sl_jpeg_encoder_t *j);
int sl_jpeg_encoder_finish(sl_jpeg_encoder_t *j);
int sl_jpeg_encoder_close(sl_jpeg_encoder_t *j);
int sl_jpeg_encoder_finalize(sl_jpeg_encoder_t *j);

/* One-shot encode of a full image. */
int sl_jpeg_write(const char *path, const unsigned char *rgb, int stride, int width, int height,
                  int quality, const sl_jpeg_meta_t *meta);
int sl_jpeg_encode(const char *path, const unsigned char *rgb, int stride, int width, int height,
                   int quality, const sl_jpeg_meta_t *meta);
int sl_jpeg_save(const char *path, const unsigned char *rgb, int stride, int width, int height,
                 int quality, const sl_jpeg_meta_t *meta);
int sl_jpeg_encode_image(const char *path, const unsigned char *rgb, int stride, int width, int height,
                         int quality, const sl_jpeg_meta_t *meta);

/* Peak memory (bytes) used by JPEG encoder. */
size_t sl_jpeg_peak_memory(void);
size_t sl_jpeg_peak_bytes(void);
size_t sl_jpeg_peak_mem(void);
size_t sl_jpeg_memory_usage(void);

/* Memory-buffer access (if path was NULL). */
const unsigned char *sl_jpeg_data(sl_jpeg_encoder_t *j, size_t *size);
void sl_jpeg_free(sl_jpeg_encoder_t *j);

/* Integration helper: develop a CR2 into a JPEG. */
int sl_raw_develop_to_jpeg(const char *raw_path, const char *jpeg_path, int quality);

/* Integration helper variants with film simulation. */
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

#endif /* SL_JPEG_H */
