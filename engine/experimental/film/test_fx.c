/* test_fx.c — host regression suite for the experimental film look engine. [HOST]
 *
 * Covers: determinism, tile-boundary consistency (including cross-tile halation),
 * exposure-dependent grain, highlight rolloff, halation/bloom/veil colour behaviour,
 * shadow/highlight tints, profile mapping for all 13 frozen profiles, parameter
 * parsing, and the .cube LUT importer (including negative controls).
 *
 * Build/run: make test   (from engine/experimental/film)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "sl_fx.h"
#include "sl_cube.h"
#include "sl_lutf.h"
#include "../../src/color.h"
#include "../../src/image.h"
#include "../../src/film.h"
#include "../../src/profile_io.h"
#include "../../src/lut3d.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) g_pass++; \
    else { g_fail++; printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__); } \
} while (0)

/* ------------------------------------------------------------------ helpers */

static sl_image *img_new(int w, int h) {
    sl_image *img = sl_image_new(w, h);
    if (!img) { fprintf(stderr, "out of memory\n"); exit(1); }
    return img;
}

static void fill_gradient(sl_image *img, int seed) {
    int x, y;
    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            int i = (y * img->w + x) * 3;
            img->data[i+0] = (unsigned char)((x * 7 + y * 3 + seed * 11) & 0xFF);
            img->data[i+1] = (unsigned char)((x * 3 + y * 11 + seed * 5 + 60) & 0xFF);
            img->data[i+2] = (unsigned char)((x * 13 + y * 5 + seed * 7 + 120) & 0xFF);
        }
    }
}

static void fill_value(sl_image *img, int v) {
    memset(img->data, (unsigned char)v, (size_t)img->w * img->h * 3u);
}

/* A black frame with a white square, for spatial-effect tests. */
static sl_image *spot_image(int w, int h, int sx, int sy, int sw, int sh) {
    sl_image *img = img_new(w, h);
    int x, y;
    fill_value(img, 0);
    for (y = sy; y < sy + sh && y < h; y++)
        for (x = sx; x < sx + sw && x < w; x++) {
            int i = (y * w + x) * 3;
            img->data[i] = img->data[i+1] = img->data[i+2] = 255;
        }
    return img;
}

static sl_image *render_tiled(const sl_fx_t *f, const sl_image *src, uint32_t seed,
                              int tw, int th) {
    sl_image *dst = img_new(src->w, src->h);
    int x, y;
    for (y = 0; y < src->h; y += th) {
        int hh = (y + th > src->h) ? src->h - y : th;
        for (x = 0; x < src->w; x += tw) {
            int ww = (x + tw > src->w) ? src->w - x : tw;
            if (sl_fx_render_rect(f, src, dst, seed, x, y, ww, hh) != 0) {
                fprintf(stderr, "render_rect failed at %d,%d\n", x, y);
                exit(1);
            }
        }
    }
    return dst;
}

static int max_abs_diff(const unsigned char *a, const unsigned char *b, size_t n) {
    size_t i;
    int m = 0;
    for (i = 0; i < n; i++) {
        int d = abs((int)a[i] - (int)b[i]);
        if (d > m) m = d;
    }
    return m;
}

static void params_effects(sl_fx_params_t *p) {
    sl_fx_defaults(p);
    p->contrast = (fx_t)(1.08 * FX_ONE + 0.5);
    p->toe = (fx_t)(0.20 * FX_ONE + 0.5);
    p->shoulder = (fx_t)(0.70 * FX_ONE + 0.5);
    p->shadow_tint[0] = (fx_t)(1.03 * FX_ONE + 0.5);
    p->shadow_tint[2] = (fx_t)(0.97 * FX_ONE + 0.5);
    p->shadow_strength = (fx_t)(0.35 * FX_ONE + 0.5);
    p->highlight_tint[2] = (fx_t)(1.03 * FX_ONE + 0.5);
    p->highlight_strength = (fx_t)(0.25 * FX_ONE + 0.5);
    p->halation_intensity = (fx_t)(0.40 * FX_ONE + 0.5);
    p->halation_radius = fx_from_int(4);
    p->halation_threshold = (fx_t)(0.80 * FX_ONE + 0.5);
    p->bloom_intensity = (fx_t)(0.35 * FX_ONE + 0.5);
    p->bloom_radius = fx_from_int(5);
    p->bloom_threshold = (fx_t)(0.60 * FX_ONE + 0.5);
    p->bloom_veil = (fx_t)(0.20 * FX_ONE + 0.5);
    p->bloom_veil_radius = fx_from_int(9);
    p->bloom_veil_threshold = (fx_t)(0.50 * FX_ONE + 0.5);
    p->grain_intensity = (fx_t)(0.50 * FX_ONE + 0.5);
    p->grain_size = (fx_t)(1.3 * FX_ONE + 0.5);
    p->grain_shadow_boost = (fx_t)(0.70 * FX_ONE + 0.5);
    p->grain_highlight_falloff = (fx_t)(0.80 * FX_ONE + 0.5);
}

/* ------------------------------------------------------------------ tests */

