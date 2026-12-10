/* sr_test.c — regression tests and negative controls for the experimental
 * multi-frame super-resolution path.  [HOST] only.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sr.h"
#include "sr_eval.h"
#include "color.h"
#include "image.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

static sl_image *make_constant(int w, int h, int r, int g, int b) {
    sl_image *img = sl_image_new(w, h);
    int i;
    if (!img) return NULL;
    for (i = 0; i < w * h; i++) {
        img->data[i * 3 + 0] = (uint8_t)r;
        img->data[i * 3 + 1] = (uint8_t)g;
        img->data[i * 3 + 2] = (uint8_t)b;
    }
    return img;
}

static sl_image *make_texture(int w, int h, uint32_t seed) {
    sl_image *img = sl_image_new(w, h);
    int x, y;
    if (!img) return NULL;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            size_t i = ((size_t)y * (size_t)w + (size_t)x) * 3;
            uint32_t v = (uint32_t)(x * 37 + y * 71) ^ seed;
            v ^= v >> 13;
            img->data[i + 0] = (uint8_t)((v & 255));
            img->data[i + 1] = (uint8_t)(((v >> 8) & 127) + 64);
            img->data[i + 2] = (uint8_t)(((v >> 16) & 255));
        }
    }
    return img;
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

static int max_constant_error(const sl_image *img, int r, int g, int b) {
    int x, y, m = 0;
    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            const uint8_t *p = img->data + ((size_t)y * (size_t)img->w + (size_t)x) * 3;
            int d0 = abs((int)p[0] - r);
            int d1 = abs((int)p[1] - g);
            int d2 = abs((int)p[2] - b);
            if (d0 > m) m = d0;
            if (d1 > m) m = d1;
            if (d2 > m) m = d2;
        }
    }
    return m;
}

static double patch_psnr(const sl_image *test, const sr_eval_ref *ref,
                         int x0, int y0, int pw, int ph) {
    double mse = 0.0;
    int x, y, c, n = 0;
    for (y = y0; y < y0 + ph; y++) {
        for (x = x0; x < x0 + pw; x++) {
            size_t idx = ((size_t)y * (size_t)test->w + (size_t)x) * 3;
            for (c = 0; c < 3; c++) {
                double t = (double)sl_srgb8_to_linear(test->data[idx + c]) / (double)FX_ONE;
                double r = ref->rgb[idx + c];
                mse += (t - r) * (t - r);
                n++;
            }
        }
    }
    if (n == 0 || mse <= 1e-14) return 99.0;
    return 10.0 * log10((double)n / mse);
}

static void free_frames(sl_image **frames, int n, uint8_t **confs) {
    int i;
    for (i = 0; i < n; i++) {
        sl_image_free(frames[i]);
        if (confs) free(confs[i]);
    }
}

static void test_sizes_and_gating(void) {
    int ow = 0, oh = 0;
    sl_sr_opts o;
    printf("sizes / 3x gating\n");
    CHECK(sl_sr_out_size(100, 80, SL_SR_NATIVE, &ow, &oh) == 0 && ow == 100 && oh == 80,
          "native size");
    CHECK(sl_sr_out_size(100, 80, SL_SR_1_5X, &ow, &oh) == 0 && ow == 150 && oh == 120,
          "1.5x size");
    CHECK(sl_sr_out_size(100, 80, SL_SR_2X, &ow, &oh) == 0 && ow == 200 && oh == 160,
          "2x size");
    CHECK(sl_sr_out_size(100, 80, SL_SR_3X_EXPERIMENTAL, &ow, &oh) == 0 &&
          ow == 300 && oh == 240, "3x size");

    sl_sr_defaults(&o);
    {
        sl_image *img = make_constant(32, 24, 80, 120, 160);
        sl_sr_frame f;
        sl_sr_stats st;
        sl_image *out;
        f.image = img;
        f.to_ref = sl_sr_transform_identity();
        f.confidence = NULL;
        f.gain = 1.0f;
        f.noise_sigma = 0.0f;
        o.allow_3x = 0;
        out = sl_sr_reconstruct_image(&f, 1, SL_SR_3X_EXPERIMENTAL, &o, &st);
        CHECK(out == NULL, "3x rejected without allow flag");
        o.allow_3x = 1;
        out = sl_sr_reconstruct_image(&f, 1, SL_SR_3X_EXPERIMENTAL, &o, &st);
        CHECK(out != NULL, "3x accepted in desktop mode");
        if (out) CHECK(out->w == 96 && out->h == 72, "3x output size");
        sl_image_free(out);
        sl_image_free(img);
    }
}

static void test_transforms(void) {
    sl_sr_transform t, inv, id, comp;
    printf("transforms\n");
    t = sl_sr_transform_translation(0.37, -0.81);
    CHECK(sl_sr_transform_invert(&t, &inv) == 0, "invertible");
    CHECK(sl_sr_transform_compose(&t, &inv, &comp) == 0, "compose");
    id = sl_sr_transform_identity();
    CHECK(fabs(comp.a - id.a) < 1e-12 && fabs(comp.b - id.b) < 1e-12 &&
          fabs(comp.tx - id.tx) < 1e-12 && fabs(comp.c - id.c) < 1e-12 &&
          fabs(comp.d - id.d) < 1e-12 && fabs(comp.ty - id.ty) < 1e-12,
          "t * inv(t) == identity");
    {
        sl_sr_transform bad;
        bad.a = 1; bad.b = 2; bad.c = 2; bad.d = 4; bad.tx = 0; bad.ty = 0;
        CHECK(sl_sr_transform_invert(&bad, &inv) != 0, "singular rejected");
    }
    {
        sl_image *img = make_constant(16, 16, 40, 80, 120);
        sl_sr_frame f;
        sl_sr_opts o;
        sl_sr_stats st;
        sl_image *out;
        f.image = img;
        f.to_ref.a = 1; f.to_ref.b = 2; f.to_ref.tx = 0;
        f.to_ref.c = 2; f.to_ref.d = 4; f.to_ref.ty = 0;
        f.confidence = NULL;
        f.gain = 1.0f;
        f.noise_sigma = 0.0f;
        sl_sr_defaults(&o);
        out = sl_sr_reconstruct_image(&f, 1, SL_SR_2X, &o, &st);
        CHECK(out == NULL, "singular transform rejected by reconstruction");
        sl_image_free(out);
        sl_image_free(img);
    }
}

static void test_constant_and_ramp(void) {
    int n = 4, k;
    sl_image *imgs[4];
    sl_sr_frame frames[4];
    sl_sr_opts o;
    sl_sr_stats st;
    sl_image *out;
    printf("constant / ramp invariants\n");
    sl_color_init();
    sl_sr_defaults(&o);
    o.iterations = 2;
    o.ram_budget = 512 * 1024;
    for (k = 0; k < n; k++) {
        imgs[k] = make_constant(64, 48, 64, 128, 192);
        frames[k].image = imgs[k];
        frames[k].to_ref = sl_sr_transform_translation(0.31 * k, -0.17 * k);
        frames[k].confidence = NULL;
        frames[k].gain = 1.0f;
        frames[k].noise_sigma = 0.005f;
    }
    out = sl_sr_reconstruct_image(frames, n, SL_SR_2X, &o, &st);
    CHECK(out != NULL, "constant 2x reconstructs");
    if (out) {
        CHECK(out->w == 128 && out->h == 96, "constant 2x dimensions");
        CHECK(max_constant_error(out, 64, 128, 192) <= 2,
              "constant image stays constant (<=2 codes)");
        CHECK(st.peak_working_bytes > 0 && st.peak_working_bytes < 4u * 1024u * 1024u,
              "constant working set bounded");
        sl_image_free(out);
    }
    /* 1.5x constant too. */
    out = sl_sr_reconstruct_image(frames, n, SL_SR_1_5X, &o, &st);
    CHECK(out != NULL && out->w == 96 && out->h == 72, "1.5x dimensions");
    if (out) {
        CHECK(max_constant_error(out, 64, 128, 192) <= 2, "1.5x constant preserved");
        sl_image_free(out);
    }
    free_frames(imgs, n, NULL);
}

