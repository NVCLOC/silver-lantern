/* test_hdr.c — host regression tests for engine/experimental/hdr.
 *
 * Synthetic RAW brackets with analytic ground-truth radiance, including a
 * known step wedge, smooth HDR gradients, controlled exposure sets, moving
 * subjects and real sl_reg_estimate() registration. Every mechanism has a
 * control that must fail when it is disabled.
 *
 * These are [HOST] tests only; they are not camera evidence.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "sl_hdr.h"
#include "../sequence/sl_seq_policy.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

#define MAX_FRAMES 64

enum {
    SC_WEDGE = 0,
    SC_GRADIENT = 1,
    SC_TEXTURE = 2,
    SC_MOTION = 3
};

typedef struct {
    int w, h, n;
    int scene;
    sl_hdr_frame_t frames[MAX_FRAMES];
    double true_dx[MAX_FRAMES];
    double true_dy[MAX_FRAMES];
    uint32_t seed;
    double noise;               /* normalized read noise sigma */
    uint64_t moving_mask;
    double move_value;
    int patch_x0, patch_y0, patch_x1, patch_y1;
    int fail_frame, fail_y;
} synth_t;

typedef struct {
    int w, h;
    double *rad;
    uint16_t *disp;
    int calls;
    int disp_calls;
    int abort_after;
    int display;
} capture_t;

static const double wedge_level[8] = {
    0.002, 0.008, 0.03, 0.12, 0.5, 2.0, 8.0, 32.0
};

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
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

/* Triangular-ish deterministic noise in [-1,1]. */
static double noise_at(const synth_t *s, int f, int x, int y, int c)
{
    double a = (double)(hash_u32((uint32_t)x, (uint32_t)y,
                                 (uint32_t)(c * 977 + f), s->seed) & 0xffffu)
               / 65535.0;
    double b = (double)(hash_u32((uint32_t)y, (uint32_t)x,
                                 (uint32_t)(c * 613 + f * 7 + 1),
                                 s->seed ^ 0xa5a5a5a5u) & 0xffffu) / 65535.0;
    return (a + b - 1.0);
}

static int in_patch(const synth_t *s, double x, double y)
{
    return x >= s->patch_x0 && x < s->patch_x1 &&
           y >= s->patch_y0 && y < s->patch_y1;
}

static void scene_color(int scene, int band, double x, double y, int c,
                        double *mul)
{
    double v = 1.0;
    if (scene == SC_WEDGE) {
        v = (c == 0) ? 1.0 : (c == 1 ? 0.72 + 0.08 * (band & 1)
                                     : 0.50 + 0.06 * (band % 3));
    } else if (scene == SC_MOTION) {
        v = (c == 0) ? 1.0 : (c == 1 ? 0.85 : 0.70);
    } else {
        v = (c == 0) ? 1.0 : (c == 1 ? 0.88 : 0.74);
        v *= 0.9 + 0.1 * y / 64.0;
        (void)x;
    }
    *mul = v;
}

static double static_radiance(const synth_t *s, double x, double y, int c)
{
    double mul, v;
    int ix = (int)floor(x);
    int iy = (int)floor(y);
    if (ix < 0) ix = 0;
    if (iy < 0) iy = 0;
    if (ix >= s->w) ix = s->w - 1;
    if (iy >= s->h) iy = s->h - 1;

    if (s->scene == SC_WEDGE) {
        int band = ix * 8 / s->w;
        if (band > 7) band = 7;
        scene_color(s->scene, band, x, y, c, &mul);
        return wedge_level[band] * mul;
    }
    if (s->scene == SC_GRADIENT) {
        v = 0.003 * pow(1000.0, (double)ix / (double)(s->w - 1));
        v *= 0.8 + 0.2 * (double)iy / (double)(s->h - 1);
    } else if (s->scene == SC_TEXTURE) {
        double tex = ((hash_u32((uint32_t)(ix >> 2), (uint32_t)(iy >> 2),
                                7u, s->seed) & 1u) ? 1.0 : -1.0) * 0.06;
        v = 0.15 + 0.05 * sin(2.0 * M_PI * x / 7.0)
                 + 0.03 * cos(2.0 * M_PI * y / 9.0)
                 + 0.02 * sin(2.0 * M_PI * (x + y) / 5.0) + tex;
        if (v < 0.01) v = 0.01;
    } else {
        v = 0.05 + 0.03 * (double)ix / (double)(s->w - 1)
                 + 0.02 * (double)iy / (double)(s->h - 1);
    }
    scene_color(s->scene, 0, x, y, c, &mul);
    return v * mul;
}

static double frame_radiance(const synth_t *s, int f, double sx, double sy,
                             int c)
{
    double x = sx - s->true_dx[f];
    double y = sy - s->true_dy[f];
    if (s->scene == SC_MOTION &&
        (s->moving_mask & ((uint64_t)1u << f)) && in_patch(s, x, y))
        return s->move_value;
    return static_radiance(s, x, y, c);
}

