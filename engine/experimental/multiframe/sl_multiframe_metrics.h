/* sl_multiframe_metrics.h — objective comparison metrics for multi-frame NR.
 *
 * Host-side analysis only (uses double and libm); the camera-side core in
 * sl_multiframe.c stays integer and portable. Evaluates a merged linear image
 * against a ground-truth linear image:
 *
 *   noise_rmse   RMS luma error in the noise/static mask (lower is better)
 *   psnr_db      20*log10(1/rmse)
 *   detail_corr  Pearson correlation of Laplacian luma (1 = detail retained)
 *   ghost_mae    mean absolute luma error inside the motion mask (lower is better)
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_MULTIFRAME_METRICS_H
#define SL_MULTIFRAME_METRICS_H

#include <stdint.h>

#include "fixed.h"

typedef struct {
    double noise_rmse;
    double psnr_db;
    double detail_corr;
    double ghost_mae;
    int    noise_pixels;
    int    ghost_pixels;
} sl_mf_metrics_t;

/* masks are one byte per pixel; 1 = include. noise_mask NULL includes every
 * pixel for noise/detail. ghost_mask NULL leaves ghost_mae at 0. */
int sl_mf_metrics_eval(const fx_t *out, const fx_t *truth, int w, int h,
                       const uint8_t *noise_mask, const uint8_t *ghost_mask,
                       sl_mf_metrics_t *m);

#endif /* SL_MULTIFRAME_METRICS_H */
