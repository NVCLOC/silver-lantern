#define _POSIX_C_SOURCE 200809L
/* bench_multiframe.c — throughput/memory/quality benchmark [HOST].
 *
 * Streams synthetic, shifted, noisy exposures from a random-access row source
 * (no full frames are stored), merges them with the experimental module in both
 * robust and plain-average modes, and reports objective noise, detail and
 * ghosting metrics plus working-set and wall-clock cost.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "sl_multiframe.h"
#include "sl_multiframe_metrics.h"

#define NOISE_AMP 0.02

typedef struct {
    int w, h, n;
    const int *dx;
    const int *dy;
    uint32_t seed;
} bench_t;

typedef struct {
    int w, h;
    fx_t *out;
} capture_t;

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static long rss_kb(void)
{
    FILE *f = fopen("/proc/self/statm", "r");
    long pages = 0;
    if (f) {
        if (fscanf(f, "%*s %ld", &pages) != 1) pages = 0;
        fclose(f);
    }
    return pages * 4; /* 4 KiB pages */
}

static fx_t D2FX(double v)
{
    return (fx_t)(v * 65536.0 + 0.5);
}

static uint32_t hash_u32(uint32_t a, uint32_t b, uint32_t c, uint32_t seed)
{
    uint32_t h = seed + 0x9e3779b9u;
    h ^= a + 0x85ebca6bu + (h << 6) + (h >> 2);
    h ^= b + 0xc2b2ae35u + (h << 6) + (h >> 2);
    h ^= c + 0x27d4eb2fu + (h << 6) + (h >> 2);
    h ^= h >> 16; h *= 0x7feb352du;
    h ^= h >> 15; h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static double truth_at(int x, int y, int w, int h)
{
    double v = 0.03 + 0.42 * (double)x / (double)(w - 1) +
               0.08 * (double)y / (double)(h - 1);
    uint32_t hb = hash_u32((uint32_t)(x >> 2), (uint32_t)(y >> 2), 11u, 99u);
    uint32_t hf = hash_u32((uint32_t)x, (uint32_t)y, 17u, 123u);
    v += (hb & 1u) ? 0.06 : -0.06;
    v += (hf & 1u) ? 0.025 : -0.025;
    if (x >= w * 3 / 4 && x < w * 3 / 4 + w / 16 &&
        y >= h / 5 && y < h / 5 + h / 8)
        v = 0.98;
    return clampd(v, 0.0, 1.0);
}

static int object_frame(int f, int n)
{
    return n >= 8 && (f % 8) == 0;
}

static int object_x(int f, int w) { return 20 + (f * 37) % (w - 50); }
static int object_y(int f, int h) { return 20 + (f * 53) % (h - 50); }

static int object_at(const bench_t *b, int f, int rx, int ry)
{
    int ox, oy;
    if (!object_frame(f, b->n)) return 0;
    ox = object_x(f, b->w);
    oy = object_y(f, b->h);
    return rx >= ox && rx < ox + 12 && ry >= oy && ry < oy + 12;
}

static int is_hot(int x, int y)
{
    return (x == 211 && y == 131) || (x == 97 && y == 307) ||
           (x == 401 && y == 61);
}

static int bench_read(void *vctx, int f, int y, int x0, int count, fx_t *dst)
{
    bench_t *b = (bench_t *)vctx;
    int i, c;
    for (i = 0; i < count; i++) {
        int x = x0 + i;
        int rx = x - b->dx[f];
        int ry = y - b->dy[f];
        double v = object_at(b, f, rx, ry) ? 0.9 : truth_at(rx, ry, b->w, b->h);
        for (c = 0; c < 3; c++) {
            double vv = v;
            uint32_t hv = hash_u32((uint32_t)f, (uint32_t)x,
                                   (uint32_t)(y * 3 + c), b->seed);
            int nz = (int)(hv & 0xffffu) - 32768;
            vv += ((double)nz / 32768.0) * NOISE_AMP;
            if (is_hot(x, y)) vv = 1.0;
            dst[i * 3 + c] = D2FX(clampd(vv, 0.0, 1.0));
        }
    }
    return 0;
}

static int capture_row(void *ctx, int y, int x0, int count, const fx_t *src)
{
    capture_t *c = (capture_t *)ctx;
    memcpy(c->out + ((size_t)y * (size_t)c->w + (size_t)x0) * 3,
           src, (size_t)count * 3 * sizeof(fx_t));
    return 0;
}

static int run_capture(const sl_mf_config_t *cfg, const sl_mf_frame_t *frames,
                       bench_t *b, fx_t **out, double *ms, long *rss_delta)
{
    capture_t cap;
    sl_mf_source_t src;
    sl_mf_sink_t sink;
    long before;
    double t0, t1;
    int rc;

    cap.w = cfg->width;
    cap.h = cfg->height;
    cap.out = (fx_t *)malloc((size_t)cfg->width * (size_t)cfg->height * 3 *
                             sizeof(fx_t));
    if (!cap.out) return -99;
    src.ctx = b;
    src.read_row = bench_read;
    sink.ctx = &cap;
    sink.write_row = capture_row;

    before = rss_kb();
    t0 = now_ms();
    rc = sl_mf_process(cfg, frames, &src, &sink);
    t1 = now_ms();
    *ms = t1 - t0;
    *rss_delta = rss_kb() - before;
    if (rc == SL_MF_OK) *out = cap.out;
    else free(cap.out);
    return rc;
}

static void build_masks(const bench_t *b, const fx_t *truth,
                        uint8_t *noise, uint8_t *ghost)
{
    int x, y, f;
    memset(noise, 0, (size_t)b->w * b->h);
    memset(ghost, 0, (size_t)b->w * b->h);

    for (f = 0; f < b->n; f++) {
        int ox, oy;
        if (!object_frame(f, b->n)) continue;
        ox = object_x(f, b->w);
        oy = object_y(f, b->h);
        for (y = oy - 1; y <= oy + 12; y++) {
            for (x = ox - 1; x <= ox + 12; x++) {
                if (x >= 0 && x < b->w && y >= 0 && y < b->h)
                    ghost[y * b->w + x] = 1;
            }
        }
    }

    for (y = 4; y < b->h - 4; y++) {
        for (x = 4; x < b->w - 4; x++) {
            double t = (double)truth[((size_t)y * b->w + x) * 3] / 65536.0;
            if (!ghost[y * b->w + x] && t < 0.9)
                noise[y * b->w + x] = 1;
        }
    }
}

static int bench_size(int w, int h, int n, int print_header)
{
    sl_mf_frame_t *frames;
    sl_mf_config_t cfg;
    bench_t b;
    fx_t *truth = NULL, *out = NULL;
    uint8_t *noise_mask = NULL, *ghost_mask = NULL;
    sl_mf_metrics_t m_avg, m_rob;
    double t_avg = 0.0, t_rob = 0.0;
    long rss_avg = 0, rss_rob = 0;
    int *dx = NULL, *dy = NULL, f, rc, fails = 0;
    size_t ws;
    int camera_th;

    frames = (sl_mf_frame_t *)malloc((size_t)n * sizeof(sl_mf_frame_t));
    dx = (int *)malloc((size_t)n * sizeof(int));
    dy = (int *)malloc((size_t)n * sizeof(int));
    truth = (fx_t *)malloc((size_t)w * (size_t)h * 3 * sizeof(fx_t));
    noise_mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    ghost_mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!frames || !dx || !dy || !truth || !noise_mask || !ghost_mask) {
        fails++;
        goto done;
    }

    b.w = w; b.h = h; b.n = n; b.seed = 424242u;
    for (f = 0; f < n; f++) {
        sl_mf_frame_init(&frames[f]);
        dx[f] = (f % 3) - 1;
        dy[f] = ((f / 3) % 3) - 1;
        frames[f].dx = fx_from_int(dx[f]);
        frames[f].dy = fx_from_int(dy[f]);
    }
    b.dx = dx;
    b.dy = dy;

    for (f = 0; f < w * h; f++) {
        int x = f % w, y = f / w;
        double v = truth_at(x, y, w, h);
        truth[(size_t)f * 3 + 0] = D2FX(v);
        truth[(size_t)f * 3 + 1] = D2FX(v);
        truth[(size_t)f * 3 + 2] = D2FX(v);
    }
    build_masks(&b, truth, noise_mask, ghost_mask);

    sl_mf_config_init(&cfg, w, h, n);
    cfg.tile_height = 64;
    cfg.noise_sigma = D2FX(NOISE_AMP / sqrt(3.0));
    cfg.hot_threshold = D2FX(0.25);
    cfg.highlight_start = D2FX(0.85);
    ws = sl_mf_working_set_bytes(w, cfg.tile_height);
    camera_th = sl_mf_tile_height_for_ram(3504, 8u * 1024u * 1024u);

    if (print_header) {
        printf("\n[HOST] synthetic shifted/noisy stack, %dx%d, uniform noise +-%.2f, "
               "3 fixed hot pixels, one moving object every 8th frame\n", w, h,
               NOISE_AMP);
        printf("| frames | mode   | ms    | Mpx/s | noise RMSE | detail r | ghost MAE | "
               "working set |\n");
        printf("|-------:|:-------|------:|------:|-----------:|---------:|----------:|"
               "------------:|\n");
    }

    cfg.mode = SL_MF_MODE_AVERAGE;
    rc = run_capture(&cfg, frames, &b, &out, &t_avg, &rss_avg);
    if (rc != SL_MF_OK) { fails++; goto done; }
    sl_mf_metrics_eval(out, truth, w, h, noise_mask, ghost_mask, &m_avg);
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_ROBUST;
    rc = run_capture(&cfg, frames, &b, &out, &t_rob, &rss_rob);
    if (rc != SL_MF_OK) { fails++; goto done; }
    sl_mf_metrics_eval(out, truth, w, h, noise_mask, ghost_mask, &m_rob);
    free(out); out = NULL;

    printf("| %6d | avg    | %5.1f | %5.1f | %10.5f | %8.3f | %9.5f | %10lu B |\n",
           n, t_avg, (double)w * h * n / t_avg / 1000.0, m_avg.noise_rmse,
           m_avg.detail_corr, m_avg.ghost_mae, (unsigned long)ws);
    printf("| %6d | robust | %5.1f | %5.1f | %10.5f | %8.3f | %9.5f | %10lu B |\n",
           n, t_rob, (double)w * h * n / t_rob / 1000.0, m_rob.noise_rmse,
           m_rob.detail_corr, m_rob.ghost_mae, (unsigned long)ws);

    if (n >= 8 && m_avg.ghost_mae > 0.005) {
        if (!(m_rob.ghost_mae < m_avg.ghost_mae)) {
            printf("  QUALITY FAIL: robust ghost %.5f >= average %.5f\n",
                   m_rob.ghost_mae, m_avg.ghost_mae);
            fails++;
        }
    }
    if (m_rob.noise_rmse > m_avg.noise_rmse * 2.0 + 1e-6) {
        printf("  QUALITY FAIL: robust noise %.5f > 2x average %.5f\n",
               m_rob.noise_rmse, m_avg.noise_rmse);
        fails++;
    }
    if (m_rob.detail_corr + 0.2 < m_avg.detail_corr) {
        printf("  QUALITY FAIL: robust detail %.3f lost vs average %.3f\n",
               m_rob.detail_corr, m_avg.detail_corr);
        fails++;
    }
    if (ws >= (size_t)n * (size_t)w * (size_t)h * 12u) {
        printf("  MEMORY FAIL: working set is not sub-linear in frames\n");
        fails++;
    }
    if (n == 8) {
        printf("  8-frame RSS delta: average %ld KiB, robust %ld KiB; "
               "camera tile for 3504x2336 @8 MiB = %d rows\n",
               rss_avg, rss_rob, camera_th);
    }

done:
    free(frames);
    free(dx);
    free(dy);
    free(truth);
    free(noise_mask);
    free(ghost_mask);
    free(out);
    return fails;
}

