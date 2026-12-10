#define _POSIX_C_SOURCE 200809L
/* test_register.c — host tests for the experimental subpixel registration.
 *
 * Synthetic ground truth: known translation, rotation, exposure gain/offset,
 * additive noise and local (moving-subject) motion, plus frame rejection.
 * Optional real sequence: set SL_TEST_CR2_PAIR=ref.cr2,src.cr2 (needs dcraw)
 * or SL_REG_PPM_PAIR=ref.ppm,src.ppm.
 *
 * These are [HOST] tests only; they are not camera evidence.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "sl_register.h"
#include "../../src/image.h"
#include "../../src/cr2_decode.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int g_pass = 0, g_fail = 0;
static double g_worst_err = 0.0, g_worst_time = 0.0;
static size_t g_worst_arena = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

typedef struct { int w, h; uint8_t *p; } img_t;

static img_t img_new(int w, int h) {
    img_t im;
    im.w = w; im.h = h;
    im.p = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!im.p) { fprintf(stderr, "out of memory\n"); exit(2); }
    memset(im.p, 0, (size_t)w * (size_t)h);
    return im;
}
static void img_free(img_t *im) { free(im->p); im->p = NULL; }

static uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }
static uint32_t lcg(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return *s; }

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

/* Deterministic, radially rich scene (sinusoids + fine texture). */
static img_t make_scene(int w, int h, uint32_t seed) {
    img_t im = img_new(w, h);
    uint32_t s = seed | 1u;
    double p1 = (double)(seed % 17) * 0.37 + 0.2;
    double p2 = (double)(seed % 29) * 0.23 + 0.7;
    double p3 = (double)(seed % 13) * 0.51 + 0.1;
    int x, y;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            double v = 128.0
                + 40.0 * sin(x * 0.061 + p1) * cos(y * 0.047 + p2)
                + 22.0 * sin((x + y) * 0.023 + p3)
                + 16.0 * sin(x * 0.23 + p2) * sin(y * 0.19 + p1)
                + 9.0 * sin(x * 0.71 + y * 0.53 + p3);
            v += (int)((lcg(&s) >> 16) & 31) - 15;
            im.p[(size_t)y * w + x] = clamp8((int)lrint(v));
        }
    }
    return im;
}

static img_t make_scene_fast(int w, int h, uint32_t seed) {
    img_t im = img_new(w, h);
    int x, y;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t a = (uint32_t)(x >> 5) * 374761393u +
                         (uint32_t)(y >> 5) * 668265263u + seed * 2246822519u;
            uint32_t b = (uint32_t)(x >> 3) * 2654435761u +
                         (uint32_t)(y >> 3) * 2246822519u + seed * 3266489917u;
            uint32_t c = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
            uint32_t d = (uint32_t)(x >> 7) * 2654435761u +
                         (uint32_t)(y >> 7) * 2246822519u + seed * 3266489917u;
            int vlow = (int)((d >> 24) & 0xffu) - 128;
            int low = (int)((a >> 24) & 0xffu) - 128;
            int mid = (int)((b >> 24) & 0xffu) - 128;
            int fine = (int)(c & 31u) - 15;
            vlow = vlow * 55 / 128;
            low = low * 30 / 128;
            mid = mid * 14 / 128;
            im.p[(size_t)y * w + x] = clamp8(128 + vlow + low + mid + fine / 2);
        }
    }
    return im;
}

/* Independent uniform noise: decorrelated with any other realisation, so it is
 * a hard negative control for frame acceptance. */
static img_t make_noise_field(int w, int h, uint32_t seed) {
    img_t im = img_new(w, h);
    uint32_t s = seed | 1u;
    int i, n = w * h;
    for (i = 0; i < n; i++)
        im.p[i] = (uint8_t)((lcg(&s) >> 16) & 0xffu);
    return im;
}

static int px_clamped(const img_t *im, int x, int y) {
    if (x < 0) x = 0; else if (x >= im->w) x = im->w - 1;
    if (y < 0) y = 0; else if (y >= im->h) y = im->h - 1;
    return im->p[(size_t)y * im->w + x];
}

