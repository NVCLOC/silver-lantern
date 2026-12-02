/* sr_gpu_bench.c — end-to-end CPU vs Vulkan benchmark for the experimental
 * multi-frame super-resolution engine.  Host-only [HOST] evidence.
 *
 * Measures wall throughput, device memory, staging traffic and numerical
 * agreement on the same simulated capture.  Only numbers produced by this
 * run are reported; there is no model or extrapolation.
 *
 * GPLv2. Part of Silver Lantern.
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sr.h"
#include "sr_eval.h"
#include "sr_vk.h"
#include "color.h"
#include "image.h"

#if defined(_WIN32)
#include <windows.h>
#endif

static double now_s(void) {
#if defined(_WIN32)
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

typedef struct {
    int width, height, frames, iterations, reps, quick;
    int scale_arg;
    int tile_w, tile_h;
    int gpus[8];
    int ngpus;
    int cpu_only;
    int require_gpu;
    float noise, lambda, psf, kernel, relax;
    uint32_t seed;
    const char *report;
} opts;

static sl_sr_scale scale_of(int a) {
    return a == 1 ? SL_SR_NATIVE : a == 15 ? SL_SR_1_5X
         : a == 2 ? SL_SR_2X : SL_SR_3X_EXPERIMENTAL;
}

static void usage(const char *p) {
    printf("usage: %s [--quick] [--size WxH] [--frames N] [--scale 1|1.5|2|3]\n"
           "          [--iterations N] [--reps N] [--tile WxH] [--gpu N]...\n"
           "          [--cpu-only] [--require-gpu] [--report FILE]\n",
           p);
}

static int parse(int argc, char **argv, opts *o) {
    int i;
    memset(o, 0, sizeof(*o));
    o->width = 480;
    o->height = 360;
    o->frames = 8;
    o->iterations = 5;
    o->reps = 3;
    o->scale_arg = 2;
    o->noise = 0.004f;
    o->lambda = 0.08f;
    o->psf = 0.55f;
    o->relax = 1.1f;
    o->seed = 20261202u;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--quick") == 0) {
            o->quick = 1;
            o->width = 320;
            o->height = 240;
            o->frames = 6;
            o->iterations = 2;
            o->reps = 2;
        } else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &o->width, &o->height) != 2) return -1;
        } else if (strcmp(a, "--frames") == 0 && i + 1 < argc) {
            o->frames = atoi(argv[++i]);
        } else if (strcmp(a, "--scale") == 0 && i + 1 < argc) {
            double s = atof(argv[++i]);
            o->scale_arg = s == 1.0 ? 1 : s == 1.5 ? 15 : s == 2.0 ? 2
                          : s == 3.0 ? 3 : -1;
            if (o->scale_arg < 0) return -1;
        } else if (strcmp(a, "--iterations") == 0 && i + 1 < argc) {
            o->iterations = atoi(argv[++i]);
        } else if (strcmp(a, "--reps") == 0 && i + 1 < argc) {
            o->reps = atoi(argv[++i]);
        } else if (strcmp(a, "--tile") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &o->tile_w, &o->tile_h) != 2) return -1;
        } else if (strcmp(a, "--gpu") == 0 && i + 1 < argc) {
            if (o->ngpus < 8) o->gpus[o->ngpus++] = atoi(argv[++i]);
        } else if (strcmp(a, "--cpu-only") == 0) {
            o->cpu_only = 1;
        } else if (strcmp(a, "--require-gpu") == 0) {
            o->require_gpu = 1;
        } else if (strcmp(a, "--report") == 0 && i + 1 < argc) {
            o->report = argv[++i];
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage(argv[0]);
            return 1;
        } else {
            fprintf(stderr, "unknown or incomplete argument: %s\n", a);
            return -1;
        }
    }
    if (o->frames < 1 || o->frames > SL_SR_MAX_FRAMES) return -1;
    if (o->width < 64 || o->height < 64) return -1;
    if (o->reps < 1 || o->reps > 16) return -1;
    return 0;
}

static double img_psnr(const sl_image *a, const sl_image *b) {
    size_t i, n;
    double se = 0.0;
    if (!a || !b || a->w != b->w || a->h != b->h) return -1.0;
    n = (size_t)a->w * a->h * 3;
    for (i = 0; i < n; i++) {
        double d = (double)a->data[i] - (double)b->data[i];
        se += d * d;
    }
    if (se <= 0.0) return 999.0;
    return 10.0 * log10(255.0 * 255.0 / (se / (double)n));
}

static int img_diff_detail(const sl_image *a, const sl_image *b, int *over1,
                           int *over2, double *mad_out) {
    size_t i, n;
    int m = 0, n1 = 0, n2 = 0;
    double s = 0.0;
    if (!a || !b || a->w != b->w || a->h != b->h) return 999;
    n = (size_t)a->w * a->h * 3;
    for (i = 0; i < n; i++) {
        int d = abs((int)a->data[i] - (int)b->data[i]);
        if (d > m) m = d;
        if (d > 1) n1++;
        if (d > 2) n2++;
        s += (double)d;
    }
    if (over1) *over1 = n1;
    if (over2) *over2 = n2;
    if (mad_out) *mad_out = s / (double)n;
    return m;
}

typedef struct {
    double wall;
    double cpu_seconds;
    size_t peak_host;
    size_t device_peak;
    size_t device_heap;
    unsigned long long transfer_bytes;
    double transfer_seconds;
    char backend[16];
    char reason[192];
    char device[128];
} run_result;

static int timed_run(const sl_sr_frame *sf, int nfr, sl_sr_scale scale,
                     sl_sr_opts *o, sl_image **out, run_result *rr) {
    sl_sr_stats st;
    double t0;
    memset(rr, 0, sizeof(*rr));
    memset(&st, 0, sizeof(st));
    t0 = now_s();
    *out = sl_sr_reconstruct_image(sf, nfr, scale, o, &st);
    rr->wall = now_s() - t0;
    rr->cpu_seconds = st.seconds;
    rr->peak_host = st.peak_working_bytes;
    rr->device_peak = st.device_peak_bytes;
    rr->device_heap = st.device_heap_bytes;
    rr->transfer_bytes = st.transfer_bytes;
    rr->transfer_seconds = st.transfer_seconds;
    snprintf(rr->backend, sizeof(rr->backend), "%s", st.backend);
    snprintf(rr->reason, sizeof(rr->reason), "%s", st.backend_reason);
    snprintf(rr->device, sizeof(rr->device), "%s", st.device);
    return *out != NULL;
}

static int run_config(opts *bo, FILE *rep) {
    sr_eval_ref *ref;
    sl_image *frames[SL_SR_MAX_FRAMES];
    uint8_t *confs[SL_SR_MAX_FRAMES];
    sl_sr_transform tr[SL_SR_MAX_FRAMES];
    sl_sr_frame sf[SL_SR_MAX_FRAMES];
    sl_sr_opts o;
    sl_image *cpu_img = NULL, *gpu_img = NULL;
    run_result best_cpu, best_gpu, rr;
    run_result cpu_runs[16], gpu_runs[16];
    double cpu_walls[16], gpu_walls[16];
    double cpu_best = 1e30, gpu_best = 1e30;
    sr_eval_metrics mc, mg;
    int k, r, rc = 0;
    int scale = bo->scale_arg;
    sl_sr_scale sc = scale_of(scale);
    int nfr = (scale == 3 && !bo->quick) ? (bo->frames < 18 ? 18 : bo->frames)
                                         : bo->frames;

    memset(frames, 0, sizeof(frames));
    memset(confs, 0, sizeof(confs));
    ref = sr_eval_scene_new(bo->width, bo->height, bo->seed);
    if (!ref) return 1;
    if (sr_eval_capture(ref, sc, nfr, bo->noise,
                        bo->seed + (uint32_t)scale * 17u, frames, tr, confs) != 0) {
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
    sl_sr_defaults(&o);
    o.iterations = bo->iterations;
    o.lambda = bo->lambda;
    o.psf_sigma = bo->psf;
    o.kernel_sigma = bo->kernel;
    o.relaxation = bo->relax;
    o.allow_3x = (scale == 3);
    o.tile_w = bo->tile_w;
    o.tile_h = bo->tile_h;
    o.backend = SL_SR_BACKEND_CPU;

    memset(&best_cpu, 0, sizeof(best_cpu));
    for (r = 0; r < bo->reps && r < 16; r++) {
        sl_image *img = NULL;
        if (!timed_run(sf, nfr, sc, &o, &img, &rr)) { rc = 1; break; }
        if (r == 0) cpu_img = img;
        else sl_image_free(img);
        cpu_walls[r] = rr.wall;
        cpu_runs[r] = rr;
    }
    if (!cpu_img) goto done;
    {
        int i, j;
        for (i = 1; i < bo->reps && i < 16; i++) {
            double w = cpu_walls[i];
            run_result rv = cpu_runs[i];
            for (j = i - 1; j >= 0 && cpu_walls[j] > w; j--) {
                cpu_walls[j + 1] = cpu_walls[j];
                cpu_runs[j + 1] = cpu_runs[j];
            }
            cpu_walls[j + 1] = w;
            cpu_runs[j + 1] = rv;
        }
        r = (bo->reps < 16 ? bo->reps : 16) / 2;
        cpu_best = cpu_walls[r];
        best_cpu = cpu_runs[r];
    }
    {
        int tw = 0, th = 0;
        if (sl_sr_tile_plan(frames[0]->w, frames[0]->h, nfr, sc, &o, &tw, &th) == 0)
            printf("  tile plan %dx%d, output %dx%d\n", tw, th, cpu_img->w,
                   cpu_img->h);
    }
    printf("CPU: %.3f s (median of %d)  %.2f MP/s  image %dx%d\n", cpu_best,
           bo->reps, (double)(cpu_img->w * cpu_img->h) / 1e6 / cpu_best,
           cpu_img->w, cpu_img->h);

    {
        char line[512];
        snprintf(line, sizeof(line),
                 "| CPU | %s | %.3f | %.2f | - | - | - | - | %.2f |\n",
                 "portable C99", cpu_best,
                 (double)(cpu_img->w * cpu_img->h) / 1e6 / cpu_best,
                 (double)best_cpu.peak_host / (1024.0 * 1024.0));
        if (rep) fputs(line, rep);
        fputs(line, stdout);
    }

    if (!bo->cpu_only) {
        int gi;
        int ngpu = bo->ngpus;
        int auto_probe[8];
        if (ngpu == 0) {
            /* Probe device indices until one is refused. */
            int idx, n = 0;
            char why[192];
            for (idx = 0; idx < 8; idx++) {
                sl_sr_opts probe = o;
                (void)probe;
                if (!sr_vk_init(idx, why, sizeof(why))) break;
                auto_probe[n++] = idx;
            }
            ngpu = n;
            for (gi = 0; gi < n; gi++) bo->gpus[gi] = auto_probe[gi];
            /* sr_vk_init was called for probing; a real run re-inits below. */
        }
        if (ngpu == 0) {
            printf("Vulkan: no supported device; CPU continues\n");
            if (rep) fputs("| Vulkan | *refused* | - | - | - | - | - | - | - | - |\n", rep);
            if (bo->require_gpu) rc = 3;
        }
        for (gi = 0; gi < ngpu && rc == 0; gi++) {
            sl_sr_opts go = o;
            char devname[128] = "-";
            go.backend = SL_SR_BACKEND_VULKAN;
            go.gpu_index = bo->gpus[gi];
            gpu_best = 1e30;
            memset(&best_gpu, 0, sizeof(best_gpu));
            /* One warm-up run (pipeline and buffer creation). */
            {
                sl_image *img = NULL;
                timed_run(sf, nfr, sc, &go, &img, &rr);
                sl_image_free(img);
                if (strcmp(rr.backend, "vulkan") != 0) {
                    printf("GPU %d refused: %s\n", bo->gpus[gi],
                           rr.reason[0] ? rr.reason : "unknown");
                    if (rep) {
                        char line[512];
                        snprintf(line, sizeof(line),
                                 "| Vulkan | %s | *refused* | - | - | - | - | - | - | %s |\n",
                                 rr.device, rr.reason);
                        fputs(line, rep);
                        fputs(line, stdout);
                    }
                    if (bo->require_gpu) rc = 3;
                    continue;
                }
                snprintf(devname, sizeof(devname), "%s", rr.device);
            }
            for (r = 0; r < bo->reps && r < 16; r++) {
                sl_image *img = NULL;
                if (!timed_run(sf, nfr, sc, &go, &img, &rr)) { rc = 1; break; }
                if (!gpu_img) gpu_img = img;
                else sl_image_free(img);
                gpu_walls[r] = rr.wall;
                gpu_runs[r] = rr;
            }
            if (!gpu_img) goto done;
            {
                int i, j;
                for (i = 1; i < bo->reps && i < 16; i++) {
                    double w = gpu_walls[i];
                    run_result rv = gpu_runs[i];
                    for (j = i - 1; j >= 0 && gpu_walls[j] > w; j--) {
                        gpu_walls[j + 1] = gpu_walls[j];
                        gpu_runs[j + 1] = gpu_runs[j];
                    }
                    gpu_walls[j + 1] = w;
                    gpu_runs[j + 1] = rv;
                }
                r = (bo->reps < 16 ? bo->reps : 16) / 2;
                gpu_best = gpu_walls[r];
                best_gpu = gpu_runs[r];
            }
            {
                int over1 = 0, over2 = 0;
                double mad = 0.0;
                int maxd = img_diff_detail(cpu_img, gpu_img, &over1, &over2, &mad);
                double psnr = img_psnr(cpu_img, gpu_img);
                double speedup = cpu_best / gpu_best;
                size_t total = (size_t)cpu_img->w * cpu_img->h * 3;
                double mp = (double)(gpu_img->w * gpu_img->h) / 1e6 / gpu_best;
                double xfer_mb = (double)best_gpu.transfer_bytes / (1024.0 * 1024.0);
                double xfer_pct = best_gpu.wall > 0
                                      ? 100.0 * best_gpu.transfer_seconds / best_gpu.wall
                                      : 0.0;
                char line[640];
                printf("GPU %d (%s): %.3f s  %.2f MP/s  speedup %.2fx  "
                       "max|d|=%d psnr=%.2f dB  vram %.1f MiB  xfer %.1f MiB (%.1f%%)\n",
                       bo->gpus[gi], devname, gpu_best, mp, speedup, maxd, psnr,
                       (double)best_gpu.device_peak / (1024.0 * 1024.0), xfer_mb,
                       xfer_pct);
                snprintf(line, sizeof(line),
                         "| Vulkan | %s | %.3f | %.2f | %.2fx | %.0f | %.1f | %.1f%% | %.2f |\n",
                         devname, gpu_best, mp, speedup,
                         (double)best_gpu.device_peak / (1024.0 * 1024.0), xfer_mb,
                         xfer_pct, (double)best_gpu.peak_host / (1024.0 * 1024.0));
                if (rep) fputs(line, rep);
                fputs(line, stdout);
                if (rep) {
                    fprintf(rep,
                            "| | numeric vs CPU | max|d| %d | mean|d| %.4f | PSNR %.2f dB | | | | |\n",
                            maxd, mad, psnr);
                }
                printf("   numeric vs CPU: max|d|=%d mean|d|=%.4f PSNR=%.2f dB, >1 code %.4f%%, >2 codes %.4f%%\n",
                       maxd, mad, psnr,
                       100.0 * (double)over1 / (double)total,
                       100.0 * (double)over2 / (double)total);
                if (best_gpu.device_heap)
                    printf("   device-local heap %.1f MiB, backend peak %.1f MiB\n",
                           (double)best_gpu.device_heap / (1024.0 * 1024.0),
                           (double)best_gpu.device_peak / (1024.0 * 1024.0));
                if (sr_eval_compare(gpu_img, ref, 8, &mg) == 0) {
                    printf("   GPU quality: PSNR %.2f dB, detail %.2f dB, SSIM %.4f\n",
                           mg.psnr_linear, mg.highpass_psnr, mg.ssim_luma);
                    if (rep)
                        fprintf(rep, "| | quality vs reference (%s) | PSNR %.2f dB | detail %.2f dB | SSIM %.4f | | | | |\n",
                                devname, mg.psnr_linear, mg.highpass_psnr,
                                mg.ssim_luma);
                }
            }
            sl_image_free(gpu_img);
            gpu_img = NULL;
        }
    }

    if (cpu_img && sr_eval_compare(cpu_img, ref, 8, &mc) == 0) {
        printf("CPU quality: PSNR %.2f dB, detail %.2f dB, SSIM %.4f\n",
               mc.psnr_linear, mc.highpass_psnr, mc.ssim_luma);
        if (rep)
            fprintf(rep, "| | quality vs reference (CPU) | PSNR %.2f dB | detail %.2f dB | SSIM %.4f | | | | |\n",
                    mc.psnr_linear, mc.highpass_psnr, mc.ssim_luma);
    }

