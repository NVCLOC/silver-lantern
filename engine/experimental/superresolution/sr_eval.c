/* sr_eval.c — see sr_eval.h.  GPLv2.  Part of Silver Lantern. */
#include "sr_eval.h"
#include "color.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint32_t eval_rng(uint32_t *s) {
    *s = *s * 1664525u + 1013904223u;
    return *s;
}

static double eval_rand(uint32_t *s) {
    return (double)(eval_rng(s) >> 8) * (1.0 / 16777216.0);
}

static double eval_gauss(uint32_t *s) {
    double u1 = eval_rand(s);
    double u2 = eval_rand(s);
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ---- scene -------------------------------------------------------------- */

static float zone_value(int x, int y, int w, int h) {
    double cx = 0.36 * (double)w;
    double cy = 0.44 * (double)h;
    double dx = (double)x - cx, dy = (double)y - cy;
    double r2 = dx * dx + dy * dy;
    double k = 0.0062;
    return (float)(0.5 + 0.5 * cos(k * r2));
}

static float star_value(int x, int y, int w, int h) {
    double cx = 0.70 * (double)w;
    double cy = 0.76 * (double)h;
    double dx = (double)x - cx, dy = (double)y - cy;
    double r = sqrt(dx * dx + dy * dy);
    double radius = 0.18 * (double)(w < h ? w : h);
    if (r > radius) return -1.0f;
    return (float)(0.5 + 0.5 * cos(42.0 * atan2(dy, dx)));
}

sr_eval_ref *sr_eval_scene_new(int w, int h, uint32_t seed) {
    sr_eval_ref *ref;
    int x, y;
    if (w < 32 || h < 32) return NULL;
    ref = (sr_eval_ref *)malloc(sizeof(*ref));
    if (!ref) return NULL;
    ref->w = w;
    ref->h = h;
    ref->rgb = (float *)malloc((size_t)w * (size_t)h * 3 * sizeof(float));
    if (!ref->rgb) { free(ref); return NULL; }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            float nx = (float)x / (float)(w - 1);
            float ny = (float)y / (float)(h - 1);
            float bg = 0.07f + 0.28f * nx + 0.10f * ny;
            float zp = zone_value(x, y, w, h);
            float v = bg * (0.42f + 0.95f * zp);
            float star = star_value(x, y, w, h);

            /* Fine gratings near the high-resolution Nyquist limit. */
            if (x > w * 3 / 5 && x < w * 95 / 100 &&
                y > h * 6 / 100 && y < h * 30 / 100) {
                int period = 3 + (x / (w / 12) + y / (h / 10)) % 4;
                v = 0.5f + 0.42f * (((x + 2 * y) % period) < period / 2 ? 1.0f : -1.0f);
            }
            /* Slanted edges and hard bars. */
            if (x > w * 8 / 100 && x < w * 32 / 100 &&
                y > h * 55 / 100 && y < h * 90 / 100) {
                int edge = (int)(w * 0.20) + (y - h * 55 / 100) / 6;
                v = (x < edge) ? 0.92f : 0.035f;
            }
            /* Small pseudo-random texture blocks (2-4 px cells). */
            if (x > w * 36 / 100 && x < w * 56 / 100 &&
                y > h * 8 / 100 && y < h * 26 / 100) {
                uint32_t hsh = (uint32_t)((x / 3) * 73856093u ^ (y / 3) * 19349663u ^ seed);
                hsh ^= hsh >> 13;
                v = 0.10f + 0.80f * (float)(hsh & 1023u) / 1023.0f;
            }
            if (star >= 0.0f) v = 0.15f + 0.78f * star;

            /* Mild chroma structure so channels are not identical. */
            {
                float rr = clampf(v * (0.88f + 0.20f * nx) + 0.015f * sinf(31.0f * ny), 0.0f, 1.0f);
                float gg = clampf(v, 0.0f, 1.0f);
                float bb = clampf(v * (1.08f - 0.20f * ny) + 0.010f * cosf(27.0f * nx), 0.0f, 1.0f);
                size_t i = ((size_t)y * (size_t)w + (size_t)x) * 3;
                ref->rgb[i + 0] = rr;
                ref->rgb[i + 1] = gg;
                ref->rgb[i + 2] = bb;
            }
        }
    }
    return ref;
}

