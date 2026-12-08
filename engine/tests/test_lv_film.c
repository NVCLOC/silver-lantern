/* Live View film simulation (src/lv_film.c) against the real film pipeline.
 *
 * Each stock's sRGB8 render (sRGB -> linear -> sl_film_pixel -> sRGB, the per-pixel stage of
 * the JPEG develop) is the reference. The fitted YUV 4:2:2 table must reproduce it on pixel
 * pairs that share chroma, far closer than leaving the frame untouched. Negative controls:
 * the wrong byte layout, another stock's table and the identity table must all miss.
 * Run from engine/: ./tests/test_lv_film. GPLv2. Part of Silver Lantern. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/lv_film.h"
#include "../src/film.h"
#include "../src/color.h"
#include "../src/profile_io.h"

static int g_fail, g_pass;
#define CHECK(c, msg) do { if (c) g_pass++; else { g_fail++; printf("  FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)

static const char *const STOCKS[] = {
    "portra400", "ektar100", "gold200", "trix400", "velvia50", "cinestill800t", "portra160",
    "provia100f", "superia400", "ultramax400", "hp5plus", "delta3200", "tmax3200",
};
#define NSTOCK (int)(sizeof STOCKS / sizeof STOCKS[0])

typedef struct { sl_profile_t p; sl_film_t f; } look_t;

static void render_film(void *ctx, const uint8_t *in, uint8_t *out, unsigned n) {
    const look_t *l = ctx;
    for (unsigned i = 0; i < n; ++i) {
        fx_t r = sl_srgb8_to_linear(in[i * 3]), g = sl_srgb8_to_linear(in[i * 3 + 1]),
             b = sl_srgb8_to_linear(in[i * 3 + 2]);
        sl_film_pixel(&l->f, &r, &g, &b);
        out[i * 3] = sl_linear_to_srgb8(r);
        out[i * 3 + 1] = sl_linear_to_srgb8(g);
        out[i * 3 + 2] = sl_linear_to_srgb8(b);
    }
}

static void render_identity(void *ctx, const uint8_t *in, uint8_t *out, unsigned n) {
    (void)ctx;
    memcpy(out, in, n * 3u);
}

/* Test frame: pixel pairs with one in-gamut chroma and two lumas 0..12 codes apart, the
 * smoothness a downscaled sensor image has. */
#define PAIRS 40000
static uint8_t g_frame[PAIRS * 4], g_work[PAIRS * 4];
static uint8_t g_rgb[PAIRS * 2 * 3];  /* each pixel's exact sRGB */

static uint32_t rng = 12345u;
static unsigned rnd(unsigned n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }

static void make_frame(void) {
    unsigned i = 0;
    while (i < PAIRS) {
        int y0 = (int)rnd(256), y1 = y0 + (int)rnd(25) - 12, u = 128 + (int)rnd(161) - 80,
            v = 128 + (int)rnd(161) - 80;
        if (y1 < 0 || y1 > 255) continue;
        int a[3], b[3], ok = 1;
        sl_lvf_yuv_to_rgb(y0, u, v, SL_LVF_FULL_RANGE, a);
        sl_lvf_yuv_to_rgb(y1, u, v, SL_LVF_FULL_RANGE, b);
        for (int k = 0; k < 3; ++k) ok &= a[k] >= 0 && a[k] <= 255 && b[k] >= 0 && b[k] <= 255;
        if (!ok) continue;
        uint8_t *f = g_frame + i * 4u;
        f[0] = (uint8_t)y0; f[1] = (uint8_t)u; f[2] = (uint8_t)y1; f[3] = (uint8_t)v;
        for (int k = 0; k < 3; ++k) { g_rgb[i * 6u + k] = (uint8_t)a[k]; g_rgb[i * 6u + 3 + k] = (uint8_t)b[k]; }
        ++i;
    }
}

/* Mean and 99th-percentile per-channel sRGB error of frame (YUYV) against the reference
 * render of g_rgb. The reference pair is subsampled to 4:2:2 the same way (mean chroma),
 * so only the transform is measured, not chroma subsampling. */
