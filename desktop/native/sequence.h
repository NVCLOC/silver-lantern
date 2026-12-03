/* sequence.h - computational sequence development for the desktop darkroom.
 *
 * Composes the experimental host modules into one bounded-memory, resumable
 * pipeline. It adds no image algorithm of its own beyond the adapters that
 * reconcile the modules' interfaces:
 *
 *   source     CR2 file, or one exposure of an .SLN container (indexed,
 *              checksum-verified extraction; the container is never written)
 *   develop    engine streaming RAW developer -> storage-backed tile cache
 *              (engine/experimental/scratch), one layer per frame
 *   register   engine/experimental/registration against the reference frame;
 *              frames below its confidence/motion thresholds are excluded
 *   fuse       multi-frame denoise (engine/experimental/multiframe) or
 *              super-resolution (engine/experimental/superresolution), one
 *              journaled band at a time (sl_journal): an interrupted job resumes
 *              at the first unfinished band
 *   film       engine streaming film renderer
 *   encode     engine JPEG encoder or the desktop TIFF writer, to <out>.part
 *
 * Transform conventions reconciled here (all in input pixels):
 *   registration  src(c + t + R(p - c)) ~ ref(p), pixel-index coordinates,
 *                 c = centre of the registration plane, R clockwise on screen
 *   multiframe    out(p) = frame(p + d): translation only; a frame whose
 *                 rotation moves any pixel by more than SEQ_ROT_EPS_PX is
 *                 resampled by the source adapter instead (one interpolation)
 *   superres      affine frame -> reference map in boundary coordinates
 *                 (pixel centre at i + 0.5)
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_SEQUENCE_H
#define SL_DESKTOP_SEQUENCE_H

#include <stddef.h>
#include <stdint.h>

#include "film.h"
#include "cr2_frame.h"
#include "sl_fx.h"
#include "sl_fx16.h"
#include "sl_lutf.h"
#include "raw_dev.h"
#include "sl_multiframe.h"
#include "sl_register.h"
#include "sr.h"

#define SEQ_ROT_EPS_PX 0.02

typedef enum {
    SEQ_FUSION_DENOISE = 1,
    SEQ_FUSION_SUPERRES = 2
} seq_fusion_t;

typedef void (*seq_progress_fn)(double fraction, const char *stage);

typedef struct {
    /* Sources: CR2 paths, or entries of one .SLN container. */
    const char *sln_path;            /* NULL for CR2 sources */
    const char *const *cr2_paths;    /* n paths when sln_path is NULL */
    const uint32_t *sln_entries;     /* n entry numbers when sln_path is set */
    int n;
    int reference;                   /* index into the sources */

    int camera;                      /* 1: camera policy (CR2 sources, at most 8, no SR) */
    const sl_cr2f_calib_t *cal;      /* sensor calibration for CR2 sources; NULL: none */
    seq_fusion_t fusion;
    sl_sr_scale scale;               /* SEQ_FUSION_SUPERRES only */
    int allow_3x;
    sl_sr_backend sr_backend;        /* super-resolution backend: auto (default),
                                        cpu or vulkan; Vulkan falls back to CPU */
    int sr_gpu_index;                /* Vulkan device index, <0: automatic */
    size_t vram_budget;              /* GPU allocation cap; 0: backend default */
    int mf_hot_repair;               /* 1: default hot-pixel repair; 0: disabled */

    size_t ram_budget;               /* bytes for the whole job */
    int reg_downsample;              /* 1, 2 or 4: registration plane factor */
    const char *work_root;           /* job directory parent */
    int keep_work;                   /* keep the journal after a successful export */

    const sl_lutf_t *lut;            /* NULL: no LUT; graded before the film stage */
    const sl_fx_t *fx;               /* NULL: no advanced film; takes priority over `film` */
    const sl_film_t *film;           /* NULL: no legacy film rendering */
    uint32_t seed;
    const char *out_path;
    const char *format;              /* "jpeg" | "tiff" */
    int quality;
    const char *preview_path;        /* PPM, or NULL */
    int preview_w, preview_h;
    seq_progress_fn progress;

    /* Cooperative cancellation (the bridge installs a signal handler and
     * points this at its flag). Checked between output bands and, during
     * super-resolution, between tiles; finished bands stay journaled. */
    volatile int *cancel;

    /* Host-test seam (the bridge never sets it): when set, frame i is produced
     * row by row through `row` instead of being developed from its CR2. The
     * sources still size and identify the job; such a job never shares a
     * journal with a real one. Returns 0 on success. */
    int (*test_frame_source)(void *user, int frame, sl_raw_rgb_row_cb row, void *row_user);
    void *test_frame_user;
} seq_job_t;

