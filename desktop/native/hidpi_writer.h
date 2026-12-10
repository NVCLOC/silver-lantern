/* hidpi_writer.h - 16-bit TIFF and linear DNG output for the desktop darkroom.
 *
 * One row-streaming writer for the two experimental high-precision containers:
 *
 *   SL_HIDPI_TIFF16  uncompressed 16-bit RGB TIFF, samples sRGB-encoded
 *                    (IEC 61966-2-1), with an embedded sRGB ICC profile,
 *                    XMP, EXIF and a human-readable conversion record.
 *   SL_HIDPI_DNG     uncompressed 16-bit LinearRaw DNG 1.4: linear camera RGB
 *                    with as-shot white balance recorded (AsShotNeutral), not
 *                    applied, plus ColorMatrix1, CalibrationIlluminant1,
 *                    BaselineExposure, BlackLevel/WhiteLevel, EXIF and XMP.
 *
 * The header (IFD0, EXIF IFD, ICC/XMP/arrays) is written before the pixels, so
 * no seek and no full-frame output buffer are required. Samples are written
 * little-endian. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_HIDPI_WRITER_H
#define SL_DESKTOP_HIDPI_WRITER_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    SL_HIDPI_TIFF16 = 0,
    SL_HIDPI_DNG = 1
} sl_hidpi_format;

typedef struct {
    char make[64];             /* "Canon", or "" when not known */
    char model[64];            /* "Canon EOS 30D" */
    char captured_at[24];      /* "YYYY:MM:DD HH:MM:SS"; "" -> deterministic default */
    char source_name[160];     /* original CR2 file name; may be "" */

    unsigned wb_r_q16;         /* as-shot WB gains: applied for TIFF16, recorded for DNG */
    unsigned wb_g_q16;
    unsigned wb_b_q16;

    double exposure_seconds;   /* 0 when unknown */
    double fnumber;            /* 0 when unknown */
    int iso;                   /* 0 when unknown */
    double exposure_bias_ev;   /* desktop push/pull, EV */
    int frames;                /* exposures blended into the output */
    int black_level;           /* RAW black level applied */
    int white_level;           /* RAW white level (sensor maximum) */
    int source_bits;           /* RAW sample depth, e.g. 12 */
} sl_hidpi_meta_t;

typedef struct sl_hidpi_writer sl_hidpi_writer_t;

/* Open `path` and emit the complete header. Returns NULL on error. */
sl_hidpi_writer_t *sl_hidpi_begin(const char *path, int width, int height,
                                  sl_hidpi_format format, const sl_hidpi_meta_t *meta);

/* Append one row of width*3 samples, already in the file's output encoding
 * (sRGB-encoded for TIFF16, linear for DNG). Returns 0 on success. */
int sl_hidpi_row(sl_hidpi_writer_t *w, const uint16_t *rgb);

/* Finish, close and free the writer (callers must drop their pointer).
 * Returns 1 only when every row was written and the file closed cleanly. */
int sl_hidpi_end(sl_hidpi_writer_t *w);

/* Close and release without checking completeness. Safe on NULL. */
void sl_hidpi_abort(sl_hidpi_writer_t *w);

/* Pixel-data offset and strip byte count of the last successful begin, for
 * host tests. Returns 0 when unavailable. */
uint32_t sl_hidpi_data_offset(const sl_hidpi_writer_t *w);
uint32_t sl_hidpi_data_bytes(const sl_hidpi_writer_t *w);

#endif /* SL_DESKTOP_HIDPI_WRITER_H */