static void test_determinism_and_tiles(void) {
    sl_image *src = img_new(61, 47);
    sl_image *a, *b;
    sl_fx_params_t p;
    sl_fx_t f;
    static const int grids[][2] = {
        {16,16},{7,5},{1,1},{61,1},{1,47},{32,32},{10,3},{128,128}
    };
    size_t i, n;

    printf("determinism and tile-boundary consistency\n");
    fill_gradient(src, 1);
    params_effects(&p);
    sl_fx_compile(&f, &p);
    n = (size_t)src->w * src->h * 3u;

    a = render_tiled(&f, src, 0x5177A1u, src->w, src->h);
    b = render_tiled(&f, src, 0x5177A1u, src->w, src->h);
    CHECK(max_abs_diff(a->data, b->data, n) == 0, "same seed identical");

    for (i = 0; i < sizeof grids / sizeof grids[0]; i++) {
        sl_image *t = render_tiled(&f, src, 0x5177A1u, grids[i][0], grids[i][1]);
        char msg[96];
        snprintf(msg, sizeof msg, "tiles %dx%d identical to whole image",
                 grids[i][0], grids[i][1]);
        CHECK(max_abs_diff(a->data, t->data, n) == 0, msg);
        sl_image_free(t);
    }

    sl_image_free(b);
    b = render_tiled(&f, src, 0x5177A2u, src->w, src->h);
    CHECK(max_abs_diff(a->data, b->data, n) > 0, "different seed changes output (control)");
    sl_image_free(b);

    /* spatial effects off: tiling is still exact (per-pixel path sanity) */
    sl_fx_defaults(&p);
    p.contrast = (fx_t)(1.1 * FX_ONE + 0.5);
    p.shadow_strength = (fx_t)(0.4 * FX_ONE + 0.5);
    p.shadow_tint[0] = (fx_t)(1.05 * FX_ONE + 0.5);
    p.highlight_strength = (fx_t)(0.4 * FX_ONE + 0.5);
    p.highlight_tint[2] = (fx_t)(1.05 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    sl_image_free(a);
    a = render_tiled(&f, src, 3, src->w, src->h);
    b = render_tiled(&f, src, 3, 5, 3);
    CHECK(max_abs_diff(a->data, b->data, n) == 0, "tiled equals whole without spatial effects");

    CHECK(sl_fx_render_rect(&f, src, a, 3, -1, 0, 4, 4) == -1, "negative origin rejected");
    CHECK(sl_fx_render_rect(&f, src, a, 3, 0, 0, src->w + 1, 4) == -1, "oversize rect rejected");
    CHECK(sl_fx_render_rect(&f, src, a, 3, 0, 0, -1, 4) == -1, "negative size rejected");
    CHECK(sl_fx_render_rect(&f, src, a, 3, 0, 0, 0, 0) == 0, "empty rect is a no-op");

    sl_image_free(a);
    sl_image_free(b);
    sl_image_free(src);
}

static void test_cross_tile_halation(void) {
    sl_image *src = spot_image(64, 32, 24, 12, 16, 16);
    sl_image *hal, *plain;
    sl_fx_params_t p;
    sl_fx_t f;
    int x = 16, y = 19;           /* 8 px left of the square, inside tile 0..15 */
    int i = (y * 64 + x) * 3;
    int ir = (y * 64 + 40) * 3;   /* 8 px right of the square */

    printf("halation crosses tile boundaries\n");
    sl_fx_defaults(&p);
    sl_fx_compile(&f, &p);
    plain = render_tiled(&f, src, 7, 16, 16);

    p.halation_intensity = (fx_t)(0.85 * FX_ONE + 0.5);
    p.halation_radius = fx_from_int(6);
    p.halation_threshold = (fx_t)(0.85 * FX_ONE + 0.5);
    p.halation_red_shift = (fx_t)(0.25 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    hal = render_tiled(&f, src, 7, 16, 16);

    CHECK(hal->data[i+0] > plain->data[i+0], "glow reaches the neighbouring tile (left)");
    CHECK(hal->data[ir+0] > plain->data[ir+0], "glow reaches the neighbouring tile (right)");
    {
        int dr = (int)hal->data[i+0] - plain->data[i+0];
        int dg = (int)hal->data[i+1] - plain->data[i+1];
        int db = (int)hal->data[i+2] - plain->data[i+2];
        CHECK(dr > dg, "halation is red-dominant");
        CHECK(dg >= db, "green leak is at least the blue leak");
        CHECK(dr > 0, "halation adds light");
    }
    {
        sl_image *whole = render_tiled(&f, src, 7, 64, 32);
        CHECK(max_abs_diff(hal->data, whole->data, (size_t)64*32*3) == 0,
              "halation render is tile-independent");
        sl_image_free(whole);
    }
    sl_image_free(hal);
    sl_image_free(plain);
    sl_image_free(src);
}

static double patch_sd(const unsigned char *a, const unsigned char *b, int w,
                       int x0, int y0, int pw, int ph) {
    int x, y, n = 0;
    double mean = 0.0, var = 0.0;
    for (y = y0; y < y0 + ph; y++)
        for (x = x0; x < x0 + pw; x++) {
            int i = (y * w + x) * 3;
            mean += (double)((int)a[i] - (int)b[i]);
            n++;
        }
    mean /= n;
    for (y = y0; y < y0 + ph; y++)
        for (x = x0; x < x0 + pw; x++) {
            int i = (y * w + x) * 3;
            double d = (double)((int)a[i] - (int)b[i]) - mean;
            var += d * d;
        }
    return sqrt(var / n);
}

static double lag1_corr(const unsigned char *a, const unsigned char *b, int w,
                        int x0, int y0, int pw, int ph) {
    int x, y;
    double sab = 0.0, sa = 0.0, sb = 0.0;
    for (y = y0; y < y0 + ph; y++)
        for (x = x0; x < x0 + pw - 1; x++) {
            int i = (y * w + x) * 3;
            double d0 = (double)((int)a[i] - (int)b[i]);
            double d1 = (double)((int)a[i+3] - (int)b[i+3]);
            sab += d0 * d1; sa += d0 * d0; sb += d1 * d1;
        }
    if (sa <= 0.0 || sb <= 0.0) return 0.0;
    return sab / sqrt(sa * sb);
}

static void test_exposure_dependent_grain(void) {
    /* three 64x64 patches: deep shadow, mid-grey, highlight */
    sl_image *src = img_new(192, 64);
    sl_image *base, *grain, *grain2;
    sl_fx_params_t p;
    sl_fx_t f;
    int x, y;
    double s_sh, s_mid, s_hi;

    printf("exposure-dependent grain\n");
    for (y = 0; y < 64; y++)
        for (x = 0; x < 192; x++) {
            int v = x < 64 ? 40 : (x < 128 ? 120 : 220);
            int i = (y * 192 + x) * 3;
            src->data[i] = src->data[i+1] = src->data[i+2] = (unsigned char)v;
        }

    sl_fx_defaults(&p);
    sl_fx_compile(&f, &p);
    base = render_tiled(&f, src, 5, 192, 64);

    p.grain_intensity = (fx_t)(0.60 * FX_ONE + 0.5);
    p.grain_size = FX_ONE;
    p.grain_shadow_boost = (fx_t)(0.70 * FX_ONE + 0.5);
    p.grain_highlight_falloff = (fx_t)(0.80 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    grain = render_tiled(&f, src, 5, 192, 64);

    s_sh = patch_sd(grain->data, base->data, 192, 4, 4, 56, 56);
    s_mid = patch_sd(grain->data, base->data, 192, 68, 4, 56, 56);
    s_hi = patch_sd(grain->data, base->data, 192, 132, 4, 56, 56);
    CHECK(s_sh > s_mid * 1.05, "shadow grain stronger than midtone grain");
    CHECK(s_mid > s_hi * 1.05, "midtone grain stronger than highlight grain");
    CHECK(s_sh > 1.0, "grain is visible in the shadows");

    /* exposure response is monotone in the controls */
    {
        sl_fx_params_t q = p;
        sl_fx_t fq;
        q.grain_intensity = (fx_t)(0.30 * FX_ONE + 0.5);
        sl_fx_compile(&fq, &q);
        grain2 = render_tiled(&fq, src, 5, 192, 64);
        CHECK(patch_sd(grain2->data, base->data, 192, 4, 4, 56, 56) < s_sh,
              "lower grain intensity lowers grain");
        sl_image_free(grain2);

        q = p;
        q.grain_shadow_boost = 0;
        sl_fx_compile(&fq, &q);
        grain2 = render_tiled(&fq, src, 5, 192, 64);
        CHECK(patch_sd(grain2->data, base->data, 192, 4, 4, 56, 56) < s_sh,
              "shadow boost increases shadow grain");
        sl_image_free(grain2);
    }

    /* larger grain size correlates horizontally adjacent residuals */
    {
        sl_fx_params_t q = p;
        sl_fx_t fq;
        double c1, c3;
        sl_image *coarse;
        q.grain_size = (fx_t)(3.0 * FX_ONE + 0.5);
        sl_fx_compile(&fq, &q);
        coarse = render_tiled(&fq, src, 5, 192, 64);
        c1 = lag1_corr(grain->data, base->data, 192, 4, 4, 56, 56);
        c3 = lag1_corr(coarse->data, base->data, 192, 4, 4, 56, 56);
        CHECK(fabs(c1) < 0.20, "grain_size 1 is nearly uncorrelated across pixels");
        CHECK(c3 > 0.45, "grain_size 3 clumps neighbouring pixels");
        CHECK(c3 - c1 > 0.30, "coarser grain raises neighbour correlation");
        sl_image_free(coarse);
    }

    /* negative control: zero intensity is a no-op */
    {
        sl_fx_params_t q = p;
        sl_fx_t fq;
        q.grain_intensity = 0;
        sl_fx_compile(&fq, &q);
        grain2 = render_tiled(&fq, src, 5, 192, 64);
        CHECK(max_abs_diff(grain2->data, base->data, (size_t)192*64*3) == 0,
              "grain_intensity 0 leaves the image unchanged (control)");
        sl_image_free(grain2);
    }

    sl_image_free(grain);
    sl_image_free(base);
    sl_image_free(src);
}

static void test_highlight_rolloff(void) {
    sl_image *src = img_new(256, 8);
    sl_image *hard, *soft;
    sl_fx_params_t p;
    sl_fx_t f;
    int x, y, mono_hard = 1, mono_soft = 1, white_hard, white_soft;
    int distinct_hard = 0, distinct_soft = 0;

    printf("film-like tonal response and highlight rolloff\n");
    for (y = 0; y < 8; y++)
        for (x = 0; x < 256; x++) {
            int i = (y * 256 + x) * 3;
            src->data[i] = src->data[i+1] = src->data[i+2] = (unsigned char)x;
        }

    p = (sl_fx_params_t){0};
    sl_fx_defaults(&p);
    p.shoulder = 0;
    sl_fx_compile(&f, &p);
    hard = render_tiled(&f, src, 1, 256, 8);
    p.shoulder = FX_ONE;
    sl_fx_compile(&f, &p);
    soft = render_tiled(&f, src, 1, 256, 8);

    for (y = 0; y < 8; y++)
        for (x = 1; x < 256; x++) {
            int i = (y * 256 + x) * 3;
            int j = (y * 256 + x - 1) * 3;
            if (hard->data[i] < hard->data[j]) mono_hard = 0;
            if (soft->data[i] < soft->data[j]) mono_soft = 0;
        }
    CHECK(mono_hard, "hard-shoulder tone curve is monotone");
    CHECK(mono_soft, "soft-shoulder tone curve is monotone");

    white_hard = hard->data[255*3];
    white_soft = soft->data[255*3];
    CHECK(white_soft < white_hard, "soft shoulder lowers display white");
    CHECK(white_soft > 200, "soft shoulder keeps white bright (not crushed)");

    for (x = 230; x < 256; x++) {
        int i = x * 3;
        int j;
        int uh = 0, us = 0;
        for (j = 0; j < x; j++) {
            if (hard->data[j*3] == hard->data[i]) uh = 1;
            if (soft->data[j*3] == soft->data[i]) us = 1;
        }
        if (!uh) distinct_hard++;
        if (!us) distinct_soft++;
    }
    CHECK(distinct_soft < distinct_hard, "soft shoulder compresses the top decade");

    {
        /* toe lifts the black floor; zero toe does not */
        sl_fx_t f0, f1;
        sl_image *t0, *t1;
        sl_fx_params_t q;
        sl_fx_defaults(&q);
        q.toe = 0;
        sl_fx_compile(&f0, &q);
        q.toe = (fx_t)(0.80 * FX_ONE + 0.5);
        sl_fx_compile(&f1, &q);
        t0 = render_tiled(&f0, src, 1, 256, 8);
        t1 = render_tiled(&f1, src, 1, 256, 8);
        CHECK(t1->data[0] > t0->data[0], "toe lifts the black floor");
        CHECK(t0->data[0] <= 2, "zero toe keeps black near zero");
        sl_image_free(t0); sl_image_free(t1);

        /* contrast raises the midtone slope */
        q.toe = 0;
        q.contrast = FX_ONE;
        sl_fx_compile(&f0, &q);
        q.contrast = (fx_t)(1.6 * FX_ONE + 0.5);
        sl_fx_compile(&f1, &q);
        t0 = render_tiled(&f0, src, 1, 256, 8);
        t1 = render_tiled(&f1, src, 1, 256, 8);
        CHECK((t1->data[200*3] - t1->data[120*3]) >
              (t0->data[200*3] - t0->data[120*3]),
              "higher contrast steepens the midtones");
        CHECK((t1->data[20*3] - t1->data[0]) <
              (t0->data[20*3] - t0->data[0]),
              "higher contrast deepens the toe");
        sl_image_free(t0); sl_image_free(t1);
    }

    {
        /* exposure gain is baked into the curve and lifts midtones */
        sl_fx_t f0, f1;
        sl_image *t0, *t1;
        sl_fx_params_t q;
        sl_fx_defaults(&q);
        sl_fx_compile(&f0, &q);
        q.exposure = FX_ONE;
        sl_fx_compile(&f1, &q);
        t0 = render_tiled(&f0, src, 1, 256, 8);
        t1 = render_tiled(&f1, src, 1, 256, 8);
        CHECK(t1->data[128*3] > t0->data[128*3], "+1 stop lifts the midtone");
        CHECK(t1->data[0] <= t0->data[0] + 2, "+1 stop does not lift black");
        sl_image_free(t0); sl_image_free(t1);
    }

    sl_image_free(hard);
    sl_image_free(soft);
    sl_image_free(src);
}

static void test_halation_bloom(void) {
    sl_image *src = spot_image(64, 32, 24, 12, 16, 16);
    sl_image *plain, *hal, *bloom, *veil, *dim;
    sl_fx_params_t p;
    sl_fx_t f;
    int i = (19 * 64 + 18) * 3;     /* 6 px left of the square */
    int far = (30 * 64 + 4) * 3;    /* far corner, for the veil test */
    int near_ring = (20 * 64 + 14) * 3; /* 10 px left, for the radius test */
    int dim_i = (16 * 64 + 16) * 3;

    printf("halation, bloom and veil\n");
    sl_fx_defaults(&p);
    sl_fx_compile(&f, &p);
    plain = render_tiled(&f, src, 9, 64, 32);

    p.halation_intensity = (fx_t)(0.70 * FX_ONE + 0.5);
    p.halation_radius = fx_from_int(3);
    p.halation_threshold = (fx_t)(0.85 * FX_ONE + 0.5);
    p.halation_red_shift = (fx_t)(0.30 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    hal = render_tiled(&f, src, 9, 64, 32);
    CHECK(hal->data[i] > plain->data[i], "halation adds a red glow");
    CHECK(hal->data[i+1] > plain->data[i+1], "halation leaks a little green");
    CHECK(hal->data[i+2] >= plain->data[i+2], "halation blue leak is non-negative");

    {
        sl_fx_params_t q = p;
        sl_fx_t fq;
        sl_image *far_rad;
        q.halation_radius = fx_from_int(9);
        sl_fx_compile(&fq, &q);
        far_rad = render_tiled(&fq, src, 9, 64, 32);
        CHECK(far_rad->data[near_ring] > hal->data[near_ring],
              "larger halation radius spreads further");
        sl_image_free(far_rad);
    }

    sl_fx_defaults(&p);
    p.bloom_intensity = (fx_t)(0.60 * FX_ONE + 0.5);
    p.bloom_radius = fx_from_int(4);
    p.bloom_threshold = (fx_t)(0.60 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    bloom = render_tiled(&f, src, 9, 64, 32);
    CHECK(bloom->data[i] > plain->data[i], "bloom brightens red");
    CHECK(abs((int)bloom->data[i+1] - plain->data[i+1] -
              ((int)bloom->data[i] - plain->data[i])) <= 1,
          "bloom is near-neutral across channels");
    CHECK(bloom->data[i+2] > plain->data[i+2], "bloom brightens blue");

    p = (sl_fx_params_t){0};
    sl_fx_defaults(&p);
    p.bloom_veil = (fx_t)(0.50 * FX_ONE + 0.5);
    p.bloom_veil_radius = fx_from_int(10);
    p.bloom_veil_threshold = (fx_t)(0.40 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    veil = render_tiled(&f, src, 9, 64, 32);
    CHECK(veil->data[far] > plain->data[far], "veil reaches the far corner");
    CHECK(veil->data[far] > bloom->data[far], "veil is wider than tight bloom");

    /* a dim frame below every threshold is untouched */
    dim = img_new(64, 32);
    fill_value(dim, 90);
    p = (sl_fx_params_t){0};
    sl_fx_defaults(&p);
    p.halation_intensity = (fx_t)(0.60 * FX_ONE + 0.5);
    p.halation_threshold = (fx_t)(0.85 * FX_ONE + 0.5);
    p.bloom_intensity = (fx_t)(0.60 * FX_ONE + 0.5);
    p.bloom_threshold = (fx_t)(0.70 * FX_ONE + 0.5);
    p.bloom_veil = (fx_t)(0.60 * FX_ONE + 0.5);
    p.bloom_veil_threshold = (fx_t)(0.60 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    {
        sl_image *out = render_tiled(&f, dim, 9, 64, 32);
        sl_fx_t f0;
        sl_image *ref;
        sl_fx_params_t q = p;
        q.halation_intensity = 0; q.bloom_intensity = 0; q.bloom_veil = 0;
        sl_fx_compile(&f0, &q);
        ref = render_tiled(&f0, dim, 9, 64, 32);
        CHECK(max_abs_diff(out->data, ref->data, (size_t)64*32*3) == 0,
              "sub-threshold frame unaffected by spatial effects (control)");
        CHECK(dim->data[dim_i] == 90, "source image is not modified");
        sl_image_free(out);
        sl_image_free(ref);
    }
    sl_image_free(dim);

    sl_image_free(veil);
    sl_image_free(bloom);
    sl_image_free(hal);
    sl_image_free(plain);
    sl_image_free(src);
}

static void test_shadow_highlight_tint(void) {
    sl_image *src = img_new(32, 32);
    sl_image *plain, *tinted;
    sl_fx_params_t p;
    sl_fx_t f;
    int dark = (16 * 32 + 16) * 3;
    int mid_dark, mid_mid;
    sl_image *src2 = img_new(32, 32);

    printf("shadow and highlight colour\n");
    fill_value(src, 40);      /* deep shadow */
    fill_value(src2, 128);    /* midtone */
    sl_fx_defaults(&p);
    sl_fx_compile(&f, &p);
    plain = render_tiled(&f, src, 3, 32, 32);
    {
        sl_image *m = render_tiled(&f, src2, 3, 32, 32);
        mid_mid = (int)m->data[dark];
        sl_image_free(m);
    }

    p.shadow_tint[0] = (fx_t)(1.10 * FX_ONE + 0.5);
    p.shadow_tint[1] = FX_ONE;
    p.shadow_tint[2] = (fx_t)(0.92 * FX_ONE + 0.5);
    p.shadow_strength = (fx_t)(0.80 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    tinted = render_tiled(&f, src, 3, 32, 32);
    mid_dark = (int)plain->data[dark];

    {
        int dr = (int)tinted->data[dark] - mid_dark;
        int db = (int)tinted->data[dark+2] - (int)plain->data[dark+2];
        sl_image *m = img_new(32, 32);
        int dmr;
        sl_image *tm;
        fill_value(m, 128);
        sl_fx_compile(&f, &p);
        tm = render_tiled(&f, m, 3, 32, 32);
        dmr = (int)tm->data[dark] - mid_mid;
        CHECK(dr > 0, "shadow tint raises red in the shadows");
        CHECK(db < 0, "shadow tint lowers blue in the shadows");
        CHECK((long)dr * mid_mid > (long)dmr * (long)plain->data[dark],
              "shadow tint mostly affects the shadows (relative)");
        sl_image_free(tm);
        sl_image_free(m);
    }
    sl_image_free(tinted);

    /* neutral tint is a no-op */
    p.shadow_tint[0] = p.shadow_tint[1] = p.shadow_tint[2] = FX_ONE;
    sl_fx_compile(&f, &p);
    tinted = render_tiled(&f, src, 3, 32, 32);
    CHECK(max_abs_diff(tinted->data, plain->data, (size_t)32*32*3) == 0,
          "neutral shadow tint is a no-op (control)");
    sl_image_free(tinted);

    /* highlight tint */
    {
        sl_image *hi = img_new(32, 32);
        sl_image *hi_plain, *hi_tint, *dk_tint;
        int hp;
        fill_value(hi, 220);
        sl_fx_defaults(&p);
        sl_fx_compile(&f, &p);
        hi_plain = render_tiled(&f, hi, 3, 32, 32);
        p.highlight_tint[0] = (fx_t)(0.95 * FX_ONE + 0.5);
        p.highlight_tint[2] = (fx_t)(1.08 * FX_ONE + 0.5);
        p.highlight_strength = (fx_t)(0.80 * FX_ONE + 0.5);
        sl_fx_compile(&f, &p);
        hi_tint = render_tiled(&f, hi, 3, 32, 32);
        dk_tint = render_tiled(&f, src, 3, 32, 32);
        hp = (16 * 32 + 16) * 3;
        CHECK(hi_tint->data[hp+2] > hi_plain->data[hp+2], "highlight tint raises blue in highlights");
        CHECK(hi_tint->data[hp] < hi_plain->data[hp], "highlight tint lowers red in highlights");
        CHECK(abs((int)dk_tint->data[dark+2] - (int)plain->data[dark+2]) <= 1,
              "highlight tint leaves deep shadows alone");
        sl_image_free(hi_tint);
        sl_image_free(hi_plain);
        sl_image_free(dk_tint);
        sl_image_free(hi);
    }

    /* monochrome */
    p = (sl_fx_params_t){0};
    sl_fx_defaults(&p);
    p.is_bw = 1;
    p.saturation = (fx_t)(1.4 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);
    {
        sl_image *c = img_new(16, 16);
        int x, y, ok = 1;
        for (y = 0; y < 16; y++)
            for (x = 0; x < 16; x++) {
                int k = (y * 16 + x) * 3;
                c->data[k] = (unsigned char)(x * 12);
                c->data[k+1] = (unsigned char)(y * 12);
                c->data[k+2] = (unsigned char)(255 - x * 8);
            }
        tinted = render_tiled(&f, c, 3, 16, 16);
        for (y = 0; y < 16 && ok; y++)
            for (x = 0; x < 16; x++) {
                int k = (y * 16 + x) * 3;
                if (tinted->data[k] != tinted->data[k+1] ||
                    tinted->data[k] != tinted->data[k+2]) { ok = 0; break; }
            }
        CHECK(ok, "is_bw collapses every pixel to R=G=B");
        sl_image_free(tinted);
        sl_image_free(c);
    }

    sl_image_free(plain);
    sl_image_free(src);
    sl_image_free(src2);
}

static void test_profiles(void) {
    static const char *names[] = {
        "cinestill800t", "delta3200", "ektar100", "gold200", "hp5plus",
        "portra160", "portra400", "provia100f", "superia400", "tmax3200",
        "trix400", "ultramax400", "velvia50"
    };
    sl_image *src = img_new(48, 32);
    sl_image *neutral;
    sl_fx_params_t np;
    sl_fx_t nf;
    int i;
    size_t n = (size_t)48 * 32 * 3;

    printf("all 13 frozen profiles map and render\n");
    fill_gradient(src, 4);

    sl_fx_defaults(&np);
    sl_fx_compile(&nf, &np);
    neutral = render_tiled(&nf, src, 11, 48, 32);

    for (i = 0; i < (int)(sizeof names / sizeof names[0]); i++) {
        char path[128];
        sl_profile_t prof;
        sl_fx_params_t p;
        sl_fx_t f;
        sl_image *a, *b;
        snprintf(path, sizeof path, "../../profiles/%s.film", names[i]);
        if (sl_profile_load_file(&prof, path) != 0) {
            char msg[96];
            snprintf(msg, sizeof msg, "profile %s loads", names[i]);
            CHECK(0, msg);
            continue;
        }
        CHECK(sl_fx_from_profile(&p, &prof) == 0, "profile maps to fx params");
        sl_fx_compile(&f, &p);
        a = render_tiled(&f, src, 11, 48, 32);
        b = render_tiled(&f, src, 11, 7, 5);
        CHECK(max_abs_diff(a->data, b->data, n) == 0, "profile render is tile-independent");
        CHECK(max_abs_diff(a->data, neutral->data, n) > 0, "profile changes the image");
        sl_image_free(a);
        sl_image_free(b);
    }
    sl_image_free(neutral);
    sl_image_free(src);
}

static void test_parse_and_looks(void) {
    sl_fx_params_t p;
    sl_fx_t f;
    sl_image *src = img_new(16, 16);
    sl_image *a, *b;
    size_t n = 16 * 16 * 3;
    int i;

    printf("parameter text and look presets\n");
    fill_gradient(src, 2);

    sl_fx_defaults(&p);
    CHECK(sl_fx_parse(&p,
        "# comment line\r\n"
        "exposure 0.5\n"
        "contrast 1.20\n"
        "shoulder 0.40\n"
        "shadow_tint 1.02 1.0 0.98\n"
        "shadow_strength 0.25\n"
        "highlight_tint 1.0 1.0 1.03\n"
        "highlight_strength 0.30\n"
        "halation_intensity 0.20\n"
        "halation_radius 3\n"
        "bloom_veil 0.10\n"
        "grain_intensity 0.25\n"
        "grain_size 1.5\n"
        "unknown_key 42\n") == 0, "parameter text parses");
    CHECK(p.exposure == (fx_t)(0.5 * FX_ONE + 0.5), "exposure parsed");
    CHECK(p.contrast == (fx_t)(1.20 * FX_ONE + 0.5), "contrast parsed");
    CHECK(p.shadow_strength == (fx_t)(0.25 * FX_ONE + 0.5), "shadow strength parsed");
    CHECK(p.grain_size == (fx_t)(1.5 * FX_ONE + 0.5), "grain size parsed");

    CHECK(sl_fx_parse(&p, "contrast 1.0 2.0\n") == -1, "extra value rejected (control)");
    CHECK(sl_fx_parse(&p, "halation_radius\n") == -1, "missing value rejected (control)");
    CHECK(sl_fx_parse(&p, "grain_size 0\n") == 0 && p.grain_size == FX_ONE,
          "grain_size below 1 is clamped");
    CHECK(sl_fx_parse(&p, "halation_radius 100\n") == 0 &&
          p.halation_radius == (fx_t)SL_FX_MAX_BLUR * FX_ONE,
          "halation radius clamps to the blur budget");
    CHECK(sl_fx_parse(&p, "is_bw 1\n") == 0 && p.is_bw == 1, "is_bw parsed");
    CHECK(sl_fx_parse(&p, "is_bw 0\n") == 0 && p.is_bw == 0, "is_bw resets");

    /* look presets change the image and stay deterministic */
    for (i = SL_FX_LOOK_NEUTRAL + 1; i <= SL_FX_LOOK_PRESS_MONO; i++) {
        sl_fx_params_t q;
        sl_fx_params_t r;
        sl_fx_t fq, fr;
        sl_fx_defaults(&q);
        q.grain_intensity = (fx_t)(0.3 * FX_ONE + 0.5);
        q.halation_intensity = (fx_t)(0.2 * FX_ONE + 0.5);
        q.bloom_intensity = (fx_t)(0.2 * FX_ONE + 0.5);
        CHECK(sl_fx_apply_look(&q, (sl_fx_look_t)i) == 0, "look applies");
        r = q;
        sl_fx_compile(&fq, &q);
        sl_fx_compile(&fr, &r);
        a = render_tiled(&fq, src, 21, 16, 16);
        b = render_tiled(&fr, src, 21, 5, 3);
        CHECK(max_abs_diff(a->data, b->data, n) == 0, "look render is deterministic and tiled");
        sl_image_free(a);
        sl_image_free(b);
    }
    CHECK(sl_fx_apply_look(&p, (sl_fx_look_t)99) == -1, "unknown look rejected (control)");

    sl_fx_compile(&f, &p);
    a = render_tiled(&f, src, 1, 16, 16);
    b = render_tiled(&f, src, 1, 16, 16);
    CHECK(max_abs_diff(a->data, b->data, n) == 0, "parsed params render deterministically");
    sl_image_free(a);
    sl_image_free(b);
    sl_image_free(src);
}

/* ------------------------------------------------------------------ cube LUT */

static void make_identity_cube(char *buf, size_t cap, int n) {
    size_t used = 0;
    int r, g, b;
    used += (size_t)snprintf(buf + used, cap - used,
                             "# identity\nTITLE \"test\"\nLUT_3D_SIZE %d\n"
                             "DOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n", n);
    for (b = 0; b < n; b++)
        for (g = 0; g < n; g++)
            for (r = 0; r < n; r++)
                used += (size_t)snprintf(buf + used, cap - used, "%.6f %.6f %.6f\n",
                                         (double)r / (n - 1), (double)g / (n - 1),
                                         (double)b / (n - 1));
}

static int cube_rejects(const char *text) {
    sl_lut3d_t *t = NULL;
    int rc = sl_cube_parse(&t, text, strlen(text));
    sl_lut3d_free(t);
    return rc;
}

static void test_cube_import(void) {
    char text[8192];
    sl_lut3d_t *l = NULL, *ref = NULL;

    printf(".cube LUT importer\n");
    make_identity_cube(text, sizeof text, 4);
    CHECK(sl_cube_parse(&l, text, strlen(text)) == 0, "identity cube parses");
    ref = sl_lut3d_new(4);
    CHECK(ref != NULL, "reference LUT allocated");
    if (ref) sl_lut3d_identity(ref);
    CHECK(l && ref && memcmp(l->data, ref->data, 4*4*4*3) == 0,
          "identity cube matches sl_lut3d_identity byte for byte");
    sl_lut3d_free(l); l = NULL;
    sl_lut3d_free(ref); ref = NULL;

    /* red-fastest ordering: output = (b, r, g) */
    {
        char t[2048];
        size_t used = 0;
        int r, g, b;
        used += (size_t)snprintf(t + used, sizeof t - used,
                                 "LUT_3D_SIZE 2\n");
        for (b = 0; b < 2; b++)
            for (g = 0; g < 2; g++)
                for (r = 0; r < 2; r++)
                    used += (size_t)snprintf(t + used, sizeof t - used,
                                             "%d %d %d\n", b, r, g);
        CHECK(sl_cube_parse(&l, t, used) == 0, "channel-swap cube parses");
        /* input (r=1,g=0,b=0) -> engine index (1*4+0+0) */
        CHECK(l && l->data[4*3+0] == 0 && l->data[4*3+1] == 255 && l->data[4*3+2] == 0,
              "cube data order is red-fastest (transposed correctly)");
        sl_lut3d_free(l); l = NULL;
    }

    /* applied through the existing engine LUT interpolator */
    {
        sl_image *img = img_new(4, 1);
        int x;
        for (x = 0; x < 4; x++) {
            img->data[x*3+0] = (unsigned char)(x * 80);
            img->data[x*3+1] = (unsigned char)(x * 40);
            img->data[x*3+2] = (unsigned char)(x * 20);
        }
        make_identity_cube(text, sizeof text, 4);
        CHECK(sl_cube_parse(&l, text, strlen(text)) == 0, "identity cube parses (apply)");
        sl_lut3d_apply_image(l, img);
        CHECK(img->data[0] == 0 && img->data[3*3+0] == 240 &&
              img->data[3*3+1] == 120 && img->data[3*3+2] == 60,
              "identity cube round-trips through sl_lut3d_apply_image");
        sl_lut3d_free(l); l = NULL;
        sl_image_free(img);
    }

    /* negative controls */
    CHECK(cube_rejects("") == -1, "empty text rejected");
    CHECK(cube_rejects("0 0 0\n") == -1, "data before size rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 1\n0 0 0\n") == -1, "n<2 rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 66\n") == -1, "n>65 rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 2\n0 0 0\n0 0 1\n") == -1,
          "short entry count rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 2\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 9\n"
                       "0 0 0\n0 0 0\n") == -1, "out-of-range value rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 2\nDOMAIN_MAX 2 2 2\n") == -1,
          "unscaled domain rejected");
    CHECK(cube_rejects("LUT_1D_SIZE 16\n") == -1, "1D LUT rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 2\nBOGUS 1\n") == -1,
          "unknown directive rejected (control)");
    CHECK(cube_rejects("LUT_3D_SIZE 2 2\n") == -1, "trailing token rejected");
    CHECK(cube_rejects("LUT_3D_SIZE 2\n0 0 nan\n") == -1, "NaN entry rejected");
    CHECK(l == NULL, "failed parse leaves the output untouched");

    /* file I/O */
    {
        FILE *fp;
        make_identity_cube(text, sizeof text, 2);
        fp = fopen("test_fx_tmp.cube", "wb");
        CHECK(fp != NULL, "temp cube file created");
        if (fp) { fwrite(text, 1, strlen(text), fp); fclose(fp); }
        CHECK(sl_cube_load_file(&l, "test_fx_tmp.cube") == 0, "cube file loads");
        sl_lut3d_free(l); l = NULL;
        {
            FILE *t = fopen("test_fx_tmp_trunc.cube", "wb");
            if (t) { fputs("LUT_3D_SIZE 2\n0 0 0\n", t); fclose(t); }
            CHECK(sl_cube_load_file(&l, "test_fx_tmp_trunc.cube") == -1,
                  "truncated cube file rejected");
            remove("test_fx_tmp_trunc.cube");
        }
        CHECK(sl_cube_load_file(&l, "does_not_exist.cube") == -1, "missing file rejected");
        remove("test_fx_tmp.cube");
    }
}


/* ------------------------------------------------------------- float LUT */

/* A non-trivial graded cube: smooth per-channel curves plus a cross term. */
static size_t make_graded_cube(char *buf, size_t cap, int n) {
    size_t used = 0;
    int r, g, b;
    used += (size_t)snprintf(buf + used, cap - used,
                             "# Input Color Space: sRGB\n# Output Color Space: sRGB\n"
                             "LUT_3D_SIZE %d\n", n);
    for (b = 0; b < n; b++)
        for (g = 0; g < n; g++)
            for (r = 0; r < n; r++) {
                double R = (double)r / (n - 1), G = (double)g / (n - 1), B = (double)b / (n - 1);
                double o0 = 0.9 * R * R + 0.1 * G, o1 = sqrt(G) * 0.95 + 0.05 * B;
                double o2 = 0.7 * B + 0.3 * R * G;
                used += (size_t)snprintf(buf + used, cap - used, "%.6f %.6f %.6f\n", o0, o1, o2);
            }
    return used;
}

static void test_float_lut(void) {
    static char text[1200000];   /* 33^3 lines of ~27 bytes */
    sl_lutf_t f;
    sl_lut3d_t *q = NULL;
    float *tab = NULL;
    int n = 0, i, worst = 0, c;
    size_t used;
    FILE *fp;
    printf("float LUT (16-bit path)\n");

    /* identity: every 16-bit code survives exactly */
    make_identity_cube(text, sizeof text, 17);
    fp = fopen("test_fx_tmp_id.cube", "wb");
    if (fp) { fputs(text, fp); fclose(fp); }
    CHECK(sl_lutf_load(&f, "test_fx_tmp_id.cube") == 0 && f.n == 17, "identity cube loads as float");
    {
        int bad = 0;
        for (i = 0; i < 65536; i += 7) {
            uint16_t px[3] = {(uint16_t)i, (uint16_t)(65535 - i), (uint16_t)((i * 31) & 0xffff)};
            uint16_t o[3] = {px[0], px[1], px[2]};
            sl_lutf_apply_u16(&f, o, 1);
            for (c = 0; c < 3; c++) if (abs((int)o[c] - (int)px[c]) > 1) bad = 1;
        }
        CHECK(!bad, "identity float LUT keeps 16-bit codes within 1");
    }
    sl_lutf_free(&f);
    remove("test_fx_tmp_id.cube");

    /* full precision is kept: the float table is not the 8-bit table */
    used = make_graded_cube(text, sizeof text, 33);
    CHECK(sl_cube_parse_float(&n, &tab, text, used) == 0 && n == 33, "graded cube parses as float");
    CHECK(sl_cube_parse(&q, text, used) == 0 && q, "graded cube parses as 8-bit");
    if (tab && q) {
        int quant_ok = 1, finer = 0;
        size_t k, cnt = (size_t)33 * 33 * 33 * 3;
        for (k = 0; k < cnt; k++) {
            int qq = (int)(tab[k] * 255.0 + 0.5);
            if (qq != q->data[k]) quant_ok = 0;
            if (fabs(tab[k] * 255.0 - q->data[k]) > 1e-3) finer = 1;
        }
        CHECK(quant_ok, "8-bit table is exactly the quantised float table");
        CHECK(finer, "float table carries precision the 8-bit table lacks");
    }

    /* agreement with the engine's integer tetrahedral apply on 8-bit inputs */
    fp = fopen("test_fx_tmp_g.cube", "wb");
    if (fp) { fwrite(text, 1, used, fp); fclose(fp); }
    if (q && sl_lutf_load(&f, "test_fx_tmp_g.cube") == 0) {
        sl_image *img = sl_image_new(256, 64);
        int x, y;
        for (y = 0; y < 64; y++)
            for (x = 0; x < 256; x++) {
                uint8_t *p = img->data + ((size_t)y * 256 + x) * 3;
                p[0] = (uint8_t)x; p[1] = (uint8_t)(y * 4); p[2] = (uint8_t)((x * 7 + y * 13) & 255);
            }
        {
            sl_image *ref = sl_image_new(256, 64);
            memcpy(ref->data, img->data, (size_t)256 * 64 * 3);
            sl_lut3d_apply_image(q, ref);
            for (i = 0; i < 256 * 64; i++) {
                float v[3];
                for (c = 0; c < 3; c++) v[c] = img->data[3 * i + c] / 255.0f;
                sl_lutf_apply(&f, v);
                for (c = 0; c < 3; c++) {
                    int d = abs((int)(v[c] * 255.0f + 0.5f) - (int)ref->data[3 * i + c]);
                    if (d > worst) worst = d;
                }
            }
            sl_image_free(ref);
        }
        sl_image_free(img);
        printf("  float vs engine 8-bit apply: max %d code(s)\n", worst);
        CHECK(worst <= 2, "float apply agrees with the engine tetrahedral apply (<= 2 codes)");
        /* .sl3d of the same table loads to the same lattice within 1/255 */
        if (sl_lut3d_save_file(q, "test_fx_tmp_g.sl3d") == 0) {
            sl_lutf_t s3;
            if (sl_lutf_load(&s3, "test_fx_tmp_g.sl3d") == 0) {
                size_t k, cnt = (size_t)33 * 33 * 33 * 3;
                float md = 0;
                for (k = 0; k < cnt; k++) {
                    float d = fabsf(s3.data[k] - f.data[k]);
                    if (d > md) md = d;
                }
                CHECK(s3.n == 33 && md <= 0.5f / 255.0f + 1e-6f, ".sl3d and .cube load to the same lattice");
                sl_lutf_free(&s3);
            } else CHECK(0, ".sl3d loads as float");
            remove("test_fx_tmp_g.sl3d");
        }
        /* negative control: a channel-swapped table must not agree */
        {
            float v[3] = {0.8f, 0.2f, 0.4f}, w[3];
            sl_lutf_apply(&f, v);
            w[0] = 0.2f; w[1] = 0.8f; w[2] = 0.4f;
            sl_lutf_apply(&f, w);
            CHECK(fabsf(v[0] - w[0]) > 0.05f, "control: swapped inputs give different outputs");
        }
        sl_lutf_free(&f);
    } else CHECK(0, "graded cube loads as float");
    remove("test_fx_tmp_g.cube");
    free(tab);
    sl_lut3d_free(q);

    /* declared colour spaces: sRGB only */
    {
        const char *ok1 = "# Input Color Space: sRGB\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
        const char *bad1 = "# Input Color Space: ACEScct\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
        const char *bad2 = "# Output Color Space: sRGB-linear\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
        CHECK(cube_rejects(ok1) == 0, "declared sRGB input accepted");
        CHECK(cube_rejects(bad1) == -1, "declared non-sRGB input rejected");
        CHECK(cube_rejects(bad2) == -1, "declared linear output rejected");
    }
    CHECK(sl_lutf_load(&f, "x.png") == -1, "unknown LUT extension rejected");
}

/* ------------------------------------------------------------------ main */

int main(void) {
    sl_color_init();
    printf("Silver Lantern experimental film engine tests [HOST]\n");

    test_determinism_and_tiles();
    test_cross_tile_halation();
    test_exposure_dependent_grain();
    test_highlight_rolloff();
    test_halation_bloom();
    test_shadow_highlight_tint();
    test_profiles();
    test_parse_and_looks();
    test_cube_import();
    test_float_lut();

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