typedef struct { double mean; int p99; } err_t;
static err_t measure(const uint8_t *frame, const uint8_t *ref) {
    static unsigned hist[256];
    memset(hist, 0, sizeof hist);
    double sum = 0;
    unsigned n = 0;
    for (unsigned i = 0; i < PAIRS; ++i) {
        int ya[3], yb[3];
        sl_lvf_rgb_to_yuv(ref + i * 6u, SL_LVF_FULL_RANGE, ya);
        sl_lvf_rgb_to_yuv(ref + i * 6u + 3u, SL_LVF_FULL_RANGE, yb);
        int ru = (ya[1] + yb[1] + 1) >> 1, rv = (ya[2] + yb[2] + 1) >> 1;
        const uint8_t *f = frame + i * 4u;
        for (int px = 0; px < 2; ++px) {
            int e[3], g[3];
            sl_lvf_yuv_to_rgb(px ? yb[0] : ya[0], ru, rv, SL_LVF_FULL_RANGE, e);
            sl_lvf_yuv_to_rgb(f[px * 2], f[1], f[3], SL_LVF_FULL_RANGE, g);
            for (int k = 0; k < 3; ++k) {
                int a = e[k] < 0 ? 0 : e[k] > 255 ? 255 : e[k], b = g[k] < 0 ? 0 : g[k] > 255 ? 255 : g[k];
                int d = a > b ? a - b : b - a;
                sum += d;
                hist[d]++;
                n++;
            }
        }
    }
    err_t r = {sum / n, 255};
    unsigned run = 0;
    for (int d = 0; d < 256; ++d) { run += hist[d]; if (run >= n - n / 100u) { r.p99 = d; break; } }
    return r;
}

static uint8_t g_ref[PAIRS * 2 * 3];
static void reference(void (*fn)(void *, const uint8_t *, uint8_t *, unsigned), void *ctx) {
    fn(ctx, g_rgb, g_ref, PAIRS * 2u);
}

static look_t g_looks[NSTOCK];
static sl_lvf_t g_tab[NSTOCK];

