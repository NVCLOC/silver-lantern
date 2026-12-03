/* sr_eval.h — deterministic scene/sensor simulation and metrics for the
 * experimental super-resolution benchmark.  Host-only test support; not part
 * of the frozen alpha and not a camera path.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SR_EVAL_H
#define SL_SR_EVAL_H

#include <stdint.h>
#include "image.h"
#include "sr.h"

#ifdef __cplusplus
extern "C" {
#endif

/* High-resolution linear-light reference scene. */
typedef struct {
    int w, h;
    float *rgb;                 /* w*h*3, linear [0,1] */
} sr_eval_ref;

typedef struct {
    double psnr_linear;         /* dB, linear RGB */
    double psnr_srgb;           /* dB, encoded RGB */
    double ssim_luma;           /* global mean SSIM on luma */
    double highpass_psnr;       /* dB, detail band (luma - 3x3 box) */
    double grad_ratio;          /* test gradient energy / reference, 1.0 is ideal */
    double overshoot_pct;       /* pixels outside the local 5x5 reference range */
    double flat_noise;          /* RMS luma error where reference is flat */
} sr_eval_metrics;

sr_eval_ref *sr_eval_scene_new(int w, int h, uint32_t seed);
void sr_eval_scene_free(sr_eval_ref *ref);

/* Write the reference as an 8-bit sRGB PPM. */
int sr_eval_scene_write_ppm(const sr_eval_ref *ref, const char *path);

/* Simulate sensor sampling: integrate the high-resolution reference over each
 * low-resolution pixel footprint, apply the known affine capture transform,
 * add Gaussian noise in linear light, then quantise to sRGB8.
 *
 * transforms[i] maps frame i coordinates to the reference LR grid.  Frame 0 is
 * the identity.  confs, when non-NULL, receives one w*h confidence buffer per
 * frame (all 255); the caller owns it and frees each entry. */
int sr_eval_capture(const sr_eval_ref *ref, sl_sr_scale scale, int nframes,
                    float noise_sigma, uint32_t seed, sl_image **frames,
                    sl_sr_transform *transforms, uint8_t **confs);

/* Same simulation but every frame uses the identity transform.  Used for the
 * negative control: fusion must not invent detail when there is no subpixel
 * diversity. */
int sr_eval_capture_identity(const sr_eval_ref *ref, sl_sr_scale scale,
                             int nframes, float noise_sigma, uint32_t seed,
                             sl_image **frames, sl_sr_transform *transforms,
                             uint8_t **confs);

/* Add deterministic Gaussian noise in linear light to an sRGB8 frame. */
void sr_eval_add_noise(sl_image *img, float sigma, uint32_t seed);

/* Bicubic upscale of one sRGB8 frame, done in linear light with the same
 * Catmull-Rom kernel used by the reconstruction's sampling operator. */
sl_image *sr_eval_bicubic(const sl_image *in, int out_w, int out_h);

int sr_eval_compare(const sl_image *test, const sr_eval_ref *ref, int border,
                    sr_eval_metrics *out);

/* Convenience: write any sRGB8 image as PPM. */
int sr_eval_write_ppm(const sl_image *img, const char *path);

#ifdef __cplusplus
}
#endif

#endif /* SL_SR_EVAL_H */
