/* sr.h — experimental multi-frame super-resolution for Silver Lantern.
 *
 * This is an experimental photography path.  It is not part of the frozen
 * alpha (docs/PHOTOGRAPHY_FREEZE.sha256) and it makes no camera claim.
 *
 * The reconstruction is genuine multi-frame super-resolution:
 *   - subpixel transforms are supplied by the caller (no registration is
 *     guessed here);
 *   - every frame contributes to a high-resolution linear-light estimate
 *     through non-uniform interpolation weighted by confidence and noise;
 *   - iterative back-projection refines the estimate against the measured
 *     low-resolution samples;
 *   - an edge-preserving smoothness term limits noise amplification.
 * Bicubic interpolation is only the sampling operator; the detail above the
 * low-resolution Nyquist limit comes from the fusion and back-projection
 * terms, not from an unsharp mask.
 *
 * All arithmetic is done in linear light.  Output is encoded to sRGB8 through
 * the engine's existing color primitives.
 *
 * Memory: reconstruction is tiled in both axes.  Every working allocation is
 * proportional to the tile, the frame count and the transform footprint, not
 * to the output image.  Tiles are delivered through a callback so the caller
 * may stream them to storage or assemble an image.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SR_H
#define SL_SR_H

#include <stddef.h>
#include <stdint.h>
#include "image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Matches the .SLN container and multi-frame denoise limits (64 exposures). */
#define SL_SR_MAX_FRAMES 64

typedef enum {
    SL_SR_NATIVE = 0,          /* 1x: same grid, multi-frame fusion only */
    SL_SR_1_5X = 1,            /* 3/2 linear reconstruction */
    SL_SR_2X = 2,              /* 2x linear reconstruction */
    SL_SR_3X_EXPERIMENTAL = 3  /* desktop-only experimental mode */
} sl_sr_scale;

/* Affine transform mapping frame low-resolution coordinates to reference
 * low-resolution coordinates.  Coordinates are continuous boundary
 * coordinates: pixel (i,j) spans [i,i+1) x [j,j+1), its centre is
 * (i+0.5, j+0.5).
 *
 *   ref_x = a * frame_x + b * frame_y + tx
 *   ref_y = c * frame_x + d * frame_y + ty
 *
 * Frame 0 is normally the identity.  A translation of (+0.3, -0.2) means the
 * frame content appears 0.3 px right and 0.2 px up of the reference.
 */
typedef struct {
    double a, b, tx;
    double c, d, ty;
} sl_sr_transform;

/* Streaming frame input, used when sl_sr_frame.image is NULL, so frames need
 * not be resident (the caller may keep them in storage-backed tiles).
 * read_row copies `count` pixels of row y starting at x0: count*3 sRGB8 bytes
 * into rgb and, when conf is non-NULL (only if has_confidence is set), count
 * confidence bytes (0 = untrusted .. 255 = trusted) into conf. Return 0, or
 * non-zero to abort; sl_sr_reconstruct then returns -1. */
typedef struct {
    void *user;
    int w, h;
    int has_confidence;
    int (*read_row)(void *user, int y, int x0, int count, uint8_t *rgb,
                    uint8_t *conf);
} sl_sr_reader;

typedef struct {
    const sl_image *image;      /* low-resolution sRGB8 frame, all frames equal size;
                                   NULL => read through `reader` */
    sl_sr_transform to_ref;     /* frame grid -> reference grid (caller supplied) */
    const uint8_t *confidence;  /* optional w*h mask, 0=untrusted, 255=fully trusted */
    float gain;                 /* linear gain applied before fusion; <=0 => 1.0 */
    float noise_sigma;          /* linear-light noise std; <=0 => estimated from frame */
    const sl_sr_reader *reader; /* consulted only when image is NULL */
} sl_sr_frame;

/* Optional reconstruction backend.  AUTO/CPU never require Vulkan; VULKAN
 * asks for the desktop compute path and falls back to the CPU with a reason
 * when the build or the machine cannot provide it. */
typedef enum {
    SL_SR_BACKEND_AUTO = 0,     /* Vulkan when compiled in and supported */
    SL_SR_BACKEND_CPU = 1,      /* portable reference path */
    SL_SR_BACKEND_VULKAN = 2    /* desktop Vulkan compute path */
} sl_sr_backend;