static double bilinear_clamped(const img_t *im, double x, double y) {
    int x0 = (int)floor(x), y0 = (int)floor(y);
    double fx = x - x0, fy = y - y0;
    double a = px_clamped(im, x0, y0), b = px_clamped(im, x0 + 1, y0);
    double c = px_clamped(im, x0, y0 + 1), d = px_clamped(im, x0 + 1, y0 + 1);
    double top = a + (b - a) * fx;
    double bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}

/* src(q) = ref(R^-1(q - c - t) + c), i.e. src moved by +t and rotated by
 * +theta about the image centre (positive is clockwise on screen). */
static img_t warp_image(const img_t *ref, double tx, double ty, double theta_deg) {
    img_t out = img_new(ref->w, ref->h);
    double th = theta_deg * M_PI / 180.0;
    double c = cos(th), s = sin(th);
    double cx = ref->w / 2.0, cy = ref->h / 2.0;
    int x, y;
    for (y = 0; y < ref->h; y++) {
        for (x = 0; x < ref->w; x++) {
            double dx = x - cx - tx, dy = y - cy - ty;
            double u = c * dx + s * dy + cx;
            double v = -s * dx + c * dy + cy;
            out.p[(size_t)y * ref->w + x] = clamp8((int)lrint(bilinear_clamped(ref, u, v)));
        }
    }
    return out;
}

static img_t shift_int(const img_t *ref, int tx, int ty) {
    img_t out = img_new(ref->w, ref->h);
    int x, y;
    for (y = 0; y < ref->h; y++)
        for (x = 0; x < ref->w; x++)
            out.p[(size_t)y * ref->w + x] = (uint8_t)px_clamped(ref, x - tx, y - ty);
    return out;
}

static void apply_exposure(img_t *im, double gain, double offset) {
    size_t i, n = (size_t)im->w * im->h;
    for (i = 0; i < n; i++)
        im->p[i] = clamp8((int)lrint(im->p[i] * gain + offset));
}

static void add_noise(img_t *im, double sigma, uint32_t seed) {
    size_t i, n = (size_t)im->w * im->h;
    uint32_t s = seed | 1u;
    for (i = 0; i < n; i++) {
        double u = ((double)((lcg(&s) >> 8) & 0xffffu) / 65535.0) - 0.5;
        double v = im->p[i] + u * sigma * 3.464101615;
        im->p[i] = clamp8((int)lrint(v));
    }
}

/* Overwrite a rectangle with content shifted by the global motion plus an
 * extra local motion (a moving subject). */
static void add_moving_subject(img_t *src, const img_t *ref,
                               double tx, double ty,
                               int rx, int ry, int rw, int rh,
                               double ex, double ey) {
    int x, y;
    for (y = ry; y < ry + rh && y < src->h; y++) {
        for (x = rx; x < rx + rw && x < src->w; x++) {
            double u = x - (tx + ex), v = y - (ty + ey);
            src->p[(size_t)y * src->w + x] =
                clamp8((int)lrint(bilinear_clamped(ref, u, v)));
        }
    }
}

static int run_reg(const img_t *ref, const img_t *src, const sl_reg_params *p,
                   sl_reg_result *r, sl_reg_tile_info *tiles, int cap,
                   size_t *arena_out, double *ms_out) {
    size_t bytes = sl_reg_arena_bytes(ref->w, ref->h, p, NULL, NULL);
    void *arena;
    double t0, t1;
    int rc;
    if (bytes == 0) return -1;
    arena = malloc(bytes);
    if (!arena) return -1;
    t0 = now_ms();
    rc = sl_reg_estimate(ref->p, ref->w, src->p, src->w,
                         ref->w, ref->h, p, arena, bytes, r, tiles, cap);
    t1 = now_ms();
    free(arena);
    if (arena_out) *arena_out = bytes;
    if (ms_out) *ms_out = t1 - t0;
    if (bytes > g_worst_arena) g_worst_arena = bytes;
    if (t1 - t0 > g_worst_time) g_worst_time = t1 - t0;
    return rc;
}

static double trans_err(const sl_reg_result *r, double tx, double ty) {
    double dx = r->dx_milli / 1000.0, dy = r->dy_milli / 1000.0;
    return hypot(dx - tx, dy - ty);
}
static double rot_err_deg(const sl_reg_result *r, double deg) {
    return fabs((r->rot_microrad / 1000000.0) * 180.0 / M_PI - deg);
}