static int synth_read_raw(void *vctx, int f, int y, int x0, int count,
                          uint16_t *dst)
{
    synth_t *s = (synth_t *)vctx;
    int i, c;
    if (f == s->fail_frame && y == s->fail_y) return 1;
    for (i = 0; i < count; i++) {
        int x = x0 + i;
        for (c = 0; c < 3; c++) {
            double L = frame_radiance(s, f, (double)x, (double)y, c);
            double e = s->frames[f].exposure;
            double black = s->frames[f].black_level;
            double white = s->frames[f].white_level;
            double sigma = ((double)white - black);
            double raw = L * e;
            long code;
            raw += noise_at(s, f, x, y, c) * s->noise;
            raw = clampd(raw, 0.0, 1.0);
            code = lround(black + raw * sigma);
            if (code < 0) code = 0;
            if (code > 65535) code = 65535;
            dst[(size_t)i * 3 + (size_t)c] = (uint16_t)code;
        }
    }
    return 0;
}

static int cap_write_radiance(void *vctx, int x, int y, int w, int h,
                              const double *rgb)
{
    capture_t *c = (capture_t *)vctx;
    int j;
    for (j = 0; j < h; j++)
        memcpy(c->rad + ((size_t)(y + j) * (size_t)c->w + (size_t)x) * 3,
               rgb + (size_t)j * (size_t)w * 3,
               (size_t)w * 3 * sizeof(double));
    c->calls++;
    if (c->abort_after > 0 && c->calls >= c->abort_after) return 1;
    return 0;
}

static int cap_write_display(void *vctx, int x, int y, int w, int h,
                             const uint16_t *rgb16)
{
    capture_t *c = (capture_t *)vctx;
    int j;
    for (j = 0; j < h; j++)
        memcpy(c->disp + ((size_t)(y + j) * (size_t)c->w + (size_t)x) * 3,
               rgb16 + (size_t)j * (size_t)w * 3,
               (size_t)w * 3 * sizeof(uint16_t));
    c->disp_calls++;
    return 0;
}

static capture_t cap_new(int w, int h)
{
    capture_t c;
    c.w = w; c.h = h;
    c.rad = (double *)calloc((size_t)w * (size_t)h * 3, sizeof(double));
    c.disp = (uint16_t *)calloc((size_t)w * (size_t)h * 3, sizeof(uint16_t));
    if (!c.rad || !c.disp) { fprintf(stderr, "out of memory\n"); exit(2); }
    c.calls = 0; c.disp_calls = 0; c.abort_after = 0; c.display = 1;
    return c;
}

static void cap_free(capture_t *c)
{
    free(c->rad); free(c->disp);
    c->rad = NULL; c->disp = NULL;
}

static int run_hdr(const synth_t *s, const sl_hdr_config_t *cfg,
                   capture_t *cap, sl_hdr_stats_t *stats)
{
    sl_hdr_source_t src;
    sl_hdr_sink_t sink;
    src.ctx = (void *)s;
    src.read_raw_row = synth_read_raw;
    sink.ctx = cap;
    sink.write_radiance = cap_write_radiance;
    sink.write_display = cap->display ? cap_write_display : NULL;
    return sl_hdr_process(cfg, s->frames, &src, &sink, stats);
}

static void synth_init(synth_t *s, int w, int h, int n, int scene)
{
    int i;
    memset(s, 0, sizeof(*s));
    s->w = w; s->h = h; s->n = n; s->scene = scene;
    s->seed = 1234567u;
    s->noise = 0.0006;
    s->fail_frame = -1;
    s->fail_y = -1;
    for (i = 0; i < n; i++) {
        sl_hdr_frame_init(&s->frames[i]);
        s->frames[i].exposure = pow(2.0, -6.0 + 2.0 * i);
        s->true_dx[i] = 0.0;
        s->true_dy[i] = 0.0;
    }
}

static void set_ev(synth_t *s, const double *ev, int n)
{
    int i;
    for (i = 0; i < n; i++)
        s->frames[i].exposure = pow(2.0, ev[i]);
}

/* Mean absolute log2 radiance error over interior pixels. */
static double log_rmse(const synth_t *s, const capture_t *c)
{
    double sum = 0.0;
    int count = 0, x, y, ch;
    for (y = 2; y < s->h - 2; y++) {
        for (x = 2; x < s->w - 2; x++) {
            for (ch = 0; ch < 3; ch++) {
                double truth = static_radiance(s, x, y, ch);
                double out = c->rad[((size_t)y * s->w + x) * 3 + ch];
                double d;
                if (truth <= 1e-7 || out <= 0.0) continue;
                d = log2(out / truth);
                sum += d * d;
                count++;
            }
        }
    }
    return count ? sqrt(sum / count) : 0.0;
}

static double patch_ghost_mae(const synth_t *s, const capture_t *c)
{
    double sum = 0.0;
    int count = 0, x, y, ch;
    for (y = s->patch_y0 + 1; y < s->patch_y1 - 1; y++) {
        for (x = s->patch_x0 + 1; x < s->patch_x1 - 1; x++) {
            for (ch = 0; ch < 3; ch++) {
                double truth = static_radiance(s, x, y, ch);
                double out = c->rad[((size_t)y * s->w + x) * 3 + ch];
                sum += fabs(out - truth);
                count++;
            }
        }
    }
    return count ? sum / count : 0.0;
}