int main(void) {
    uint8_t scratch[2 * SL_LVF_BATCH * 3];
    sl_color_init();
    make_frame();
    printf("lv_film: %d pairs, %d stocks\n", PAIRS, NSTOCK);

    /* Identity look: the fitted table must leave frames (nearly) unchanged. */
    static sl_lvf_t id;
    CHECK(sl_lvf_fit(&id, render_identity, NULL, SL_LVF_FULL_RANGE, scratch) == 0, "fit identity");
    reference(render_identity, NULL);
    memcpy(g_work, g_frame, sizeof g_work);
    sl_lvf_apply(&id, g_work, PAIRS, SL_LVF_YUYV);
    err_t e = measure(g_work, g_ref);
    printf("  identity fit:   mean %.2f  p99 %d\n", e.mean, e.p99);
    CHECK(e.mean < 1.0 && e.p99 <= 3, "identity fit leaves frames unchanged");
    int maxd = 0;
    for (unsigned i = 0; i < sizeof g_work; ++i) {
        int d = g_work[i] - g_frame[i];
        if (d < 0) d = -d;
        if (d > maxd) maxd = d;
    }
    CHECK(maxd <= 2, "identity fit changes no YUV byte by more than 2");
    CHECK(sl_lvf_fit(NULL, render_identity, NULL, 0, scratch) == -1, "NULL table refused");
    CHECK(sl_lvf_fit(&id, NULL, NULL, 0, scratch) == -1, "NULL render refused");

    double worst = 0;
    for (int s = 0; s < NSTOCK; ++s) {
        char path[96];
        snprintf(path, sizeof path, "profiles/%s.film", STOCKS[s]);
        look_t *l = &g_looks[s];
        sl_profile_defaults(&l->p);
        if (sl_profile_load_file(&l->p, path) != 0) { CHECK(0, path); continue; }
        sl_film_compile(&l->f, &l->p);
        CHECK(sl_lvf_fit(&g_tab[s], render_film, l, SL_LVF_FULL_RANGE, scratch) == 0, "fit stock");
        reference(render_film, l);
        err_t none = measure(g_frame, g_ref);           /* frame left untouched */
        memcpy(g_work, g_frame, sizeof g_work);
        sl_lvf_apply(&g_tab[s], g_work, PAIRS, SL_LVF_YUYV);
        err_t fit = measure(g_work, g_ref);
        printf("  %-14s untouched mean %5.2f p99 %3d | fitted mean %4.2f p99 %2d%s\n", STOCKS[s],
               none.mean, none.p99, fit.mean, fit.p99, l->p.is_bw ? "  (mono)" : "");
        if (fit.mean > worst) worst = fit.mean;
        CHECK(fit.mean <= 2.5, "fitted stock within 2.5 sRGB codes on average");
        CHECK(fit.p99 <= 20, "fitted stock within 20 codes at the 99th percentile");
        CHECK(fit.mean * 8.0 < none.mean, "fit at least 8x closer than an untouched frame");
        if (l->p.is_bw) {
            int spread = 0;
            for (unsigned i = 0; i < PAIRS; ++i) {
                int du = g_work[i * 4u + 1] - g_work[1], dv = g_work[i * 4u + 3] - g_work[3];
                du = du < 0 ? -du : du; dv = dv < 0 ? -dv : dv;
                if (du > spread) spread = du;
                if (dv > spread) spread = dv;
            }
            CHECK(spread <= 4, "monochrome stock removes chroma variation");
        }
        /* Negative control: the right table in the wrong byte layout must miss badly. */
        memcpy(g_work, g_frame, sizeof g_work);
        sl_lvf_apply(&g_tab[s], g_work, PAIRS, SL_LVF_UYVY);
        err_t wrong = measure(g_work, g_ref);
        CHECK(wrong.mean > fit.mean * 4.0, "wrong layout is detected (control)");
    }
    printf("  worst fitted mean %.2f\n", worst);

    /* Negative control: a different stock's table must not match this stock. */
    reference(render_film, &g_looks[3]);   /* Tri-X */
    memcpy(g_work, g_frame, sizeof g_work);
    sl_lvf_apply(&g_tab[4], g_work, PAIRS, SL_LVF_YUYV);  /* Velvia's table */
    err_t cross = measure(g_work, g_ref);
    memcpy(g_work, g_frame, sizeof g_work);
    sl_lvf_apply(&g_tab[3], g_work, PAIRS, SL_LVF_YUYV);
    err_t own = measure(g_work, g_ref);
    printf("  control: Tri-X with Velvia's table mean %.2f vs own %.2f\n", cross.mean, own.mean);
    CHECK(cross.mean > own.mean * 4.0, "another stock's table does not match (control)");

    /* UYVY and unaligned buffers give the same pixels as aligned YUYV. */
    static uint8_t a[PAIRS * 4], b[PAIRS * 4 + 1];
    memcpy(a, g_frame, sizeof a);
    sl_lvf_apply(&g_tab[0], a, PAIRS, SL_LVF_YUYV);
    for (unsigned i = 0; i < PAIRS; ++i) {
        b[1 + i * 4] = g_frame[i * 4 + 1]; b[1 + i * 4 + 1] = g_frame[i * 4];
        b[1 + i * 4 + 2] = g_frame[i * 4 + 3]; b[1 + i * 4 + 3] = g_frame[i * 4 + 2];
    }
    sl_lvf_apply(&g_tab[0], b + 1, PAIRS, SL_LVF_UYVY);
    int same = 1;
    for (unsigned i = 0; i < PAIRS && same; ++i)
        same = a[i * 4] == b[1 + i * 4 + 1] && a[i * 4 + 1] == b[1 + i * 4] &&
               a[i * 4 + 2] == b[1 + i * 4 + 3] && a[i * 4 + 3] == b[1 + i * 4 + 2];
    CHECK(same, "UYVY unaligned path equals YUYV aligned path");

    /* Video range: identity still holds when the frame uses 16..235 quantisation. */
    static sl_lvf_t vid;
    sl_lvf_fit(&vid, render_identity, NULL, SL_LVF_VIDEO_RANGE, scratch);
    int vmax = 0;
    for (unsigned i = 0; i < PAIRS; ++i) {
        uint8_t px[4], o[4];
        for (int k = 0; k < 4; ++k) px[k] = o[k] = (uint8_t)(16 + g_frame[i * 4u + k] * 219 / 255);
        sl_lvf_apply(&vid, px, 1, SL_LVF_YUYV);
        for (int k = 0; k < 4; ++k) {
            int d = px[k] - o[k];
            if (d < 0) d = -d;
            if (d > vmax) vmax = d;
        }
    }
    CHECK(vmax <= 3, "video-range identity fit leaves video-range frames unchanged");

    /* Host timing for one 720 x 240 4:2:2 frame (the camera figure comes from the ARM run). */
    static uint8_t big[720 * 240 * 2];
    for (unsigned i = 0; i < sizeof big; ++i) big[i] = g_frame[i % sizeof g_frame];
    clock_t t0 = clock();
    for (int r = 0; r < 200; ++r) sl_lvf_apply(&g_tab[0], big, sizeof big / 4u, SL_LVF_YUYV);
    double ms = (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC / 200.0;
    printf("  host: %.3f ms per 720x240 frame\n", ms);

    printf("lv_film: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