static void report(const char *name, const sl_reg_result *r,
                   double err, double ms, size_t arena) {
    printf("  %-34s dx=%8.3f dy=%8.3f rot=%7.3f deg  err=%6.3f px  "
           "conf=%4d motion=%4d res=%4d  %7.2f ms  arena=%zu\n",
           name, r->dx_milli / 1000.0, r->dy_milli / 1000.0,
           r->rot_microrad / 1e6 * 180.0 / M_PI, err,
           r->confidence, r->motion_milli, r->residual_milli, ms, arena);
}

static void test_translation(void) {
    static const double cases[][2] = {
        { 0.0, 0.0 }, { 17.0, -11.0 }, { -23.0, 9.0 },
        { 3.4, -2.6 }, { -7.75, 5.25 }, { 31.0, 24.0 }
    };
    sl_reg_params p;
    img_t ref;
    size_t i;
    printf("translation / subpixel\n");
    sl_reg_params_default(&p);
    ref = make_scene(640, 480, 12345u);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        img_t src = warp_image(&ref, cases[i][0], cases[i][1], 0.0);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0, err;
        int rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "estimate returns 0");
        err = trans_err(&r, cases[i][0], cases[i][1]);
        if (err > g_worst_err) g_worst_err = err;
        report("translation", &r, err, ms, arena);
        CHECK(err < 0.20, "translation error < 0.20 px");
        CHECK(rot_err_deg(&r, 0.0) < 0.05, "rotation stays near zero");
        CHECK(r.accepted, "frame accepted");
        CHECK(r.confidence >= 700, "confidence high on clean pair");
        img_free(&src);
    }
    img_free(&ref);
}

/* An exact integer match has no sub-pixel residual: identical frames and
 * integer shifts must register exactly (no bias from the SAD parabola). */
static void test_exact_match(void) {
    static const int shifts[][2] = { { 0, 0 }, { 5, -3 }, { -12, 7 } };
    uint32_t seeds[] = { 12345u, 777u };
    sl_reg_params p;
    size_t si, i;
    printf("exact integer match\n");
    sl_reg_params_default(&p);
    for (si = 0; si < sizeof(seeds) / sizeof(seeds[0]); si++) {
        img_t ref = make_scene(640, 480, seeds[si]);
        for (i = 0; i < sizeof(shifts) / sizeof(shifts[0]); i++) {
            img_t src = shift_int(&ref, shifts[i][0], shifts[i][1]);
            sl_reg_result r;
            size_t arena = 0;
            double ms = 0;
            int rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
            CHECK(rc == 0, "estimate returns 0");
            report("exact", &r, trans_err(&r, shifts[i][0], shifts[i][1]), ms, arena);
            if (shifts[i][0] == 0 && shifts[i][1] == 0) {
                CHECK(r.dx_milli == 0 && r.dy_milli == 0 && r.rot_microrad == 0,
                      "identical frames register exactly");
            } else {
                /* Tiles touching the edge-clamped border are not exact matches. */
                CHECK(trans_err(&r, shifts[i][0], shifts[i][1]) <= 0.005,
                      "integer shift within 0.005 px");
                CHECK(fabs(rot_err_deg(&r, 0.0)) <= 0.005, "integer shift rotation within 0.005 deg");
            }
            img_free(&src);
        }
        img_free(&ref);
    }
}

static void test_rotation(void) {
    static const double cases[][3] = {
        { 1.0, 6.0, -4.0 }, { -1.5, -9.0, 7.0 }, { 2.0, 12.0, -6.0 }
    };
    sl_reg_params p;
    img_t ref;
    size_t i;
    printf("rotation\n");
    sl_reg_params_default(&p);
    ref = make_scene(640, 480, 777u);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        img_t src = warp_image(&ref, cases[i][1], cases[i][2], cases[i][0]);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0, err, rerr;
        int rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "estimate returns 0");
        err = trans_err(&r, cases[i][1], cases[i][2]);
        rerr = rot_err_deg(&r, cases[i][0]);
        if (err > g_worst_err) g_worst_err = err;
        report("rotation", &r, err, ms, arena);
        printf("      rotation error %.3f deg\n", rerr);
        CHECK(rerr < 0.15, "rotation error < 0.15 deg");
        CHECK(err < 0.60, "centre translation error < 0.60 px");
        CHECK(r.accepted, "rotated frame accepted");
        img_free(&src);
    }
    img_free(&ref);
}