static void test_tiling(void) {
    int n = 3, k;
    sl_image *imgs[3];
    sl_sr_frame frames[3];
    sl_sr_opts o;
    sl_sr_stats st1, st2;
    sl_image *a, *b;
    printf("bounded-memory tiling equivalence\n");
    sl_sr_defaults(&o);
    o.iterations = 2;
    for (k = 0; k < n; k++) {
        imgs[k] = make_texture(96, 72, 1234u + (uint32_t)k * 99u);
        frames[k].image = imgs[k];
        frames[k].to_ref = sl_sr_transform_translation(0.23 * k, 0.41 * k);
        frames[k].confidence = NULL;
        frames[k].gain = 1.0f;
        frames[k].noise_sigma = 0.004f;
    }
    o.tile_w = 32; o.tile_h = 24;
    a = sl_sr_reconstruct_image(frames, n, SL_SR_2X, &o, &st1);
    o.tile_w = 512; o.tile_h = 512;
    b = sl_sr_reconstruct_image(frames, n, SL_SR_2X, &o, &st2);
    CHECK(a != NULL && b != NULL, "both tiled and whole reconstruct");
    if (a && b) {
        int d = max_abs_diff(a, b);
        CHECK(d <= 3, "tiled result matches whole image (<=3 codes)");
        printf("  tiled/whole max diff: %d codes\n", d);
    }
    CHECK(st1.peak_working_bytes < st2.peak_working_bytes,
          "small tiles use less working memory than a whole-image tile");
    printf("  peak working: tiled=%lu whole=%lu bytes\n",
           (unsigned long)st1.peak_working_bytes, (unsigned long)st2.peak_working_bytes);
    sl_image_free(a);
    sl_image_free(b);
    free_frames(imgs, n, NULL);
}