static double patch_rel_error(const synth_t *s, const capture_t *c,
                              int x0, int x1, int y0, int y1)
{
    double sum = 0.0, tsum = 0.0;
    int count = 0, x, y, ch;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            for (ch = 0; ch < 3; ch++) {
                double truth = static_radiance(s, x, y, ch);
                double out = c->rad[((size_t)y * s->w + x) * 3 + ch];
                sum += fabs(out - truth);
                tsum += truth;
                count++;
            }
        }
    }
    (void)count;
    return tsum > 0.0 ? sum / tsum : 0.0;
}

/* ---- configuration, policy and weighting ------------------------------- */

static void test_config_policy_weight(void)
{
    sl_hdr_config_t cfg;
    sl_hdr_frame_t f;
    sl_reg_result reg;
    sl_hdr_config_t wcfg;

    CHECK(SL_HDR_CAMERA_MAX_FRAMES == 8, "camera policy is eight exposures");
    CHECK(SL_HDR_CAMERA_MAX_FRAMES == SL_SEQ_CAMERA_MAX_EXPOSURES,
          "camera policy agrees with sequence policy");
    CHECK(SL_HDR_MAX_FRAMES == SL_SEQ_SLN_MAX_EXPOSURES,
          "desktop maximum agrees with SLN maximum");
    CHECK(SL_HDR_MIN_FRAMES == SL_SEQ_SLN_MIN_EXPOSURES,
          "minimum agrees with SLN minimum");
    CHECK(sl_hdr_max_frames(SL_HDR_POLICY_CAMERA) == 8, "max frames camera");
    CHECK(sl_hdr_max_frames(SL_HDR_POLICY_DESKTOP) == 64, "max frames desktop");
    CHECK(sl_hdr_max_frames((sl_hdr_policy_t)99) == 0, "unknown policy rejected");

    sl_hdr_config_init(&cfg, 100, 80, 5);
    CHECK(cfg.width == 100 && cfg.height == 80 && cfg.frames == 5, "config init");
    CHECK(cfg.enable_deghost == 1 && cfg.enable_alignment == 1, "config flags");
    CHECK(cfg.ref_frame == -1, "config reference auto");
    CHECK(fabs(cfg.tonemap_gamma - 2.2) < 1e-12, "config gamma");

    sl_hdr_frame_init(&f);
    CHECK(f.exposure == 1.0 && f.white_level == 65535.0, "frame init");
    CHECK(f.weight == FX_ONE && f.accepted == 1, "frame init confidence");

    memset(&reg, 0, sizeof(reg));
    reg.dx_milli = 1234;
    reg.dy_milli = -567;
    reg.confidence = 850;
    reg.accepted = 1;
    CHECK(sl_hdr_frame_from_registration(&f, &reg, NULL, 0) == 0,
          "registration adapter succeeds");
    CHECK(fabs(f.dx - 1.234) < 1e-12 && fabs(f.dy + 0.567) < 1e-12,
          "registration adapter copies subpixel displacement");
    CHECK(f.weight == (fx_t)((int64_t)850 * FX_ONE / 1000),
          "registration adapter copies confidence");
    CHECK(f.accepted == 1, "registration adapter copies acceptance");
    CHECK(sl_hdr_frame_from_registration(NULL, &reg, NULL, 0) == -1,
          "registration adapter rejects NULL");

    sl_hdr_config_init(&wcfg, 10, 10, 2);
    wcfg.enable_saturation = 0;
    wcfg.enable_shadow = 0;
    wcfg.enable_noise = 0;
    CHECK(sl_hdr_sample_weight(&wcfg, 0.5, 1.0) == 1.0,
          "all weighting disabled gives unit weight");
    CHECK(sl_hdr_sample_weight(&wcfg, 0.5, 0.0) == 0.0,
          "non-positive exposure has no weight");

    wcfg.enable_shadow = 1;
    wcfg.shadow_floor = 0.01;
    CHECK(sl_hdr_sample_weight(&wcfg, 0.001, 1.0) <
          0.2 * sl_hdr_sample_weight(&wcfg, 0.1, 1.0),
          "shadow weight suppresses near-black samples");
    wcfg.enable_shadow = 0;
    CHECK(fabs(sl_hdr_sample_weight(&wcfg, 0.001, 1.0) - 1.0) < 1e-12,
          "shadow control restores unit weight");

    wcfg.enable_saturation = 1;
    wcfg.saturation_start = 0.9;
    wcfg.saturation_end = 1.0;
    CHECK(sl_hdr_sample_weight(&wcfg, 1.0, 1.0) == 0.0,
          "saturation weight zero at white");
    CHECK(sl_hdr_sample_weight(&wcfg, 0.95, 1.0) <
          sl_hdr_sample_weight(&wcfg, 0.8, 1.0),
          "saturation weight ramps down");
    wcfg.enable_saturation = 0;
    CHECK(sl_hdr_sample_weight(&wcfg, 1.0, 1.0) == 1.0,
          "saturation control restores clipped weight");

    wcfg.enable_shadow = 0;
    wcfg.enable_noise = 1;
    wcfg.read_noise = 0.001;
    wcfg.shot_noise = 0.0;
    CHECK(fabs(sl_hdr_sample_weight(&wcfg, 0.5, 2.0) /
               sl_hdr_sample_weight(&wcfg, 0.5, 1.0) - 4.0) < 1e-9,
          "inverse-variance weight scales with exposure squared");
    wcfg.enable_noise = 0;
    CHECK(fabs(sl_hdr_sample_weight(&wcfg, 0.5, 2.0) /
               sl_hdr_sample_weight(&wcfg, 0.5, 1.0) - 1.0) < 1e-12,
          "noise control removes exposure-squared weighting");
}

