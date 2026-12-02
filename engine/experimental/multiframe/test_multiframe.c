/* test_multiframe.c — host regression tests for engine/experimental/multiframe.
 *
 * Every positive behaviour has a control that must fail when the mechanism is
 * disabled (hot-pixel repair, motion rejection, highlight preservation,
 * external alignment). All results are [HOST] only.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "sl_multiframe.h"
#include "sl_multiframe_metrics.h"

#define PI 3.14159265358979323846

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

static fx_t D2FX(double v)
{
    return (fx_t)(v * 65536.0 + (v >= 0.0 ? 0.5 : -0.5));
}

static double FX2D(fx_t v)
{
    return (double)v / 65536.0;
}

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

/* ---- deterministic synthetic source ------------------------------------ */

typedef enum {
    SC_FLAT,
    SC_TEXTURE,
    SC_RAMP,
    SC_SINE,
    SC_HIGHLIGHT,
    SC_MOTION
} scene_t;

typedef struct {
    int w, h, n;
    scene_t scene;
    const sl_mf_frame_t *frames;
    const fx_t *src_dx;         /* optional true shifts, independent of transforms */
    const fx_t *src_dy;
    const double *frame_values; /* optional per-frame flat values */
    double base;
    double tex_amp;
    fx_t noise_amp;
    uint32_t seed;
    int hot;
    int hot_x, hot_y;
    double hot_value;
    double hl_hi, hl_lo;
} synth_t;

static double static_scene(const synth_t *s, double rx, double ry)
{
    int ix = (int)floor(rx);
    int iy = (int)floor(ry);
    double tex = ((hash_u32((uint32_t)(ix >> 2), (uint32_t)(iy >> 2), 7u, 42u) & 1u)
                  ? 1.0 : -1.0) * s->tex_amp;

    switch (s->scene) {
    case SC_FLAT:      return s->base;
    case SC_TEXTURE:   return s->base + tex;
    case SC_RAMP:
        return 0.08 + 0.60 * rx / (double)(s->w - 1) +
               0.15 * ry / (double)(s->h - 1);
    case SC_SINE:
        return s->base + s->tex_amp *
               sin(2.0 * PI * rx / 8.0) * cos(2.0 * PI * ry / 8.0);
    case SC_HIGHLIGHT: return s->base + tex;
    case SC_MOTION:    return s->base + tex;
    }
    return s->base;
}

static int in_highlight(const synth_t *s, double rx, double ry)
{
    int x0 = s->w / 2 - 3, y0 = s->h / 2 - 3;
    return rx >= x0 && rx < x0 + 6 && ry >= y0 && ry < y0 + 6;
}

static int motion_at(const synth_t *s, int f, double rx, double ry)
{
    if (s->n < 8) return 0;
    if ((f == 1 || f == 2) && rx >= 8 && rx < 16 && ry >= 8 && ry < 16) return 1;
    if ((f == 6 || f == 7) && rx >= 40 && rx < 48 && ry >= 40 && ry < 48) return 1;
    return 0;
}

static double frame_value(const synth_t *s, int f, double rx, double ry)
{
    double v;
    if (s->scene == SC_HIGHLIGHT && in_highlight(s, rx, ry))
        return (f & 1) ? s->hl_lo : s->hl_hi;
    if (s->scene == SC_FLAT && s->frame_values)
        return s->frame_values[f];
    v = static_scene(s, rx, ry);
    if (s->scene == SC_MOTION && motion_at(s, f, rx, ry)) v = 0.9;
    return v;
}

static int synth_read_row(void *vctx, int f, int y, int x0, int count, fx_t *dst)
{
    synth_t *s = (synth_t *)vctx;
    fx_t fdx = s->src_dx ? s->src_dx[f] : s->frames[f].dx;
    fx_t fdy = s->src_dy ? s->src_dy[f] : s->frames[f].dy;
    double dx = FX2D(fdx);
    double dy = FX2D(fdy);
    int i, c;

    for (i = 0; i < count; i++) {
        int x = x0 + i;
        double rx = (double)x - dx;
        double ry = (double)y - dy;
        double v = frame_value(s, f, rx, ry);
        for (c = 0; c < 3; c++) {
            double vv = v;
            if (s->noise_amp > 0) {
                uint32_t hv = hash_u32((uint32_t)f, (uint32_t)x,
                                       (uint32_t)(y * 3 + c), s->seed);
                int nz = (int)(hv & 0xffffu) - 32768;
                vv += ((double)nz / 32768.0) * FX2D(s->noise_amp);
            }
            if (s->hot && x == s->hot_x && y == s->hot_y) vv = s->hot_value;
            dst[i * 3 + c] = D2FX(clampd(vv, 0.0, 1.0));
        }
    }
    return 0;
}