static void test_memory_scaling(void) {
    sl_sr_opts o;
    sl_sr_stats small, large;
    sl_image *i1[3], *i2[3];
    sl_sr_frame f1[3], f2[3];
    sl_image *a, *b;
    int k;
    printf("working set independent of output size\n");
    sl_sr_defaults(&o);
    o.iterations = 1;
    o.ram_budget = 1024 * 1024;
    o.tile_w = 64; o.tile_h = 48;
    for (k = 0; k < 3; k++) {
        i1[k] = make_texture(120, 90, 7u + (uint32_t)k);
        i2[k] = make_texture(240, 180, 8u + (uint32_t)k);
        f1[k].image = i1[k];
        f2[k].image = i2[k];
        f1[k].to_ref = f2[k].to_ref = sl_sr_transform_translation(0.2 * k, -0.3 * k);
        f1[k].confidence = f2[k].confidence = NULL;
        f1[k].gain = f2[k].gain = 1.0f;
        f1[k].noise_sigma = f2[k].noise_sigma = 0.004f;
    }
    a = sl_sr_reconstruct_image(f1, 3, SL_SR_2X, &o, &small);
    b = sl_sr_reconstruct_image(f2, 3, SL_SR_2X, &o, &large);
    CHECK(a != NULL && b != NULL, "both sizes reconstruct");
    CHECK(large.output_bytes > small.output_bytes * 3, "large output is much larger");
    CHECK(large.peak_working_bytes <= small.peak_working_bytes + 65536,
          "working set does not grow with output size");
    printf("  peak working: %lu (small) vs %lu (large) bytes; output %lu vs %lu\n",
           (unsigned long)small.peak_working_bytes,
           (unsigned long)large.peak_working_bytes,
           (unsigned long)small.output_bytes, (unsigned long)large.output_bytes);
    sl_image_free(a);
    sl_image_free(b);
    for (k = 0; k < 3; k++) { sl_image_free(i1[k]); sl_image_free(i2[k]); }
}

