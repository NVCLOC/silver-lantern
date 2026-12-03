/* sr_bench.c — benchmark the experimental super-resolution path against
 * bicubic upscaling on known high-resolution references with simulated sensor
 * sampling.  Host-only.  [HOST] evidence; no camera claim.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sr.h"
#include "sr_eval.h"
#include "color.h"
#include "image.h"

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

typedef struct {
    int quick;
    int scale_arg;
    int frames;
    int frames_set;
    float noise;
    int width, height;
    int iterations;
    float lambda;
    float psf;
    float kernel;
    float relax;
    const char *report;
    const char *outdir;
    uint32_t seed;
} bench_opts;

static FILE *g_report = NULL;

static void emit(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (g_report) {
        va_start(ap, fmt);
        vfprintf(g_report, fmt, ap);
        va_end(ap);
    }
}

static void usage(const char *argv0) {
    printf("usage: %s [--quick] [--scale N] [--frames N] [--noise V]\n"
           "          [--size WxH] [--seed N] [--report FILE] [--out DIR]\n"
           "  scale N: 1, 1.5, 2 or 3 (3 is the experimental desktop mode)\n",
           argv0);
}

static int parse_opts(int argc, char **argv, bench_opts *o) {
    int i;
    memset(o, 0, sizeof(*o));
    o->scale_arg = 0;
    o->frames = 8;
    o->noise = 0.004f;
    o->width = 480;
    o->height = 360;
    o->iterations = 5;
    o->lambda = 0.08f;
    o->psf = 0.55f;
    o->kernel = 0.0f;
    o->relax = 1.1f;
    o->seed = 20261202u;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quick") == 0) o->quick = 1;
        else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            double s = atof(argv[++i]);
            o->scale_arg = (s == 1.0) ? 1 : (s == 1.5) ? 15 : (s == 2.0) ? 2 :
                           (s == 3.0) ? 3 : -1;
            if (o->scale_arg < 0) return -1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            o->frames = atoi(argv[++i]);
            o->frames_set = 1;
        } else if (strcmp(argv[i], "--noise") == 0 && i + 1 < argc) {
            o->noise = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            o->iterations = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--lambda") == 0 && i + 1 < argc) {
            o->lambda = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--psf") == 0 && i + 1 < argc) {
            o->psf = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--kernel") == 0 && i + 1 < argc) {
            o->kernel = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--relax") == 0 && i + 1 < argc) {
            o->relax = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &o->width, &o->height) != 2) return -1;
        } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            o->seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--report") == 0 && i + 1 < argc) {
            o->report = argv[++i];
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            o->outdir = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 1;
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return -1;
        }
    }
    if (o->frames < 1 || o->frames > SL_SR_MAX_FRAMES) return -1;
    if (o->width < 64 || o->height < 64) return -1;
    return 0;
}

static sl_sr_scale scale_from_arg(int s) {
    switch (s) {
    case 1: return SL_SR_NATIVE;
    case 15: return SL_SR_1_5X;
    case 2: return SL_SR_2X;
    default: return SL_SR_3X_EXPERIMENTAL;
    }
}

static const char *scale_label(int s) {
    switch (s) {
    case 1: return "1x";
    case 15: return "1.5x";
    case 2: return "2x";
    default: return "3x*";
    }
}

static int write_path(char *dst, size_t cap, const char *dir, const char *name) {
    if (!dir) return -1;
    return snprintf(dst, cap, "%s/%s", dir, name) < (int)cap ? 0 : -1;
}

static void print_metric_row(const char *name, const sr_eval_metrics *m,
                             const sl_sr_stats *st) {
    emit("| %-18s | %7.3f | %7.3f | %6.3f | %6.4f | %7.4f | %6.2f%% | %8.2f | %8.0f |\n",
         name, m->psnr_linear, m->highpass_psnr, m->grad_ratio, m->ssim_luma,
         m->flat_noise, m->overshoot_pct, st ? st->seconds : 0.0,
         st ? (double)st->peak_working_bytes : 0.0);
}

static int run_one(int scale_arg, const bench_opts *bo) {
    sl_sr_scale scale = scale_from_arg(scale_arg);
    int nfr = bo->quick ? (scale_arg == 3 ? 6 : 5) : bo->frames;
    if (!bo->quick && scale_arg == 3 && !bo->frames_set && bo->frames < 18) nfr = 18;
    sr_eval_ref *ref;
    sl_image *frames[SL_SR_MAX_FRAMES];
    uint8_t *confs[SL_SR_MAX_FRAMES];
    sl_sr_transform tr[SL_SR_MAX_FRAMES];
    sl_sr_frame sf[SL_SR_MAX_FRAMES];
    sl_sr_opts o;
    sl_sr_stats st;
    sr_eval_metrics mbic, msr, msingle;
    sl_image *bicubic = NULL, *sr = NULL, *single = NULL;
    int k, rc = 0;
    char path[512];

    memset(frames, 0, sizeof(frames));
    memset(confs, 0, sizeof(confs));
    ref = sr_eval_scene_new(bo->width, bo->height, bo->seed);
    if (!ref) { fprintf(stderr, "scene allocation failed\n"); return 1; }
    if (sr_eval_capture(ref, scale, nfr, bo->noise,
                        bo->seed + (uint32_t)scale_arg * 17u, frames, tr, confs) != 0) {
        fprintf(stderr, "capture failed for %s\n", scale_label(scale_arg));
        sr_eval_scene_free(ref);
        return 1;
    }
    for (k = 0; k < nfr; k++) {
        sf[k].image = frames[k];
        sf[k].to_ref = tr[k];
        sf[k].confidence = confs[k];
        sf[k].gain = 1.0f;
        sf[k].noise_sigma = bo->noise;
    }
    bicubic = sr_eval_bicubic(frames[0], ref->w, ref->h);
    sl_sr_defaults(&o);
    o.iterations = bo->quick ? 2 : bo->iterations;
    o.allow_3x = (scale_arg == 3);
    o.lambda = bo->lambda;
    o.psf_sigma = bo->psf;
    o.kernel_sigma = bo->kernel;
    o.relaxation = bo->relax;
    o.ram_budget = 16u * 1024u * 1024u;
    sr = sl_sr_reconstruct_image(sf, nfr, scale, &o, &st);
    if (!bicubic || !sr) {
        fprintf(stderr, "reconstruction failed for %s\n", scale_label(scale_arg));
        rc = 1;
        goto done;
    }
    if (sr_eval_compare(bicubic, ref, 8, &mbic) != 0 ||
        sr_eval_compare(sr, ref, 8, &msr) != 0) {
        fprintf(stderr, "metrics failed for %s\n", scale_label(scale_arg));
        rc = 1;
        goto done;
    }
    emit("| **%s** | | | | | | | |\n", scale_label(scale_arg));
    print_metric_row("bicubic (frame 0)", &mbic, NULL);
    print_metric_row("multi-frame SR", &msr, &st);

    /* Single-frame ablation at 2x: same algorithm, one frame. */
    if (scale_arg == 2) {
        o.iterations = bo->quick ? 1 : 2;
        single = sl_sr_reconstruct_image(sf, 1, SL_SR_2X, &o, &st);
        if (single && sr_eval_compare(single, ref, 8, &msingle) == 0) {
            print_metric_row("single-frame SR", &msingle, &st);
        }
    }

    if (bo->outdir) {
        sl_image *refimg = sl_image_new(ref->w, ref->h);
        if (refimg) {
            size_t i;
            for (i = 0; i < (size_t)ref->w * (size_t)ref->h * 3; i++) {
                float v = ref->rgb[i];
                if (v < 0.0f) v = 0.0f;
                if (v > 1.0f) v = 1.0f;
                refimg->data[i] = sl_linear_to_srgb8((fx_t)(v * (float)FX_ONE + 0.5f));
            }
            if (write_path(path, sizeof(path), bo->outdir, "reference.ppm") == 0)
                sr_eval_write_ppm(refimg, path);
            sl_image_free(refimg);
        }
        if (write_path(path, sizeof(path), bo->outdir, "bicubic.ppm") == 0)
            sr_eval_write_ppm(bicubic, path);
        if (snprintf(path, sizeof(path), "%s/sr_%s.ppm", bo->outdir,
                     scale_label(scale_arg)) < (int)sizeof(path))
            sr_eval_write_ppm(sr, path);
    }