typedef struct {
    int w, h;
    fx_t *out;
} capture_t;

static int capture_row(void *ctx, int y, int x0, int count, const fx_t *src)
{
    capture_t *c = (capture_t *)ctx;
    memcpy(c->out + ((size_t)y * (size_t)c->w + (size_t)x0) * 3,
           src, (size_t)count * 3 * sizeof(fx_t));
    return 0;
}

static int run_case(const sl_mf_config_t *cfg, const sl_mf_frame_t *frames,
                    synth_t *syn, fx_t **out)
{
    capture_t cap;
    sl_mf_source_t src;
    sl_mf_sink_t sink;
    int rc;

    *out = NULL;
    cap.w = cfg->width;
    cap.h = cfg->height;
    cap.out = (fx_t *)malloc((size_t)cfg->width * (size_t)cfg->height * 3 *
                             sizeof(fx_t));
    if (!cap.out) return -99;

    src.ctx = syn;
    src.read_row = synth_read_row;
    sink.ctx = &cap;
    sink.write_row = capture_row;

    rc = sl_mf_process(cfg, frames, &src, &sink);
    if (rc == SL_MF_OK) *out = cap.out;
    else free(cap.out);
    return rc;
}

static void frames_init(sl_mf_frame_t *frames, int n)
{
    int f;
    for (f = 0; f < n; f++) sl_mf_frame_init(&frames[f]);
}

static fx_t *make_truth(const synth_t *s)
{
    fx_t *t = (fx_t *)malloc((size_t)s->w * (size_t)s->h * 3 * sizeof(fx_t));
    int x, y, c;
    if (!t) return NULL;
    for (y = 0; y < s->h; y++) {
        for (x = 0; x < s->w; x++) {
            double v = clampd(static_scene(s, (double)x, (double)y), 0.0, 1.0);
            for (c = 0; c < 3; c++)
                t[((size_t)y * (size_t)s->w + (size_t)x) * 3 + (size_t)c] = D2FX(v);
        }
    }
    return t;
}

static double luma_fx(const fx_t *p)
{
    return (0.2126 * FX2D(p[0]) + 0.7152 * FX2D(p[1]) + 0.0722 * FX2D(p[2]));
}

static double max_abs_diff(const fx_t *a, const fx_t *b, int w, int h)
{
    double m = 0.0;
    int i, n = w * h * 3;
    for (i = 0; i < n; i++) {
        double d = fabs(FX2D(a[i]) - FX2D(b[i]));
        if (d > m) m = d;
    }
    return m;
}

static double flat_rmse(const fx_t *out, int w, int h, double expected)
{
    double sq = 0.0;
    int i, n = w * h;
    for (i = 0; i < n; i++) {
        double d = luma_fx(out + (size_t)i * 3) - expected;
        sq += d * d;
    }
    return sqrt(sq / (double)n);
}

static double region_mae(const fx_t *out, const fx_t *truth, int w,
                         int x0, int y0, int x1, int y1)
{
    double sum = 0.0;
    int x, y, n = 0;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            size_t p = ((size_t)y * (size_t)w + (size_t)x) * 3;
            sum += fabs(luma_fx(out + p) - luma_fx(truth + p));
            n++;
        }
    }
    return n ? sum / (double)n : 0.0;
}

static double rmse_vs_truth(const fx_t *out, const fx_t *truth, int w, int h)
{
    double sq = 0.0;
    int i, n = w * h;
    for (i = 0; i < n; i++) {
        double d = luma_fx(out + (size_t)i * 3) - luma_fx(truth + (size_t)i * 3);
        sq += d * d;
    }
    return sqrt(sq / (double)n);
}

