/* raw_dev.h — bounded-memory RAW development pipeline for Silver Lantern.
 * Integrates the streaming CR2 decoder with black-level correction,
 * bilinear demosaicing, white balance and color conversion.
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_RAW_DEV_H
#define SL_RAW_DEV_H

#include <stddef.h>
#include <stdint.h>
#include "image.h"
#include "color.h"
#include "cr2_meta.h"
#include "cr2_decode.h"

typedef struct {
    int black_level;          /* 0 => auto */
    fx_t wb_r, wb_g, wb_b;   /* Q16 gains (0 => from metadata / identity) */
    sl_ccm_t ccm;            /* color conversion matrix */
    int tile_h;              /* tile height for bounded memory (>=1) */
} sl_raw_dev_opts_t;

void sl_raw_dev_defaults(sl_raw_dev_opts_t *o, const sl_cr2_meta_t *m);

/* Black-level correction in place on a raw sample array. */
void sl_raw_black_level(uint16_t *pixels, int n, int black);

/* Demosaic a raw Bayer array (w*h, row-major) into an RGB sl_image. */
int sl_raw_demosaic(const uint16_t *raw, int w, int h, int black_level, sl_image **out);

/* White balance an RGB image in linear light. */
void sl_raw_white_balance(sl_image *img, fx_t gr, fx_t gg, fx_t gb);

/* Color conversion (CCM) an RGB image in linear light. */
void sl_raw_color_convert(sl_image *img, const sl_ccm_t *ccm);

/* Auto black and white levels from the sample depth (what the streaming developer uses). */
void sl_raw_levels(const sl_cr2_meta_t *m, int *black, int *white);

/* Bilinear RGGB demosaic + WB + CCM of row abs_y into dst (width*3 sRGB bytes). prev/next
 * are the neighbouring raw rows; at the image edges pass curr instead. */
void sl_raw_demosaic_row(const uint16_t *prev_row, const uint16_t *curr_row, const uint16_t *next_row,
                         int abs_y, int width, int black, int white,
                         fx_t wb_r, fx_t wb_g, fx_t wb_b, const sl_ccm_t *ccm, unsigned char *dst);

/* RGB row callback used by the streaming developer. */
typedef int (*sl_raw_rgb_row_cb)(int row, const unsigned char *rgb, int width, void *user);

/* Develop a CR2 file into an RGB image (bounded memory internally). */
int sl_raw_develop_file(const char *path, sl_image **out);

/* Streaming develop: emits one RGB row at a time. */
int sl_raw_develop_stream(const char *path, sl_raw_rgb_row_cb cb, void *user);

/* Peak memory used by the last develop call (bytes). */
size_t sl_raw_peak_memory(void);

/* ---- common aliases ---- */
/* black level */
void sl_raw_black_level_correct(uint16_t *pixels, int n, int black);
void sl_black_level(uint16_t *pixels, int n, int black);
void sl_black_level_correct(uint16_t *pixels, int n, int black);
void sl_raw_subtract_black(uint16_t *pixels, int n, int black);
void sl_subtract_black(uint16_t *pixels, int n, int black);
/* demosaic */
int sl_raw_demosaicing(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
int sl_demosaic(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
int sl_demosaicing(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
int sl_demosaic_rggb(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
int sl_raw_demosaic_rggb(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
int sl_raw_demosaic_to_image(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
int sl_demosaic_to_image(const uint16_t *raw, int w, int h, int black_level, sl_image **out);
/* white balance */
void sl_raw_wb(sl_image *img, fx_t gr, fx_t gg, fx_t gb);
void sl_raw_apply_wb(sl_image *img, fx_t gr, fx_t gg, fx_t gb);
void sl_white_balance(sl_image *img, fx_t gr, fx_t gg, fx_t gb);
void sl_wb_correct(sl_image *img, fx_t gr, fx_t gg, fx_t gb);
void sl_apply_white_balance(sl_image *img, fx_t gr, fx_t gg, fx_t gb);
/* color conversion */
void sl_raw_color_conversion(sl_image *img, const sl_ccm_t *ccm);
void sl_color_convert(sl_image *img, const sl_ccm_t *ccm);
void sl_color_conversion(sl_image *img, const sl_ccm_t *ccm);
void sl_raw_ccm_apply(sl_image *img, const sl_ccm_t *ccm);
/* develop */
int sl_raw_develop(const char *path, sl_image **out);
int sl_raw_develop_cr2(const char *path, sl_image **out);
int sl_raw_pipeline(const char *path, sl_image **out);
int sl_raw_pipeline_run(const char *path, sl_image **out);
int sl_raw_process(const char *path, sl_image **out);
int sl_cr2_develop(const char *path, sl_image **out);
int sl_develop_raw(const char *path, sl_image **out);
int sl_develop_cr2(const char *path, sl_image **out);
int sl_raw_dev_develop_file(const char *path, sl_image **out);
/* stream */
int sl_raw_stream(const char *path, sl_raw_rgb_row_cb cb, void *user);
int sl_raw_develop_streaming(const char *path, sl_raw_rgb_row_cb cb, void *user);
int sl_stream_develop(const char *path, sl_raw_rgb_row_cb cb, void *user);
/* memory */
size_t sl_raw_memory_usage(void);
size_t sl_raw_peak_bytes(void);
size_t sl_peak_memory(void);

#endif /* SL_RAW_DEV_H */