void sr_eval_scene_free(sr_eval_ref *ref) {
    if (!ref) return;
    free(ref->rgb);
    free(ref);
}

int sr_eval_write_ppm(const sl_image *img, const char *path) {
    return sl_image_write_ppm(img, path);
}

static void eval_ref_to_image(const sr_eval_ref *ref, sl_image *img) {
    size_t i, n = (size_t)ref->w * (size_t)ref->h * 3;
    for (i = 0; i < n; i++) {
        float v = clampf(ref->rgb[i], 0.0f, 1.0f);
        img->data[i] = sl_linear_to_srgb8((fx_t)(v * (float)FX_ONE + 0.5f));
    }
}

int sr_eval_scene_write_ppm(const sr_eval_ref *ref, const char *path) {
    sl_image *img;
    int rc;
    if (!ref) return -1;
    img = sl_image_new(ref->w, ref->h);
    if (!img) return -1;
    eval_ref_to_image(ref, img);
    rc = sl_image_write_ppm(img, path);
    sl_image_free(img);
    return rc;
}

/* ---- simulation --------------------------------------------------------- */

static void eval_sample_ref(const sr_eval_ref *ref, double x, double y,
                            float out[3]) {
    double sx = x - 0.5, sy = y - 0.5;
    int ix = (int)floor(sx), iy = (int)floor(sy);
    double fx = sx - ix, fy = sy - iy;
    int x0 = ix < 0 ? 0 : (ix >= ref->w ? ref->w - 1 : ix);
    int x1 = ix + 1 < 0 ? 0 : (ix + 1 >= ref->w ? ref->w - 1 : ix + 1);
    int y0 = iy < 0 ? 0 : (iy >= ref->h ? ref->h - 1 : iy);
    int y1 = iy + 1 < 0 ? 0 : (iy + 1 >= ref->h ? ref->h - 1 : iy + 1);
    int c;
    for (c = 0; c < 3; c++) {
        double a = ref->rgb[((size_t)y0 * (size_t)ref->w + (size_t)x0) * 3 + c];
        double b = ref->rgb[((size_t)y0 * (size_t)ref->w + (size_t)x1) * 3 + c];
        double d = ref->rgb[((size_t)y1 * (size_t)ref->w + (size_t)x0) * 3 + c];
        double e = ref->rgb[((size_t)y1 * (size_t)ref->w + (size_t)x1) * 3 + c];
        out[c] = (float)((a * (1.0 - fx) + b * fx) * (1.0 - fy) +
                         (d * (1.0 - fx) + e * fx) * fy);
    }
}

int sr_eval_capture(const sr_eval_ref *ref, sl_sr_scale scale, int nframes,
                    float noise_sigma, uint32_t seed, sl_image **frames,
                    sl_sr_transform *transforms, uint8_t **confs);

static int capture_fail(sl_image **frames, uint8_t **confs, int n) {
    int k;
    for (k = 0; k < n; k++) {
        sl_image_free(frames[k]);
        frames[k] = NULL;
        if (confs) { free(confs[k]); confs[k] = NULL; }
    }
    return -1;
}

