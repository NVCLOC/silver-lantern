/* sr_vk_test.c — numerical agreement and refusal tests for the optional
 * Vulkan SR backend.  [HOST] only; no camera claim.
 *
 * The test always compares against the CPU reference on identical inputs and
 * with identical tiling.  When no Vulkan device is available it still passes
 * the refusal check and reports that the portable CPU path produced the
 * image; pass --require-gpu on a machine where the GPU must be exercised.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sr.h"
#include "sr_eval.h"
#include "sr_vk.h"
#include "color.h"
#include "image.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

static double image_psnr(const sl_image *a, const sl_image *b) {
    size_t n, i;
    double se = 0.0;
    if (!a || !b || a->w != b->w || a->h != b->h) return -1.0;
    n = (size_t)a->w * (size_t)a->h * 3;
    for (i = 0; i < n; i++) {
        double d = (double)a->data[i] - (double)b->data[i];
        se += d * d;
    }
    if (se <= 0.0) return 999.0;
    return 10.0 * log10(255.0 * 255.0 / (se / (double)n));
}

static int max_abs_diff(const sl_image *a, const sl_image *b) {
    size_t n, i;
    int m = 0;
    if (!a || !b || a->w != b->w || a->h != b->h) return 999;
    n = (size_t)a->w * (size_t)a->h * 3;
    for (i = 0; i < n; i++) {
        int d = abs((int)a->data[i] - (int)b->data[i]);
        if (d > m) m = d;
    }
    return m;
}

static double mean_abs_diff(const sl_image *a, const sl_image *b) {
    size_t n, i;
    double s = 0.0;
    if (!a || !b || a->w != b->w || a->h != b->h) return 999.0;
    n = (size_t)a->w * (size_t)a->h * 3;
    for (i = 0; i < n; i++)
        s += fabs((double)a->data[i] - (double)b->data[i]);
    return s / (double)n;
}

static void fill_frames(sl_sr_frame *sf, sl_image **frames, uint8_t **confs,
                        sl_sr_transform *tr, int nfr, float noise) {
    int k;
    for (k = 0; k < nfr; k++) {
        sf[k].image = frames[k];
        sf[k].to_ref = tr[k];
        sf[k].confidence = confs[k];
        sf[k].gain = 1.0f;
        sf[k].noise_sigma = noise;
    }
}

int main(int argc, char **argv) {
    const int W = 160, H = 120, NFR = 5;
    const float NOISE = 0.004f;
    int require_gpu = 0, gpu_index = -1, i;
    sr_eval_ref *ref;
    sl_image *frames[8];
    uint8_t *confs[8];
    sl_sr_transform tr[8];
    sl_sr_frame sf[8];
    sl_sr_opts o;
    sl_sr_stats st_cpu, st_gpu, st_refuse, st_budget;
    sl_image *cpu, *gpu, *refused, *budget;
    int maxd, rc = 0;
    double psnr, mad;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--require-gpu") == 0) require_gpu = 1;
        else if (strcmp(argv[i], "--gpu") == 0 && i + 1 < argc)
            gpu_index = atoi(argv[++i]);
    }

    /* Capability probe: enumerate before any device is created. */
    {
        sr_vk_device devs[8];
        char why[192];
        int n = sr_vk_enumerate(devs, 8, why, sizeof(why));
        printf("  probe: %d device(s)%s%s\n", n,
               why[0] ? " reason=" : "", why);
        CHECK(n >= 0 || (n == -1 && why[0] != '\0'),
              "device enumeration returns a count or a reason");
        if (n > 0) {
            CHECK(devs[0].name[0] != '\0', "enumerated device has a name");
            CHECK(devs[0].device_type != NULL, "enumerated device has a type");
            if (!devs[0].supported)
                CHECK(devs[0].reason[0] != '\0', "unsupported device carries a reason");
            if (require_gpu && gpu_index >= 0 && gpu_index < n)
                CHECK(devs[gpu_index].supported, "requested device passes capability checks");
        }
    }

    memset(frames, 0, sizeof(frames));
    memset(confs, 0, sizeof(confs));
    sl_color_init();
    ref = sr_eval_scene_new(W, H, 424242u);
    if (!ref) return 2;
    if (sr_eval_capture(ref, SL_SR_2X, NFR, NOISE, 99u, frames, tr, confs) != 0) {
        sr_eval_scene_free(ref);
        return 2;
    }
    fill_frames(sf, frames, confs, tr, NFR, NOISE);

    sl_sr_defaults(&o);
    o.tile_w = 128;
    o.tile_h = 96;
    o.iterations = 2;
    o.lambda = 0.08f;
    o.backend = SL_SR_BACKEND_CPU;
    cpu = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &st_cpu);
    CHECK(cpu != NULL, "CPU reference reconstruction succeeds");

    o.backend = SL_SR_BACKEND_VULKAN;
    o.gpu_index = gpu_index;
    gpu = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &st_gpu);
    CHECK(gpu != NULL, "requested Vulkan reconstruction returns an image");
    printf("  backend=%s device=%s reason=%s\n", st_gpu.backend,
           st_gpu.device[0] ? st_gpu.device : "-",
           st_gpu.backend_reason[0] ? st_gpu.backend_reason : "-");
    if (require_gpu) {
        CHECK(strcmp(st_gpu.backend, "vulkan") == 0,
              "Vulkan backend was actually used (--require-gpu)");
    }
    if (strcmp(st_gpu.backend, "vulkan") == 0) {
        maxd = max_abs_diff(cpu, gpu);
        psnr = image_psnr(cpu, gpu);
        mad = mean_abs_diff(cpu, gpu);
        printf("  full: max|d|=%d mean|d|=%.4f psnr=%.2f dB\n", maxd, mad, psnr);
        CHECK(maxd <= 2, "full reconstruction agrees within 2 sRGB codes");
        CHECK(mad <= 0.25, "full reconstruction mean error <= 0.25 code");
        CHECK(psnr >= 40.0, "full reconstruction PSNR >= 40 dB");
        CHECK(st_gpu.device_peak_bytes > 0, "backend reports device memory");
        CHECK(st_gpu.transfer_bytes > 0, "backend reports transfer traffic");
        CHECK(st_gpu.wall_seconds >= 0.0, "backend reports wall time");

        /* Stage A in isolation: no back-projection, no regularisation. */
        o.iterations = 0;
        o.lambda = 0.0f;
        {
            sl_image *cpu_a, *gpu_a;
            sl_sr_stats sa, sb;
            o.backend = SL_SR_BACKEND_CPU;
            cpu_a = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &sa);
            o.backend = SL_SR_BACKEND_VULKAN;
            gpu_a = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &sb);
            CHECK(cpu_a && gpu_a, "stage-A-only reconstructions succeed");
            if (cpu_a && gpu_a) {
                maxd = max_abs_diff(cpu_a, gpu_a);
                printf("  stage A only: max|d|=%d\n", maxd);
                CHECK(maxd <= 2, "stage A agrees within 2 sRGB codes");
            }
            sl_image_free(cpu_a);
            sl_image_free(gpu_a);
        }

        /* Back-projection and regularisation with a confidence mask. */
        {
            sl_image *cpu_b, *gpu_b;
            sl_sr_stats sa, sb;
            int xx, yy;
            size_t frame2_bytes = (size_t)frames[2]->w * frames[2]->h * 3;
            uint8_t *saved = (uint8_t *)malloc(frame2_bytes);
            if (saved) memcpy(saved, frames[2]->data, frame2_bytes);
            for (yy = frames[2]->h / 4; yy < frames[2]->h * 3 / 4; yy++) {
                for (xx = frames[2]->w / 4; xx < frames[2]->w * 3 / 4; xx++) {
                    size_t p = ((size_t)yy * frames[2]->w + (size_t)xx) * 3;
                    frames[2]->data[p + 0] = 250;
                    frames[2]->data[p + 1] = 20;
                    frames[2]->data[p + 2] = 20;
                    confs[2][(size_t)yy * frames[2]->w + (size_t)xx] = 0;
                }
            }
            o.iterations = 2;
            o.lambda = 0.08f;
            o.backend = SL_SR_BACKEND_CPU;
            cpu_b = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &sa);
            o.backend = SL_SR_BACKEND_VULKAN;
            gpu_b = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &sb);
            CHECK(cpu_b && gpu_b, "masked reconstructions succeed");
            if (cpu_b && gpu_b) {
                maxd = max_abs_diff(cpu_b, gpu_b);
                printf("  masked: max|d|=%d\n", maxd);
                CHECK(maxd <= 2, "confidence-masked reconstruction agrees");
            }
            sl_image_free(cpu_b);
            sl_image_free(gpu_b);
            for (yy = frames[2]->h / 4; yy < frames[2]->h * 3 / 4; yy++)
                for (xx = frames[2]->w / 4; xx < frames[2]->w * 3 / 4; xx++)
                    confs[2][(size_t)yy * frames[2]->w + (size_t)xx] = 255;
            if (saved) {
                memcpy(frames[2]->data, saved, frame2_bytes);
                free(saved);
            }
        }
    } else {
        printf("  Vulkan refused; CPU fallback is the measured path here\n");
        maxd = max_abs_diff(cpu, gpu);
        CHECK(maxd == 0, "refused backend returns the CPU result unchanged");
        CHECK(st_gpu.backend_reason[0] != '\0', "refusal carries a reason");
    }

    /* Negative control: a device that cannot exist must be refused, and the
     * CPU result must still be produced. */
    o.backend = SL_SR_BACKEND_VULKAN;
    o.gpu_index = 9999;
    refused = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &st_refuse);
    CHECK(refused != NULL, "impossible device still yields a CPU image");
    CHECK(strcmp(st_refuse.backend, "cpu") == 0,
          "impossible device selects the CPU backend");
    CHECK(st_refuse.backend_reason[0] != '\0',
          "impossible device refusal carries a reason");
    if (refused && cpu) CHECK(max_abs_diff(cpu, refused) == 0,
                              "refused run matches the CPU reference");

    /* Resource budget: an allocation cap below the tile requirement must be
     * refused with an actionable reason, not a crash or a partial image. */
    {
        int gpu_was_used = strcmp(st_gpu.backend, "vulkan") == 0;
        o.vram_budget = 64u << 10;
        o.backend = SL_SR_BACKEND_VULKAN;
        o.gpu_index = -1;
        budget = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &st_budget);
        CHECK(budget != NULL, "over-budget GPU run still yields a CPU image");
        CHECK(strcmp(st_budget.backend, "cpu") == 0,
              "over-budget GPU run selects the CPU backend");
        CHECK(st_budget.backend_reason[0] != '\0',
              "over-budget refusal carries a reason");
        if (gpu_was_used)
            CHECK(strstr(st_budget.backend_reason, "budget") != NULL ||
                      strstr(st_budget.backend_reason, "memory") != NULL,
                  "over-budget refusal names the memory limit");
        if (budget && cpu) CHECK(max_abs_diff(cpu, budget) == 0,
                                 "over-budget run matches the CPU reference");
        sl_image_free(budget);
        /* vram_budget 0 must restore the default on the next run by itself */
        o.vram_budget = 0;
        budget = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &st_budget);
        if (gpu_was_used)
            CHECK(strcmp(st_budget.backend, "vulkan") == 0,
                  "vram_budget 0 restores the default budget");
        sl_image_free(budget);
        /* a tile frame 0 does not cover runs on the CPU and says so */
        if (gpu_was_used) {
            sl_sr_frame moved[NFR];
            memcpy(moved, sf, sizeof moved);
            moved[0].to_ref.tx += 100000.0;
            budget = sl_sr_reconstruct_image(moved, NFR, SL_SR_2X, &o, &st_budget);
            CHECK(strstr(st_budget.backend_reason, "frame 0") != NULL,
                  "CPU fallback for uncovered frame 0 is recorded");
            sl_image_free(budget);
        }
        /* a CPU run after a GPU run reports no device */
        o.backend = SL_SR_BACKEND_CPU;
        budget = sl_sr_reconstruct_image(sf, NFR, SL_SR_2X, &o, &st_budget);
        CHECK(st_budget.device[0] == '\0' && st_budget.device_heap_bytes == 0,
              "CPU run reports no GPU device metadata");
        sl_image_free(budget);
    }

    printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    rc = g_fail ? 1 : 0;
    sl_image_free(cpu);
    sl_image_free(gpu);
    sl_image_free(refused);
    for (i = 0; i < NFR; i++) {
        sl_image_free(frames[i]);
        free(confs[i]);
    }
    sr_eval_scene_free(ref);
    return rc;
}
