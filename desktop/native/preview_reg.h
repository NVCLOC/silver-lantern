/* preview_reg.h - registered reduced-resolution preview for the desktop darkroom.
 *
 * The preview proxies are the cached, area-downscaled developments of each
 * exposure. Registration runs on the proxies with the experimental subpixel
 * estimator (engine/experimental/registration) and its result is cached by
 * proxy content, reference frame and working bound. The compositor samples the
 * proxies in linear light using the cached transforms and excludes tiles the
 * estimator marked as local motion, so a preview follows the same registration
 * and motion policy as a registered export without developing the originals
 * again.
 *
 * GPLv2. Part of Silver Lantern. Host-only; not linked into the camera alpha.
 */
#ifndef SL_DESKTOP_PREVIEW_REG_H
#define SL_DESKTOP_PREVIEW_REG_H

#include <stddef.h>
#include <stdint.h>

#include "image.h"
#include "sl_hdr.h"
#include "sl_register.h"

#define SL_PREVIEW_REG_CACHE_MAGIC "SLPREV"
#define SL_PREVIEW_REG_CACHE_VERSION 2

typedef struct {
    int used;                 /* contributes to the composite */
    int is_reference;
    double tx, ty;            /* proxy-pixel displacement, sl_register sense */
    double theta;             /* radians, clockwise on screen */
    double cx, cy;            /* rotation centre, proxy pixel-index coords */
    int confidence, motion_milli, textured, inliers;
    int ntiles;               /* moving tiles retained for the motion mask */
    sl_reg_tile_info tiles[SL_REG_MAX_TILES];
} sl_preview_frame_reg_t;

typedef struct {
    int n;
    int width, height;        /* proxy dimensions */
    int reference;
    int max_dim;              /* registration working-image bound */
    int frames_used;
    int cached;               /* transforms were loaded from the cache */
    sl_preview_frame_reg_t *frames;
    uint64_t *hashes;         /* per-proxy content identity, cache validation */
} sl_preview_regs_t;

void sl_preview_regs_init(sl_preview_regs_t *regs);
void sl_preview_regs_free(sl_preview_regs_t *regs);

/* Register each proxy against `reference` (0-based, clamped). When cache_path
 * is non-NULL and its header and per-frame proxy hashes match, the transforms
 * are loaded instead of estimated; otherwise a successful estimate is written
 * atomically to that path. Returns 0 on success, -1 on invalid arguments or
 * allocation/registration failure (the cache itself is optional and never
 * makes the call fail). */
int sl_preview_register(sl_image **proxies, int n, int reference, int max_dim,
                        const char *cache_path, sl_preview_regs_t *out,
                        char *err, size_t errcap);

/* Same as sl_preview_register(), with optional per-frame relative linear
 * exposures (length n, reference = 1.0). When non-NULL, luma planes are
 * exposure-normalised in linear light before estimating alignment and
 * exposures are mixed into the proxy hash so HDR caches stay separate. */
int sl_preview_register_ex(sl_image **proxies, int n, int reference, int max_dim,
                           const double *exposures, const char *cache_path,
                           sl_preview_regs_t *out, char *err, size_t errcap);

/* Composite registered proxies into `dst` (same dimensions as the proxies).
 * The reference frame contributes exactly; each used frame is bilinearly
 * sampled in linear light. A pixel covered by a frame's moving tile is
 * excluded from that frame and is filled by the remaining frames/reference.
 * When `mask` is non-NULL and has the same dimensions, 255 marks every pixel
 * that was excluded from at least one non-reference frame because of local
 * motion. Returns 0 on success. */
int sl_preview_composite_registered(sl_image *dst, sl_image **proxies,
                                    const sl_preview_regs_t *regs,
                                    sl_image *mask);

/* Composite registered proxies with exposure-normalised HDR reconstruction
 * (engine/experimental/hdr/sl_hdr) and adjustable tone mapping ending in
 * C2 display sRGB8. `exposures` has length regs->n (relative linear exposure,
 * reference = 1.0). Optional `mask` marks motion-masked pixels; optional
 * `stats_out` receives sl_hdr_stats_t. Returns 0 on success. */
int sl_preview_composite_hdr(sl_image *dst, sl_image **proxies,
                             const sl_preview_regs_t *regs,
                             const double *exposures,
                             sl_hdr_tonemap_t tonemap,
                             double tonemap_exposure_ev,
                             double tonemap_white,
                             int enable_deghost,
                             sl_image *mask,
                             sl_hdr_stats_t *stats_out);

#endif /* SL_DESKTOP_PREVIEW_REG_H */
