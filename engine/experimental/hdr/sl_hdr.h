/* sl_hdr.h — experimental linear-light HDR reconstruction from bracketed RAW.
 *
 * This module is deliberately outside the frozen photography surface
 * (docs/PHOTOGRAPHY_FREEZE.sha256) and is not linked into the alpha product.
 * It makes no camera, ARM or deployment claim.
 *
 * It consumes 2..64 bracketed linear RAW exposures and reconstructs a
 * high-dynamic-range radiance image:
 *
 *   - per-frame transforms and confidence come from the existing experimental
 *     registration interface (sl_reg_result / sl_reg_tile_info),
 *   - samples are exposure-normalised into scene radiance in linear light,
 *   - fusion weights combine saturation headroom, shadow/noise reliability and
 *     a caller confidence,
 *   - a reference radiance pass plus radiance-deviation rejection and the
 *     registration local-motion tiles deghost moving subjects,
 *   - processing is tiled in both axes; every working allocation is bounded by
 *     the tile and transform footprint, not by the exposure count,
 *   - the reconstructed radiance is delivered through a double-precision
 *     callback, with an optional adjustable-tone-mapped 16-bit display callback.
 *
 * Camera execution policy: 2..8 exposures (the eight-exposure camera
 * development policy); desktop: 2..64. Above eight the camera policy is refused.
 *
 * Camera-side use would need a fixed-point port: this host implementation uses
 * double arithmetic and libm. No such port or measurement exists.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_HDR_H
#define SL_HDR_H

#include <stddef.h>
#include <stdint.h>

#include "../../src/fixed.h"
#include "../registration/sl_register.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SL_HDR_MIN_FRAMES        2
#define SL_HDR_MAX_FRAMES        64
#define SL_HDR_CAMERA_MAX_FRAMES 8
#define SL_HDR_MAX_TILE          512

typedef enum {
    SL_HDR_POLICY_DESKTOP = 0,
    SL_HDR_POLICY_CAMERA  = 1
} sl_hdr_policy_t;

typedef enum {
    SL_HDR_TONEMAP_LINEAR   = 0,  /* clip at the white point */
    SL_HDR_TONEMAP_REINHARD = 1,  /* extended Reinhard */
    SL_HDR_TONEMAP_FILMIC   = 2   /* Hable filmic curve */
} sl_hdr_tonemap_t;

enum {
    SL_HDR_OK           =  0,
    SL_HDR_ERR_ARG      = -1,
    SL_HDR_ERR_FRAMES   = -2,
    SL_HDR_ERR_POLICY   = -3,
    SL_HDR_ERR_IO       = -4,
    SL_HDR_ERR_MEMORY   = -5,
    SL_HDR_ERR_CALLBACK = -6
};

/* Per-frame input.
 *
 * dx,dy use the sl_align_translation() / sl_reg_result sense: the source
 * content has moved right/down by this many input pixels, so the aligned
 * sample for output (x,y) is frame(x+dx, y+dy). dx,dy are only applied when
 * cfg.enable_alignment is set. Registration rotation is not applied yet.
 *
 * exposure is the linear exposure relative to the reference exposure
 * (reference = 1.0). A frame exposed two stops brighter has exposure = 4.0.
 * black_level and white_level are RAW code values; a sample is normalised as
 * (raw - black) / (white - black), clamped to [0,1].
 *
 * weight is the caller's global confidence in [0,FX_ONE]; accepted = 0
 * excludes the frame. tiles/tile_count optionally carry the registration
 * local-motion map; moving tiles are excluded from fusion when
 * cfg.enable_motion_tiles is set.
 */
typedef struct {
    double dx;
    double dy;
    double exposure;
    double black_level;
    double white_level;
    fx_t weight;
    int accepted;
    const sl_reg_tile_info *tiles;
    int tile_count;
} sl_hdr_frame_t;

/* Random-access RAW rows. read_raw_row copies count interleaved 16-bit RGB
 * samples for frame `frame`, row y, columns x0..x0+count-1 into dst (3*count
 * samples). The requested range is always inside the image. Return 0 on
 * success; any other value aborts with SL_HDR_ERR_IO. */
typedef struct {
    void *ctx;
    int (*read_raw_row)(void *ctx, int frame, int y, int x0, int count,
                        uint16_t *dst);
} sl_hdr_source_t;

/* Output callbacks, invoked once per delivered tile.
 *
 * write_radiance receives row-major 3-channel double radiance in scene-linear
 * units (unbounded above 1.0). It is the high-precision result.
 *
 * write_display is optional. It receives row-major 3-channel 16-bit codes
 * after cfg.tone mapping and gamma. Both buffers are valid only for the
 * duration of the call. Return 0 to continue; non-zero aborts with
 * SL_HDR_ERR_CALLBACK. */
typedef struct {
    void *ctx;
    int (*write_radiance)(void *ctx, int x, int y, int w, int h,
                          const double *rgb);
    int (*write_display)(void *ctx, int x, int y, int w, int h,
                         const uint16_t *rgb16);
} sl_hdr_sink_t;