static int capture_impl(const sr_eval_ref *ref, sl_sr_scale scale, int nframes,
                        float noise_sigma, uint32_t seed, sl_image **frames,
                        sl_sr_transform *transforms, uint8_t **confs,
                        int use_random_transforms) {
    int num, den, lw, lh, k, x, y, c;
    double s;
    uint32_t rng = seed ? seed : 7u;
    if (!ref || !frames || !transforms || nframes < 1 ||
        nframes > SL_SR_MAX_FRAMES) return -1;
    switch (scale) {
    case SL_SR_NATIVE: num = 1; den = 1; break;
    case SL_SR_1_5X: num = 3; den = 2; break;
    case SL_SR_2X: num = 2; den = 1; break;
    case SL_SR_3X_EXPERIMENTAL: num = 3; den = 1; break;
    default: return -1;
    }
    s = (double)num / (double)den;
    lw = (ref->w * den) / num;
    lh = (ref->h * den) / num;
    if (lw < 2 || lh < 2) return -1;
    if (((lw * num + den - 1) / den) != ref->w ||
        ((lh * num + den - 1) / den) != ref->h) return -1;

    for (k = 0; k < nframes; k++) {
        sl_sr_transform t;
        if (k == 0 || !use_random_transforms) {
            t = sl_sr_transform_identity();
        } else {
            double dx = (eval_rand(&rng) - 0.5) * 2.2;
            double dy = (eval_rand(&rng) - 0.5) * 2.2;
            double rot = (eval_rand(&rng) - 0.5) * 0.006;
            double sc = 1.0 + (eval_rand(&rng) - 0.5) * 0.004;
            double ca = cos(rot), sa = sin(rot);
            double cx = 0.5 * (double)lw, cy = 0.5 * (double)lh;
            t.a = sc * ca; t.b = -sc * sa;
            t.c = sc * sa; t.d = sc * ca;
            t.tx = dx + cx - t.a * cx - t.b * cy;
            t.ty = dy + cy - t.c * cx - t.d * cy;
        }
        transforms[k] = t;
        frames[k] = sl_image_new(lw, lh);
        if (!frames[k]) return capture_fail(frames, confs, k);
        if (confs) {
            confs[k] = (uint8_t *)malloc((size_t)lw * (size_t)lh);
            if (!confs[k]) return capture_fail(frames, confs, k + 1);
            memset(confs[k], 255, (size_t)lw * (size_t)lh);
        }
        for (y = 0; y < lh; y++) {
            for (x = 0; x < lw; x++) {
                double px = (double)x + 0.5, py = (double)y + 0.5;
                double rx = t.a * px + t.b * py + t.tx;
                double ry = t.c * px + t.d * py + t.ty;
                float acc[3] = {0.0f, 0.0f, 0.0f};
                int sy, sx;
                size_t idx = ((size_t)y * (size_t)lw + (size_t)x) * 3;
                for (sy = 0; sy < 4; sy++) {
                    for (sx = 0; sx < 4; sx++) {
                        double ox = ((double)sx + 0.5) / 4.0 - 0.5;
                        double oy = ((double)sy + 0.5) / 4.0 - 0.5;
                        float v[3];
                        eval_sample_ref(ref, (rx + ox) * s, (ry + oy) * s, v);
                        acc[0] += v[0]; acc[1] += v[1]; acc[2] += v[2];
                    }
                }
                for (c = 0; c < 3; c++) {
                    double v = (double)acc[c] / 16.0;
                    if (noise_sigma > 0.0f) v += (double)noise_sigma * eval_gauss(&rng);
                    if (v < 0.0) v = 0.0;
                    if (v > 1.0) v = 1.0;
                    frames[k]->data[idx + c] =
                        sl_linear_to_srgb8((fx_t)(v * (double)FX_ONE + 0.5));
                }
            }
        }
    }
    return 0;
}

int sr_eval_capture(const sr_eval_ref *ref, sl_sr_scale scale, int nframes,
                    float noise_sigma, uint32_t seed, sl_image **frames,
                    sl_sr_transform *transforms, uint8_t **confs) {
    return capture_impl(ref, scale, nframes, noise_sigma, seed, frames,
                        transforms, confs, 1);
}

int sr_eval_capture_identity(const sr_eval_ref *ref, sl_sr_scale scale,
                             int nframes, float noise_sigma, uint32_t seed,
                             sl_image **frames, sl_sr_transform *transforms,
                             uint8_t **confs) {
    return capture_impl(ref, scale, nframes, noise_sigma, seed, frames,
                        transforms, confs, 0);
}