/* ---- tests ------------------------------------------------------------- */

static void test_limits(void)
{
    synth_t s;
    sl_mf_frame_t frames[SL_MF_MAX_FRAMES + 1];
    sl_mf_config_t cfg;
    fx_t *out = NULL;
    int rc;

    printf("frame limits and policy\n");
    memset(&s, 0, sizeof(s));
    s.w = 4; s.h = 4; s.n = SL_MF_MAX_FRAMES; s.scene = SC_FLAT; s.base = 0.4;
    frames_init(frames, SL_MF_MAX_FRAMES + 1);
    s.frames = frames;

    sl_mf_config_init(&cfg, 4, 4, 1);
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_ERR_FRAMES, "1 exposure rejected");
    free(out); out = NULL;

    cfg.frames = SL_MF_MAX_FRAMES + 1;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_ERR_FRAMES, "65 exposures rejected");
    free(out); out = NULL;

    cfg.frames = 2;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_OK, "2 exposures accepted");
    free(out); out = NULL;

    cfg.frames = SL_MF_MAX_FRAMES;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_OK, "64 exposures accepted on desktop");
    free(out); out = NULL;

    cfg.frames = SL_MF_CAMERA_MAX_FRAMES;
    cfg.policy = SL_MF_POLICY_CAMERA;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_OK, "8 exposures accepted on camera policy");
    free(out); out = NULL;

    cfg.frames = SL_MF_CAMERA_MAX_FRAMES + 1;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_ERR_POLICY, "9 exposures rejected on camera policy");
    free(out); out = NULL;

    CHECK(sl_mf_max_frames(SL_MF_POLICY_CAMERA) == 8, "camera max is 8");
    CHECK(sl_mf_max_frames(SL_MF_POLICY_DESKTOP) == 64, "desktop max is 64");
    CHECK(sl_mf_max_frames((sl_mf_policy_t)99) == 0, "unknown policy rejected");
}

static void test_identity(void)
{
    enum { N = 5 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL, *truth;
    int rc;

    printf("identity / tile independence of the merge\n");
    memset(&s, 0, sizeof(s));
    s.w = 20; s.h = 14; s.n = N; s.scene = SC_TEXTURE; s.base = 0.4;
    s.tex_amp = 0.06;
    frames_init(frames, N);
    s.frames = frames;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 5;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_OK, "identity run");
    truth = make_truth(&s);
    CHECK(truth && max_abs_diff(out, truth, s.w, s.h) <= 1e-4,
          "robust merge of identical frames is identity");
    free(out); out = NULL;
    free(truth);

    cfg.mode = SL_MF_MODE_AVERAGE;
    rc = run_case(&cfg, frames, &s, &out);
    CHECK(rc == SL_MF_OK, "average identity run");
    truth = make_truth(&s);
    CHECK(truth && max_abs_diff(out, truth, s.w, s.h) <= 1e-4,
          "average of identical frames is identity");
    free(out);
    free(truth);
}

static void test_noise(void)
{
    enum { N = 16 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL;
    double r_robust, r_avg;

    printf("noise reduction vs simple averaging\n");
    memset(&s, 0, sizeof(s));
    s.w = 64; s.h = 48; s.n = N; s.scene = SC_FLAT; s.base = 0.3;
    s.noise_amp = D2FX(0.08);
    s.seed = 1234u;
    frames_init(frames, N);
    s.frames = frames;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 11;
    cfg.highlight_start = FX_ONE;
    /* Uniform noise of amplitude a has sigma = a/sqrt(3); the robust scale
     * must describe the actual per-sample noise. */
    cfg.noise_sigma = D2FX(0.08 / sqrt(3.0));
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "robust noise run");
    r_robust = flat_rmse(out, s.w, s.h, 0.3);
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_AVERAGE;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "average noise run");
    r_avg = flat_rmse(out, s.w, s.h, 0.3);
    free(out); out = NULL;

    printf("    robust rmse=%.4f  average rmse=%.4f\n", r_robust, r_avg);
    CHECK(r_robust < 0.03, "16-frame robust mean reduces noise");
    CHECK(r_avg < 0.03, "16-frame average reduces noise");
    CHECK(r_robust < r_avg * 1.6, "robust does not sacrifice much noise reduction");
}

