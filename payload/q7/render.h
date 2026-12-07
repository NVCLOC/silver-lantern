/* Q8 EOS 30D base rendering for the staged developer (A:/SL/ENGINE.BIN).
 * Replaces Q7's identity colour matrix, 4095 white and plain linear->sRGB encode with:
 *   - dcraw's EOS 30D camera->sRGB matrix (fitted, RESEARCH.md 4af),
 *   - raw white Q8_RAW_WHITE (below the lowest measured 30D clip, so clipped highlights
 *     stay neutral instead of turning magenta),
 *   - a base tone table measured against Canon's own in-camera JPEG rendering,
 *   - the stock's tone (contrast, shadow lift, highlight softness) as a mid-grey-anchored
 *     curve in the encoded domain, folded into the same 12-bit table.
 * The full-resolution develop and the low-resolution preview use the same tables and the
 * same row function, so they share one colour path. GPLv2. Part of Silver Lantern. */
#ifndef SL_Q8_RENDER_H
#define SL_Q8_RENDER_H
#include <stdint.h>
#include "sl_cr2src.h"
#include "film.h"

#define Q8_RAW_BLACK 128
#define Q8_RAW_WHITE 3100

/* Q16 camera RGB (white-balanced) -> linear sRGB, rows sum to 1.0. */
extern const sl_ccm_t q8_cam_to_srgb;

/* Retune a probed source for the Q8 rendering (black, white, matrix). WB stays as probed. */
void q8_src_tune(sl_cr2src_t *s);

/* Build the job's tone from the profile's contrast, shadow_lift, highlight_soft and
 * push_pull (menu adjustments already applied), then neutralise those four fields so the
 * film stage keeps only the stock's WB, matrix, saturation and spatial effects. */
void q8_tone_take(sl_profile_t *p);

/* Row encoder for q8_demosaic_row: JOB = base tone + stock tone (single frame);
 * PLAIN = IEC 61966-2-1 sRGB, for linear blending (multi-exposure sources). */
enum { Q8_ENC_JOB = 0, Q8_ENC_PLAIN = 1 };
void q8_encode_mode(int mode);

/* Linear Q16 -> base + stock toned sRGB byte (12-bit table index). */
uint8_t q8_job_encode(fx_t lin);
/* sRGB byte -> stock-toned sRGB byte (for the HDR tonemap, which has its own base). */
uint8_t q8_stock_tone8(uint8_t e);

/* Bilinear RGGB demosaic + WB + CCM + encode of crop-relative row abs_y into rgb
 * (width * 3 sRGB bytes). prev/next are neighbouring stored rows (curr at edges). */
void q8_demosaic_row(const uint16_t *prev, const uint16_t *curr, const uint16_t *next,
                     int abs_y, int width, const sl_cr2src_t *s, uint8_t *rgb);

/* sl_cr2src_row with the Q8 rendering: same decode order, priming and tail check. */
sl_status_t q8_src_row(sl_cr2src_t *s, uint8_t *rgb, int *produced);
/* Combine each RGGB quad into one RGB pixel using the same WB, matrix and tone. */
sl_status_t q8_src_binned_row(sl_cr2src_t *s, uint8_t *rgb, int *produced);
#endif
