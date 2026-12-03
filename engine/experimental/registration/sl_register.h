/* sl_register.h — experimental coarse-to-fine subpixel registration for
 * handheld multi-exposure photography.
 *
 * This module is deliberately outside the frozen photography surface
 * (docs/PHOTOGRAPHY_FREEZE.sha256). It extends the translation-only
 * engine/src/align.c idea with a pyramid, subpixel refinement, rotation,
 * confidence estimation, local-motion tiles and frame rejection.
 *
 * Design constraints for the eventual DIGIC II / ARMv5 target:
 *   - no floating point in the estimator,
 *   - no malloc: all working memory comes from a caller-provided arena,
 *   - working resolution is bounded by sl_reg_params.max_dim, so peak memory
 *     does not grow with the input resolution,
 *   - integer Q16.16 angles and subpixel offsets.
 *
 * Input planes are 8-bit luma with a caller stride. Callers with 12-bit RAW
 * data downsample/scale to 8-bit before calling; this is an alignment signal,
 * not a rendering path.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_REGISTER_H
#define SL_REGISTER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SL_REG_MAX_LEVELS 6
#define SL_REG_MAX_TILES  256

typedef struct sl_reg_params {
    int max_dim;            /* longest side of the working image; 0 = no limit.
                               Default 640. Bounds the arena and the cost. */
    int levels;             /* 0 = auto, else clamp the pyramid depth 1..6. */
    int search;             /* coarsest integer search radius, px (1..32). */
    int refine_search;      /* per-level integer radius around the prediction. */
    int tile;               /* tile edge at working resolution, px (>=16). */
    int tile_search;        /* tile search radius in working level-0 px. */
    int min_tile_contrast;  /* mean absolute deviation below which a tile is flat. */
    int min_confidence;     /* acceptance threshold, 0..1000. */
    int max_motion_milli;   /* acceptance threshold for rejected textured tiles. */
    int inlier_milli_px;    /* rotation-fit inlier tolerance, 1/1000 working px. */
} sl_reg_params;

/* One local-motion tile. Coordinates and displacements are in INPUT pixels. */
typedef struct sl_reg_tile_info {
    int x, y, w, h;
    int32_t dx_milli, dy_milli;  /* measured tile displacement */
    int32_t residual_milli;      /* residual to the fitted global model */
    int32_t contrast;            /* tile mean absolute deviation, 0..255 */
    uint8_t valid;               /* textured enough to measure */
    uint8_t moving;              /* residual above the inlier tolerance */
} sl_reg_tile_info;

typedef struct sl_reg_result {
    int32_t dx_milli, dy_milli;  /* src content displacement, input px * 1000 */
    int32_t rot_microrad;        /* src rotation about the image centre */
    int32_t confidence;          /* 0..1000 */
    int32_t motion_milli;        /* rejected textured tiles / textured tiles */
    int32_t residual_milli;      /* mean abs error / reference contrast * 1000 */
    int32_t mean_abs_error;      /* mean abs error after exposure normalisation */
    int32_t inliers, textured;   /* tile counts */
    int32_t scale;               /* input -> working downsample factor */
    int32_t levels;              /* pyramid levels used */
    int accepted;                /* 1 when confidence/motion thresholds pass */
} sl_reg_result;

void sl_reg_params_default(sl_reg_params *p);

/* Bytes of arena required. Returns 0 for invalid dimensions/parameters.
 * scale_out/levels_out may be NULL. */
size_t sl_reg_arena_bytes(int w, int h, const sl_reg_params *p,
                          int *scale_out, int *levels_out);

/* Estimate the global motion of `src` relative to `ref`.
 *
 * Positive dx/dy mean the source content has moved right/down relative to the
 * reference: src(x + dx, y + dy) ~= ref(x, y). This matches the convention of
 * sl_align_translation() in engine/src/align.c.
 *
 * Rotation is about the image centre; positive is clockwise on screen (the
 * usual image-coordinate rotation with y pointing down).
 *
 * `arena` must hold at least sl_reg_arena_bytes() bytes. `tiles` is optional;
 * up to tile_capacity entries are filled with the level-0 motion tiles.
 *
 * Returns 0 on success (including a rejected frame), -1 on invalid arguments
 * or an undersized arena. */
int sl_reg_estimate(const uint8_t *ref, int ref_stride,
                    const uint8_t *src, int src_stride,
                    int w, int h,
                    const sl_reg_params *params,
                    void *arena, size_t arena_bytes,
                    sl_reg_result *out,
                    sl_reg_tile_info *tiles, int tile_capacity);

#ifdef __cplusplus
}
#endif

#endif /* SL_REGISTER_H */