static void test_hot_pixel(void)
{
    enum { N = 6 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL;
    double hot_on, hot_off, avg_on;
    size_t p = ((size_t)16 * 32 + 16) * 3;

    printf("hot-pixel rejection (spatial)\n");
    memset(&s, 0, sizeof(s));
    s.w = 32; s.h = 32; s.n = N; s.scene = SC_FLAT; s.base = 0.2;
    s.hot = 1; s.hot_x = 16; s.hot_y = 16; s.hot_value = 1.0;
    frames_init(frames, N);
    s.frames = frames;

    /* Motion rejection is disabled so the spatial repair is the only mechanism
     * that can remove a sensor-fixed spike. */
    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 8;
    cfg.noise_sigma = FX_ONE;
    cfg.motion_k = FX_ONE;
    cfg.reject_k = FX_ONE;
    cfg.highlight_start = FX_ONE;
    cfg.hot_threshold = fx_from_num_den(15, 100);
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "hot-on run");
    hot_on = FX2D(out[p]);
    free(out); out = NULL;

    cfg.hot_threshold = FX_ONE; /* disables repair */
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "hot-off control run");
    hot_off = FX2D(out[p]);
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_AVERAGE;
    cfg.hot_threshold = fx_from_num_den(15, 100);
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "average hot run");
    avg_on = FX2D(out[p]);
    free(out); out = NULL;

    printf("    hot repaired=%.3f  repair disabled=%.3f  average=%.3f\n",
           hot_on, hot_off, avg_on);
    CHECK(fabs(hot_on - 0.2) < 0.01, "hot pixel repaired to background");
    CHECK(hot_off > 0.5, "control: unrepaired hot pixel dominates");
    CHECK(avg_on > 0.5, "control: average cannot remove a fixed hot pixel");
}

static void test_motion(void)
{
    enum { N = 12 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL, *truth;
    double g_robust, g_avg, g_off;

    printf("motion-aware rejection / ghosting\n");
    memset(&s, 0, sizeof(s));
    s.w = 64; s.h = 64; s.n = N; s.scene = SC_MOTION; s.base = 0.25;
    s.tex_amp = 0.06;
    frames_init(frames, N);
    s.frames = frames;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 9;
    cfg.highlight_start = FX_ONE;
    truth = make_truth(&s);
    CHECK(truth != NULL, "motion truth");

    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "robust motion run");
    g_robust = 0.5 * (region_mae(out, truth, s.w, 8, 8, 16, 16) +
                      region_mae(out, truth, s.w, 40, 40, 48, 48));
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_AVERAGE;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "average motion run");
    g_avg = 0.5 * (region_mae(out, truth, s.w, 8, 8, 16, 16) +
                   region_mae(out, truth, s.w, 40, 40, 48, 48));
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_ROBUST;
    cfg.noise_sigma = FX_ONE;
    cfg.motion_k = FX_ONE;
    cfg.reject_k = FX_ONE;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "motion-off control run");
    g_off = 0.5 * (region_mae(out, truth, s.w, 8, 8, 16, 16) +
                   region_mae(out, truth, s.w, 40, 40, 48, 48));
    free(out); out = NULL;

    printf("    ghost robust=%.3f  average=%.3f  rejection-off=%.3f\n",
           g_robust, g_avg, g_off);
    CHECK(g_robust < 0.02, "robust merge suppresses moving objects");
    CHECK(g_avg > 0.08, "control: averaging ghosts");
    CHECK(g_off > 0.05, "control: ghosting returns when rejection is disabled");
    free(truth);
}