/* ---- bicubic baseline --------------------------------------------------- */

void sr_eval_add_noise(sl_image *img, float sigma, uint32_t seed) {
    uint32_t rng = seed ? seed : 3u;
    size_t i, n;
    if (!img || sigma <= 0.0f) return;
    n = (size_t)img->w * (size_t)img->h * 3;
    for (i = 0; i < n; i++) {
        double v = (double)sl_srgb8_to_linear(img->data[i]) / (double)FX_ONE;
        v += (double)sigma * eval_gauss(&rng);
        if (v < 0.0) v = 0.0;
        if (v > 1.0) v = 1.0;
        img->data[i] = sl_linear_to_srgb8((fx_t)(v * (double)FX_ONE + 0.5));
    }
}

static double eval_cubic_weight(double t) {
    t = fabs(t);
    if (t <= 1.0) return 1.5 * t * t * t - 2.5 * t * t + 1.0;
    if (t < 2.0) return -0.5 * t * t * t + 2.5 * t * t - 4.0 * t + 2.0;
    return 0.0;
}

static void eval_sample_srgb_cubic(const sl_image *in, double x, double y,
                                   float out[3]) {
    double sx = x - 0.5, sy = y - 0.5;
    int ix = (int)floor(sx), iy = (int)floor(sy);
    double fx = sx - ix, fy = sy - iy;
    int i, j, c;
    int x0 = ix < 0 ? 0 : (ix >= in->w ? in->w - 1 : ix);
    int y0 = iy < 0 ? 0 : (iy >= in->h ? in->h - 1 : iy);
    out[0] = out[1] = out[2] = 0.0f;
    for (j = 0; j < 4; j++) {
        int yy = y0 - 1 + j;
        double wy = eval_cubic_weight(fy - (double)(j - 1));
        if (yy < 0) yy = 0;
        if (yy >= in->h) yy = in->h - 1;
        for (i = 0; i < 4; i++) {
            int xx = x0 - 1 + i;
            double w = wy * eval_cubic_weight(fx - (double)(i - 1));
            const uint8_t *p;
            if (xx < 0) xx = 0;
            if (xx >= in->w) xx = in->w - 1;
            p = in->data + ((size_t)yy * (size_t)in->w + (size_t)xx) * 3;
            for (c = 0; c < 3; c++) {
                out[c] += (float)(w * (double)sl_srgb8_to_linear(p[c]) /
                                  (double)FX_ONE);
            }
        }
    }
}

sl_image *sr_eval_bicubic(const sl_image *in, int out_w, int out_h) {
    sl_image *out;
    double sx, sy;
    int x, y, c;
    if (!in || out_w <= 0 || out_h <= 0) return NULL;
    out = sl_image_new(out_w, out_h);
    if (!out) return NULL;
    sx = (double)in->w / (double)out_w;
    sy = (double)in->h / (double)out_h;
    for (y = 0; y < out_h; y++) {
        for (x = 0; x < out_w; x++) {
            float v[3];
            size_t idx = ((size_t)y * (size_t)out_w + (size_t)x) * 3;
            eval_sample_srgb_cubic(in, ((double)x + 0.5) * sx, ((double)y + 0.5) * sy, v);
            for (c = 0; c < 3; c++) {
                v[c] = clampf(v[c], 0.0f, 1.0f);
                out->data[idx + c] =
                    sl_linear_to_srgb8((fx_t)(v[c] * (float)FX_ONE + 0.5f));
            }
        }
    }
    return out;
}

/* ---- metrics ------------------------------------------------------------ */

static double psnr_from_mse(double mse) {
    if (mse <= 1e-14) return 99.0;
    return 10.0 * log10(1.0 / mse);
}