/* ---- tone mapping ------------------------------------------------------ */

static void test_tone_mapping(void)
{
    sl_hdr_config_t cfg;
    int i;
    double prev;

    sl_hdr_config_init(&cfg, 16, 16, 2);
    cfg.tonemap = SL_HDR_TONEMAP_LINEAR;
    cfg.tonemap_gamma = 1.0;
    cfg.tonemap_white = 4.0;
    cfg.tonemap_exposure = 1.0;
    CHECK(fabs(sl_hdr_tonemap_channel(&cfg, 1.0) - 0.25) < 1e-12,
          "linear tone map divides by white");
    cfg.tonemap_exposure = 2.0;
    CHECK(fabs(sl_hdr_tonemap_channel(&cfg, 1.0) - 0.5) < 1e-12,
          "tone-map exposure gain is adjustable");
    cfg.tonemap_exposure = 1.0;
    cfg.tonemap_gamma = 2.2;
    CHECK(fabs(sl_hdr_tonemap_channel(&cfg, 1.0) - pow(0.25, 1.0 / 2.2)) <
          1e-12, "tone-map gamma is adjustable");

    cfg.tonemap = SL_HDR_TONEMAP_REINHARD;
    cfg.tonemap_gamma = 1.0;
    cfg.tonemap_white = 16.0;
    CHECK(fabs(sl_hdr_tonemap_channel(&cfg, 16.0) - 1.0) < 1e-9,
          "Reinhard maps white point to one");
    CHECK(sl_hdr_tonemap_channel(&cfg, 0.0) == 0.0, "tone map zero");
    prev = -1.0;
    for (i = 0; i < 200; i++) {
        double v = sl_hdr_tonemap_channel(&cfg, (double)i * 0.5);
        CHECK(v >= prev, "Reinhard monotonic");
        prev = v;
    }

    cfg.tonemap = SL_HDR_TONEMAP_FILMIC;
    CHECK(sl_hdr_tonemap_channel(&cfg, 0.0) == 0.0, "filmic zero");
    CHECK(fabs(sl_hdr_tonemap_channel(&cfg, 16.0) - 1.0) < 1e-9,
          "filmic maps white point to one");
    prev = -1.0;
    for (i = 0; i < 200; i++) {
        double v = sl_hdr_tonemap_channel(&cfg, (double)i * 0.5);
        CHECK(v >= prev, "filmic monotonic");
        prev = v;
    }

    {
        double rgb[3] = { 0.5, 1.0, 20.0 };
        uint16_t out[3];
        sl_hdr_tonemap_pixel(&cfg, rgb, out);
        CHECK(out[0] < out[1] && out[1] < out[2], "pixel tone map order");
        CHECK(out[2] == 65535, "pixel tone map reaches 16-bit white");
    }
}

/* ---- known reference step wedge ---------------------------------------- */

static void test_known_step_wedge(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t cap;
    sl_hdr_stats_t st;
    double ev[7] = { -6.0, -4.0, -2.0, 0.0, 2.0, 4.0, 6.0 };
    int band, rc, x, y, ch;
    double maxout = 0.0;

    synth_init(&s, 256, 96, 7, SC_WEDGE);
    set_ev(&s, ev, 7);
    sl_hdr_config_init(&cfg, s.w, s.h, s.n);
    cfg.tile_w = 64;
    cfg.tile_h = 32;

    cap = cap_new(s.w, s.h);
    rc = run_hdr(&s, &cfg, &cap, &st);
    CHECK(rc == SL_HDR_OK, "step wedge reconstruction succeeds");
    CHECK(st.frames_used == 7, "step wedge uses all frames");
    CHECK(st.tiles == 12, "step wedge tile count");
    CHECK(st.samples > 0, "step wedge sample count");
    CHECK(st.saturated > 0, "step wedge recorded saturation");
    CHECK(cap.calls == 12 && cap.disp_calls == 12, "step wedge callbacks");

    for (band = 0; band < 8; band++) {
        double err = patch_rel_error(&s, &cap, band * 32 + 6,
                                     band * 32 + 26, 32, 64);
        char msg[96];
        snprintf(msg, sizeof(msg), "step wedge band %d within 4%% (err %.4f)",
                 band, err);
        CHECK(err < 0.04, msg);
    }

    for (y = 2; y < s.h - 2; y++)
        for (x = 2; x < s.w - 2; x++)
            for (ch = 0; ch < 3; ch++) {
                double v = cap.rad[((size_t)y * s.w + x) * 3 + ch];
                if (v > maxout) maxout = v;
            }
    CHECK(maxout > 20.0, "HDR radiance exceeds the reference exposure range");
    CHECK(log_rmse(&s, &cap) < 0.05, "step wedge log radiance RMSE < 0.05");
    cap_free(&cap);
}

/* ---- exposure normalisation and alignment controls --------------------- */

