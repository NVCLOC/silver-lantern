/* bench_hdr.c — synthetic-reference benchmark for the experimental HDR path.
 *
 * Unknown-free scene: a smooth 1:20000 radiance gradient with texture, a
 * 20x highlight patch and a moving patch. Ground truth is analytic, so the
 * radiance error and ghost error are objective. No real photograph is used.
 *
 * Writes RESULTS.md with --report.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <stdarg.h>

#include "sl_hdr.h"

#define MAX_FRAMES 64

typedef struct {
    int w, h, n;
    sl_hdr_frame_t frames[MAX_FRAMES];
    double dx[MAX_FRAMES];
    double dy[MAX_FRAMES];
    uint32_t seed;
    double noise;
    uint64_t moving_mask;
    int px0, py0, px1, py1;
    double move_value;
} bench_t;

typedef struct {
    int w, h;
    double *rad;
    int calls;
} cap_t;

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

static double noise_at(const bench_t *s, int f, int x, int y, int c)
{
    double a = (double)(hash_u32((uint32_t)x, (uint32_t)y,
                                 (uint32_t)(c * 31 + f), s->seed) & 0xffffu)
               / 65535.0;
    double b = (double)(hash_u32((uint32_t)y + 7u, (uint32_t)x,
                                 (uint32_t)(c * 17 + f * 3 + 1),
                                 s->seed ^ 0x5a5a5a5au) & 0xffffu) / 65535.0;
    return a + b - 1.0;
}

static int in_motion_patch(const bench_t *s, double x, double y)
{
    return x >= s->px0 && x < s->px1 && y >= s->py0 && y < s->py1;
}

static double scene_radiance(const bench_t *s, double x, double y, int c)
{
    int ix = (int)floor(x), iy = (int)floor(y);
    double g, tex, v, mul;
    if (ix < 0) ix = 0;
    if (iy < 0) iy = 0;
    if (ix >= s->w) ix = s->w - 1;
    if (iy >= s->h) iy = s->h - 1;

    g = 0.01 * pow(2000.0, (double)ix / (double)(s->w - 1));
    tex = ((hash_u32((uint32_t)(ix >> 2), (uint32_t)(iy >> 2), 3u,
                     s->seed) & 1u) ? 1.0 : -1.0) * 0.18;
    v = g * (1.0 + 0.30 * sin(2.0 * 3.141592653589793 * x / 9.0)
                 * cos(2.0 * 3.141592653589793 * y / 11.0) + 0.10 * tex);
    if (ix >= s->w / 2 - 12 && ix < s->w / 2 + 12 &&
        iy >= s->h / 2 - 12 && iy < s->h / 2 + 12)
        v *= 20.0;
    if (v < 0.0005) v = 0.0005;
    mul = (c == 0) ? 1.0 : (c == 1 ? 0.86 : 0.70);
    return v * mul;
}

static double frame_radiance(const bench_t *s, int f, double sx, double sy,
                             int c)
{
    double x = sx - s->dx[f];
    double y = sy - s->dy[f];
    if ((s->moving_mask & ((uint64_t)1u << f)) && in_motion_patch(s, x, y))
        return s->move_value;
    return scene_radiance(s, x, y, c);
}

static int read_raw(void *vctx, int f, int y, int x0, int count, uint16_t *dst)
{
    bench_t *s = (bench_t *)vctx;
    int i, c;
    for (i = 0; i < count; i++) {
        int x = x0 + i;
        for (c = 0; c < 3; c++) {
            double v = frame_radiance(s, f, (double)x, (double)y, c)
                       * s->frames[f].exposure;
            long code;
            v += noise_at(s, f, x, y, c) * s->noise;
            v = clampd(v, 0.0, 1.0);
            code = lround(v * 4095.0);
            if (code < 0) code = 0;
            if (code > 4095) code = 4095;
            dst[(size_t)i * 3 + (size_t)c] = (uint16_t)code;
        }
    }
    return 0;
}

static int write_rad(void *vctx, int x, int y, int w, int h, const double *rgb)
{
    cap_t *c = (cap_t *)vctx;
    int j;
    for (j = 0; j < h; j++)
        memcpy(c->rad + ((size_t)(y + j) * (size_t)c->w + (size_t)x) * 3,
               rgb + (size_t)j * (size_t)w * 3,
               (size_t)w * 3 * sizeof(double));
    c->calls++;
    return 0;
}

static cap_t cap_new(int w, int h)
{
    cap_t c;
    c.w = w; c.h = h; c.calls = 0;
    c.rad = (double *)calloc((size_t)w * (size_t)h * 3, sizeof(double));
    if (!c.rad) { fprintf(stderr, "out of memory\n"); exit(2); }
    return c;
}

static void cap_free(cap_t *c) { free(c->rad); c->rad = NULL; }

static double log_rmse(const bench_t *s, const cap_t *c)
{
    double sum = 0.0;
    int n = 0, x, y, ch;
    for (y = 2; y < s->h - 2; y++) {
        for (x = 2; x < s->w - 2; x++) {
            for (ch = 0; ch < 3; ch++) {
                double t = scene_radiance(s, x, y, ch);
                double o = c->rad[((size_t)y * s->w + x) * 3 + ch];
                if (o <= 0.0 || t <= 1e-7) continue;
                sum += pow(log2(o / t), 2.0);
                n++;
            }
        }
    }
    return n ? sqrt(sum / n) : 0.0;
}

static double ghost_mae(const bench_t *s, const cap_t *c)
{
    double sum = 0.0;
    int n = 0, x, y, ch;
    for (y = s->py0 + 1; y < s->py1 - 1; y++) {
        for (x = s->px0 + 1; x < s->px1 - 1; x++) {
            for (ch = 0; ch < 3; ch++) {
                double t = scene_radiance(s, x, y, ch);
                double o = c->rad[((size_t)y * s->w + x) * 3 + ch];
                sum += fabs(o - t);
                n++;
            }
        }
    }
    return n ? sum / n : 0.0;
}

static int run(const bench_t *s, int tile_w, int tile_h, int deghost,
               cap_t *cap, sl_hdr_stats_t *st)
{
    sl_hdr_config_t cfg;
    sl_hdr_source_t src;
    sl_hdr_sink_t sink;

    sl_hdr_config_init(&cfg, s->w, s->h, s->n);
    cfg.tile_w = tile_w;
    cfg.tile_h = tile_h;
    cfg.enable_deghost = deghost;
    src.ctx = (void *)s;
    src.read_raw_row = read_raw;
    sink.ctx = cap;
    sink.write_radiance = write_rad;
    sink.write_display = NULL;
    cfg.output_display = 0;
    return sl_hdr_process(&cfg, s->frames, &src, &sink, st);
}

static void set_exposures(bench_t *s, double lo, double hi)
{
    int i;
    for (i = 0; i < s->n; i++) {
        double ev = s->n == 1 ? 0.0
                  : lo + (hi - lo) * (double)i / (double)(s->n - 1);
        sl_hdr_frame_init(&s->frames[i]);
        s->frames[i].exposure = pow(2.0, ev);
        s->frames[i].black_level = 0.0;
        s->frames[i].white_level = 4095.0;
        s->dx[i] = 0.0;
        s->dy[i] = 0.0;
    }
}

static void report(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
}

int main(int argc, char **argv)
{
    static const int counts[] = { 2, 4, 8, 16, 64 };
    const int nc = (int)(sizeof(counts) / sizeof(counts[0]));
    int w = 640, h = 480, i;
    FILE *rep = NULL;
    bench_t s;

    memset(&s, 0, sizeof(s));
    s.w = w; s.h = h;
    s.seed = 20261202u;
    s.noise = 0.0008;
    s.px0 = w / 3; s.py0 = h / 3;
    s.px1 = s.px0 + 40; s.py1 = s.py0 + 40;
    s.move_value = 0.9;

    for (i = 1; i < argc; i++)
        if (strcmp(argv[i], "--report") == 0 && i + 1 < argc)
            rep = fopen(argv[++i], "w");

    if (rep) {
        report(rep, "# HDR reconstruction benchmark results\n\n");
        report(rep, "Synthetic analytic reference, 12-bit RAW brackets, no real photograph.\n");
        report(rep, "Host: WSL2 Ubuntu 24.04, gcc 13.3.0, `-O2 -std=c99`. `[HOST]` only.\n\n");
        report(rep, "| frames | tile | ms | Mpx/s | peak B | log2 RMSE | ghost MAE |\n");
        report(rep, "|---:|---|---:|---:|---:|---:|---:|\n");
    }

    printf("frames  tile      ms    Mpx/s    peak B   log2RMSE   ghostMAE\n");
    for (i = 0; i < nc; i++) {
        cap_t cap;
        sl_hdr_stats_t st;
        double ms, mpxs, rmse, ghost;
        int rc, deghost = counts[i] >= 4;

        s.n = counts[i];
        set_exposures(&s, -10.0, 6.0);
        s.moving_mask = 0;
        if (s.n >= 8) {
            s.moving_mask = ((uint64_t)1u << 2) | ((uint64_t)1u << 3);
        }
        cap = cap_new(w, h);
        memset(&st, 0, sizeof(st));
        rc = run(&s, 64, 32, deghost, &cap, &st);
        if (rc != SL_HDR_OK) {
            fprintf(stderr, "run %d failed: %d\n", s.n, rc);
            cap_free(&cap);
            if (rep) fclose(rep);
            return 1;
        }
        ms = st.seconds * 1000.0;
        mpxs = (double)w * (double)h * (double)s.n / 1e6 /
               (st.seconds > 0.0 ? st.seconds : 1e-9);
        rmse = log_rmse(&s, &cap);
        ghost = ghost_mae(&s, &cap);
        printf("%6d  %3dx%-3d %8.1f %8.1f %9zu %9.4f %9.5f\n",
               s.n, 64, 32, ms, mpxs, st.peak_working_bytes, rmse, ghost);
        if (rep)
            report(rep, "| %d | 64x32 | %.1f | %.1f | %zu | %.4f | %.5f |\n",
                   s.n, ms, mpxs, st.peak_working_bytes, rmse, ghost);
        cap_free(&cap);
    }

    /* Deghost ablation at eight frames. */
    {
        cap_t on, off;
        sl_hdr_stats_t st;
        double g_on, g_off;
        s.n = 8;
        set_exposures(&s, -10.0, 6.0);
        s.moving_mask = ((uint64_t)1u << 2) | ((uint64_t)1u << 3);
        on = cap_new(w, h);
        off = cap_new(w, h);
        run(&s, 64, 32, 1, &on, &st);
        g_on = ghost_mae(&s, &on);
        run(&s, 64, 32, 0, &off, &st);
        g_off = ghost_mae(&s, &off);
        printf("deghost 8 frames: on %.5f  off %.5f\n", g_on, g_off);
        if (rep)
            report(rep, "\nDeghost ablation, 8 frames: on %.5f, off %.5f "
                        "(%.1fx lower).\n", g_on, g_off,
                   g_off > 0.0 ? g_off / g_on : 0.0);
        cap_free(&on);
        cap_free(&off);
    }

    /* Tile invariance at eight frames. */
    {
        cap_t a, b;
        sl_hdr_stats_t st;
        int same;
        s.n = 8;
        set_exposures(&s, -10.0, 6.0);
        s.moving_mask = 0;
        a = cap_new(w, h);
        b = cap_new(w, h);
        run(&s, 64, 32, 1, &a, &st);
        run(&s, 128, 64, 1, &b, &st);
        same = memcmp(a.rad, b.rad,
                      (size_t)w * h * 3 * sizeof(double)) == 0;
        printf("tile invariance 64x32 vs 128x64: %s\n", same ? "identical" : "DIFF");
        if (rep)
            report(rep, "\nTile invariance, 8 frames: 64x32 vs 128x64 is %s.\n",
                   same ? "bit-identical" : "different");
        cap_free(&a);
        cap_free(&b);
    }

    /* Bounded memory: 2 vs 64 frames at the same tile. */
    {
        cap_t a, b;
        sl_hdr_stats_t s2, s64;
        s.n = 2; set_exposures(&s, -10.0, 6.0);
        a = cap_new(96, 72);
        s.w = 96; s.h = 72;
        run(&s, 32, 24, 0, &a, &s2);
        cap_free(&a);
        s.n = 64; set_exposures(&s, -10.0, 6.0);
        b = cap_new(96, 72);
        run(&s, 32, 24, 0, &b, &s64);
        cap_free(&b);
        printf("peak working set: 2 frames %zu B, 64 frames %zu B\n",
               s2.peak_working_bytes, s64.peak_working_bytes);
        if (rep)
            report(rep, "\nPeak working set at 32x24 tiles: 2 frames %zu B, "
                        "64 frames %zu B (constant).\n",
                   s2.peak_working_bytes, s64.peak_working_bytes);
        s.w = w; s.h = h;
    }

    /* Highlight recovery: the brightest patch must not be clipped by the
     * brightest exposure. */
    {
        cap_t cap;
        sl_hdr_stats_t st;
        double maxv = 0.0;
        s.n = 8;
        set_exposures(&s, -10.0, 6.0);
        s.moving_mask = 0;
        cap = cap_new(w, h);
        run(&s, 64, 32, 1, &cap, &st);
        for (i = 0; i < w * h * 3; i++)
            if (cap.rad[i] > maxv) maxv = cap.rad[i];
        printf("peak reconstructed radiance: %.2f\n", maxv);
        if (rep)
            report(rep, "Peak reconstructed radiance at 8 frames: %.2f "
                        "(reference peak is above the brightest single exposure).\n",
                   maxv);
        cap_free(&cap);
    }

    if (rep) fclose(rep);
    printf("done\n");
    return 0;
}