done:
    sl_image_free(bicubic);
    sl_image_free(sr);
    sl_image_free(single);
    for (k = 0; k < nfr; k++) {
        sl_image_free(frames[k]);
        free(confs[k]);
    }
    sr_eval_scene_free(ref);
    return rc;
}

static int run_ablations(const bench_opts *bo) {
    sr_eval_ref *ref;
    sl_image *frames[8];
    uint8_t *confs[8];
    sl_sr_transform tr[8];
    sl_sr_frame sf[8];
    sl_sr_opts o;
    sl_sr_stats st;
    sr_eval_metrics m;
    int k, x, y;
    char path[512];

    memset(frames, 0, sizeof(frames));
    memset(confs, 0, sizeof(confs));
    ref = sr_eval_scene_new(bo->quick ? 240 : 320, bo->quick ? 180 : 240, 91u);
    if (!ref) return 1;
    if (sr_eval_capture(ref, SL_SR_2X, 6, 0.004f, 123u, frames, tr, confs) != 0) {
        sr_eval_scene_free(ref);
        return 1;
    }
    for (k = 0; k < 6; k++) {
        sf[k].image = frames[k];
        sf[k].to_ref = tr[k];
        sf[k].confidence = confs[k];
        sf[k].gain = 1.0f;
        sf[k].noise_sigma = 0.004f;
    }
    sl_sr_defaults(&o);
    o.iterations = bo->quick ? 2 : bo->iterations;
    o.lambda = bo->lambda;
    o.psf_sigma = bo->psf;
    o.kernel_sigma = bo->kernel;
    o.relaxation = bo->relax;

    emit("\n### 2x ablations\n\n");
    emit("| variant | PSNR dB | detail dB | grad ratio | SSIM | flat noise | overshoot | time s | peak B |\n");
    emit("|---|---:|---:|---:|---:|---:|---:|---:|---:|\n");
    {
        sl_image *sr = sl_sr_reconstruct_image(sf, 6, SL_SR_2X, &o, &st);
        if (sr && sr_eval_compare(sr, ref, 8, &m) == 0)
            print_metric_row("registered + conf", &m, &st);
        if (sr && bo->outdir &&
            write_path(path, sizeof(path), bo->outdir, "ablation_registered.ppm") == 0)
            sr_eval_write_ppm(sr, path);
        sl_image_free(sr);
    }
    {
        /* Registration ablated: keep the true frames but claim identity. */
        sl_sr_frame bad[8];
        sl_image *sr;
        for (k = 0; k < 6; k++) {
            bad[k] = sf[k];
            bad[k].to_ref = sl_sr_transform_identity();
        }
        sr = sl_sr_reconstruct_image(bad, 6, SL_SR_2X, &o, &st);
        if (sr && sr_eval_compare(sr, ref, 8, &m) == 0)
            print_metric_row("no registration", &m, &st);
        if (sr && bo->outdir &&
            write_path(path, sizeof(path), bo->outdir, "ablation_noreg.ppm") == 0)
            sr_eval_write_ppm(sr, path);
        sl_image_free(sr);
    }
    {
        /* Confidence ablated: corrupt one frame in a patch and do not mask it. */
        sl_sr_frame bad[8];
        sl_image *sr;
        for (y = 60; y < 160 && y < frames[0]->h; y++) {
            for (x = 80; x < 220 && x < frames[0]->w; x++) {
                size_t i = ((size_t)y * (size_t)frames[0]->w + (size_t)x) * 3;
                frames[3]->data[i + 0] = 250;
                frames[3]->data[i + 1] = 20;
                frames[3]->data[i + 2] = 20;
                confs[3][(size_t)y * (size_t)frames[0]->w + (size_t)x] = 0;
            }
        }
        for (k = 0; k < 6; k++) {
            bad[k] = sf[k];
            bad[k].confidence = NULL;
        }
        sr = sl_sr_reconstruct_image(bad, 6, SL_SR_2X, &o, &st);
        if (sr && sr_eval_compare(sr, ref, 8, &m) == 0)
            print_metric_row("corrupt, no mask", &m, &st);
        sl_image_free(sr);
        for (k = 0; k < 6; k++) sf[k].confidence = confs[k];
        sr = sl_sr_reconstruct_image(sf, 6, SL_SR_2X, &o, &st);
        if (sr && sr_eval_compare(sr, ref, 8, &m) == 0)
            print_metric_row("corrupt, masked", &m, &st);
        if (sr && bo->outdir &&
            write_path(path, sizeof(path), bo->outdir, "ablation_masked.ppm") == 0)
            sr_eval_write_ppm(sr, path);
        sl_image_free(sr);
    }
    {
        /* Noise-aware weighting: add strong noise to one frame, then compare
         * equal per-frame weights against a high declared sigma for it. */
        sl_sr_frame nf[8];
        sl_image *sr;
        sr_eval_add_noise(frames[4], 0.12f, 555u);
        for (k = 0; k < 6; k++) {
            nf[k] = sf[k];
            nf[k].noise_sigma = 0.004f;
        }
        sr = sl_sr_reconstruct_image(nf, 6, SL_SR_2X, &o, &st);
        if (sr && sr_eval_compare(sr, ref, 8, &m) == 0)
            print_metric_row("one noisy, equal", &m, &st);
        sl_image_free(sr);
        nf[4].noise_sigma = 0.12f;
        sr = sl_sr_reconstruct_image(nf, 6, SL_SR_2X, &o, &st);
        if (sr && sr_eval_compare(sr, ref, 8, &m) == 0)
            print_metric_row("one noisy, weighted", &m, &st);
        if (sr && bo->outdir &&
            write_path(path, sizeof(path), bo->outdir, "ablation_noise.ppm") == 0)
            sr_eval_write_ppm(sr, path);
        sl_image_free(sr);
    }
    for (k = 0; k < 6; k++) { sl_image_free(frames[k]); free(confs[k]); }
    sr_eval_scene_free(ref);
    return 0;
}