static void test_exposure(void) {
    static const double cases[][2] = { { 1.40, 18.0 }, { 0.65, -10.0 }, { 1.80, 0.0 } };
    sl_reg_params p;
    img_t ref;
    size_t i;
    printf("exposure differences\n");
    sl_reg_params_default(&p);
    ref = make_scene(640, 480, 4242u);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        img_t src = warp_image(&ref, 9.25, -6.5, 0.0);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0, err;
        int rc;
        apply_exposure(&src, cases[i][0], cases[i][1]);
        rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "estimate returns 0");
        err = trans_err(&r, 9.25, -6.5);
        if (err > g_worst_err) g_worst_err = err;
        report("exposure", &r, err, ms, arena);
        CHECK(err < 0.30, "translation error < 0.30 px under exposure change");
        CHECK(r.accepted, "exposure-different frame accepted");
        img_free(&src);
    }
    img_free(&ref);
}

static void test_noise(void) {
    static const double sigmas[] = { 4.0, 8.0, 14.0 };
    sl_reg_params p;
    img_t ref;
    size_t i;
    printf("sensor noise\n");
    sl_reg_params_default(&p);
    ref = make_scene(640, 480, 909u);
    for (i = 0; i < sizeof(sigmas) / sizeof(sigmas[0]); i++) {
        img_t src = warp_image(&ref, -13.6, 8.25, 0.0);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0, err;
        int rc;
        add_noise(&src, sigmas[i], 1000u + (uint32_t)i);
        rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "estimate returns 0");
        err = trans_err(&r, -13.6, 8.25);
        if (err > g_worst_err) g_worst_err = err;
        report("noise", &r, err, ms, arena);
        CHECK(err < 0.35, "translation error < 0.35 px under noise");
        if (sigmas[i] <= 8.0) CHECK(r.accepted, "moderate noise frame accepted");
        img_free(&src);
    }
    img_free(&ref);
}

static void test_motion(void) {
    sl_reg_params p;
    img_t ref;
    printf("local motion / moving subject\n");
    sl_reg_params_default(&p);
    ref = make_scene(640, 480, 31337u);
    {
        img_t src = warp_image(&ref, 12.0, -8.0, 0.0);
        sl_reg_tile_info tiles[SL_REG_MAX_TILES];
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0, err;
        int rc, i, moving = 0;
        add_moving_subject(&src, &ref, 12.0, -8.0, 350, 250, 120, 90, 24.0, 15.0);
        rc = run_reg(&ref, &src, &p, &r, tiles, SL_REG_MAX_TILES, &arena, &ms);
        CHECK(rc == 0, "estimate returns 0");
        err = trans_err(&r, 12.0, -8.0);
        if (err > g_worst_err) g_worst_err = err;
        report("moving subject (small)", &r, err, ms, arena);
        for (i = 0; i < r.textured && i < SL_REG_MAX_TILES; i++)
            if (tiles[i].moving) moving++;
        printf("      moving tiles %d / %d textured, tile map entries %d\n",
               moving, r.textured, r.textured);
        CHECK(err < 0.60, "global translation survives a small subject");
        CHECK(r.motion_milli > 20, "local motion reported");
        CHECK(moving > 0, "at least one tile flagged moving");
        CHECK(r.accepted, "small moving subject still accepted");
        img_free(&src);
    }
    {
        img_t src = warp_image(&ref, 12.0, -8.0, 0.0);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0;
        int rc;
        add_moving_subject(&src, &ref, 12.0, -8.0, 150, 120, 320, 260, 30.0, -18.0);
        rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "estimate returns 0");
        report("moving subject (large)", &r, -1.0, ms, arena);
        CHECK(r.motion_milli > 250, "large subject exceeds the motion budget");
        CHECK(!r.accepted, "large moving subject rejects the frame");
        img_free(&src);
    }
    img_free(&ref);
}

