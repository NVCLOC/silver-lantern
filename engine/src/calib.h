/* calib.h — sensor/film calibration helpers (least squares, noise stats).
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_CALIB_H
#define SL_CALIB_H

#include <stdint.h>
#include "fixed.h"
#include "color.h"

/* Fit a 3x3 color correction matrix mapping src RGB -> dst RGB in linear
 * light using ordinary least squares over n samples. Returns 0 on success. */
int sl_calib_fit_ccm(const fx_t *src, const fx_t *dst, int n, sl_ccm_t *out);

/* Estimate read noise (stddev at black) and shot-noise coefficient from a
 * set of linear samples (mean,variance pairs not required; uses simple
 * variance of the provided samples). Writes Q16 values. */
void sl_calib_noise_stats(const fx_t *samples, int n, fx_t *mean_out, fx_t *stddev_out);

#endif /* SL_CALIB_H */