typedef struct {
    int used;                        /* contributes to the fusion */
    int is_reference;
    double tx, ty;                   /* input pixels */
    double theta;                    /* radians, clockwise on screen */
    double cx, cy;                   /* rotation centre, input pixel-index coords */
    int confidence, motion_milli, textured, inliers;
    int warp;                        /* multiframe: resampled by the source adapter */
    const char *reason;              /* why a frame is not used, or NULL */
    int ntiles;
    sl_reg_tile_info tiles[SL_REG_MAX_TILES];  /* motion tiles, input pixels */
} seq_frame_reg_t;

typedef struct {
    int width, height;               /* developed frame */
    int out_w, out_h;                /* fused output */
    int frames_used;
    int bands_total, bands_resumed, bands_rendered;
    int complete;                    /* output committed */
    uint64_t signature;
    char work_dir[1024];
    double mf_noise_sigma;
    /* Super-resolution backend actually used and its diagnostics. */
    char sr_backend[16];             /* "cpu" or "vulkan" */
    char sr_backend_requested[16];   /* "auto", "cpu" or "vulkan" */
    char sr_backend_reason[320];     /* why the GPU was refused, or empty */
    char sr_device[128];             /* Vulkan device name, or empty */
    char sr_device_type[24];         /* "discrete", "integrated", ... */
    size_t sr_device_peak;           /* peak device allocation, bytes */
    size_t sr_device_heap;           /* device-local heap, bytes */
    size_t sr_device_budget;         /* applied GPU budget, bytes */
    unsigned long long sr_transfer_bytes;
    double sr_transfer_seconds;
    /* Memory plan and measurement, bytes. */
    size_t mem_frame_window, mem_registration, mem_fusion, mem_output_window;
    size_t mem_film;                 /* film + encode + preview stage */
    size_t mem_develop_peak;
    size_t peak_rss;
    seq_frame_reg_t *regs;           /* n entries, owned by the report */
    int nregs;
} seq_report_t;

/* Run the job. Returns 0 on success; otherwise writes a message to err.
 * seq_report_free() must be called in both cases. */
int seq_run(const seq_job_t *job, seq_report_t *rep, char *err, size_t errcap);
void seq_report_free(seq_report_t *rep);

/* ---- adapters, exposed for the host tests ---- */

/* Source position (pixel-index coords) that registration maps to reference
 * pixel (x, y). */
void seq_src_pos(const seq_frame_reg_t *r, double x, double y, double *sx, double *sy);

/* Largest displacement the rotation alone causes over a w x h frame. */
double seq_rotation_extent(const seq_frame_reg_t *r, int w, int h);

/* Multiframe frame transform (translation in Q16) and whether the source adapter
 * must resample the frame because the rotation is not negligible. */
void seq_mf_frame(const seq_frame_reg_t *r, int w, int h, sl_mf_frame_t *f, int *warp);

/* Super-resolution frame -> reference transform (boundary coordinates). */
sl_sr_transform seq_sr_transform(const seq_frame_reg_t *r);

/* Fill a registration record from an sl_reg_result measured on a plane that is
 * `ds` times smaller than the developed frame (plane size pw x ph). */
void seq_reg_from_result(seq_frame_reg_t *r, const sl_reg_result *res,
                         const sl_reg_tile_info *tiles, int ntiles,
                         int pw, int ph, int ds);

/* Process peak resident set in bytes (0 when unavailable). */
size_t seq_peak_rss(void);

#endif /* SL_DESKTOP_SEQUENCE_H */