static void test_rejection(void) {
    sl_reg_params p;
    printf("frame rejection\n");
    sl_reg_params_default(&p);
    {
        img_t ref = img_new(640, 480);
        img_t src = img_new(640, 480);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0;
        int rc;
        memset(ref.p, 128, (size_t)ref.w * ref.h);
        memset(src.p, 128, (size_t)src.w * src.h);
        rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "flat frame returns 0");
        report("flat frame", &r, -1.0, ms, arena);
        CHECK(r.confidence == 0, "flat frame has zero confidence");
        CHECK(!r.accepted, "flat frame rejected");
        img_free(&ref);
        img_free(&src);
    }
    {
        img_t ref = make_noise_field(640, 480, 100u);
        img_t src = make_noise_field(640, 480, 200u);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0;
        int rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "unrelated frame returns 0");
        report("unrelated content", &r, -1.0, ms, arena);
        CHECK(!r.accepted, "unrelated frame rejected");
        img_free(&ref);
        img_free(&src);
    }
    {
        img_t ref = make_scene(640, 480, 55u);
        img_t src = warp_image(&ref, 5.0, 5.0, 0.0);
        sl_reg_result r;
        size_t arena = 0;
        double ms = 0;
        int rc, i;
        for (i = 0; i < src.w * src.h; i++) src.p[i] = 255;
        rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "clipped frame returns 0");
        report("clipped frame", &r, -1.0, ms, arena);
        CHECK(!r.accepted, "clipped frame rejected");
        img_free(&ref);
        img_free(&src);
    }
}

static void test_bounds(void) {
    sl_reg_params p;
    img_t ref, src;
    sl_reg_result r;
    size_t bytes;
    int scale = 0, levels = 0;
    printf("bounds and bounded memory\n");
    sl_reg_params_default(&p);
    ref = make_scene(640, 480, 71u);
    src = warp_image(&ref, 10.0, -6.0, 0.0);

    bytes = sl_reg_arena_bytes(ref.w, ref.h, &p, &scale, &levels);
    CHECK(bytes > 0, "arena size query succeeds");
    CHECK(scale == 1 && levels >= 3, "default working scale/pyramid");

    {
        void *arena = malloc(bytes);
        int rc = sl_reg_estimate(ref.p, ref.w, src.p, src.w,
                                 ref.w, ref.h, &p, arena, bytes - 1, &r, NULL, 0);
        CHECK(rc == -1, "undersized arena is refused");
        rc = sl_reg_estimate(NULL, ref.w, src.p, src.w, ref.w, ref.h,
                             &p, arena, bytes, &r, NULL, 0);
        CHECK(rc == -1, "NULL reference is refused");
        rc = sl_reg_estimate(ref.p, ref.w - 1, src.p, src.w, ref.w, ref.h,
                             &p, arena, bytes, &r, NULL, 0);
        CHECK(rc == -1, "short stride is refused");
        free(arena);
    }

    {
        sl_reg_params q;
        sl_reg_result r2;
        size_t arena = 0;
        double ms = 0, err;
        int rc;
        sl_reg_params_default(&q);
        q.max_dim = 320;
        rc = run_reg(&ref, &src, &q, &r2, NULL, 0, &arena, &ms);
        CHECK(rc == 0, "bounded-resolution estimate succeeds");
        err = trans_err(&r2, 10.0, -6.0);
        report("max_dim=320", &r2, err, ms, arena);
        CHECK(r2.scale == 2, "input downsampled by 2");
        CHECK(err < 0.60, "bounded resolution translation error < 0.60 px");
        CHECK(arena < bytes, "bounded arena is smaller");
    }
    {
        /* deep pyramid on a small frame: the search border must stay inside */
        img_t sref = make_scene(64, 48, 777u), ssrc = warp_image(&sref, 7.0, -4.2, 0.0);
        sl_reg_params q;
        sl_reg_result r3;
        sl_reg_params_default(&q);
        q.levels = 6; q.search = 32; q.refine_search = 16;
        CHECK(run_reg(&sref, &ssrc, &q, &r3, NULL, 0, NULL, NULL) == 0,
              "small frame with deep pyramid searches inside the border");
        img_free(&sref);
        img_free(&ssrc);
    }
    img_free(&ref);
    img_free(&src);
}

