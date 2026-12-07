/* sl_multiframe.h — streaming linear-light multi-frame noise reduction.
 *
 * Experimental foundation. This module lives outside the frozen photography
 * surface (docs/PHOTOGRAPHY_FREEZE.sha256) and is not linked into the alpha
 * product. It extends the conventions of engine/src/{expo,denoise,tile,align}.c:
 *
 *   - Q16.16 linear-light samples (fixed.h), never gamma-encoded arithmetic;
 *   - hot-pixel rejection by a 4-neighbour median, as sl_denoise_hotpixel();
 *   - bounded horizontal tiles, as sl_film_render_image_tiled();
 *   - alignment transforms with the same sense as sl_align_translation().
 *
 * The caller supplies frames through a random-access row source and supplies
 * each frame's alignment transform. No frame is resident: five seed frames are
 * retained as tiles to form a per-pixel median, then every frame is folded into
 * a robust weighted mean that rejects motion outliers. Peak memory is
 * O(width * tile_height), independent of the number of exposures.
 *
 * Camera execution policy: 2..8 exposures. Desktop workloads: 2..64.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_MULTIFRAME_H
#define SL_MULTIFRAME_H

#include <stddef.h>
#include <stdint.h>

#include "fixed.h"

#define SL_MF_MIN_FRAMES        2
#define SL_MF_MAX_FRAMES        64
#define SL_MF_CAMERA_MAX_FRAMES 8

typedef enum {
    SL_MF_POLICY_DESKTOP = 0,
    SL_MF_POLICY_CAMERA  = 1
} sl_mf_policy_t;

typedef enum {
    SL_MF_MODE_ROBUST  = 0,  /* hot-pixel repair + robust weighted mean */
    SL_MF_MODE_AVERAGE = 1   /* plain aligned average (comparison baseline) */
} sl_mf_mode_t;

enum {
    SL_MF_OK          =  0,
    SL_MF_ERR_ARG     = -1,
    SL_MF_ERR_FRAMES  = -2,
    SL_MF_ERR_POLICY  = -3,
    SL_MF_ERR_IO      = -4,
    SL_MF_ERR_MEMORY  = -5
};

/* Per-frame alignment and confidence.
 *
 * dx,dy use the sl_align_translation() sense: they are the displacement of this
 * frame relative to the reference frame, and the aligned result is
 *
 *     out(x,y) = frame(x + dx, y + dy)
 *
 * Subpixel Q16 values are allowed; sampling is bilinear in linear light.
 * gain is a linear exposure/level normalisation (FX_ONE = unchanged).
 * weight is the caller's confidence in [0,FX_ONE]; robust mode only.
 */
typedef struct {
    fx_t dx;
    fx_t dy;
    fx_t gain;
    fx_t weight;
} sl_mf_frame_t;

/* Random-access linear Q16 RGB rows in source-image coordinates. `dst`
 * receives 3*count samples. Rows may be requested in any order (tile-major),
 * but every requested range is inside [0,width-1] x [0,height-1].
 * Return 0 on success; any other value aborts processing with SL_MF_ERR_IO. */
typedef struct {
    void *ctx;
    int (*read_row)(void *ctx, int frame, int y, int x0, int count, fx_t *dst);
} sl_mf_source_t;

/* Linear Q16 RGB output rows. Return 0 on success; any other value aborts with
 * SL_MF_ERR_IO. */
typedef struct {
    void *ctx;
    int (*write_row)(void *ctx, int y, int x0, int count, const fx_t *src);
} sl_mf_sink_t;

typedef struct {
    int width;
    int height;
    int frames;           /* must equal the frame array length, 2..64 */

    /* 0 = choose from ram_budget (or 16 if no budget). The selected height is
     * clamped to height. An explicit value overrides ram_budget. */
    int tile_height;

    /* Working-set budget in bytes for automatic tile selection. 0 = unbounded. */
    size_t ram_budget;

    /* Output row range [y_begin, y_end). 0,0 = the whole image. Output rows do
     * not depend on the tile grid, so a band is bit-identical to the same rows
     * of a whole-image run; resumable callers process one band at a time. */
    int y_begin;
    int y_end;

    sl_mf_policy_t policy;
    sl_mf_mode_t mode;

    /* Robust mode parameters, all Q16 linear. */
    fx_t noise_sigma;     /* per-sample noise standard deviation, > 0 */
    fx_t motion_k;        /* robust scale, in sigma (e.g. 3.0) */
    fx_t reject_k;        /* hard rejection, in sigma (e.g. 6.0), >= motion_k */
    fx_t hot_threshold;   /* spatial spike threshold; FX_ONE disables repair */
    fx_t highlight_start; /* max-blend ramp start (e.g. 0.85) */
    fx_t highlight_full;  /* max-blend full weight (e.g. 1.0) */
} sl_mf_config_t;

/* Fill cfg with documented defaults for a w x h, n-frame job. */
void sl_mf_config_init(sl_mf_config_t *cfg, int w, int h, int n);

/* dx=dy=0, gain=weight=FX_ONE. */
void sl_mf_frame_init(sl_mf_frame_t *frame);

/* 8 for CAMERA, 64 for DESKTOP, 0 for an unknown policy. */
int sl_mf_max_frames(sl_mf_policy_t policy);

/* Largest tile height whose estimated working set fits ram_budget. Returns 16
 * for budget 0, and 1 as the floor when even one row exceeds the budget. Clamp
 * to the image height at the call site if desired. */
int sl_mf_tile_height_for_ram(int width, size_t ram_budget);

/* Deterministic upper bound for the module's working set at a tile height. */
size_t sl_mf_working_set_bytes(int width, int tile_height);

/* Process all frames and write the aligned, merged result.
 *
 * Each frame is read once per tile: up to five evenly spaced frames are kept as
 * seed tiles and the rest are streamed in. No full frame is ever resident.
 * Returns SL_MF_OK or a negative SL_MF_ERR_* code. */
int sl_mf_process(const sl_mf_config_t *cfg,
                  const sl_mf_frame_t *frames,
                  const sl_mf_source_t *source,
                  const sl_mf_sink_t *sink);

#endif /* SL_MULTIFRAME_H */