int main(int argc, char **argv) {
    bench_opts bo;
    int prc, rc = 0;
    int scales[4];
    int nscales = 0, i;
    clock_t t0;

    prc = parse_opts(argc, argv, &bo);
    if (prc != 0) return prc > 0 ? 0 : 2;
    if (bo.report) {
        g_report = fopen(bo.report, "wb");
        if (!g_report) {
            fprintf(stderr, "cannot write %s\n", bo.report);
            return 2;
        }
    }
    sl_color_init();
#if defined(__unix__) || defined(__APPLE__)
    {
        struct rusage ru;
        getrusage(RUSAGE_SELF, &ru);
    }
#endif
    if (bo.scale_arg) {
        scales[0] = bo.scale_arg;
        nscales = 1;
    } else if (bo.quick) {
        scales[0] = 1; scales[1] = 2; nscales = 2;
    } else {
        scales[0] = 1; scales[1] = 15; scales[2] = 2; scales[3] = 3; nscales = 4;
    }

    emit("# Multi-frame super-resolution benchmark\n\n");
    emit("Reference: %dx%d synthetic high-resolution scene (zone plate, slanted\n"
         "edges, gratings near Nyquist, texture, radial star, chroma).  Frames are\n"
         "simulated by integrating that reference over each sensor pixel, applying\n"
         "known subpixel translation/rotation/scale, adding Gaussian noise in linear\n"
         "light and quantising to sRGB8.  Metrics exclude an 8 px border.\n\n",
         bo.width, bo.height);
    emit("Noise sigma: %.4f (linear).  Frames: %d (3x uses 18 unless --frames is\n"
         "given).  Iterations: %d.  Kernel: %s.  Lambda: %.3f.  PSF: %.2f LR px.\n"
         "Seed: %u.\n\n",
         (double)bo.noise, bo.frames, bo.quick ? 2 : bo.iterations,
         bo.kernel > 0.0f ? "fixed" : "auto", (double)bo.lambda, (double)bo.psf,
         bo.seed);
    emit("| variant | PSNR dB | detail dB | grad ratio | SSIM | flat noise | overshoot | time s | peak B |\n");
    emit("|---|---:|---:|---:|---:|---:|---:|---:|---:|\n");

    t0 = clock();
    for (i = 0; i < nscales && rc == 0; i++) {
        rc = run_one(scales[i], &bo);
    }
    if (rc == 0 && bo.scale_arg == 0) rc = run_ablations(&bo);
    emit("\nTotal benchmark wall/CPU time: %.2f s\n",
         (double)(clock() - t0) / (double)CLOCKS_PER_SEC);
    emit("\n`3x*` is the experimental desktop-only mode.  All results are [HOST] on\n"
         "simulated sampling; they are not camera evidence.  No genuine multi-frame\n"
         "capture sequence is present in the repository; `sr_cli recon` accepts\n"
         "external PPM/PGM sequences and caller-supplied transforms, so real captures\n"
         "can be benchmarked with the same metrics when available.\n");
#if defined(__unix__) || defined(__APPLE__)
    {
        struct rusage ru;
        if (getrusage(RUSAGE_SELF, &ru) == 0) {
            emit("\nProcess peak RSS: %.1f MiB\n",
                 (double)ru.ru_maxrss / 1024.0);
        }
    }
#endif
    if (g_report) fclose(g_report);
    return rc;
}