static void test_large(void) {
    sl_reg_params p;
    img_t ref, src;
    sl_reg_result r;
    size_t arena = 0;
    double ms = 0, err;
    int rc, scale = 0;
    printf("full-resolution input (3504x2336)\n");
    sl_reg_params_default(&p);
    ref = make_scene_fast(3504, 2336, 88u);
    src = shift_int(&ref, 40, -32);
    rc = run_reg(&ref, &src, &p, &r, NULL, 0, &arena, &ms);
    CHECK(rc == 0, "full-resolution estimate succeeds");
    (void)sl_reg_arena_bytes(ref.w, ref.h, &p, &scale, NULL);
    err = trans_err(&r, 40.0, -32.0);
    report("3504x2336", &r, err, ms, arena);
    printf("      working scale=%d, arena=%zu B (%.1f KiB), input=%.1f MiB/frame\n",
           scale, arena, arena / 1024.0,
           (double)ref.w * ref.h / (1024.0 * 1024.0));
    CHECK(scale == 8, "3504-wide input downsamples by 8");
    CHECK(arena < 1024 * 1024, "arena stays below 1 MiB");
    CHECK(err < 1.5, "full-resolution error < 1.5 input px");
    img_free(&ref);
    img_free(&src);
}

static int load_pair(const char *env, img_t *a, img_t *b) {
    char buf[1024], *comma;
    const char *first = getenv(env);
    if (!first || !*first) return 0;
    snprintf(buf, sizeof buf, "%s", first);
    comma = strchr(buf, ',');
    if (!comma) { printf("  %s must be 'ref,src'\n", env); return -1; }
    *comma = 0;
    if (strstr(env, "CR2")) {
        sl_image *ia = NULL, *ib = NULL;
        int x, y;
        if (sl_cr2_decode_file(buf, &ia) != 0 ||
            sl_cr2_decode_file(comma + 1, &ib) != 0) {
            if (ia) sl_image_free(ia);
            printf("  could not decode CR2 pair (is dcraw installed?)\n");
            return -1;
        }
        a->w = ia->w; a->h = ia->h;
        b->w = ib->w; b->h = ib->h;
        a->p = (uint8_t *)malloc((size_t)a->w * a->h);
        b->p = (uint8_t *)malloc((size_t)b->w * b->h);
        if (!a->p || !b->p) return -1;
        for (y = 0; y < a->h; y++)
            for (x = 0; x < a->w; x++) {
                size_t i = ((size_t)y * a->w + x) * 3;
                a->p[(size_t)y * a->w + x] = (uint8_t)((ia->data[i] * 77 +
                    ia->data[i + 1] * 150 + ia->data[i + 2] * 29) >> 8);
            }
        for (y = 0; y < b->h; y++)
            for (x = 0; x < b->w; x++) {
                size_t i = ((size_t)y * b->w + x) * 3;
                b->p[(size_t)y * b->w + x] = (uint8_t)((ib->data[i] * 77 +
                    ib->data[i + 1] * 150 + ib->data[i + 2] * 29) >> 8);
            }
        sl_image_free(ia);
        sl_image_free(ib);
        return 1;
    } else {
        sl_image *ia = sl_image_read_ppm(buf);
        sl_image *ib = sl_image_read_ppm(comma + 1);
        int x, y;
        if (!ia || !ib) {
            if (ia) sl_image_free(ia);
            printf("  could not read PPM pair\n");
            return -1;
        }
        a->w = ia->w; a->h = ia->h;
        b->w = ib->w; b->h = ib->h;
        a->p = (uint8_t *)malloc((size_t)a->w * a->h);
        b->p = (uint8_t *)malloc((size_t)b->w * b->h);
        if (!a->p || !b->p) return -1;
        for (y = 0; y < a->h; y++)
            for (x = 0; x < a->w; x++) {
                size_t i = ((size_t)y * a->w + x) * 3;
                a->p[(size_t)y * a->w + x] = (uint8_t)((ia->data[i] * 77 +
                    ia->data[i + 1] * 150 + ia->data[i + 2] * 29) >> 8);
            }
        for (y = 0; y < b->h; y++)
            for (x = 0; x < b->w; x++) {
                size_t i = ((size_t)y * b->w + x) * 3;
                b->p[(size_t)y * b->w + x] = (uint8_t)((ib->data[i] * 77 +
                    ib->data[i + 1] * 150 + ib->data[i + 2] * 29) >> 8);
            }
        sl_image_free(ia);
        sl_image_free(ib);
        return 1;
    }
}

