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
 *  - sl_jpeg_data() is valid only after a successful sl_jpeg_end(). It returns
 *    the complete finalized JPEG bytes and writes their size to *size. The
 *    returned pointer is owned by the encoder and remains valid until
 *    sl_jpeg_free().
 *  - Before sl_jpeg_end(), or after an unsuccessful encode, sl_jpeg_data()
 *    returns NULL and sets *size to 0.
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

typedef struct {
    const char *when;   /* optional timestamp metadata */
    const char *desc;   /* optional description */
    const char *fstop;  /* optional aperture string */
} sl_jpeg_meta_t;

typedef struct sl_jpeg_encoder sl_jpeg_encoder_t;

/* Begin a streaming JPEG. path==NULL creates an in-memory JPEG. */
sl_jpeg_encoder_t *sl_jpeg_begin(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta);

/* Sink mode for bounded-memory platforms (contract v0.2 S5.4): the encoder lives in
 * caller memory of sl_jpeg_footprint(width) bytes (pointer-aligned) and hands output to
 * sink in chunks of at most 8 KB; a non-zero sink return fails the encode. No heap, no stdio.
 * sl_jpeg_free() is a no-op for such an encoder; the caller releases the memory. */
typedef int (*sl_jpeg_sink_fn)(void *user, const unsigned char *data, size_t len);
size_t sl_jpeg_footprint(int width);   /* 0 for an invalid width */
sl_jpeg_encoder_t *sl_jpeg_begin_sink(void *mem, size_t mem_size, sl_jpeg_sink_fn sink,
                                      void *user, int width, int height, int quality);
/* Sink mode with flags. SL_JPEG_H2V1 writes 4:2:2 (luma 2x1, chroma full height), the
 * sampling Canon's EOS 30D uses for its own JPEGs; 0 is the default 4:2:0. The footprint
 * depends on the flags. */
#define SL_JPEG_H2V1 1u
size_t sl_jpeg_footprint_ex(int width, unsigned flags);
sl_jpeg_encoder_t *sl_jpeg_begin_sink_ex(void *mem, size_t mem_size, sl_jpeg_sink_fn sink,
                                         void *user, int width, int height, int quality,
                                         unsigned flags);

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

/* Returns 1 if encoder has no recorded error, 0 if NULL or failed. */
int sl_jpeg_ok(const sl_jpeg_encoder_t *j);

/* Memory-buffer access for path==NULL encoders. Valid only after sl_jpeg_end(). */
const unsigned char *sl_jpeg_data(sl_jpeg_encoder_t *j, size_t *size);

/* Free encoder and owned buffers. Safe on NULL. */
void sl_jpeg_free(sl_jpeg_encoder_t *j);

/* "<path>.sl_tmp", malloc'd (caller frees); NULL on allocation failure. Develop helpers
 * write here and rename on success, so a failed job never leaves a partial JPEG. */
char *sl_jpeg_tmp_path(const char *path);

/* Integration helper: develop a CR2 into a JPEG. */
int sl_raw_develop_to_jpeg(const char *raw_path, const char *jpeg_path, int quality);

/* Test hook: exercises jpeg_dev_row_cb validation. */
int sl_jpeg_test_dev_row_cb(int row, const unsigned char *rgb, int width,
                             sl_jpeg_encoder_t *enc, int expected_width);

#endif /* SL_JPEG_H */