typedef struct {
    int width;
    int height;
    int frames;               /* must equal the frame array length, 2..64 */

    /* Tile size. 0 = choose from ram_budget. Explicit values override the
     * budget; both are clamped to the image and SL_HDR_MAX_TILE. */
    int tile_w;
    int tile_h;

    /* Working-set budget in bytes for automatic tile selection. 0 = 16 MiB. */
    size_t ram_budget;

    /* Optional output region [x_begin,x_end) x [y_begin,y_end). 0,0 in each
     * axis = the whole image. The region may be any rectangle; output depends
     * only on the pixel and the inputs, so a band is bit-identical to the same
     * pixels of a whole-image run. */
    int x_begin, x_end;
    int y_begin, y_end;

    sl_hdr_policy_t policy;

    /* Reference frame for deghosting: -1 = choose the usable frame whose
     * linear exposure is closest to 1.0. The reference pixel radiance is taken
     * from a single best-exposed frame, not averaged, so a bright mover cannot
     * pull the reference and invert the rejection. */
    int ref_frame;

    int enable_alignment;       /* apply dx,dy (1 default) */
    int enable_saturation;      /* saturation headroom weight (1 default) */
    int enable_shadow;          /* shadow reliability weight (1 default) */
    int enable_noise;           /* inverse-variance noise weight (1 default) */
    int enable_deghost;         /* reference radiance deviation rejection (1) */
    int enable_motion_tiles;    /* registration moving-tile rejection (1) */

    /* Sensor model, normalised to the white level. read_noise is the per-sample
     * read-noise sigma; shot_noise scales the signal-dependent variance
     * (variance = read_noise^2 + shot_noise * sample). shadow_floor is the
     * normalised signal at which the shadow weight is one half. */
    double read_noise;
    double shot_noise;
    double shadow_floor;

    /* Saturation ramp in normalised sensor units. 1.0 down to 0.0. */
    double saturation_start;
    double saturation_end;

    /* Deghosting. A sample farther than deghost_k combined sigmas and
     * deghost_rel relative to the reference radiance is soft-rejected. */
    double deghost_k;
    double deghost_rel;

    /* Adjustable tone mapping for the optional 16-bit display callback. */
    sl_hdr_tonemap_t tonemap;
    double tonemap_exposure;    /* linear gain, default 1.0 */
    double tonemap_white;       /* white point, default 16.0 */
    double tonemap_gamma;       /* display gamma, default 2.2 */
    int output_display;         /* invoke write_display when non-NULL */
} sl_hdr_config_t;

typedef struct {
    int frames_used;                 /* accepted frames with weight > 0 */
    int tiles;                       /* tiles delivered */
    unsigned long long samples;      /* final-pass samples examined */
    unsigned long long saturated;    /* samples at/above saturation_end */
    unsigned long long rejected;     /* samples softened by deghosting */
    size_t peak_working_bytes;       /* internal arena bytes */
    double seconds;                  /* CPU time in sl_hdr_process */
} sl_hdr_stats_t;

/* Documented desktop defaults for a w x h, n-frame job. */
void sl_hdr_config_init(sl_hdr_config_t *cfg, int w, int h, int n);

/* dx=dy=0, exposure=1, black=0, white=65535, weight=FX_ONE, accepted=1. */
void sl_hdr_frame_init(sl_hdr_frame_t *frame);

/* 8 for CAMERA, 64 for DESKTOP, 0 for an unknown policy. */
int sl_hdr_max_frames(sl_hdr_policy_t policy);

/* Fill dx,dy,weight,accepted and the optional motion tiles from the existing
 * registration result. rotation and the rest of the frame fields are left to
 * the caller. Returns 0, or -1 on NULL arguments. */
int sl_hdr_frame_from_registration(sl_hdr_frame_t *frame,
                                   const sl_reg_result *reg,
                                   const sl_reg_tile_info *tiles,
                                   int tile_count);

/* Weight of one normalised sensor sample at a linear relative exposure.
 * Includes the saturation, shadow and inverse-variance terms selected by cfg;
 * excludes the caller confidence, motion and deghost factors. A sample at or
 * above saturation_end returns 0; a non-positive exposure returns 0. */
double sl_hdr_sample_weight(const sl_hdr_config_t *cfg, double sample,
                            double exposure);

/* Deterministic tile plan. Explicit cfg.tile_w/tile_h win; otherwise the
 * largest tile whose calculated working set fits ram_budget (default 16 MiB)
 * is chosen. Returns 0, or -1 for invalid dimensions. */
int sl_hdr_tile_plan(const sl_hdr_config_t *cfg,
                     const sl_hdr_frame_t *frames,
                     int *tile_w, int *tile_h);

/* Deterministic upper bound for the internal working set at a tile size,
 * including the translated source halo. */
size_t sl_hdr_working_set_bytes(const sl_hdr_config_t *cfg,
                                const sl_hdr_frame_t *frames,
                                int tile_w, int tile_h);

/* Reconstruct and deliver tiles. Each frame is read twice when deghosting is
 * enabled (reference pass + fusion pass) and once otherwise. No frame is
 * resident. Returns SL_HDR_OK or a negative SL_HDR_ERR_* code. */
int sl_hdr_process(const sl_hdr_config_t *cfg,
                   const sl_hdr_frame_t *frames,
                   const sl_hdr_source_t *source,
                   const sl_hdr_sink_t *sink,
                   sl_hdr_stats_t *stats);

/* Tone mapping helpers, exposed so a caller can reuse the exact display
 * curve. sl_hdr_tonemap_linear returns display-linear [0,1] (before gamma /
 * sRGB OETF); sl_hdr_tonemap_channel applies cfg->tonemap_gamma on top. */
double sl_hdr_tonemap_linear(const sl_hdr_config_t *cfg, double radiance);
double sl_hdr_tonemap_channel(const sl_hdr_config_t *cfg, double radiance);
void sl_hdr_tonemap_pixel(const sl_hdr_config_t *cfg, const double rgb[3],
                          uint16_t out[3]);

const char *sl_hdr_error_text(int code);

#ifdef __cplusplus
}
#endif

#endif /* SL_HDR_H */