int main(void)
{
    static const int counts[] = { 2, 4, 8, 16, 64 };
    int i, fails = 0;
    size_t naive64;

    printf("Silver Lantern multiframe benchmark [HOST]\n");
    printf("policy: camera max %d exposures, desktop max %d exposures\n",
           sl_mf_max_frames(SL_MF_POLICY_CAMERA),
           sl_mf_max_frames(SL_MF_POLICY_DESKTOP));

    for (i = 0; i < (int)(sizeof(counts) / sizeof(counts[0])); i++)
        fails += bench_size(640, 480, counts[i], i == 0);

    printf("\n[HOST] desktop-size check, 1280x720, 8 exposures\n");
    fails += bench_size(1280, 720, 8, 0);

    naive64 = (size_t)64 * 3504u * 2336u * 12u;
    printf("\nmemory model: 64-frame 3504x2336 resident stack = %.0f MiB; "
           "module working set at tile 16 = %.1f MiB (ratio %.1fx)\n",
           (double)naive64 / (1024.0 * 1024.0),
           (double)sl_mf_working_set_bytes(3504, 16) / (1024.0 * 1024.0),
           (double)naive64 / (double)sl_mf_working_set_bytes(3504, 16));

    printf("\n== benchmark %s ==\n", fails ? "FAILED" : "PASSED");
    return fails ? 1 : 0;
}