static void test_exposure_and_alignment(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t cap;
    sl_hdr_stats_t st;
    double ev[3] = { -4.0, 0.0, 4.0 };
    double rmse_good, rmse_bad;
    int i;

    synth_init(&s, 192, 128, 3, SC_GRADIENT);
    set_ev(&s, ev, 3);
    sl_hdr_config_init(&cfg, s.w, s.h, s.n);
    cfg.tile_w = 48;
    cfg.tile_h = 32;

    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "exposure-normalised run succeeds");
    rmse_good = log_rmse(&s, &cap);
    cap_free(&cap);

    for (i = 0; i < s.n; i++) s.frames[i].exposure = 1.0;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "wrong-exposure control runs");
    rmse_bad = log_rmse(&s, &cap);
    cap_free(&cap);
    CHECK(rmse_good < 0.25 * rmse_bad,
          "exposure normalisation is required for bracketed input");

    /* Alignment control: true shifts, then claim identity. */
    synth_init(&s, 192, 128, 3, SC_GRADIENT);
    set_ev(&s, ev, 3);
    s.true_dx[1] = 3.0; s.true_dy[1] = -2.0;
    s.true_dx[2] = -2.0; s.true_dy[2] = 4.0;
    for (i = 0; i < 3; i++) {
        s.frames[i].dx = s.true_dx[i];
        s.frames[i].dy = s.true_dy[i];
    }
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK, "aligned run succeeds");
    rmse_good = log_rmse(&s, &cap);
    cap_free(&cap);

    cfg.enable_alignment = 0;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK, "unaligned control runs");
    rmse_bad = log_rmse(&s, &cap);
    cap_free(&cap);
    CHECK(rmse_good < 0.5 * rmse_bad,
          "subpixel alignment improves the reconstruction");
}

/* ---- frame limits and camera policy ------------------------------------ */

static void test_limits(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t cap;
    sl_hdr_stats_t st;
    int i;

    synth_init(&s, 16, 12, 2, SC_GRADIENT);
    sl_hdr_config_init(&cfg, s.w, s.h, 1);
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_FRAMES,
          "one exposure rejected");
    cfg.frames = 65;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_FRAMES,
          "sixty-five exposures rejected");
    cap_free(&cap);

    synth_init(&s, 8, 6, 8, SC_GRADIENT);
    for (i = 0; i < 8; i++) s.frames[i].exposure = pow(2.0, i - 4);
    sl_hdr_config_init(&cfg, s.w, s.h, 8);
    cfg.policy = SL_HDR_POLICY_CAMERA;
    cfg.tile_w = 8; cfg.tile_h = 6;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "eight exposures accepted by camera policy");
    CHECK(st.frames_used == 8, "camera policy uses eight frames");
    cap_free(&cap);

    cfg.frames = 9;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_POLICY,
          "nine exposures refused by camera policy");
    cap_free(&cap);

    synth_init(&s, 8, 6, 64, SC_GRADIENT);
    for (i = 0; i < 64; i++) s.frames[i].exposure = pow(2.0, (i % 13) - 6);
    sl_hdr_config_init(&cfg, s.w, s.h, 64);
    cfg.policy = SL_HDR_POLICY_DESKTOP;
    cfg.tile_w = 8; cfg.tile_h = 6;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "sixty-four exposures accepted by desktop policy");
    CHECK(st.frames_used == 64, "desktop policy uses sixty-four frames");
    cap_free(&cap);
}

/* ---- deghosting and registration motion tiles -------------------------- */

static void test_deghost_and_motion_tiles(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t cap;
    sl_hdr_stats_t st;
    double ev[8] = { -3.0, -2.0, -1.0, 0.0, 1.0, 2.0, 3.0, 4.0 };
    double ghost_on, ghost_off, ghost_tiles;
    int i;

    synth_init(&s, 96, 72, 8, SC_MOTION);
    set_ev(&s, ev, 8);
    s.moving_mask = ((uint64_t)1u << 1) | ((uint64_t)1u << 2);
    s.move_value = 0.9;
    s.patch_x0 = 32; s.patch_y0 = 24;
    s.patch_x1 = 52; s.patch_y1 = 44;

    sl_hdr_config_init(&cfg, s.w, s.h, s.n);
    cfg.tile_w = 32; cfg.tile_h = 24;

    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK, "deghost run succeeds");
    ghost_on = patch_ghost_mae(&s, &cap);
    CHECK(st.rejected > 0, "deghost rejects moving samples");
    cap_free(&cap);

    cfg.enable_deghost = 0;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK, "no-deghost control runs");
    ghost_off = patch_ghost_mae(&s, &cap);
    cap_free(&cap);
    CHECK(ghost_on < 0.25 * ghost_off,
          "deghosting reduces moving-subject error");

    /* Registration moving tiles alone, with radiance deghosting disabled. */
    {
        sl_reg_tile_info tiles[2];
        memset(tiles, 0, sizeof(tiles));
        for (i = 0; i < 2; i++) {
            tiles[i].x = s.patch_x0;
            tiles[i].y = s.patch_y0;
            tiles[i].w = s.patch_x1 - s.patch_x0;
            tiles[i].h = s.patch_y1 - s.patch_y0;
            tiles[i].valid = 1;
            tiles[i].moving = 1;
            tiles[i].contrast = 40;
        }
        s.frames[1].tiles = &tiles[0]; s.frames[1].tile_count = 1;
        s.frames[2].tiles = &tiles[1]; s.frames[2].tile_count = 1;

        cfg.enable_deghost = 0;
        cfg.enable_motion_tiles = 1;
        cap = cap_new(s.w, s.h);
        CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
              "motion-tile run succeeds");
        ghost_tiles = patch_ghost_mae(&s, &cap);
        cap_free(&cap);

        cfg.enable_motion_tiles = 0;
        cap = cap_new(s.w, s.h);
        CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
              "motion-tile control runs");
        CHECK(ghost_tiles < 0.5 * patch_ghost_mae(&s, &cap),
              "registration moving tiles reduce ghosting");
        cap_free(&cap);
    }
}

