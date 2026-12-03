/* cr2_frame.h - slice-correct CR2 sensor frame for the desktop darkroom.
 *
 * Canon stores the lossless-JPEG stream of a CR2 slice-major. An EOS 30D file
 * declares cr2_slice = [1, 1798, 1798] and a two-component 1798-sample JPEG
 * frame: the decoded stream holds the left 1798 columns for every row, then
 * the right 1798 columns. The frozen engine decoder (engine/src/cr2_decode.c)
 * emits that stream as raster rows, which is why its developer reconstructed
 * 30D files as a 2x2 tiled image (R-72). This module, outside the frozen
 * surface, places every decoded sample at its sensor position before any
 * development, crops the masked border to the declared active area
 * (SensorInfo, CFA-aligned) and applies an optional body-specific sensor
 * calibration (black level, defect repair, crop override).
 *
 * The decoder still runs unchanged; only the sample placement is new.
 *
 * GPLv2. Part of Silver Lantern. Host-only; not linked into the camera alpha.
 */
#ifndef SL_DESKTOP_CR2_FRAME_H
#define SL_DESKTOP_CR2_FRAME_H

#include <stddef.h>
#include <stdint.h>

#include "cr2_decode.h"
#include "cr2_meta.h"
#include "raw_dev.h"

/* Optional sensor calibration (tools/sensor_calibration profile, chosen by the
 * desktop for the frame's ISO). NULL or zeroed = engine black level, no
 * repair, metadata active-area crop. */
typedef struct {
    int black;            /* > 0: measured black level in DN; <= 0: engine default */
    int full_frame;       /* 1: keep the masked border (no crop at all) */
    int crop_x, crop_y;   /* crop_w > 0: this crop instead of the metadata one, */
    int crop_w, crop_h;   /* in stored-frame coordinates */
    const int *defects;   /* x,y pairs in stored-frame coordinates */
    int ndefects;
} sl_cr2f_calib_t;

typedef struct {
    sl_cr2_meta_t meta;
    int stored_w, stored_h;   /* decoded sensor frame */
    int x0, y0;               /* crop origin (even, so the RGGB phase is kept) */
    int width, height;        /* developed frame (crop, or the stored frame) */
    int black, white;         /* engine levels every consumer normalises with */
    int sliced;               /* 1: the slice table was applied */
    int defects_repaired;
    uint16_t *raw;            /* stored_w * stored_h samples, sensor order */
} sl_cr2f_t;

/* Decode `path` into sensor order and apply `cal` (may be NULL). Returns 0, or
 * -1 with a message in err. The CR2 is only read. A measured black level is
 * applied by re-referencing the samples exactly (linear map of [black, white]
 * onto the engine's [black, white]), so consumers keep the engine levels. */
int sl_cr2f_load(const char *path, const sl_cr2f_calib_t *cal, sl_cr2f_t *f,
                 char *err, size_t errcap);
void sl_cr2f_free(sl_cr2f_t *f);

/* Developed-frame dimensions without decoding (metadata + calibration). */
int sl_cr2f_dims(const char *path, const sl_cr2f_calib_t *cal, int *w, int *h);

/* Row y (0..height-1) of the developed frame: width samples starting at the
 * crop origin. */
static inline const uint16_t *sl_cr2f_row(const sl_cr2f_t *f, int y) {
    return f->raw + (size_t)(y + f->y0) * (size_t)f->stored_w + (size_t)f->x0;
}

/* Row streams over the developed frame, for consumers written against the
 * engine's streaming decoder/developer: same callback types, rows 0..height-1
 * in sensor order. sl_cr2f_develop_stream is sl_raw_develop_stream (engine
 * levels, as-shot WB, identity CCM, bilinear row demosaic) on corrected rows. */
int sl_cr2f_stream(const char *path, const sl_cr2f_calib_t *cal, sl_cr2_row_cb cb,
                   void *user);
int sl_cr2f_develop_stream(const char *path, const sl_cr2f_calib_t *cal,
                           sl_raw_rgb_row_cb cb, void *user);

/* Validate a slice table against the frame width: [0,0,0] (unsliced) or
 * n >= 0 slices of width a followed by one of width b with n*a + b == width.
 * Returns the number of slices (1 for unsliced), or -1 if inconsistent. */
int sl_cr2f_slice_count(const int slices[3], int width);

/* Map decoded stream index k to its sensor position. Exposed for tests. */
void sl_cr2f_stream_pos(const int slices[3], int width, int height, size_t k,
                        int *x, int *y);

/* CFA-aligned crop: origin rounded up and end rounded down to even, clamped to
 * the stored frame. Returns 0, or -1 when nothing remains. */
int sl_cr2f_align_crop(int stored_w, int stored_h, int x, int y, int w, int h,
                       int *ox, int *oy, int *ow, int *oh);

#endif /* SL_DESKTOP_CR2_FRAME_H */