static void test_alignment(void)
{
    enum { N = 6 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL, *truth;
    fx_t true_dx[N], true_dy[N];
    double aligned, unaligned;
    int f;
    static const int dx[N] = { -3, -1, 0, 1, 3, 0 };
    static const int dy[N] = {  1,  0, -1, 0, 1, 0 };

    printf("externally supplied alignment (integer)\n");
    memset(&s, 0, sizeof(s));
    s.w = 48; s.h = 48; s.n = N; s.scene = SC_TEXTURE; s.base = 0.4;
    s.tex_amp = 0.25;
    frames_init(frames, N);
    for (f = 0; f < N; f++) {
        true_dx[f] = D2FX((double)dx[f]);
        true_dy[f] = D2FX((double)dy[f]);
        frames[f].dx = true_dx[f];
        frames[f].dy = true_dy[f];
    }
    s.frames = frames;
    s.src_dx = true_dx;
    s.src_dy = true_dy;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 10;
    cfg.hot_threshold = FX_ONE;   /* block edges are texture, not spikes */
    cfg.highlight_start = FX_ONE;

    truth = make_truth(&s);
    CHECK(truth != NULL, "alignment truth");
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "aligned run");
    aligned = rmse_vs_truth(out, truth, s.w, s.h);
    free(out); out = NULL;

    for (f = 0; f < N; f++) { frames[f].dx = 0; frames[f].dy = 0; }
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "unaligned control run");
    unaligned = rmse_vs_truth(out, truth, s.w, s.h);
    free(out); out = NULL;

    printf("    aligned rmse=%.4f  transforms zeroed=%.4f\n", aligned, unaligned);
    CHECK(aligned < 0.01, "supplied transforms align the stack");
    CHECK(unaligned > 0.05, "control: zero transforms ghost the stack");
    free(truth);
}

static void test_subpixel(void)
{
    enum { N = 5 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL, *truth;
    fx_t true_dx[N];
    double aligned, unaligned;
    int f;
    static const double dx[N] = { 0.5, 0.5, 0.5, -0.5, -0.5 };

    printf("externally supplied alignment (Q16 subpixel)\n");
    memset(&s, 0, sizeof(s));
    s.w = 40; s.h = 32; s.n = N; s.scene = SC_SINE; s.base = 0.4;
    s.tex_amp = 0.2;
    frames_init(frames, N);
    for (f = 0; f < N; f++) {
        true_dx[f] = D2FX(dx[f]);
        frames[f].dx = true_dx[f];
    }
    s.frames = frames;
    s.src_dx = true_dx;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 7;
    cfg.hot_threshold = FX_ONE;
    cfg.highlight_start = FX_ONE;

    truth = make_truth(&s);
    CHECK(truth != NULL, "subpixel truth");
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "subpixel aligned run");
    aligned = rmse_vs_truth(out, truth, s.w, s.h);
    free(out); out = NULL;

    for (f = 0; f < N; f++) frames[f].dx = 0;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "subpixel control run");
    unaligned = rmse_vs_truth(out, truth, s.w, s.h);
    free(out); out = NULL;

    printf("    aligned rmse=%.4f  transforms zeroed=%.4f\n", aligned, unaligned);
    CHECK(aligned < 0.01, "subpixel transforms are applied bilinearly");
    CHECK(unaligned > 0.03, "control: subpixel shift without transform is visible");
    free(truth);
}

static void test_highlight(void)
{
    enum { N = 8 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL;
    size_t p = ((size_t)16 * 32 + 16) * 3;
    double with_hl, without_hl, avg;

    printf("highlight preservation\n");
    memset(&s, 0, sizeof(s));
    s.w = 32; s.h = 32; s.n = N; s.scene = SC_HIGHLIGHT; s.base = 0.5;
    s.tex_amp = 0.0;
    s.hl_hi = 0.99; s.hl_lo = 0.90;
    frames_init(frames, N);
    s.frames = frames;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 8;
    cfg.noise_sigma = fx_from_num_den(1, 10);
    cfg.hot_threshold = FX_ONE;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "highlight-on run");
    with_hl = FX2D(out[p]);
    free(out); out = NULL;

    cfg.highlight_start = FX_ONE; /* disabled */
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "highlight-off control");
    without_hl = FX2D(out[p]);
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_AVERAGE;
    cfg.highlight_start = fx_from_num_den(85, 100);
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "average highlight run");
    avg = FX2D(out[p]);
    free(out); out = NULL;

    printf("    preserved=%.3f  blend disabled=%.3f  average=%.3f\n",
           with_hl, without_hl, avg);
    CHECK(with_hl > 0.97, "highlight peak retained");
    CHECK(without_hl < 0.96, "control: plain mean dims the peak");
    CHECK(avg < 0.96, "plain average dims the peak");
}