done:
    sl_image_free(cpu_img);
    sl_image_free(gpu_img);
    for (k = 0; k < nfr; k++) {
        sl_image_free(frames[k]);
        free(confs[k]);
    }
    sr_eval_scene_free(ref);
    return rc;
}

int main(int argc, char **argv) {
    opts bo;
    FILE *rep = NULL;
    int prc, rc = 0;
    double t0;

    prc = parse(argc, argv, &bo);
    if (prc != 0) return prc > 0 ? 0 : 2;
    if (bo.report) {
        rep = fopen(bo.report, "wb");
        if (!rep) { fprintf(stderr, "cannot write %s\n", bo.report); return 2; }
    }
    sl_color_init();

    t0 = now_s();
    fprintf(stdout, "# Vulkan SR backend benchmark\n\n");
    if (rep) {
        fprintf(rep, "# Vulkan SR backend benchmark\n\n");
        fprintf(rep, "Measured host run, no model.  CPU is the portable C99 path; Vulkan is the optional compute backend.\n\n");
        fprintf(rep, "Reference %dx%d, %d frame(s), %s, iterations %d, noise %.4f.  Tile: %s.\n\n",
                bo.width, bo.height, bo.frames,
                bo.scale_arg == 1 ? "1x" : bo.scale_arg == 15 ? "1.5x" :
                bo.scale_arg == 2 ? "2x" : "3x*",
                bo.iterations, (double)bo.noise,
                bo.tile_w > 0 ? "explicit" : "engine plan");
        fprintf(rep, "| backend | device | wall s (median) | MP/s | speedup | device peak MiB | transfer MiB | transfer/wall | host peak MiB |\n");
        fprintf(rep, "|---|---|---:|---:|---:|---:|---:|---:|---:|\n");
    }
    rc = run_config(&bo, rep);
    if (rep) {
        fprintf(rep, "\nWall time is the full sl_sr_reconstruct() call (extraction, upload, compute, download, encode).  Transfer is measured host staging copy time, not a modelled share.\n");
        fprintf(rep, "Vulkan rows are one physical device; a refused device is recorded as refused and the CPU path still runs.\n");
        fclose(rep);
    }
    fprintf(stdout, "\nTotal benchmark wall time: %.2f s\n", now_s() - t0);
    return rc;
}