static void test_detail_gain(void) {
    sr_eval_ref *ref;
    sl_image *frames[10];
    uint8_t *confs[10];
    sl_sr_transform tr[10];
    sl_sr_frame sf[10];
    sr_eval_metrics mb, ms;
    sl_image *bicubic, *sr;
    sl_sr_opts o;
    sl_sr_stats st;
    int k;
    printf("detail gain vs bicubic (known reference, simulated sampling)\n");
    ref = sr_eval_scene_new(240, 180, 42u);
    CHECK(ref != NULL, "reference scene");
    if (!ref) return;
    CHECK(sr_eval_capture(ref, SL_SR_2X, 8, 0.004f, 99u, frames, tr, confs) == 0,
          "capture 8 synthetic 2x frames");
    for (k = 0; k < 8; k++) {
        sf[k].image = frames[k];
        sf[k].to_ref = tr[k];
        sf[k].confidence = confs[k];
        sf[k].gain = 1.0f;
        sf[k].noise_sigma = 0.004f;
    }
    bicubic = sr_eval_bicubic(frames[0], ref->w, ref->h);
    sl_sr_defaults(&o);
    o.iterations = 5;
    o.ram_budget = 4u * 1024u * 1024u;
    sr = sl_sr_reconstruct_image(sf, 8, SL_SR_2X, &o, &st);
    CHECK(bicubic && sr, "bicubic and SR outputs");
    if (bicubic && sr) {
        CHECK(sr_eval_compare(bicubic, ref, 8, &mb) == 0, "bicubic metrics");
        CHECK(sr_eval_compare(sr, ref, 8, &ms) == 0, "SR metrics");
        printf("  bicubic: psnr=%.3f hp=%.3f grad=%.3f ssim=%.4f\n",
               mb.psnr_linear, mb.highpass_psnr, mb.grad_ratio, mb.ssim_luma);
        printf("  sr     : psnr=%.3f hp=%.3f grad=%.3f ssim=%.4f\n",
               ms.psnr_linear, ms.highpass_psnr, ms.grad_ratio, ms.ssim_luma);
        CHECK(ms.psnr_linear > mb.psnr_linear + 0.5, "SR improves PSNR by >0.5 dB");
        CHECK(ms.highpass_psnr > mb.highpass_psnr + 0.5, "SR improves detail band by >0.5 dB");
        CHECK(fabs(ms.grad_ratio - 1.0) < fabs(mb.grad_ratio - 1.0),
              "SR gradient energy closer to reference");
        CHECK(ms.ssim_luma > mb.ssim_luma, "SR improves SSIM");
        sl_image_free(sr);
    }
    sl_image_free(bicubic);
    free_frames(frames, 8, confs);
    sr_eval_scene_free(ref);

    /* Negative control: no subpixel diversity, no back-projection.  Fusion of
     * identical frames must not invent detail. */
    ref = sr_eval_scene_new(160, 120, 7u);
    if (ref) {
        sl_image *fr[4];
        uint8_t *cf[4];
        sl_sr_transform tt[4];
        sl_sr_frame ff[4];
        sr_eval_metrics m0, m1;
        sl_image *b0, *s0;
        sl_sr_opts oo;
        sl_sr_stats ss;
        int j;
        CHECK(sr_eval_capture_identity(ref, SL_SR_2X, 4, 0.0f, 11u, fr, tt, cf) == 0,
              "capture identity-control frames");
        for (j = 0; j < 4; j++) {
            ff[j].image = fr[j];
            ff[j].to_ref = tt[j];
            ff[j].confidence = cf[j];
            ff[j].gain = 1.0f;
            ff[j].noise_sigma = 0.002f;
        }
        b0 = sr_eval_bicubic(fr[0], ref->w, ref->h);
        sl_sr_defaults(&oo);
        oo.iterations = 0;
        s0 = sl_sr_reconstruct_image(ff, 4, SL_SR_2X, &oo, &ss);
        if (b0 && s0 && sr_eval_compare(b0, ref, 8, &m0) == 0 &&
            sr_eval_compare(s0, ref, 8, &m1) == 0) {
            printf("  control (identical frames, no BP): sr=%.3f bicubic=%.3f db\n",
                   m1.psnr_linear, m0.psnr_linear);
            CHECK(m1.psnr_linear <= m0.psnr_linear + 0.15,
                  "no-detail control: SR does not beat bicubic without subpixel data");
        } else {
            CHECK(0, "control metrics");
        }
        sl_image_free(b0);
        sl_image_free(s0);
        free_frames(fr, 4, cf);
        sr_eval_scene_free(ref);
    }
}