/* ---- real registration integration ------------------------------------- */

static void make_luma(const synth_t *s, int f, uint8_t *dst)
{
    int x, y;
    for (y = 0; y < s->h; y++) {
        for (x = 0; x < s->w; x++) {
            double sum = 0.0;
            int c;
            for (c = 0; c < 3; c++) {
                double L = frame_radiance(s, f, (double)x, (double)y, c);
                sum += clampd(L * s->frames[f].exposure, 0.0, 1.0);
            }
            dst[(size_t)y * s->w + x] = (uint8_t)lround(sum / 3.0 * 255.0);
        }
    }
}

static void test_registration_integration(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t cap;
    sl_hdr_stats_t st;
    double ev[3] = { 0.0, 1.0, -1.0 };
    uint8_t *ref, *src;
    sl_reg_params rp;
    sl_reg_result rr;
    size_t arena_bytes;
    void *arena;
    int i, rc;
    double rmse_reg, rmse_zero;

    synth_init(&s, 320, 240, 3, SC_TEXTURE);
    set_ev(&s, ev, 3);
    s.true_dx[1] = 3.0; s.true_dy[1] = -2.0;
    s.true_dx[2] = -2.0; s.true_dy[2] = 4.0;

    ref = (uint8_t *)malloc((size_t)s.w * s.h);
    src = (uint8_t *)malloc((size_t)s.w * s.h);
    if (!ref || !src) { fprintf(stderr, "out of memory\n"); exit(2); }
    make_luma(&s, 0, ref);

    sl_reg_params_default(&rp);
    arena_bytes = sl_reg_arena_bytes(s.w, s.h, &rp, NULL, NULL);
    arena = malloc(arena_bytes);
    CHECK(arena != NULL && arena_bytes > 0, "registration arena allocated");

    for (i = 0; i < 3; i++) {
        s.frames[i].dx = 0.0;
        s.frames[i].dy = 0.0;
    }
    for (i = 1; i < 3; i++) {
        make_luma(&s, i, src);
        memset(&rr, 0, sizeof(rr));
        rc = sl_reg_estimate(ref, s.w, src, s.w, s.w, s.h, &rp,
                             arena, arena_bytes, &rr, NULL, 0);
        CHECK(rc == 0, "sl_reg_estimate runs");
        CHECK(rr.accepted == 1, "registration accepts a known shift");
        CHECK(fabs((double)rr.dx_milli / 1000.0 - s.true_dx[i]) < 0.5,
              "registration recovers dx");
        CHECK(fabs((double)rr.dy_milli / 1000.0 - s.true_dy[i]) < 0.5,
              "registration recovers dy");
        CHECK(sl_hdr_frame_from_registration(&s.frames[i], &rr,
                                             NULL, 0) == 0,
              "registration feeds HDR frame");
        CHECK(s.frames[i].accepted == 1, "registration acceptance feeds HDR");
        CHECK(s.frames[i].weight > 0, "registration confidence feeds HDR");
    }

    sl_hdr_config_init(&cfg, s.w, s.h, s.n);
    cfg.tile_w = 64; cfg.tile_h = 48;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "registered HDR run succeeds");
    rmse_reg = log_rmse(&s, &cap);
    cap_free(&cap);

    for (i = 0; i < 3; i++) {
        s.frames[i].dx = 0.0;
        s.frames[i].dy = 0.0;
    }
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "identity-transform control runs");
    rmse_zero = log_rmse(&s, &cap);
    cap_free(&cap);
    CHECK(rmse_reg < 0.6 * rmse_zero,
          "registration-derived transforms improve HDR fusion");

    free(arena);
    free(ref);
    free(src);
}

/* ---- tiling, bounded memory and band processing ------------------------ */