static void test_real_pair(void) {
    img_t a, b;
    sl_reg_params p;
    sl_reg_result r;
    size_t arena = 0;
    double ms = 0;
    int rc, loaded;
    printf("real sequence\n");
    sl_reg_params_default(&p);
    loaded = load_pair("SL_TEST_CR2_PAIR", &a, &b);
    if (loaded == 0) loaded = load_pair("SL_REG_PPM_PAIR", &a, &b);
    if (loaded == 0) {
        printf("  SKIP: set SL_TEST_CR2_PAIR=ref.cr2,src.cr2 "
               "(or SL_REG_PPM_PAIR=ref.ppm,src.ppm)\n");
        return;
    }
    CHECK(loaded > 0, "real sequence decoded");
    if (loaded < 0) return;
    CHECK(a.w == b.w && a.h == b.h, "real pair dimensions match");
    if (a.w != b.w || a.h != b.h) {
        img_free(&a);
        img_free(&b);
        return;
    }
    rc = run_reg(&a, &b, &p, &r, NULL, 0, &arena, &ms);
    CHECK(rc == 0, "real sequence estimate succeeds");
    report("real pair", &r, -1.0, ms, arena);
    /* A real pair has no ground truth. It must either produce usable
     * confidence or be a decisive rejection (decorrelated/flat), not a silent
     * zero. Set SL_REG_EXPECT_ACCEPT=1 for a known handheld sequence. */
    CHECK(r.confidence > 0 || r.motion_milli > 500 || r.residual_milli > 500,
          "real pair produced a decisive estimate or rejection");
    if (getenv("SL_REG_EXPECT_ACCEPT"))
        CHECK(r.accepted, "real pair accepted (SL_REG_EXPECT_ACCEPT)");
    CHECK(abs(r.dx_milli) < 2000000 && abs(r.dy_milli) < 2000000,
          "real pair displacement is plausible");
    img_free(&a);
    img_free(&b);
}

static void run_bench(void) {
    struct bench_case { int w, h; double tx, ty; int iters; int large; };
    static const struct bench_case cases[] = {
        { 320, 240, 5.5, -3.25, 40, 0 },
        { 640, 480, 12.5, -7.25, 20, 0 },
        { 3504, 2336, 40.0, -32.0, 5, 1 }
    };
    size_t c;
    printf("== subpixel registration benchmark [HOST] ==\n");
    for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const struct bench_case *b = &cases[c];
        sl_reg_params p;
        img_t ref, src;
        sl_reg_result r;
        size_t bytes;
        void *arena;
        double best = 1e9, total = 0.0, err;
        int i, rc = -1;
        sl_reg_params_default(&p);
        ref = b->large ? make_scene_fast(b->w, b->h, 5u)
                       : make_scene(b->w, b->h, 5u);
        src = b->large ? shift_int(&ref, (int)b->tx, (int)b->ty)
                       : warp_image(&ref, b->tx, b->ty, 0.0);
        bytes = sl_reg_arena_bytes(ref.w, ref.h, &p, NULL, NULL);
        arena = malloc(bytes);
        for (i = 0; i < b->iters; i++) {
            double t0 = now_ms();
            rc = sl_reg_estimate(ref.p, ref.w, src.p, src.w, ref.w, ref.h,
                                 &p, arena, bytes, &r, NULL, 0);
            {
                double dt = now_ms() - t0;
                total += dt;
                if (dt < best) best = dt;
            }
        }
        free(arena);
        err = trans_err(&r, b->tx, b->ty);
        printf("  %4dx%-4d  best %7.2f ms  mean %7.2f ms  err %6.3f px  "
               "conf %4d  arena %zu B\n",
               b->w, b->h, best, total / b->iters, err, r.confidence, bytes);
        CHECK(rc == 0, "benchmark estimate succeeds");
        img_free(&ref);
        img_free(&src);
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--bench") == 0) {
        run_bench();
        printf("== %d passed, %d failed ==\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    printf("== Silver Lantern experimental subpixel registration [HOST] ==\n");
    test_translation();
    test_exact_match();
    test_rotation();
    test_exposure();
    test_noise();
    test_motion();
    test_rejection();
    test_bounds();
    test_large();
    test_real_pair();

    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    printf("worst alignment error %.3f px; worst single-call time %.2f ms; "
           "largest arena %zu B (%zu KiB)\n",
           g_worst_err, g_worst_time, g_worst_arena, g_worst_arena / 1024);
    printf("NOTE: [HOST] evidence only; not EOS 30D camera evidence.\n");
    return g_fail ? 1 : 0;
}