static void test_confidence(void) {
    sr_eval_ref *ref;
    sl_image *frames[6];
    uint8_t *confs[6];
    sl_sr_transform tr[6];
    sl_sr_frame sf[6];
    sl_image *with_mask, *without_mask;
    sl_sr_opts o;
    sl_sr_stats st;
    int k, x, y, lw, lh, xa, xb, ya, yb;
    double p_on, p_off;
    printf("confidence-mask rejection\n");
    ref = sr_eval_scene_new(192, 144, 21u);
    CHECK(ref != NULL, "confidence reference");
    if (!ref) return;
    CHECK(sr_eval_capture(ref, SL_SR_2X, 6, 0.003f, 33u, frames, tr, confs) == 0,
          "capture confidence frames");
    lw = frames[0]->w;
    lh = frames[0]->h;
    xa = lw / 3; xb = 2 * lw / 3;
    ya = lh / 3; yb = 2 * lh / 3;
    /* Corrupt one frame in a central patch, and mark just that patch untrusted. */
    for (y = ya; y < yb; y++) {
        for (x = xa; x < xb; x++) {
            size_t i = ((size_t)y * (size_t)lw + (size_t)x) * 3;
            frames[2]->data[i + 0] = 250;
            frames[2]->data[i + 1] = 10;
            frames[2]->data[i + 2] = 10;
            confs[2][(size_t)y * (size_t)lw + (size_t)x] = 0;
        }
    }
    for (k = 0; k < 6; k++) {
        sf[k].image = frames[k];
        sf[k].to_ref = tr[k];
        sf[k].confidence = confs[k];
        sf[k].gain = 1.0f;
        sf[k].noise_sigma = 0.003f;
    }
    sl_sr_defaults(&o);
    o.iterations = 2;
    o.ram_budget = 4u * 1024u * 1024u;
    with_mask = sl_sr_reconstruct_image(sf, 6, SL_SR_2X, &o, &st);
    for (k = 0; k < 6; k++) sf[k].confidence = NULL;
    without_mask = sl_sr_reconstruct_image(sf, 6, SL_SR_2X, &o, &st);
    CHECK(with_mask && without_mask, "both confidence variants reconstruct");
    if (with_mask && without_mask) {
        p_on = patch_psnr(with_mask, ref, 2 * xa, 2 * ya, 2 * (xb - xa), 2 * (yb - ya));
        p_off = patch_psnr(without_mask, ref, 2 * xa, 2 * ya, 2 * (xb - xa), 2 * (yb - ya));
        printf("  corrupted patch PSNR: masked=%.3f unmasked=%.3f dB\n", p_on, p_off);
        CHECK(p_on > p_off + 1.0, "confidence mask rejects corrupted samples by >1 dB");
    }
    sl_image_free(with_mask);
    sl_image_free(without_mask);
    free_frames(frames, 6, confs);
    sr_eval_scene_free(ref);
}

static void test_3x(void) {
    sr_eval_ref *ref;
    sl_image *frames[8];
    uint8_t *confs[8];
    sl_sr_transform tr[8];
    sl_sr_frame sf[8];
    sl_image *sr;
    sl_sr_opts o;
    sl_sr_stats st;
    sr_eval_metrics m;
    int k;
    printf("experimental 3x desktop mode\n");
    ref = sr_eval_scene_new(180, 135, 5u);
    CHECK(ref != NULL, "3x reference");
    if (!ref) return;
    CHECK(sr_eval_capture(ref, SL_SR_3X_EXPERIMENTAL, 8, 0.002f, 77u, frames, tr, confs) == 0,
          "capture 3x frames");
    for (k = 0; k < 8; k++) {
        sf[k].image = frames[k];
        sf[k].to_ref = tr[k];
        sf[k].confidence = confs[k];
        sf[k].gain = 1.0f;
        sf[k].noise_sigma = 0.002f;
    }
    sl_sr_defaults(&o);
    o.allow_3x = 1;
    o.iterations = 2;
    o.tile_w = 96; o.tile_h = 72;
    sr = sl_sr_reconstruct_image(sf, 8, SL_SR_3X_EXPERIMENTAL, &o, &st);
    CHECK(sr != NULL, "3x reconstructs");
    if (sr) {
        CHECK(sr->w == 180 && sr->h == 135, "3x dimensions");
        CHECK(sr_eval_compare(sr, ref, 10, &m) == 0, "3x metrics");
        CHECK(m.psnr_linear > 13.0, "3x output is sane (>13 dB)");
        printf("  3x: psnr=%.3f hp=%.3f grad=%.3f overshoot=%.2f%%\n",
               m.psnr_linear, m.highpass_psnr, m.grad_ratio, m.overshoot_pct);
        sl_image_free(sr);
    }
    free_frames(frames, 8, confs);
    sr_eval_scene_free(ref);
}