static void test_weights_gain(void)
{
    enum { N = 4 };
    static const double values[N] = { 0.8, 0.4, 0.4, 0.4 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL;
    size_t p = ((size_t)8 * 16 + 8) * 3;
    double excluded, included, gained;

    printf("frame weights and linear gain\n");
    memset(&s, 0, sizeof(s));
    s.w = 16; s.h = 16; s.n = N; s.scene = SC_FLAT; s.base = 0.4;
    s.frame_values = values;
    frames_init(frames, N);
    s.frames = frames;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 4;
    cfg.noise_sigma = fx_from_num_den(1, 10);
    cfg.highlight_start = FX_ONE;

    /* Exclude the bright frame entirely. */
    frames[0].weight = 0;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "weight-zero run");
    excluded = FX2D(out[p]);
    free(out); out = NULL;

    /* Include it; it is a minority outlier and is weighted down, not removed. */
    frames[0].weight = FX_ONE;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "weight-one run");
    included = FX2D(out[p]);
    free(out); out = NULL;

    /* Gain 0.5 makes the bright frame 0.4, matching the rest. */
    frames[0].gain = FX_HALF;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_OK, "gain run");
    gained = FX2D(out[p]);
    free(out); out = NULL;

    printf("    weight0=%.3f  weight1=%.3f  gain0.5=%.3f\n",
           excluded, included, gained);
    CHECK(fabs(excluded - 0.4) < 0.001, "weight zero excludes a frame");
    CHECK(included > 0.42 && included < 0.49,
          "included outlier is down-weighted, not ignored");
    CHECK(fabs(gained - 0.4) < 0.001, "linear gain is applied before merge");
}

