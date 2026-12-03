/* hdr_seq.h — bounded-memory, exposure-normalized, registered HDR reconstruction
 * pipeline for the Silver Lantern Digital Darkroom.
 *
 * Composes:
 *   - cr2_frame.c (C0 slice-correct sensor-order 16-bit Bayer frames + calibration)
 *   - cr2_exif.c (read-only EXIF ExposureTime / FNumber / ISO -> relative exposure)
 *   - sl_scratch (bounded storage-backed 16-bit Bayer tile cache, 2 bytes/px)
 *   - sl_register (exposure-normalized subpixel translation + rotation + motion tiles)
 *   - sl_hdr (tiled linear-light exposure-normalized fusion, saturation/shadow/noise
 *             weighting, reference-based deghosting, moving-tile rejection)
 *   - Explicit colour-space contract:
 *       jpeg / tiff:  C1_HDR -> ref WB+CCM -> sl_hdr_tonemap_linear -> C2 sRGB8
 *                     -> optional LUT (C2->C2) -> optional sl_fx_stream -> encode
 *       tiff16:       C1_HDR -> ref WB+CCM -> sl_hdr_tonemap_linear -> C2 sRGB16
 *                     -> optional LUT (C2->C2, float) -> optional sl_fx16_stream -> encode
 *       dng:          C1_HDR / dng_scale -> LinearRaw 16-bit DNG with AsShotNeutral
 *                     and BaselineExposure = log2(dng_scale) + push_ev
 *                     (LUT and film are explicitly refused)
 *
 * Outside the frozen photography surface (docs/PHOTOGRAPHY_FREEZE.sha256).
 * Host-only; no camera or ARM claim. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_HDR_SEQ_H
#define SL_DESKTOP_HDR_SEQ_H

#include <stddef.h>
#include <stdint.h>

#include "cr2_exif.h"
#include "cr2_frame.h"
#include "film.h"
#include "hidpi_writer.h"
#include "sl_fx.h"
#include "sl_fx16.h"
#include "sl_hdr.h"
#include "sl_lutf.h"
#include "sl_register.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Sources: loose CR2 paths, or entries of one .SLN container. */
    const char *sln_path;             /* NULL for loose CR2 paths */
    const char *const *cr2_paths;     /* n paths when sln_path is NULL */
    const uint32_t *sln_entries;      /* n entry numbers when sln_path is set */
    int n;                            /* 2..64 (desktop) or 2..8 (camera) */
    int reference;                    /* 0..n-1, or -1 for middle exposure */

    int camera;                       /* 1: enforce 8-exposure camera policy */
    const sl_cr2f_calib_t *cal;       /* optional sensor calibration; NULL = none */
    const double *explicit_exposures; /* optional n positive exposures; NULL = read EXIF */

    /* HDR fusion & adjustable tone mapping */
    sl_hdr_tonemap_t tonemap;         /* LINEAR | REINHARD | FILMIC */
    double tonemap_exposure_ev;       /* linear gain = 2^ev, default 0.0 */
    double tonemap_white;             /* linear white point, default 4.0 */
    int enable_deghost;               /* 1 default */
    int enable_motion_tiles;          /* 1 default */
    double deghost_k;                 /* <= 0 -> sl_hdr default (4.0) */
    double deghost_rel;               /* <= 0 -> sl_hdr default (0.12) */

    /* Memory & registration */
    size_t ram_budget;                /* bytes, 0 -> 512 MiB */
    int reg_downsample;               /* 1, 2 or 4 */
    const char *work_root;            /* directory for transient tile store */

    /* Look & output */
    const sl_lutf_t *lut;             /* NULL: no LUT; refused for DNG */
    const sl_fx_t *fx;                /* NULL: no advanced film; refused for DNG */
    const sl_film_t *legacy_film;     /* NULL: no legacy 8-bit film; refused for tiff16/dng */
    uint32_t seed;
    double push_ev;                   /* EV recorded in EXIF / DNG BaselineExposure */
    const char *out_path;
    const char *format;               /* "jpeg" | "tiff" | "tiff16" | "dng" */
    int quality;                      /* 1..100 for JPEG */
    const char *preview_path;         /* optional output preview PPM (not for DNG) */
    int preview_w, preview_h;
    void (*progress)(double fraction, const char *stage);

    /* Host-test seam (bridge never sets): supplies 16-bit Bayer CFA frames
     * directly without requiring multi-bracket CR2 files on disk. `bayer_out`
     * must be allocated with malloc() and is freed by hdr_seq_run(). */
    int (*test_raw_source)(void *user, int frame, int *w, int *h,
                           int *black, int *white, fx_t wb[3],
                           sl_cr2_exif_t *exif, uint16_t **bayer_out);
    void *test_raw_user;
} hdr_seq_job_t;

typedef struct {
    int used;
    int is_reference;
    double exposure;                  /* relative linear exposure (ref = 1.0) */
    double ev;                        /* log2(exposure) */
    double exposure_seconds;
    double fnumber;
    int iso;
    double tx, ty;
    double theta;
    double cx, cy;
    int confidence, motion_milli, textured, inliers;
    int warp;                         /* 1: rotation resampled in source adapter */
    int moving_tiles;
    const char *reason;
    int ntiles;
    sl_reg_tile_info tiles[SL_REG_MAX_TILES];
} hdr_seq_frame_t;

typedef struct {
    int width, height;
    int frames_used;
    int reference;
    int aperture_assumed;
    int explicit_exposures_used;
    double dng_scale;
    double dng_baseline_ev;
    unsigned long long hdr_samples;
    unsigned long long hdr_saturated;
    unsigned long long hdr_rejected;
    int hdr_tiles;
    sl_hidpi_meta_t meta;
    size_t mem_frame_window;
    size_t mem_registration;
    size_t mem_hdr_working;
    size_t mem_film;
    size_t peak_rss;
    hdr_seq_frame_t *frames;
    int nframes;
} hdr_seq_report_t;

/* Run the HDR reconstruction job. Returns 0 on success; otherwise writes a
 * human-readable message to err. Always call hdr_seq_report_free(rep). */
int  hdr_seq_run(const hdr_seq_job_t *job, hdr_seq_report_t *rep,
                 char *err, size_t errcap);
void hdr_seq_report_free(hdr_seq_report_t *rep);

#ifdef __cplusplus
}
#endif

#endif /* SL_DESKTOP_HDR_SEQ_H */