/* ---- integration surface: streaming reader, bands, noise, frame cap ---- */

typedef struct {
    const sl_image *img;
    const uint8_t *conf;
    int fail_row;               /* row whose read fails, or -1 */
    unsigned long reads;
} reader_ctx;

static int reader_row(void *user, int y, int x0, int count, uint8_t *rgb, uint8_t *conf) {
    reader_ctx *r = (reader_ctx *)user;
    size_t off = (size_t)y * (size_t)r->img->w + (size_t)x0;
    r->reads++;
    if (y == r->fail_row) return -1;
    if (y < 0 || y >= r->img->h || x0 < 0 || x0 + count > r->img->w) return -1;
    memcpy(rgb, r->img->data + off * 3, (size_t)count * 3);
    if (conf && r->conf) memcpy(conf, r->conf + off, (size_t)count);
    return 0;
}

typedef struct { sl_image *img; } band_sink;

static int band_cb(void *user, int x, int y, int w, int h, const uint8_t *rgb) {
    band_sink *b = (band_sink *)user;
    int row;
    for (row = 0; row < h; row++)
        memcpy(b->img->data + ((size_t)(y + row) * (size_t)b->img->w + (size_t)x) * 3,
               rgb + (size_t)row * (size_t)w * 3, (size_t)w * 3);
    return 0;
}