static void test_tile_invariance(void)
{
    enum { N = 8 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *a = NULL, *b = NULL, *c = NULL;
    int f;

    printf("bit-identical output across tile heights\n");
    memset(&s, 0, sizeof(s));
    s.w = 40; s.h = 33; s.n = N; s.scene = SC_TEXTURE; s.base = 0.35;
    s.tex_amp = 0.06;
    s.noise_amp = D2FX(0.02);
    s.seed = 777u;
    s.hot = 1; s.hot_x = 11; s.hot_y = 9; s.hot_value = 1.0;
    frames_init(frames, N);
    for (f = 0; f < N; f++) {
        frames[f].dx = D2FX((double)((f % 3) - 1));
        frames[f].dy = D2FX((double)(((f / 3) % 3) - 1));
    }
    s.frames = frames;

    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 1;
    CHECK(run_case(&cfg, frames, &s, &a) == SL_MF_OK, "tile 1");
    cfg.tile_height = 4;
    CHECK(run_case(&cfg, frames, &s, &b) == SL_MF_OK, "tile 4");
    cfg.tile_height = 33;
    CHECK(run_case(&cfg, frames, &s, &c) == SL_MF_OK, "tile 33");
    CHECK(a && b && c &&
          memcmp(a, b, (size_t)s.w * s.h * 3 * sizeof(fx_t)) == 0 &&
          memcmp(a, c, (size_t)s.w * s.h * 3 * sizeof(fx_t)) == 0,
          "robust output is tile-height invariant");
    free(a); free(b); free(c); a = b = c = NULL;

    cfg.mode = SL_MF_MODE_AVERAGE;
    cfg.tile_height = 1;
    CHECK(run_case(&cfg, frames, &s, &a) == SL_MF_OK, "avg tile 1");
    cfg.tile_height = 16;
    CHECK(run_case(&cfg, frames, &s, &b) == SL_MF_OK, "avg tile 16");
    CHECK(a && b && memcmp(a, b, (size_t)s.w * s.h * 3 * sizeof(fx_t)) == 0,
          "average output is tile-height invariant");
    free(a); free(b);
}

/* Bands [y_begin, y_end) reproduce the whole-image rows bit-exactly, which is
 * what lets the darkroom journal and resume a merge one band at a time. */
static void test_row_bands(void)
{
    enum { N = 6 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    capture_t cap;
    sl_mf_source_t src;
    sl_mf_sink_t sink;
    fx_t *whole = NULL;
    size_t bytes;
    int f, y, ok = 1;

    printf("row bands match the whole-image merge\n");
    memset(&s, 0, sizeof(s));
    s.w = 37; s.h = 29; s.n = N; s.scene = SC_TEXTURE; s.base = 0.4;
    s.tex_amp = 0.05;
    s.noise_amp = D2FX(0.02);
    s.seed = 4242u;
    s.hot = 1; s.hot_x = 7; s.hot_y = 12; s.hot_value = 1.0;
    frames_init(frames, N);
    for (f = 0; f < N; f++) {
        frames[f].dx = D2FX(0.25 * (double)((f % 3) - 1));
        frames[f].dy = D2FX(0.5 * (double)(((f / 3) % 2)));
    }
    s.frames = frames;
    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 6;
    CHECK(run_case(&cfg, frames, &s, &whole) == SL_MF_OK, "whole image");

    bytes = (size_t)s.w * s.h * 3 * sizeof(fx_t);
    cap.w = s.w; cap.h = s.h;
    cap.out = (fx_t *)calloc(1, bytes);
    src.ctx = &s; src.read_row = synth_read_row;
    sink.ctx = &cap; sink.write_row = capture_row;
    for (y = 0; y < s.h; y += 7) {
        cfg.y_begin = y;
        cfg.y_end = y + 7 < s.h ? y + 7 : s.h;
        if (sl_mf_process(&cfg, frames, &src, &sink) != SL_MF_OK) ok = 0;
    }
    CHECK(ok, "every band merges");
    CHECK(whole && cap.out && memcmp(whole, cap.out, bytes) == 0,
          "bands of 7 rows reproduce the 6-row-tile whole image bit-exactly");

    cfg.y_begin = 5; cfg.y_end = 5;
    CHECK(sl_mf_process(&cfg, frames, &src, &sink) == SL_MF_ERR_ARG, "empty band rejected");
    cfg.y_begin = 0; cfg.y_end = s.h + 1;
    CHECK(sl_mf_process(&cfg, frames, &src, &sink) == SL_MF_ERR_ARG, "band past the image rejected");
    free(whole);
    free(cap.out);
}

static void test_working_set(void)
{
    size_t ws16, ws32, budget = 4u * 1024u * 1024u;
    int th;
    size_t naive8;

    printf("working-set bounds\n");
    ws16 = sl_mf_working_set_bytes(3504, 16);
    ws32 = sl_mf_working_set_bytes(3504, 32);
    th = sl_mf_tile_height_for_ram(3504, budget);
    naive8 = (size_t)8 * 3504u * 2336u * 12u;

    CHECK(ws16 > 0 && ws32 > ws16, "working set scales with tile height");
    CHECK(sl_mf_working_set_bytes(3504, th) <= budget,
          "automatic tile height fits the RAM budget");
    CHECK(th >= 1 && th <= 256, "tile height clamped");
    CHECK(ws16 < naive8, "tile working set is far below an 8-frame resident stack");
    CHECK(sl_mf_working_set_bytes(3504, 0) == 0, "invalid tile height rejected");
    printf("    ws(3504x16)=%lu B  ws(3504x32)=%lu B  camera tile for 4 MiB=%d\n",
           (unsigned long)ws16, (unsigned long)ws32, th);
}

static void test_metrics(void)
{
    enum { W = 8, H = 8 };
    fx_t truth[W * H * 3], out[W * H * 3];
    uint8_t ghost[W * H], noise[W * H];
    sl_mf_metrics_t m;
    int x, y, c;

    printf("objective metrics\n");
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            double v = 0.1 + 0.8 * (double)x / (W - 1) + 0.05 * (double)y / (H - 1);
            for (c = 0; c < 3; c++)
                truth[((size_t)y * W + x) * 3 + c] = D2FX(v);
        }
    }
    memcpy(out, truth, sizeof(out));
    memset(ghost, 0, sizeof(ghost));
    memset(noise, 1, sizeof(noise));
    CHECK(sl_mf_metrics_eval(out, truth, W, H, noise, ghost, &m) == 0,
          "metrics eval");
    CHECK(m.noise_rmse < 1e-9, "identical image has zero noise error");
    CHECK(fabs(m.detail_corr - 1.0) < 1e-6, "identical image retains detail");
    CHECK(m.ghost_mae == 0.0, "identical image has no ghost error");

    /* Add +0.1 to every sample: RMSE 0.1, PSNR ~20 dB. */
    {
        int i;
        for (i = 0; i < W * H * 3; i++) out[i] += D2FX(0.1);
    }
    CHECK(sl_mf_metrics_eval(out, truth, W, H, noise, ghost, &m) == 0,
          "metrics eval shifted");
    CHECK(fabs(m.noise_rmse - 0.1) < 1e-3, "noise RMSE tracks a known offset");
    CHECK(fabs(m.psnr_db - 20.0) < 0.1, "PSNR tracks a known offset");

    /* Ghost mask isolates one pixel. */
    memcpy(out, truth, sizeof(out));
    {
        int c;
        for (c = 0; c < 3; c++) out[((size_t)4 * W + 4) * 3 + c] += D2FX(0.2);
    }
    memset(ghost, 0, sizeof(ghost));
    ghost[4 * W + 4] = 1;
    CHECK(sl_mf_metrics_eval(out, truth, W, H, noise, ghost, &m) == 0,
          "metrics eval ghost");
    CHECK(fabs(m.ghost_mae - 0.2) < 2e-3, "ghost MAE uses the supplied mask");
}