static void test_tiling_memory(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t whole, small, tiny, band;
    sl_hdr_stats_t st_w, st_s, st_t, st_b;
    double ev[3] = { -2.0, 0.0, 2.0 };
    size_t bound;

    synth_init(&s, 96, 72, 3, SC_GRADIENT);
    set_ev(&s, ev, 3);
    sl_hdr_config_init(&cfg, s.w, s.h, s.n);
    cfg.tile_w = 96; cfg.tile_h = 72;
    whole = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &whole, &st_w) == SL_HDR_OK,
          "whole-image tile run");
    bound = sl_hdr_working_set_bytes(&cfg, s.frames, 96, 72);
    CHECK(st_w.peak_working_bytes <= bound, "whole tile within bound");

    cfg.tile_w = 13; cfg.tile_h = 7;
    small = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &small, &st_s) == SL_HDR_OK, "small tile run");
    bound = sl_hdr_working_set_bytes(&cfg, s.frames, 13, 7);
    CHECK(st_s.peak_working_bytes <= bound, "small tile within bound");
    CHECK(memcmp(whole.rad, small.rad,
                 (size_t)s.w * s.h * 3 * sizeof(double)) == 0,
          "tile size does not change radiance output");
    CHECK(memcmp(whole.disp, small.disp,
                 (size_t)s.w * s.h * 3 * sizeof(uint16_t)) == 0,
          "tile size does not change display output");

    cfg.tile_w = 1; cfg.tile_h = 1;
    tiny = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &tiny, &st_t) == SL_HDR_OK, "1x1 tile run");
    CHECK(memcmp(whole.rad, tiny.rad,
                 (size_t)s.w * s.h * 3 * sizeof(double)) == 0,
          "1x1 tile radiance is identical");
    CHECK(memcmp(whole.disp, tiny.disp,
                 (size_t)s.w * s.h * 3 * sizeof(uint16_t)) == 0,
          "1x1 tile display is identical");

    /* Band processing: two calls reproduce the whole image. */
    cfg.tile_w = 24; cfg.tile_h = 12;
    band = cap_new(s.w, s.h);
    cfg.y_begin = 0; cfg.y_end = 36;
    CHECK(run_hdr(&s, &cfg, &band, &st_b) == SL_HDR_OK, "first band run");
    cfg.y_begin = 36; cfg.y_end = 72;
    CHECK(run_hdr(&s, &cfg, &band, &st_b) == SL_HDR_OK, "second band run");
    CHECK(memcmp(whole.rad, band.rad,
                 (size_t)s.w * s.h * 3 * sizeof(double)) == 0,
          "band processing equals the whole-image radiance");
    CHECK(memcmp(whole.disp, band.disp,
                 (size_t)s.w * s.h * 3 * sizeof(uint16_t)) == 0,
          "band processing equals the whole-image display");

    /* Auto tile plan respects a small budget. */
    cfg.tile_w = 0; cfg.tile_h = 0; cfg.ram_budget = 32768;
    {
        int tw, th;
        CHECK(sl_hdr_tile_plan(&cfg, s.frames, &tw, &th) == 0,
              "auto tile plan succeeds");
        CHECK(tw >= 1 && th >= 1, "auto tile plan positive");
        CHECK(sl_hdr_working_set_bytes(&cfg, s.frames, tw, th) <= 32768 ||
              (tw == 1 && th == 1), "auto tile plan fits budget");
    }

    cap_free(&whole);
    cap_free(&small);
    cap_free(&tiny);
    cap_free(&band);
}

static void test_bounded_by_frames(void)
{
    synth_t s2, s64;
    sl_hdr_config_t cfg;
    capture_t c;
    sl_hdr_stats_t st2, st64;
    int i;

    synth_init(&s2, 16, 12, 2, SC_GRADIENT);
    synth_init(&s64, 16, 12, 64, SC_GRADIENT);
    for (i = 0; i < 64; i++)
        s64.frames[i].exposure = pow(2.0, (i % 13) - 6);
    sl_hdr_config_init(&cfg, 16, 12, 2);
    cfg.tile_w = 8; cfg.tile_h = 6;
    c = cap_new(16, 12);
    CHECK(run_hdr(&s2, &cfg, &c, &st2) == SL_HDR_OK, "2-frame memory run");
    cap_free(&c);

    cfg.frames = 64;
    c = cap_new(16, 12);
    CHECK(run_hdr(&s64, &cfg, &c, &st64) == SL_HDR_OK, "64-frame memory run");
    cap_free(&c);
    CHECK(st2.peak_working_bytes == st64.peak_working_bytes,
          "peak working set is independent of exposure count");
}

/* ---- callbacks, precision and error paths ------------------------------ */