typedef struct {
    int iterations;             /* back-projection passes, 0..16; 0 disables it */
    int tile_w, tile_h;         /* high-resolution tile size; 0 => choose automatically */
    float lambda;               /* edge-preserving smoothness, 0..1; 0 disables */
    float psf_sigma;            /* sensor PSF std in low-resolution pixels, 0..2 */
    float kernel_sigma;         /* stage-A splat kernel std in HR pixels; 0 => auto */
    float relaxation;           /* back-projection step, clamped to 0.05..1.5 */
    int allow_3x;               /* must be 1 for SL_SR_3X_EXPERIMENTAL */
    int backend;                /* sl_sr_backend; default CPU */
    int gpu_index;              /* Vulkan physical device, <0 => auto (discrete first) */
    size_t ram_budget;          /* target working-set bytes; 0 => 16 MiB */
    size_t vram_budget;         /* GPU allocation cap in bytes; 0 => 256 MiB.
                                   Checked before every device allocation; an
                                   over-budget tile is completed on the CPU. */
    int out_y0, out_y1;         /* output row band [y0,y1); 0,0 => whole image.
                                   Both must fall on the tile grid (y1 may be the
                                   image height), so a band reproduces exactly the
                                   same rows of a whole-image run. */
} sl_sr_opts;

typedef struct {
    int out_w, out_h;           /* reconstructed dimensions */
    int frames_used;            /* frames that contributed at least one sample */
    int iterations;
    size_t output_bytes;        /* out_w * out_h * 3 */
    size_t peak_working_bytes;  /* peak host allocation, excludes output */
    unsigned long long samples; /* CPU: samples projecting into tiles; Vulkan:
                                   extracted source rectangles (not comparable) */
    double seconds;             /* CPU time spent in sl_sr_reconstruct */
    double wall_seconds;        /* end-to-end wall time, including GPU waits */
    char backend[16];           /* "cpu" or "vulkan" actually used */
    char backend_reason[320];   /* why the requested GPU was refused, or empty */
    char device[128];           /* Vulkan device name, or empty */
    char device_type[24];       /* "discrete", "integrated", ... or empty */
    unsigned device_driver_version; /* Vulkan driverVersion, 0 when CPU */
    unsigned device_api_version;    /* Vulkan apiVersion, 0 when CPU */
    size_t device_peak_bytes;   /* peak Vulkan allocations (staging included) */
    size_t device_heap_bytes;   /* total device-local heap, or 0 */
    size_t device_budget_bytes; /* GPU allocation cap applied this run */
    unsigned long long transfer_bytes; /* host <-> device staging traffic */
    double transfer_seconds;    /* measured host-side staging copy time */
} sl_sr_stats;

/* Callback for one reconstructed tile.  rgb is row-major w*h*3 sRGB8 and is
 * only valid for the duration of the call.  Tiles cover the output exactly.
 * Return 0 to continue, non-zero to abort the reconstruction. */
typedef int (*sl_sr_tile_cb)(void *user, int x, int y, int w, int h,
                             const uint8_t *rgb);

void sl_sr_defaults(sl_sr_opts *opts);

const char *sl_sr_scale_name(sl_sr_scale scale);

/* Output dimensions for a low-resolution size and scale. */
int sl_sr_out_size(int w, int h, sl_sr_scale scale, int *out_w, int *out_h);

/* Transform helpers. */
sl_sr_transform sl_sr_transform_identity(void);
sl_sr_transform sl_sr_transform_translation(double dx, double dy);
/* Compose b after a: result(x) = b(a(x)).  Returns 0, or -1 if not invertible. */
int sl_sr_transform_compose(const sl_sr_transform *a, const sl_sr_transform *b,
                            sl_sr_transform *out);
int sl_sr_transform_invert(const sl_sr_transform *in, sl_sr_transform *out);

/* The output tile grid sl_sr_reconstruct uses for these inputs: explicit
 * opts->tile_w/tile_h, else the RAM-budget choice. Band callers align
 * out_y0/out_y1 to *tile_h. Returns 0, or -1 for invalid sizes. */
int sl_sr_tile_plan(int lw, int lh, int nframes, sl_sr_scale scale,
                    const sl_sr_opts *opts, int *tile_w, int *tile_h);

/* Robust linear-light noise sigma of one frame (the estimate used when
 * noise_sigma <= 0). Callers that reconstruct in bands estimate once and pass
 * the value in noise_sigma. Returns a value > 0, or -1 on a read or
 * allocation failure. */
float sl_sr_frame_noise(const sl_sr_frame *frame);

/* Reconstruct and deliver tiles.  Returns 0 on success, -1 on invalid input or
 * allocation failure, -2 if the tile callback aborted. */
int sl_sr_reconstruct(const sl_sr_frame *frames, int nframes, sl_sr_scale scale,
                      const sl_sr_opts *opts, sl_sr_tile_cb cb, void *user,
                      sl_sr_stats *stats);

/* Convenience wrapper that assembles the tiles into one image.  The returned
 * image is allocated with sl_image_new(); free it with sl_image_free().  It is
 * always full size: with an out_y0/out_y1 band, rows outside the band are 0. */
sl_image *sl_sr_reconstruct_image(const sl_sr_frame *frames, int nframes,
                                  sl_sr_scale scale, const sl_sr_opts *opts,
                                  sl_sr_stats *stats);

#ifdef __cplusplus
}
#endif

#endif /* SL_SR_H */