static void test_streaming_reader(void) {
    enum { N = 4, W = 80, H = 60 };
    sl_image *imgs[N];
    uint8_t *conf = NULL;
    sl_sr_frame res[N], str[N];
    sl_sr_reader rd[N];
    reader_ctx rc[N];
    sl_sr_opts o;
    sl_sr_stats st;
    sl_image *a, *b, *bands;
    int k, i, ow, oh, y;
    printf("streaming reader, bands and frame cap\n");
    conf = (uint8_t *)malloc((size_t)W * H);
    for (i = 0; i < W * H; i++) conf[i] = (uint8_t)((i % 7 == 0) ? 0 : 255);
    for (k = 0; k < N; k++) {
        imgs[k] = make_texture(W, H, 777u + (uint32_t)k * 31u);
        res[k].image = imgs[k];
        res[k].to_ref = sl_sr_transform_translation(0.27 * k, -0.19 * k);
        res[k].confidence = k == 2 ? conf : NULL;
        res[k].gain = 1.0f;
        res[k].noise_sigma = 0.0f;
        res[k].reader = NULL;
        rc[k].img = imgs[k];
        rc[k].conf = k == 2 ? conf : NULL;
        rc[k].fail_row = -1;
        rc[k].reads = 0;
        rd[k].user = &rc[k];
        rd[k].w = W;
        rd[k].h = H;
        rd[k].has_confidence = k == 2;
        rd[k].read_row = reader_row;
        str[k] = res[k];
        str[k].image = NULL;
        str[k].confidence = NULL;
        str[k].reader = &rd[k];
    }
    sl_sr_defaults(&o);
    o.iterations = 2;
    o.tile_w = 48; o.tile_h = 24;
    a = sl_sr_reconstruct_image(res, N, SL_SR_2X, &o, &st);
    b = sl_sr_reconstruct_image(str, N, SL_SR_2X, &o, &st);
    CHECK(a && b && max_abs_diff(a, b) == 0,
          "streaming reader reproduces the resident-image result bit-exactly");
    CHECK(rc[0].reads > 0 && rc[2].reads > 0, "frames were read through the reader");

    for (k = 0; k < N; k++) {
        float s1 = sl_sr_frame_noise(&res[k]), s2 = sl_sr_frame_noise(&str[k]);
        CHECK(s1 > 0.0f && s1 == s2, "frame noise estimate identical for both inputs");
        str[k].noise_sigma = s2;
    }
    sl_sr_out_size(W, H, SL_SR_2X, &ow, &oh);
    bands = sl_image_new(ow, oh);
    for (y = 0; y < oh; y += 48) {
        band_sink sink;
        sl_sr_opts ob = o;
        sink.img = bands;
        ob.out_y0 = y;
        ob.out_y1 = y + 48 < oh ? y + 48 : oh;
        CHECK(sl_sr_reconstruct(str, N, SL_SR_2X, &ob, band_cb, &sink, NULL) == 0,
              "band reconstruct succeeds");
    }
    CHECK(a && bands && max_abs_diff(a, bands) == 0,
          "per-band reconstruction (precomputed noise) equals the whole image");
    {
        sl_sr_opts ob = o;
        band_sink sink;
        sink.img = bands;
        ob.out_y0 = 10; ob.out_y1 = 48;
        CHECK(sl_sr_reconstruct(str, N, SL_SR_2X, &ob, band_cb, &sink, NULL) == -1,
              "band start off the tile grid is rejected");
        ob.out_y0 = 0; ob.out_y1 = oh + 1;
        CHECK(sl_sr_reconstruct(str, N, SL_SR_2X, &ob, band_cb, &sink, NULL) == -1,
              "band past the image is rejected");
        rc[1].fail_row = H / 2;
        CHECK(sl_sr_reconstruct(str, N, SL_SR_2X, &o, band_cb, &sink, NULL) == -1,
              "a failing reader aborts the reconstruction");
        rc[1].fail_row = -1;
    }
    sl_image_free(a);
    sl_image_free(b);
    sl_image_free(bands);
    for (k = 0; k < N; k++) sl_image_free(imgs[k]);

    {
        /* Frame cap: the .SLN maximum of 64 is accepted, 65 is not. */
        static sl_sr_frame many[SL_SR_MAX_FRAMES + 1];
        sl_image *flat = make_texture(16, 12, 5u);
        sl_image *out;
        CHECK(SL_SR_MAX_FRAMES == 64, "frame cap equals the SLN/multiframe maximum");
        for (k = 0; k <= SL_SR_MAX_FRAMES; k++) {
            many[k].image = flat;
            many[k].to_ref = sl_sr_transform_translation(0.01 * k, 0.0);
            many[k].confidence = NULL;
            many[k].gain = 1.0f;
            many[k].noise_sigma = 0.01f;
            many[k].reader = NULL;
        }
        sl_sr_defaults(&o);
        o.iterations = 0;
        out = sl_sr_reconstruct_image(many, SL_SR_MAX_FRAMES, SL_SR_NATIVE, &o, NULL);
        CHECK(out != NULL, "64 frames accepted");
        sl_image_free(out);
        out = sl_sr_reconstruct_image(many, SL_SR_MAX_FRAMES + 1, SL_SR_NATIVE, &o, NULL);
        CHECK(out == NULL, "65 frames rejected");
        sl_image_free(flat);
    }
    free(conf);
}

/* Two high-pass samples (1.0 and 0.25): an even count must take their mean. */
static void test_noise_median(void) {
    sl_image *img = make_constant(4, 3, 0, 0, 0);
    sl_sr_frame fr;
    float s;
    printf("noise estimate median\n");
    if (!img) { CHECK(0, "noise image alloc"); return; }
    memset(img->data + (1 * 4 + 1) * 3, 255, 3);
    memset(&fr, 0, sizeof fr);
    fr.image = img;
    s = sl_sr_frame_noise(&fr) * 0.6744898f * 1.118034f;
    CHECK(fabsf(s - 0.625f) < 1e-3f, "even-count median averages the middle pair");
    sl_image_free(img);
}

int main(void) {
    printf("== super-resolution experimental tests ==\n");
    test_noise_median();
    test_sizes_and_gating();
    test_transforms();
    test_constant_and_ramp();
    test_tiling();
    test_memory_scaling();
    test_detail_gain();
    test_confidence();
    test_3x();
    test_streaming_reader();
    printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