static void test_callbacks_and_errors(void)
{
    synth_t s;
    sl_hdr_config_t cfg;
    capture_t cap;
    sl_hdr_stats_t st;
    sl_hdr_source_t src;
    sl_hdr_sink_t sink;
    double ev[3] = { -2.0, 0.0, 2.0 };
    int i, precision = 0;

    synth_init(&s, 64, 48, 3, SC_GRADIENT);
    set_ev(&s, ev, 3);
    sl_hdr_config_init(&cfg, s.w, s.h, s.n);
    cfg.tile_w = 16; cfg.tile_h = 12;

    cap = cap_new(s.w, s.h);
    cap.abort_after = 1;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_CALLBACK,
          "radiance callback abort propagates");
    CHECK(cap.calls == 1, "callback abort stops after one tile");
    cap_free(&cap);

    cap = cap_new(s.w, s.h);
    cap.display = 0;
    cfg.output_display = 1;
    s.fail_frame = 1; s.fail_y = 5;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_IO,
          "source read failure propagates");
    s.fail_frame = -1; s.fail_y = -1;
    cap_free(&cap);

    cap = cap_new(s.w, s.h);
    cfg.output_display = 0;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK,
          "display-disabled run succeeds");
    CHECK(cap.disp_calls == 0, "display callback is optional");
    cap_free(&cap);

    cfg.output_display = 1;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_OK, "precision run succeeds");
    for (i = 0; i < s.w * s.h * 3; i++) {
        double v = cap.rad[i];
        long code = lround(v * 255.0);
        if (fabs(v - (double)code / 255.0) > 1e-9) precision++;
    }
    CHECK(precision > 100, "radiance callback carries sub-8-bit precision");
    {
        int non8 = 0;
        for (i = 0; i < s.w * s.h * 3; i++)
            if (cap.disp[i] % 257 != 0) non8++;
        CHECK(non8 > 100, "display callback carries 16-bit precision");
    }
    cap_free(&cap);

    /* Invalid argument paths. */
    src.ctx = &s;
    src.read_raw_row = synth_read_raw;
    sink.ctx = NULL;
    sink.write_radiance = cap_write_radiance;
    sink.write_display = NULL;
    CHECK(sl_hdr_process(NULL, s.frames, &src, &sink, &st) == SL_HDR_ERR_ARG,
          "NULL config rejected");
    CHECK(sl_hdr_process(&cfg, s.frames, NULL, &sink, &st) == SL_HDR_ERR_ARG,
          "NULL source rejected");
    CHECK(sl_hdr_process(&cfg, s.frames, &src, NULL, &st) == SL_HDR_ERR_ARG,
          "NULL sink rejected");

    cfg.frames = 3;
    cfg.ref_frame = 3;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_ARG,
          "out-of-range reference frame rejected");
    cfg.ref_frame = -1;
    cap_free(&cap);

    cfg.x_begin = 10; cfg.x_end = 5;
    cap = cap_new(s.w, s.h);
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_ARG,
          "invalid x region rejected");
    cfg.x_begin = 0; cfg.x_end = 0;

    cfg.y_begin = 0; cfg.y_end = 999;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_ARG,
          "invalid y region rejected");
    cfg.y_begin = 0; cfg.y_end = 0;

    cfg.tonemap_gamma = 0.0;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_ARG,
          "invalid gamma rejected");
    cfg.tonemap_gamma = 2.2;

    s.frames[0].white_level = s.frames[0].black_level;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_ARG,
          "invalid RAW levels rejected");
    s.frames[0].white_level = 65535.0;

    s.frames[0].weight = -1;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_ARG,
          "negative confidence rejected");
    s.frames[0].weight = FX_ONE;

    s.frames[0].accepted = 0;
    s.frames[1].accepted = 0;
    s.frames[2].accepted = 0;
    CHECK(run_hdr(&s, &cfg, &cap, &st) == SL_HDR_ERR_FRAMES,
          "no usable frames rejected");
    s.frames[0].accepted = 1;
    s.frames[1].accepted = 1;
    s.frames[2].accepted = 1;

    CHECK(strcmp(sl_hdr_error_text(SL_HDR_ERR_POLICY),
                 "exposure count outside the selected execution policy") == 0,
          "error text policy");
    cap_free(&cap);
}

static void test_tonemap_linear(void)
{
    sl_hdr_config_t cfg;
    sl_hdr_tonemap_t modes[3] = {
        SL_HDR_TONEMAP_LINEAR, SL_HDR_TONEMAP_REINHARD, SL_HDR_TONEMAP_FILMIC
    };
    int m;

    sl_hdr_config_init(&cfg, 16, 16, 2);
    cfg.tonemap_exposure = 1.0;
    cfg.tonemap_white = 4.0;
    cfg.tonemap_gamma = 1.0;

    for (m = 0; m < 3; m++) {
        double prev = -1.0;
        int i;
        cfg.tonemap = modes[m];
        CHECK(sl_hdr_tonemap_linear(&cfg, 0.0) == 0.0, "linear tonemap zero -> 0");
        CHECK(sl_hdr_tonemap_linear(&cfg, -1.0) == 0.0, "linear tonemap negative -> 0");
        CHECK(fabs(sl_hdr_tonemap_linear(&cfg, cfg.tonemap_white) - 1.0) < 1e-9,
              "linear tonemap white point -> 1.0");
        for (i = 0; i <= 40; i++) {
            double r = (double)i * 0.1;
            double lin = sl_hdr_tonemap_linear(&cfg, r);
            double ch = sl_hdr_tonemap_channel(&cfg, r);
            CHECK(lin >= prev - 1e-12, "linear tonemap monotone");
            CHECK(fabs(lin - ch) < 1e-12, "linear tonemap matches channel at gamma=1.0");
            prev = lin;
        }
    }
    /* Negative controls: gamma 2.2 differs from linear midtones; NULL cfg returns 0. */
    cfg.tonemap = SL_HDR_TONEMAP_REINHARD;
    cfg.tonemap_gamma = 2.2;
    CHECK(sl_hdr_tonemap_channel(&cfg, 0.5) > sl_hdr_tonemap_linear(&cfg, 0.5) + 0.1,
          "control: gamma 2.2 raises midtones above linear tonemap");
    CHECK(sl_hdr_tonemap_linear(NULL, 1.0) == 0.0, "control: NULL cfg returns 0");
}

int main(void)
{
    printf("Silver Lantern experimental HDR reconstruction tests\n");
    test_config_policy_weight();
    test_tone_mapping();
    test_tonemap_linear();
    test_known_step_wedge();
    test_exposure_and_alignment();
    test_limits();
    test_deghost_and_motion_tiles();
    test_registration_integration();
    test_tiling_memory();
    test_bounded_by_frames();
    test_callbacks_and_errors();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