static float test_luma(const sl_image *img, int x, int y) {
    const uint8_t *p = img->data + ((size_t)y * (size_t)img->w + (size_t)x) * 3;
    return (0.299f * (float)sl_srgb8_to_linear(p[0]) +
            0.587f * (float)sl_srgb8_to_linear(p[1]) +
            0.114f * (float)sl_srgb8_to_linear(p[2])) / (float)FX_ONE;
}

static float ref_luma(const sr_eval_ref *ref, int x, int y) {
    const float *p = ref->rgb + ((size_t)y * (size_t)ref->w + (size_t)x) * 3;
    return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
}

static float luma_boxes(float *l, int w, int h, int x, int y, int r,
                        float *minv, float *maxv) {
    float sum = 0.0f;
    int n = 0, yy, xx;
    float lo = 1e9f, hi = -1e9f;
    for (yy = y - r; yy <= y + r; yy++) {
        if (yy < 0 || yy >= h) continue;
        for (xx = x - r; xx <= x + r; xx++) {
            float v;
            if (xx < 0 || xx >= w) continue;
            v = l[(size_t)yy * (size_t)w + (size_t)xx];
            sum += v;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
            n++;
        }
    }
    if (minv) *minv = lo;
    if (maxv) *maxv = hi;
    return n ? sum / (float)n : 0.0f;
}