static int failing_read(void *ctx, int f, int y, int x0, int count, fx_t *dst)
{
    (void)ctx; (void)y; (void)x0; (void)count; (void)dst;
    return f == 3 ? 1 : 0;
}

static int failing_write(void *ctx, int y, int x0, int count, const fx_t *src)
{
    (void)ctx; (void)y; (void)x0; (void)count; (void)src;
    return 1;
}

static void test_io_errors(void)
{
    enum { N = 5 };
    synth_t s;
    sl_mf_frame_t frames[N];
    sl_mf_config_t cfg;
    fx_t *out = NULL;
    sl_mf_source_t src;
    sl_mf_sink_t sink;
    capture_t cap;

    printf("I/O error propagation\n");
    memset(&s, 0, sizeof(s));
    s.w = 8; s.h = 8; s.n = N; s.scene = SC_FLAT; s.base = 0.4;
    frames_init(frames, N);
    s.frames = frames;
    sl_mf_config_init(&cfg, s.w, s.h, N);
    cfg.tile_height = 4;

    src.ctx = NULL; src.read_row = failing_read;
    sink.ctx = &cap; sink.write_row = capture_row;
    cap.w = s.w; cap.h = s.h; cap.out = (fx_t *)malloc(8 * 8 * 3 * sizeof(fx_t));
    CHECK(sl_mf_process(&cfg, frames, &src, &sink) == SL_MF_ERR_IO,
          "source read failure aborts");
    free(cap.out);

    src.read_row = synth_read_row; src.ctx = &s;
    sink.write_row = failing_write;
    CHECK(sl_mf_process(&cfg, frames, &src, &sink) == SL_MF_ERR_IO,
          "sink write failure aborts");

    cfg.noise_sigma = 0;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_ERR_ARG,
          "robust mode requires a noise sigma");
    free(out); out = NULL;

    cfg.noise_sigma = fx_from_num_den(1, 100);
    cfg.mode = (sl_mf_mode_t)99;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_ERR_ARG,
          "unknown mode rejected");
    free(out); out = NULL;

    cfg.mode = SL_MF_MODE_ROBUST;
    cfg.tile_height = -1;
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_ERR_ARG,
          "negative tile height rejected");
    free(out); out = NULL;

    cfg.tile_height = 4;
    {
        int f;
        for (f = 0; f < N; f++) frames[f].weight = 0;
    }
    CHECK(run_case(&cfg, frames, &s, &out) == SL_MF_ERR_ARG,
          "robust mode requires at least one eligible frame");
    free(out);
}

int main(void)
{
    test_limits();
    test_identity();
    test_noise();
    test_hot_pixel();
    test_motion();
    test_alignment();
    test_subpixel();
    test_highlight();
    test_weights_gain();
    test_tile_invariance();
    test_row_bands();
    test_working_set();
    test_metrics();
    test_io_errors();

    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