int sr_eval_compare(const sl_image *test, const sr_eval_ref *ref, int border,
                    sr_eval_metrics *out) {
    int w, h, x, y;
    float *lr = NULL, *lt = NULL;
    double mse_lin = 0.0, mse_srgb = 0.0, mse_hp = 0.0;
    double grad_ref = 0.0, grad_test = 0.0;
    double flat_sq = 0.0;
    long flat_n = 0, over_n = 0, count = 0;
    double ssim_sum = 0.0;
    long ssim_n = 0;
    if (!test || !ref || !out) return -1;
    if (test->w != ref->w || test->h != ref->h) return -1;
    if (border < 0) border = 0;
    w = test->w; h = test->h;
    if (w <= 2 * border + 8 || h <= 2 * border + 8) return -1;
    lr = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
    lt = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
    if (!lr || !lt) { free(lr); free(lt); return -1; }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            lr[(size_t)y * (size_t)w + (size_t)x] = ref_luma(ref, x, y);
            lt[(size_t)y * (size_t)w + (size_t)x] = test_luma(test, x, y);
        }
    }
    for (y = border; y < h - border; y++) {
        for (x = border; x < w - border; x++) {
            size_t idx = ((size_t)y * (size_t)w + (size_t)x) * 3;
            const uint8_t *p = test->data + idx;
            float tr = (float)sl_srgb8_to_linear(p[0]) / (float)FX_ONE;
            float tg = (float)sl_srgb8_to_linear(p[1]) / (float)FX_ONE;
            float tb = (float)sl_srgb8_to_linear(p[2]) / (float)FX_ONE;
            float rr = ref->rgb[idx + 0];
            float rg = ref->rgb[idx + 1];
            float rb = ref->rgb[idx + 2];
            float hp_t, hp_r, fmin, fmax;
            float gxt, gyt, gxr, gyr;
            int sr, sg, sb;
            mse_lin += ((tr - rr) * (tr - rr) + (tg - rg) * (tg - rg) +
                        (tb - rb) * (tb - rb)) / 3.0;
            sr = sl_linear_to_srgb8((fx_t)(clampf(rr, 0.0f, 1.0f) * (float)FX_ONE + 0.5f));
            sg = sl_linear_to_srgb8((fx_t)(clampf(rg, 0.0f, 1.0f) * (float)FX_ONE + 0.5f));
            sb = sl_linear_to_srgb8((fx_t)(clampf(rb, 0.0f, 1.0f) * (float)FX_ONE + 0.5f));
            mse_srgb += ((double)(p[0] - sr) * (p[0] - sr) +
                         (double)(p[1] - sg) * (p[1] - sg) +
                         (double)(p[2] - sb) * (p[2] - sb)) / (3.0 * 255.0 * 255.0);

            hp_t = lt[(size_t)y * (size_t)w + (size_t)x] -
                   luma_boxes(lt, w, h, x, y, 1, NULL, NULL);
            hp_r = lr[(size_t)y * (size_t)w + (size_t)x] -
                   luma_boxes(lr, w, h, x, y, 1, NULL, NULL);
            mse_hp += (hp_t - hp_r) * (hp_t - hp_r);

            gxt = lt[(size_t)y * (size_t)w + (size_t)(x + 1)] -
                  lt[(size_t)y * (size_t)w + (size_t)(x - 1)];
            gyt = lt[(size_t)(y + 1) * (size_t)w + (size_t)x] -
                  lt[(size_t)(y - 1) * (size_t)w + (size_t)x];
            gxr = lr[(size_t)y * (size_t)w + (size_t)(x + 1)] -
                  lr[(size_t)y * (size_t)w + (size_t)(x - 1)];
            gyr = lr[(size_t)(y + 1) * (size_t)w + (size_t)x] -
                  lr[(size_t)(y - 1) * (size_t)w + (size_t)x];
            grad_test += sqrt(0.25 * (gxt * gxt + gyt * gyt));
            grad_ref += sqrt(0.25 * (gxr * gxr + gyr * gyr));

            if (sqrt(0.25 * (gxr * gxr + gyr * gyr)) < 0.004f) {
                float e = lt[(size_t)y * (size_t)w + (size_t)x] -
                          lr[(size_t)y * (size_t)w + (size_t)x];
                flat_sq += (double)e * e;
                flat_n++;
            }
            luma_boxes(lr, w, h, x, y, 2, &fmin, &fmax);
            {
                float tl = lt[(size_t)y * (size_t)w + (size_t)x];
                if (tl > fmax + 0.04f || tl < fmin - 0.04f) over_n++;
            }
            count++;
        }
    }
    /* SSIM on luma, 8x8 windows. */
    {
        int wy, wx;
        for (wy = border; wy + 8 <= h - border; wy += 4) {
            for (wx = border; wx + 8 <= w - border; wx += 4) {
                double ma = 0.0, mb = 0.0, va = 0.0, vb = 0.0, cov = 0.0;
                int yy, xx, n = 0;
                for (yy = wy; yy < wy + 8; yy++) {
                    for (xx = wx; xx < wx + 8; xx++) {
                        ma += lr[(size_t)yy * (size_t)w + (size_t)xx];
                        mb += lt[(size_t)yy * (size_t)w + (size_t)xx];
                        n++;
                    }
                }
                ma /= n; mb /= n;
                for (yy = wy; yy < wy + 8; yy++) {
                    for (xx = wx; xx < wx + 8; xx++) {
                        double a = lr[(size_t)yy * (size_t)w + (size_t)xx] - ma;
                        double b = lt[(size_t)yy * (size_t)w + (size_t)xx] - mb;
                        va += a * a; vb += b * b; cov += a * b;
                    }
                }
                va /= n; vb /= n; cov /= n;
                ssim_sum += ((2.0 * ma * mb + 0.0001) * (2.0 * cov + 0.0009)) /
                            ((ma * ma + mb * mb + 0.0001) * (va + vb + 0.0009));
                ssim_n++;
            }
        }
    }
    free(lr);
    free(lt);
    if (count == 0) return -1;
    out->psnr_linear = psnr_from_mse(mse_lin / (double)count);
    out->psnr_srgb = psnr_from_mse(mse_srgb / (double)count);
    out->ssim_luma = ssim_n ? ssim_sum / (double)ssim_n : 0.0;
    out->highpass_psnr = psnr_from_mse(mse_hp / (double)count);
    out->grad_ratio = grad_ref > 1e-12 ? grad_test / grad_ref : 1.0;
    out->overshoot_pct = 100.0 * (double)over_n / (double)count;
    out->flat_noise = flat_n ? sqrt(flat_sq / (double)flat_n) : 0.0;
    return 0;
}
