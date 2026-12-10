/* sr.c — experimental multi-frame super-resolution.  See sr.h.
 *
 * GPLv2. Part of Silver Lantern.
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "sr.h"
#include "color.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(SL_SR_ENABLE_VULKAN)
#include "gpu/vulkan/sr_vk.h"
#endif

#if defined(_WIN32)
#include <windows.h>
#endif

static double sr_wall_now(void) {
#if defined(_WIN32)
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

#if defined(SL_ENGINE_NO_HOST_IO) && !defined(SL_SR_ENABLE_3X_EMBEDDED)
#define SL_SR_HAVE_3X 0
#else
#define SL_SR_HAVE_3X 1
#endif

#define SR_FRAME_EPS 1e-8f

typedef struct {
    size_t current;
    size_t peak;
} sr_mem;

typedef struct {
    int active;
    int x0, y0, bw, bh;
    float *lin;                 /* bw*bh*3, linear light, gain applied */
    float *conf;                /* bw*bh, or NULL */
    double ia, ib, itx;         /* reference -> frame inverse */
    double ic, id, ity;
    float gain;
    float noise_w;
} sr_src;

typedef struct {
    const sl_sr_frame *frames;
    int nframes;
    int lw, lh;
    int out_w, out_h;
    int num, den;
    double scale;               /* num / den */
    int tile_w, tile_h;
    sl_sr_opts opt;
    float *frame_noise;         /* per-frame sigma, linear */
    float mean_noise;
    float kernel_sigma;         /* stage-A reconstruction kernel, HR pixels */
    unsigned char used[SL_SR_MAX_FRAMES];
    unsigned long long samples;
    int io_error;               /* a streaming reader failed */
    int use_vk;                 /* this run is using the Vulkan backend */
    char vk_reason[320];
    sr_mem mem;
} sr_ctx;

/* ---- bounded working-set accounting ------------------------------------ */

static void *sr_alloc(sr_mem *m, size_t n) {
    void *p;
    if (n == 0) n = 1;
    p = malloc(n);
    if (!p) return NULL;
    m->current += n;
    if (m->current > m->peak) m->peak = m->current;
    return p;
}

static void sr_free(sr_mem *m, void *p, size_t n) {
    if (!p) return;
    free(p);
    if (n == 0) n = 1;
    if (m->current >= n) m->current -= n;
    else m->current = 0;
}

/* ---- transforms --------------------------------------------------------- */

sl_sr_transform sl_sr_transform_identity(void) {
    sl_sr_transform t;
    t.a = 1.0; t.b = 0.0; t.tx = 0.0;
    t.c = 0.0; t.d = 1.0; t.ty = 0.0;
    return t;
}

sl_sr_transform sl_sr_transform_translation(double dx, double dy) {
    sl_sr_transform t = sl_sr_transform_identity();
    t.tx = dx;
    t.ty = dy;
    return t;
}

int sl_sr_transform_compose(const sl_sr_transform *a, const sl_sr_transform *b,
                            sl_sr_transform *out) {
    sl_sr_transform r;
    if (!a || !b || !out) return -1;
    r.a = b->a * a->a + b->b * a->c;
    r.b = b->a * a->b + b->b * a->d;
    r.tx = b->a * a->tx + b->b * a->ty + b->tx;
    r.c = b->c * a->a + b->d * a->c;
    r.d = b->c * a->b + b->d * a->d;
    r.ty = b->c * a->tx + b->d * a->ty + b->ty;
    *out = r;
    return 0;
}

int sl_sr_transform_invert(const sl_sr_transform *in, sl_sr_transform *out) {
    double det;
    sl_sr_transform r;
    if (!in || !out) return -1;
    det = in->a * in->d - in->b * in->c;
    if (fabs(det) < 1e-12) return -1;
    r.a = in->d / det;
    r.b = -in->b / det;
    r.c = -in->c / det;
    r.d = in->a / det;
    r.tx = -(r.a * in->tx + r.b * in->ty);
    r.ty = -(r.c * in->tx + r.d * in->ty);
    *out = r;
    return 0;
}

static void sr_inverse_coeffs(const sl_sr_transform *t, double *ia, double *ib,
                              double *itx, double *ic, double *id, double *ity) {
    sl_sr_transform inv;
    if (sl_sr_transform_invert(t, &inv) != 0) {
        inv = sl_sr_transform_identity();
    }
    *ia = inv.a; *ib = inv.b; *itx = inv.tx;
    *ic = inv.c; *id = inv.d; *ity = inv.ty;
}

/* ---- sampling ----------------------------------------------------------- */

static float cubic_weight(float t) {
    /* Catmull-Rom (a = -0.5). */
    if (t < 0.0f) t = -t;
    if (t <= 1.0f) return 1.5f * t * t * t - 2.5f * t * t + 1.0f;
    if (t < 2.0f) return -0.5f * t * t * t + 2.5f * t * t - 4.0f * t + 2.0f;
    return 0.0f;
}

static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Bicubic sample from a planar float buffer.  x,y are local boundary
 * coordinates (pixel i spans [i,i+1), centre i+0.5). */
static void sr_sample3(const float *buf, int w, int h, float x, float y,
                       float out[3]) {
    float sx = x - 0.5f, sy = y - 0.5f;
    int ix = (int)floorf(sx), iy = (int)floorf(sy);
    float fx = sx - (float)ix, fy = sy - (float)iy;
    float wx[4], wy[4];
    int j, i, c;
    for (i = 0; i < 4; i++) wx[i] = cubic_weight(fx - (float)(i - 1));
    for (j = 0; j < 4; j++) wy[j] = cubic_weight(fy - (float)(j - 1));
    out[0] = out[1] = out[2] = 0.0f;
    for (j = 0; j < 4; j++) {
        int yy = clampi(iy - 1 + j, 0, h - 1);
        for (i = 0; i < 4; i++) {
            int xx = clampi(ix - 1 + i, 0, w - 1);
            float wgt = wx[i] * wy[j];
            const float *p = buf + ((size_t)yy * (size_t)w + (size_t)xx) * 3;
            for (c = 0; c < 3; c++) out[c] += wgt * p[c];
        }
    }
}

/* Bilinear sample of a single-channel float buffer at boundary coordinates. */
static float sr_sample1(const float *buf, int w, int h, float x, float y) {
    float sx = x - 0.5f, sy = y - 0.5f;
    int ix = (int)floorf(sx), iy = (int)floorf(sy);
    float fx = sx - (float)ix, fy = sy - (float)iy;
    int x0 = clampi(ix, 0, w - 1), x1 = clampi(ix + 1, 0, w - 1);
    int y0 = clampi(iy, 0, h - 1), y1 = clampi(iy + 1, 0, h - 1);
    float a = buf[(size_t)y0 * (size_t)w + (size_t)x0];
    float b = buf[(size_t)y0 * (size_t)w + (size_t)x1];
    float c = buf[(size_t)y1 * (size_t)w + (size_t)x0];
    float d = buf[(size_t)y1 * (size_t)w + (size_t)x1];
    return (a * (1.0f - fx) + b * fx) * (1.0f - fy) +
           (c * (1.0f - fx) + d * fx) * fy;
}

/* Sensor PSF approximation: a five-tap Gaussian cross around the sample point.
 * sigma is in high-resolution pixels; 0 means point sampling. */
static void sr_sample_psf(const float *buf, int w, int h, float x, float y,
                          float sigma, float out[3]) {
    float c[3], a[3], b[3];
    int k;
    if (sigma <= 0.05f) {
        sr_sample3(buf, w, h, x, y, out);
        return;
    }
    sr_sample3(buf, w, h, x, y, c);
    out[0] = 0.4f * c[0];
    out[1] = 0.4f * c[1];
    out[2] = 0.4f * c[2];
    sr_sample3(buf, w, h, x - sigma, y, a);
    sr_sample3(buf, w, h, x + sigma, y, b);
    for (k = 0; k < 3; k++) out[k] += 0.15f * (a[k] + b[k]);
    sr_sample3(buf, w, h, x, y - sigma, a);
    sr_sample3(buf, w, h, x, y + sigma, b);
    for (k = 0; k < 3; k++) out[k] += 0.15f * (a[k] + b[k]);
}

/* ---- frame access (resident image or streaming reader) ------------------ */

static int sr_frame_w(const sl_sr_frame *fr) {
    return fr->image ? fr->image->w : (fr->reader ? fr->reader->w : 0);
}

static int sr_frame_h(const sl_sr_frame *fr) {
    return fr->image ? fr->image->h : (fr->reader ? fr->reader->h : 0);
}

static int sr_frame_has_conf(const sl_sr_frame *fr) {
    return fr->image ? fr->confidence != NULL
                     : (fr->reader && fr->reader->has_confidence);
}

/* `count` RGB pixels of row y from x0 (and confidence when conf_out is
 * non-NULL). A resident frame returns pointers into its own memory; a
 * streaming frame fills rgb_buf/conf_buf. NULL on a read failure. */
static const uint8_t *sr_frame_row(const sl_sr_frame *fr, int y, int x0, int count,
                                   uint8_t *rgb_buf, uint8_t *conf_buf,
                                   const uint8_t **conf_out) {
    if (fr->image) {
        size_t off = (size_t)y * (size_t)fr->image->w + (size_t)x0;
        if (conf_out) *conf_out = fr->confidence ? fr->confidence + off : NULL;
        return fr->image->data + off * 3;
    }
    if (!fr->reader || !fr->reader->read_row) return NULL;
    if (fr->reader->read_row(fr->reader->user, y, x0, count, rgb_buf,
                             (conf_out && fr->reader->has_confidence) ? conf_buf : NULL) != 0)
        return NULL;
    if (conf_out) *conf_out = fr->reader->has_confidence ? conf_buf : NULL;
    return rgb_buf;
}

/* Direct sRGB bicubic sample from a frame (only used as a last resort when
 * every confidence mask rejects a pixel). */
static void sr_sample_image(const sl_sr_frame *fr, float gain, float x, float y,
                            float out[3], int *io_error) {
    float sx = x - 0.5f, sy = y - 0.5f;
    int ix = (int)floorf(sx), iy = (int)floorf(sy);
    float fx = sx - (float)ix, fy = sy - (float)iy;
    float wx[4], wy[4];
    int j, i, c;
    int fw = sr_frame_w(fr), fh = sr_frame_h(fr);
    uint8_t px[3];
    for (i = 0; i < 4; i++) wx[i] = cubic_weight(fx - (float)(i - 1));
    for (j = 0; j < 4; j++) wy[j] = cubic_weight(fy - (float)(j - 1));
    out[0] = out[1] = out[2] = 0.0f;
    for (j = 0; j < 4; j++) {
        int yy = clampi(iy - 1 + j, 0, fh - 1);
        for (i = 0; i < 4; i++) {
            int xx = clampi(ix - 1 + i, 0, fw - 1);
            float wgt = wx[i] * wy[j];
            const uint8_t *p = sr_frame_row(fr, yy, xx, 1, px, NULL, NULL);
            if (!p) { *io_error = 1; return; }
            for (c = 0; c < 3; c++) {
                float lin = (float)sl_srgb8_to_linear(p[c]) / (float)FX_ONE;
                out[c] += wgt * gain * lin;
            }
        }
    }
}

/* ---- noise estimation --------------------------------------------------- */

static int cmp_float(const void *pa, const void *pb) {
    float a = *(const float *)pa, b = *(const float *)pb;
    return (a < b) ? -1 : (a > b) ? 1 : 0;
}

/* Robust per-frame noise sigma from the median absolute high-pass response.
 * For r = p - mean(4 neighbours), median(|r|) = 0.6745 * sqrt(1.25) * sigma. */
static float sr_estimate_noise(const sl_sr_frame *fr, float gain, sr_mem *mem) {
    int w = sr_frame_w(fr), h = sr_frame_h(fr);
    size_t total = (size_t)w * (size_t)h;
    size_t want = total < 4096 ? total : 4096;
    int stride = 1;
    float *vals;
    size_t n = 0, k;
    int x, y;
    float sigma;
    uint8_t *rows = NULL;
    size_t row_bytes = (size_t)w * 3;
    while ((size_t)stride * (size_t)stride * want < total) stride++;
    vals = (float *)sr_alloc(mem, (want ? want : 1) * sizeof(float));
    if (!vals) return -1.0f;
    if (!fr->image) {
        rows = (uint8_t *)sr_alloc(mem, 3 * row_bytes);
        if (!rows) { sr_free(mem, vals, (want ? want : 1) * sizeof(float)); return -1.0f; }
    }
    for (y = 1; y + 1 < h; y += stride) {
        const uint8_t *ru, *rc, *rd;
        if (fr->image) {
            rc = fr->image->data + (size_t)y * row_bytes;
            ru = rc - row_bytes;
            rd = rc + row_bytes;
        } else {
            ru = sr_frame_row(fr, y - 1, 0, w, rows, NULL, NULL);
            rc = ru ? sr_frame_row(fr, y, 0, w, rows + row_bytes, NULL, NULL) : NULL;
            rd = rc ? sr_frame_row(fr, y + 1, 0, w, rows + 2 * row_bytes, NULL, NULL) : NULL;
            if (!rd) {
                sr_free(mem, rows, 3 * row_bytes);
                sr_free(mem, vals, (want ? want : 1) * sizeof(float));
                return -1.0f;
            }
        }
        for (x = 1; x + 1 < w; x += stride) {
            int i;
            const uint8_t *p = rc + (size_t)x * 3;
            const uint8_t *l = p - 3;
            const uint8_t *r = p + 3;
            const uint8_t *u = ru + (size_t)x * 3;
            const uint8_t *d = rd + (size_t)x * 3;
            float lum[5];
            const uint8_t *srcs[5];
            srcs[0] = p; srcs[1] = l; srcs[2] = r; srcs[3] = u; srcs[4] = d;
            for (i = 0; i < 5; i++) {
                lum[i] = (0.299f * (float)sl_srgb8_to_linear(srcs[i][0]) +
                          0.587f * (float)sl_srgb8_to_linear(srcs[i][1]) +
                          0.114f * (float)sl_srgb8_to_linear(srcs[i][2])) /
                         (float)FX_ONE * gain;
            }
            vals[n++] = fabsf(lum[0] - 0.25f * (lum[1] + lum[2] + lum[3] + lum[4]));
            if (n >= want) break;
        }
        if (n >= want) break;
    }
    if (rows) sr_free(mem, rows, 3 * row_bytes);
    if (n == 0) {
        sr_free(mem, vals, (want ? want : 1) * sizeof(float));
        return 0.01f;
    }
    qsort(vals, n, sizeof(float), cmp_float);
    k = n / 2;
    if (n & 1) sigma = vals[k];
    else sigma = 0.5f * (vals[k - 1] + vals[k]);
    sigma = sigma / (0.6744898f * 1.118034f);
    if (sigma < 1e-4f) sigma = 1e-4f;
    sr_free(mem, vals, (want ? want : 1) * sizeof(float));
    return sigma;
}

/* ---- source tile extraction --------------------------------------------- */

static int sr_src_region(const sr_ctx *c, const sl_sr_frame *fr,
                         int px0, int py0, int px1, int py1, int extra,
                         int *x0, int *y0, int *bw, int *bh) {
    double ia, ib, itx, ic, id, ity;
    double corners[4][2];
    double minx = 1e30, miny = 1e30, maxx = -1e30, maxy = -1e30;
    int i;
    sr_inverse_coeffs(&fr->to_ref, &ia, &ib, &itx, &ic, &id, &ity);
    corners[0][0] = (double)px0 / c->scale; corners[0][1] = (double)py0 / c->scale;
    corners[1][0] = (double)px1 / c->scale; corners[1][1] = (double)py0 / c->scale;
    corners[2][0] = (double)px0 / c->scale; corners[2][1] = (double)py1 / c->scale;
    corners[3][0] = (double)px1 / c->scale; corners[3][1] = (double)py1 / c->scale;
    for (i = 0; i < 4; i++) {
        double u = corners[i][0], v = corners[i][1];
        double p = ia * u + ib * v + itx;
        double q = ic * u + id * v + ity;
        if (p < minx) minx = p;
        if (p > maxx) maxx = p;
        if (q < miny) miny = q;
        if (q > maxy) maxy = q;
    }
    *x0 = (int)floor(minx) - 2 - extra;
    *y0 = (int)floor(miny) - 2 - extra;
    {
        int x1 = (int)ceil(maxx) + 3 + extra;
        int y1 = (int)ceil(maxy) + 3 + extra;
        if (*x0 < 0) *x0 = 0;
        if (*y0 < 0) *y0 = 0;
        if (x1 > c->lw) x1 = c->lw;
        if (y1 > c->lh) y1 = c->lh;
        *bw = x1 - *x0;
        *bh = y1 - *y0;
    }
    if (*bw <= 0 || *bh <= 0) return -1;
    return 0;
}

static void sr_src_free(sr_ctx *c, sr_src *s);

/* 0: extracted; -1: the frame does not cover this tile; -2: allocation or
 * reader failure (the reconstruction must stop). */
static int sr_src_extract(sr_ctx *c, const sl_sr_frame *fr, sr_src *s,
                          int px0, int py0, int px1, int py1) {
    int x0, y0, bw, bh, x, y, ch;
    uint8_t *rowbuf = NULL;
    int extra = 2 + (int)ceilf(2.5f * c->kernel_sigma / (float)c->scale);
    size_t npix, bytes;
    memset(s, 0, sizeof(*s));
    if (sr_src_region(c, fr, px0, py0, px1, py1, extra, &x0, &y0, &bw, &bh) != 0)
        return -1;
    npix = (size_t)bw * (size_t)bh;
    bytes = npix * 3 * sizeof(float);
    s->lin = (float *)sr_alloc(&c->mem, bytes);
    if (!s->lin) return -2;
    if (sr_frame_has_conf(fr)) {
        size_t cb = npix * sizeof(float);
        s->conf = (float *)sr_alloc(&c->mem, cb);
        if (!s->conf) { sr_free(&c->mem, s->lin, bytes); s->lin = NULL; return -2; }
    }
    s->x0 = x0; s->y0 = y0; s->bw = bw; s->bh = bh;
    s->gain = fr->gain > 0.0f ? fr->gain : 1.0f;
    s->noise_w = 1.0f / (c->frame_noise[(int)(fr - c->frames)] *
                         c->frame_noise[(int)(fr - c->frames)] + SR_FRAME_EPS);
    sr_inverse_coeffs(&fr->to_ref, &s->ia, &s->ib, &s->itx, &s->ic, &s->id, &s->ity);
    if (!fr->image) {
        rowbuf = (uint8_t *)sr_alloc(&c->mem, (size_t)bw * 4);
        if (!rowbuf) { sr_src_free(c, s); return -2; }
    }
    for (y = 0; y < bh; y++) {
        const uint8_t *conf_row = NULL;
        const uint8_t *rgb = sr_frame_row(fr, y + y0, x0, bw, rowbuf,
                                          rowbuf ? rowbuf + (size_t)bw * 3 : NULL,
                                          s->conf ? &conf_row : NULL);
        if (!rgb) {
            if (rowbuf) sr_free(&c->mem, rowbuf, (size_t)bw * 4);
            sr_src_free(c, s);
            c->io_error = 1;
            return -2;
        }
        for (x = 0; x < bw; x++) {
            size_t di = ((size_t)y * (size_t)bw + (size_t)x) * 3;
            for (ch = 0; ch < 3; ch++) {
                s->lin[di + ch] = s->gain *
                    (float)sl_srgb8_to_linear(rgb[(size_t)x * 3 + ch]) /
                    (float)FX_ONE;
            }
            if (s->conf) {
                s->conf[(size_t)y * (size_t)bw + (size_t)x] = conf_row[x] / 255.0f;
            }
        }
    }
    if (rowbuf) sr_free(&c->mem, rowbuf, (size_t)bw * 4);
    s->active = 1;
    return 0;
}

static void sr_src_free(sr_ctx *c, sr_src *s) {
    if (!s) return;
    if (s->lin) sr_free(&c->mem, s->lin, (size_t)s->bw * (size_t)s->bh * 3 * sizeof(float));
    if (s->conf) sr_free(&c->mem, s->conf, (size_t)s->bw * (size_t)s->bh * sizeof(float));
    memset(s, 0, sizeof(*s));
}

/* ---- stage A: noise- and confidence-weighted non-uniform interpolation -- */

static void sr_fuse_pixel(sr_ctx *c, sr_src *srcs, int n,
                          float u, float v, float out[3]) {
    float acc[3] = {0.0f, 0.0f, 0.0f};
    float sumw = 0.0f;
    int k;
    for (k = 0; k < n; k++) {
        sr_src *s = &srcs[k];
        float p, q, conf, w, rgb[3];
        if (!s->active) continue;
        p = (float)(s->ia * u + s->ib * v + s->itx);
        q = (float)(s->ic * u + s->id * v + s->ity);
        if (p < (float)s->x0 || p > (float)(s->x0 + s->bw) ||
            q < (float)s->y0 || q > (float)(s->y0 + s->bh)) continue;
        conf = s->conf ? sr_sample1(s->conf, s->bw, s->bh,
                                    p - (float)s->x0, q - (float)s->y0) : 1.0f;
        if (conf <= 0.0f) continue;
        w = conf * s->noise_w;
        sr_sample3(s->lin, s->bw, s->bh, p - (float)s->x0, q - (float)s->y0, rgb);
        acc[0] += w * rgb[0];
        acc[1] += w * rgb[1];
        acc[2] += w * rgb[2];
        sumw += w;
    }
    if (sumw > 1e-12f) {
        out[0] = acc[0] / sumw;
        out[1] = acc[1] / sumw;
        out[2] = acc[2] / sumw;
    } else {
        sr_sample_image(&c->frames[0],
                        c->frames[0].gain > 0.0f ? c->frames[0].gain : 1.0f,
                        u, v, out, &c->io_error);
    }
}

/* ---- regularisation ----------------------------------------------------- */

static void sr_regularize(float *x, float *tmp, int w, int h, float lambda,
                          float edge) {
    int px, py, ch;
    if (lambda <= 0.0f) return;
    if (edge < 1e-4f) edge = 1e-4f;
    memcpy(tmp, x, (size_t)w * (size_t)h * 3 * sizeof(float));
    for (py = 1; py + 1 < h; py++) {
        for (px = 1; px + 1 < w; px++) {
            size_t i = ((size_t)py * (size_t)w + (size_t)px) * 3;
            size_t l = i - 3, r = i + 3;
            size_t u = i - (size_t)w * 3, d = i + (size_t)w * 3;
            float ll = 0.299f * tmp[l] + 0.587f * tmp[l + 1] + 0.114f * tmp[l + 2];
            float lr = 0.299f * tmp[r] + 0.587f * tmp[r + 1] + 0.114f * tmp[r + 2];
            float lu = 0.299f * tmp[u] + 0.587f * tmp[u + 1] + 0.114f * tmp[u + 2];
            float ld = 0.299f * tmp[d] + 0.587f * tmp[d + 1] + 0.114f * tmp[d + 2];
            float gx = lr - ll, gy = ld - lu;
            float g2 = gx * gx + gy * gy;
            float conduct = 1.0f / (1.0f + g2 / (edge * edge));
            for (ch = 0; ch < 3; ch++) {
                float lap = 0.25f * (tmp[l + ch] + tmp[r + ch] +
                                     tmp[u + ch] + tmp[d + ch] - 4.0f * tmp[i + ch]);
                x[i + ch] = tmp[i + ch] + lambda * conduct * lap;
                if (x[i + ch] < -0.25f) x[i + ch] = -0.25f;
                if (x[i + ch] > 1.25f) x[i + ch] = 1.25f;
            }
        }
    }
}

/* ---- one tile ----------------------------------------------------------- */

static int sr_process_tile(sr_ctx *c, int tx, int ty, int tw, int th,
                           uint8_t *tilebuf) {
    const sl_sr_opts *o = &c->opt;
    int margin = 4 + (int)ceil(c->scale) * 2;
    int px0 = tx - margin, py0 = ty - margin;
    int px1 = tx + tw + margin, py1 = ty + th + margin;
    int pw, ph, px, py, k, iter, ch;
    size_t hnpix, hbytes, wbytes;
    float *xbuf = NULL, *bp = NULL, *bpw = NULL, *tmp = NULL;
    sr_src *srcs = NULL;
    double relax = o->relaxation > 0.0f ? (double)o->relaxation : 0.7;
    int ok = 1;

    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > c->out_w) px1 = c->out_w;
    if (py1 > c->out_h) py1 = c->out_h;
    pw = px1 - px0;
    ph = py1 - py0;
    if (pw <= 0 || ph <= 0) return -1;

    hnpix = (size_t)pw * (size_t)ph;
    hbytes = hnpix * 3 * sizeof(float);
    wbytes = hnpix * sizeof(float);
    srcs = (sr_src *)sr_alloc(&c->mem, (size_t)c->nframes * sizeof(sr_src));
    if (srcs) memset(srcs, 0, (size_t)c->nframes * sizeof(sr_src));
    if (!srcs) { ok = 0; goto done; }

    /* Extract each frame's low-resolution support for this tile once.  The
     * Vulkan path consumes exactly these buffers, so extraction, confidence
     * handling and the streaming-reader contract stay shared. */
    for (k = 0; k < c->nframes; k++) {
        int er = sr_src_extract(c, &c->frames[k], &srcs[k], px0, py0, px1, py1);
        if (er == 0) c->used[k] = 1;
        else if (er == -2) { ok = 0; goto done; }
    }

#if defined(SL_SR_ENABLE_VULKAN)
    if (c->use_vk && !srcs[0].active && !c->vk_reason[0])
        snprintf(c->vk_reason, sizeof(c->vk_reason),
                 "frame 0 does not cover some tiles; the CPU path completed them");
    if (c->use_vk && srcs[0].active) {
        sr_vk_job job;
        sr_vk_result vr;
        int jk;
        memset(&job, 0, sizeof(job));
        job.tx = tx; job.ty = ty; job.tw = tw; job.th = th;
        job.px0 = px0; job.py0 = py0; job.pw = pw; job.ph = ph;
        job.nframes = c->nframes;
        job.iterations = o->iterations;
        job.scale = c->scale;
        job.kernel_sigma = c->kernel_sigma;
        job.psf_sigma = o->psf_sigma;
        job.lambda = o->lambda;
        job.relax = (float)relax;
        job.edge = c->mean_noise > 0.0f ? 2.0f * c->mean_noise : 0.01f;
        if (job.edge < 1e-4f) job.edge = 1e-4f;
        for (jk = 0; jk < c->nframes; jk++) {
            sr_src *s = &srcs[jk];
            sr_vk_frame_job *f = &job.frames[jk];
            f->active = s->active;
            f->x0 = s->x0; f->y0 = s->y0; f->bw = s->bw; f->bh = s->bh;
            f->lin = s->lin;
            f->conf = s->conf;
            f->ia = s->ia; f->ib = s->ib; f->itx = s->itx;
            f->ic = s->ic; f->id = s->id; f->ity = s->ity;
            f->fa = c->frames[jk].to_ref.a;
            f->fb = c->frames[jk].to_ref.b;
            f->ftx = c->frames[jk].to_ref.tx;
            f->fc = c->frames[jk].to_ref.c;
            f->fd = c->frames[jk].to_ref.d;
            f->fty = c->frames[jk].to_ref.ty;
            f->noise_w = s->noise_w;
        }
        if (sr_vk_process_tile(&job, tilebuf, &vr) == 0) {
            c->samples += vr.samples;
            for (jk = 0; jk < c->nframes; jk++)
                if (vr.used[jk]) c->used[jk] = 1;
            goto done;
        }
        c->use_vk = 0;
        snprintf(c->vk_reason, sizeof(c->vk_reason),
                 "Vulkan tile failed (%s); the CPU path completed this run",
                 sr_vk_last_error()[0] ? sr_vk_last_error() : "no reason reported");
    }
#endif

    xbuf = (float *)sr_alloc(&c->mem, hbytes);
    bp = (float *)sr_alloc(&c->mem, hbytes);
    bpw = (float *)sr_alloc(&c->mem, wbytes);
    tmp = (float *)sr_alloc(&c->mem, hbytes);
    if (!xbuf || !bp || !bpw || !tmp) { ok = 0; goto done; }

    /* Stage A: genuine shift-and-add.  Each measured low-resolution sample is
     * placed at its true subpixel position on the high-resolution grid and
     * splatted with a narrow reconstruction kernel.  This uses the union of
     * all frames' samples, so detail above the single-frame Nyquist limit is
     * present before back-projection.  Confidence and per-frame noise set the
     * sample weight; holes fall back to per-frame bicubic fusion. */
    memset(xbuf, 0, hbytes);
    memset(bpw, 0, wbytes);
    {
        float ksig = c->kernel_sigma;
        float support = 2.5f * ksig;
        float inv2s = 1.0f / (2.0f * ksig * ksig);
        float support2 = support * support;
        for (k = 0; k < c->nframes; k++) {
            sr_src *s = &srcs[k];
            int i, j;
            if (!s->active) continue;
            for (j = 0; j < s->bh; j++) {
                for (i = 0; i < s->bw; i++) {
                    size_t ci = (size_t)j * (size_t)s->bw + (size_t)i;
                    size_t si = ci * 3;
                    float fi = (float)s->x0 + (float)i + 0.5f;
                    float fj = (float)s->y0 + (float)j + 0.5f;
                    double rx = c->frames[k].to_ref.a * fi +
                                c->frames[k].to_ref.b * fj + c->frames[k].to_ref.tx;
                    double ry = c->frames[k].to_ref.c * fi +
                                c->frames[k].to_ref.d * fj + c->frames[k].to_ref.ty;
                    float hx = (float)(rx * c->scale);
                    float hy = (float)(ry * c->scale);
                    float conf = s->conf ? s->conf[ci] : 1.0f;
                    float w0;
                    int gx, gy, gx0, gx1, gy0, gy1;
                    if (conf <= 0.0f) continue;
                    if (hx + support < (float)px0 || hx - support > (float)px1 ||
                        hy + support < (float)py0 || hy - support > (float)py1)
                        continue;
                    w0 = conf * s->noise_w;
                    gx0 = (int)floorf(hx - support);
                    gx1 = (int)ceilf(hx + support);
                    gy0 = (int)floorf(hy - support);
                    gy1 = (int)ceilf(hy + support);
                    if (gx0 < px0) gx0 = px0;
                    if (gy0 < py0) gy0 = py0;
                    if (gx1 >= px1) gx1 = px1 - 1;
                    if (gy1 >= py1) gy1 = py1 - 1;
                    for (gy = gy0; gy <= gy1; gy++) {
                        for (gx = gx0; gx <= gx1; gx++) {
                            float dx = (float)gx + 0.5f - hx;
                            float dy = (float)gy + 0.5f - hy;
                            float d2 = dx * dx + dy * dy;
                            float kw, w;
                            size_t bi;
                            if (d2 > support2) continue;
                            kw = expf(-d2 * inv2s);
                            if (kw < 0.01f) continue;
                            w = w0 * kw;
                            bi = (size_t)(gy - py0) * (size_t)pw + (size_t)(gx - px0);
                            xbuf[bi * 3 + 0] += w * s->lin[si + 0];
                            xbuf[bi * 3 + 1] += w * s->lin[si + 1];
                            xbuf[bi * 3 + 2] += w * s->lin[si + 2];
                            bpw[bi] += w;
                        }
                    }
                    c->samples++;
                }
            }
        }
    }
    for (py = 0; py < ph; py++) {
        for (px = 0; px < pw; px++) {
            size_t bi = (size_t)py * (size_t)pw + (size_t)px;
            if (bpw[bi] > 1e-12f) {
                xbuf[bi * 3 + 0] /= bpw[bi];
                xbuf[bi * 3 + 1] /= bpw[bi];
                xbuf[bi * 3 + 2] /= bpw[bi];
            } else {
                float u = (float)((px + px0 + 0.5) / c->scale);
                float v = (float)((py + py0 + 0.5) / c->scale);
                sr_fuse_pixel(c, srcs, c->nframes, u, v, &xbuf[bi * 3]);
            }
        }
    }
    memset(bpw, 0, wbytes);

    /* Stage B: iterative back-projection against every measured frame. */
    for (iter = 0; iter < o->iterations; iter++) {
        memset(bp, 0, hbytes);
        memset(bpw, 0, wbytes);
        for (k = 0; k < c->nframes; k++) {
            sr_src *s = &srcs[k];
            size_t npix, rbytes, cbytes, i, j;
            float *res = NULL, *rw = NULL;
            if (!s->active) continue;
            npix = (size_t)s->bw * (size_t)s->bh;
            rbytes = npix * 3 * sizeof(float);
            cbytes = npix * sizeof(float);
            res = (float *)sr_alloc(&c->mem, rbytes);
            rw = (float *)sr_alloc(&c->mem, cbytes);
            if (!res || !rw) {
                if (res) sr_free(&c->mem, res, rbytes);
                if (rw) sr_free(&c->mem, rw, cbytes);
                ok = 0;
                goto done;
            }
            memset(res, 0, rbytes);
            memset(rw, 0, cbytes);
            for (j = 0; j < (size_t)s->bh; j++) {
                for (i = 0; i < (size_t)s->bw; i++) {
                    size_t si = (j * (size_t)s->bw + i) * 3;
                    size_t ci = j * (size_t)s->bw + i;
                    float fi = (float)s->x0 + (float)i + 0.5f;
                    float fj = (float)s->y0 + (float)j + 0.5f;
                    double rx = c->frames[k].to_ref.a * fi +
                                c->frames[k].to_ref.b * fj + c->frames[k].to_ref.tx;
                    double ry = c->frames[k].to_ref.c * fi +
                                c->frames[k].to_ref.d * fj + c->frames[k].to_ref.ty;
                    float hx = (float)(rx * c->scale);
                    float hy = (float)(ry * c->scale);
                    float conf, wgt, pred[3];
                    if (hx < (float)px0 || hx > (float)px1 ||
                        hy < (float)py0 || hy > (float)py1) continue;
                    conf = s->conf ? s->conf[ci] : 1.0f;
                    if (conf <= 0.0f) continue;
                    wgt = conf * s->noise_w;
                    sr_sample_psf(xbuf, pw, ph, hx - (float)px0, hy - (float)py0,
                                  o->psf_sigma * (float)c->scale, pred);
                    res[si + 0] = (s->lin[si + 0] - pred[0]) * wgt;
                    res[si + 1] = (s->lin[si + 1] - pred[1]) * wgt;
                    res[si + 2] = (s->lin[si + 2] - pred[2]) * wgt;
                    rw[ci] = wgt;
                }
            }
            /* Back-project the residual onto the high-resolution grid. */
            for (py = py0; py < py1; py++) {
                for (px = px0; px < px1; px++) {
                    float u = (float)((px + 0.5) / c->scale);
                    float v = (float)((py + 0.5) / c->scale);
                    float p = (float)(s->ia * u + s->ib * v + s->itx);
                    float q = (float)(s->ic * u + s->id * v + s->ity);
                    float rv[3], w;
                    size_t bi = ((size_t)(py - py0) * (size_t)pw + (size_t)(px - px0));
                    if (p < (float)s->x0 || p > (float)(s->x0 + s->bw) ||
                        q < (float)s->y0 || q > (float)(s->y0 + s->bh)) continue;
                    w = sr_sample1(rw, s->bw, s->bh,
                                   p - (float)s->x0, q - (float)s->y0);
                    if (w <= 1e-12f) continue;
                    sr_sample3(res, s->bw, s->bh,
                               p - (float)s->x0, q - (float)s->y0, rv);
                    bp[bi * 3 + 0] += rv[0];
                    bp[bi * 3 + 1] += rv[1];
                    bp[bi * 3 + 2] += rv[2];
                    bpw[bi] += w;
                }
            }
            sr_free(&c->mem, res, rbytes);
            sr_free(&c->mem, rw, cbytes);
        }
        for (py = 0; py < ph; py++) {
            for (px = 0; px < pw; px++) {
                size_t i = (size_t)py * (size_t)pw + (size_t)px;
                size_t ic = i * 3;
                if (bpw[i] <= 1e-12f) continue;
                for (ch = 0; ch < 3; ch++) {
                    xbuf[ic + ch] += (float)relax * bp[ic + ch] / bpw[i];
                    if (xbuf[ic + ch] < -0.25f) xbuf[ic + ch] = -0.25f;
                    if (xbuf[ic + ch] > 1.25f) xbuf[ic + ch] = 1.25f;
                }
            }
        }
        sr_regularize(xbuf, tmp, pw, ph, o->lambda,
                      c->mean_noise > 0.0f ? 2.0f * c->mean_noise : 0.01f);
    }

    /* Encode the central tile. */
    for (py = 0; py < th; py++) {
        for (px = 0; px < tw; px++) {
            size_t si = ((size_t)(ty + py - py0) * (size_t)pw +
                         (size_t)(tx + px - px0)) * 3;
            size_t di = ((size_t)py * (size_t)tw + (size_t)px) * 3;
            for (ch = 0; ch < 3; ch++) {
                float v = xbuf[si + ch];
                if (v < 0.0f) v = 0.0f;
                if (v > 1.0f) v = 1.0f;
                tilebuf[di + ch] = sl_linear_to_srgb8((fx_t)(v * (float)FX_ONE + 0.5f));
            }
        }
    }

done:
    if (srcs) {
        for (k = 0; k < c->nframes; k++) sr_src_free(c, &srcs[k]);
        sr_free(&c->mem, srcs, (size_t)c->nframes * sizeof(sr_src));
    }
    if (xbuf) sr_free(&c->mem, xbuf, hbytes);
    if (bp) sr_free(&c->mem, bp, hbytes);
    if (bpw) sr_free(&c->mem, bpw, wbytes);
    if (tmp) sr_free(&c->mem, tmp, hbytes);
    return ok ? 0 : -1;
}

/* ---- tiling policy ------------------------------------------------------ */

static size_t sr_estimate_tile_bytes(int tw, int th, int nframes, double scale,
                                     float psf) {
    int margin = 4 + (int)ceil(scale) * 2;
    double padded = (double)(tw + 2 * margin) * (double)(th + 2 * margin);
    double lw = (double)tw / scale + 2.0 * (2.0 + ceil((double)psf)) + 8.0;
    double lh = (double)th / scale + 2.0 * (2.0 + ceil((double)psf)) + 8.0;
    double src = lw * lh * 16.0 * 1.35;    /* per-frame float RGB + mask */
    return (size_t)(padded * 40.0 + src * (double)(nframes > 0 ? nframes : 1) +
                    src);
}

static void sr_choose_tiles(int out_w, int out_h, int nframes, double scale,
                            float psf, size_t budget, int *tw, int *th) {
    int max_w = out_w < 192 ? out_w : 192;
    int w, h;
    if (budget == 0) budget = 16u * 1024u * 1024u;
    for (w = max_w; w >= 16; w -= 16) {
        for (h = 96; h >= 16; h -= 8) {
            if (h > out_h) continue;
            /* sr_estimate_tile_bytes already accounts for the padded tile,
             * every frame's low-resolution support and the residual buffers.
             * sl_tile_height_for_ram() answers a different question (its
             * returned height is already divided by the width), so using it
             * as an extra cap here shrank the default tile to a few rows. */
            if (sr_estimate_tile_bytes(w, h, nframes, scale, psf) <= budget) {
                *tw = w > out_w ? out_w : w;
                *th = h > out_h ? out_h : h;
                return;
            }
        }
    }
    *tw = max_w < 16 ? max_w : 16;
    *th = out_h < 16 ? out_h : 16;
}

/* ---- public entry points ------------------------------------------------ */

void sl_sr_defaults(sl_sr_opts *opts) {
    if (!opts) return;
    opts->iterations = 5;
    opts->tile_w = 0;
    opts->tile_h = 0;
    opts->lambda = 0.08f;
    opts->psf_sigma = 0.55f;
    opts->kernel_sigma = 0.0f;
    opts->relaxation = 1.1f;
    opts->allow_3x = 0;
    opts->backend = SL_SR_BACKEND_CPU;
    opts->gpu_index = -1;
    opts->ram_budget = 16u * 1024u * 1024u;
    opts->vram_budget = 0;
    opts->out_y0 = 0;
    opts->out_y1 = 0;
}

const char *sl_sr_scale_name(sl_sr_scale scale) {
    switch (scale) {
    case SL_SR_NATIVE: return "1x";
    case SL_SR_1_5X: return "1.5x";
    case SL_SR_2X: return "2x";
    case SL_SR_3X_EXPERIMENTAL: return "3x (experimental desktop)";
    default: return "?";
    }
}

static int sr_scale_ratio(sl_sr_scale scale, int *num, int *den) {
    switch (scale) {
    case SL_SR_NATIVE: *num = 1; *den = 1; return 0;
    case SL_SR_1_5X: *num = 3; *den = 2; return 0;
    case SL_SR_2X: *num = 2; *den = 1; return 0;
    case SL_SR_3X_EXPERIMENTAL: *num = 3; *den = 1; return 0;
    default: return -1;
    }
}

int sl_sr_out_size(int w, int h, sl_sr_scale scale, int *out_w, int *out_h) {
    int num, den;
    if (w <= 0 || h <= 0) return -1;
    if (sr_scale_ratio(scale, &num, &den) != 0) return -1;
    if (out_w) *out_w = (w * num + den - 1) / den;
    if (out_h) *out_h = (h * num + den - 1) / den;
    return 0;
}

int sl_sr_reconstruct(const sl_sr_frame *frames, int nframes, sl_sr_scale scale,
                      const sl_sr_opts *opts, sl_sr_tile_cb cb, void *user,
                      sl_sr_stats *stats) {
    sl_sr_opts o;
    sr_ctx c;
    int k, tx, ty, num, den, rc = 0;
    size_t tile_bytes;
    uint8_t *tilebuf = NULL;
    clock_t t0;
    double wall0 = sr_wall_now();
#if defined(SL_SR_ENABLE_VULKAN)
    sr_vk_counters vk0, vk1;
    memset(&vk0, 0, sizeof(vk0));
    memset(&vk1, 0, sizeof(vk1));
#endif

    if (!frames || nframes < 1 || nframes > SL_SR_MAX_FRAMES || !cb) return -1;
    if (sr_scale_ratio(scale, &num, &den) != 0) return -1;
    if (scale == SL_SR_3X_EXPERIMENTAL) {
        if (!SL_SR_HAVE_3X) return -1;
        if (!opts || !opts->allow_3x) return -1;
    }
    for (k = 0; k < nframes; k++) {
        if (!frames[k].image &&
            (!frames[k].reader || !frames[k].reader->read_row)) return -1;
        if (sr_frame_w(&frames[k]) <= 0 || sr_frame_h(&frames[k]) <= 0) return -1;
        if (k > 0 && (sr_frame_w(&frames[k]) != sr_frame_w(&frames[0]) ||
                      sr_frame_h(&frames[k]) != sr_frame_h(&frames[0]))) return -1;
        {
            sl_sr_transform inv;
            const sl_sr_transform *t = &frames[k].to_ref;
            if (!isfinite(t->a) || !isfinite(t->b) || !isfinite(t->tx) ||
                !isfinite(t->c) || !isfinite(t->d) || !isfinite(t->ty)) return -1;
            if (sl_sr_transform_invert(t, &inv) != 0) return -1;
        }
    }

    if (opts) o = *opts;
    else sl_sr_defaults(&o);
    if (o.iterations < 0) o.iterations = 0;
    if (o.iterations > 16) o.iterations = 16;
    if (o.lambda < 0.0f) o.lambda = 0.0f;
    if (o.lambda > 1.0f) o.lambda = 1.0f;
    if (o.psf_sigma < 0.0f) o.psf_sigma = 0.0f;
    if (o.psf_sigma > 2.0f) o.psf_sigma = 2.0f;

    memset(&c, 0, sizeof(c));
    c.frames = frames;
    c.nframes = nframes;
    c.lw = sr_frame_w(&frames[0]);
    c.lh = sr_frame_h(&frames[0]);
    c.num = num; c.den = den;
    c.scale = (double)num / (double)den;
    c.kernel_sigma = 0.35f * (float)c.scale / sqrtf((float)nframes);
    if (c.kernel_sigma < 0.20f) c.kernel_sigma = 0.20f;
    if (c.scale > 2.0) {
        /* 3x is sampling-limited with realistic frame counts.  A wider
         * reconstruction kernel is used deliberately; forcing a narrow kernel
         * produces aliasing that the metrics score as false detail. */
        c.kernel_sigma = 0.70f;
    }
    if (o.kernel_sigma > 0.0f) c.kernel_sigma = o.kernel_sigma;
    if (c.kernel_sigma < 0.15f) c.kernel_sigma = 0.15f;
    if (c.kernel_sigma > 3.0f) c.kernel_sigma = 3.0f;
    if (o.relaxation < 0.05f) o.relaxation = 0.05f;
    if (o.relaxation > 1.5f) o.relaxation = 1.5f;
    c.opt = o;
    if (sl_sr_out_size(c.lw, c.lh, scale, &c.out_w, &c.out_h) != 0) return -1;
    if (sl_sr_tile_plan(c.lw, c.lh, nframes, scale, &o, &c.tile_w, &c.tile_h) != 0)
        return -1;
    if (o.out_y0 != 0 || o.out_y1 != 0) {
        if (o.out_y0 < 0 || o.out_y1 <= o.out_y0 || o.out_y1 > c.out_h) return -1;
        if (o.out_y0 % c.tile_h != 0) return -1;
        if (o.out_y1 != c.out_h && o.out_y1 % c.tile_h != 0) return -1;
    } else {
        o.out_y0 = 0;
        o.out_y1 = c.out_h;
    }
    c.opt = o;

    c.use_vk = 0;
    c.vk_reason[0] = '\0';
#if defined(SL_SR_ENABLE_VULKAN)
    if (o.backend != SL_SR_BACKEND_CPU) {
        char why[192];
        why[0] = '\0';
        sr_vk_set_budget(o.vram_budget);   /* 0 restores the default each run */
        if (sr_vk_init(o.gpu_index, why, sizeof(why))) c.use_vk = 1;
        else snprintf(c.vk_reason, sizeof(c.vk_reason), "%s", why);
    }
#else
    if (o.backend != SL_SR_BACKEND_CPU) {
        snprintf(c.vk_reason, sizeof(c.vk_reason),
                 "this build has no Vulkan backend (SL_SR_ENABLE_VULKAN is off)");
    }
#endif
#if defined(SL_SR_ENABLE_VULKAN)
    if (c.use_vk) sr_vk_get_counters(&vk0);
#endif

    sl_color_init();
    c.frame_noise = (float *)sr_alloc(&c.mem, (size_t)nframes * sizeof(float));
    if (!c.frame_noise) return -1;
    for (k = 0; k < nframes; k++) {
        float sigma = frames[k].noise_sigma;
        float gain = frames[k].gain > 0.0f ? frames[k].gain : 1.0f;
        if (sigma <= 0.0f) sigma = sr_estimate_noise(&frames[k], gain, &c.mem);
        if (sigma < 0.0f) {
            sr_free(&c.mem, c.frame_noise, (size_t)nframes * sizeof(float));
            return -1;
        }
        if (sigma < 1e-4f) sigma = 1e-4f;
        c.frame_noise[k] = sigma;
        c.mean_noise += sigma;
    }
    c.mean_noise /= (float)nframes;
    if (c.mean_noise < 1e-3f) c.mean_noise = 1e-3f;

    tile_bytes = (size_t)c.tile_w * (size_t)c.tile_h * 3;
    tilebuf = (uint8_t *)sr_alloc(&c.mem, tile_bytes);
    if (!tilebuf) { sr_free(&c.mem, c.frame_noise, (size_t)nframes * sizeof(float)); return -1; }

    t0 = clock();
    for (ty = o.out_y0; ty < o.out_y1 && rc == 0; ty += c.tile_h) {
        int th = (ty + c.tile_h > c.out_h) ? (c.out_h - ty) : c.tile_h;
        for (tx = 0; tx < c.out_w; tx += c.tile_w) {
            int tw = (tx + c.tile_w > c.out_w) ? (c.out_w - tx) : c.tile_w;
            if (sr_process_tile(&c, tx, ty, tw, th, tilebuf) != 0 || c.io_error) {
                rc = -1;
                break;
            }
            if (cb(user, tx, ty, tw, th, tilebuf) != 0) { rc = -2; break; }
        }
    }

    if (stats) {
        int used = 0;
        for (k = 0; k < nframes; k++) if (c.used[k]) used++;
        memset(stats, 0, sizeof(*stats));
        stats->out_w = c.out_w;
        stats->out_h = c.out_h;
        stats->frames_used = used;
        stats->iterations = o.iterations;
        stats->output_bytes = (size_t)c.out_w * (size_t)c.out_h * 3;
        stats->peak_working_bytes = c.mem.peak;
        stats->samples = c.samples;
        stats->seconds = (double)(clock() - t0) / (double)CLOCKS_PER_SEC;
        stats->wall_seconds = sr_wall_now() - wall0;
        snprintf(stats->backend, sizeof(stats->backend), "%s",
                 c.use_vk ? "vulkan" : "cpu");
        snprintf(stats->backend_reason, sizeof(stats->backend_reason), "%s",
                 c.vk_reason);
#if defined(SL_SR_ENABLE_VULKAN)
        memset(&vk1, 0, sizeof(vk1));
        sr_vk_get_counters(&vk1);
        if (c.use_vk) {   /* a CPU run must not report the last GPU run's device */
            stats->device_budget_bytes = vk1.budget_bytes;
            if (vk1.device_name)
                snprintf(stats->device, sizeof(stats->device), "%s", vk1.device_name);
            if (vk1.device_type)
                snprintf(stats->device_type, sizeof(stats->device_type), "%s",
                         vk1.device_type);
            stats->device_driver_version = vk1.driver_version;
            stats->device_api_version = vk1.api_version;
            stats->device_heap_bytes = vk1.device_heap_bytes;
            stats->device_peak_bytes = vk1.peak_device_bytes;
            stats->transfer_bytes = vk1.transfer_bytes >= vk0.transfer_bytes
                                        ? vk1.transfer_bytes - vk0.transfer_bytes
                                        : vk1.transfer_bytes;
            stats->transfer_seconds =
                vk1.transfer_seconds >= vk0.transfer_seconds
                    ? vk1.transfer_seconds - vk0.transfer_seconds
                    : vk1.transfer_seconds;
        }
#endif
    }

    sr_free(&c.mem, tilebuf, tile_bytes);
    sr_free(&c.mem, c.frame_noise, (size_t)nframes * sizeof(float));
    return rc;
}

int sl_sr_tile_plan(int lw, int lh, int nframes, sl_sr_scale scale,
                    const sl_sr_opts *opts, int *tile_w, int *tile_h) {
    sl_sr_opts o;
    int out_w, out_h, num, den, tw, th;
    float psf;
    if (!tile_w || !tile_h || nframes < 1) return -1;
    if (sr_scale_ratio(scale, &num, &den) != 0) return -1;
    if (sl_sr_out_size(lw, lh, scale, &out_w, &out_h) != 0) return -1;
    if (opts) o = *opts;
    else sl_sr_defaults(&o);
    psf = o.psf_sigma < 0.0f ? 0.0f : (o.psf_sigma > 2.0f ? 2.0f : o.psf_sigma);
    if (o.tile_w > 0 && o.tile_h > 0) {
        tw = o.tile_w < out_w ? o.tile_w : out_w;
        th = o.tile_h < out_h ? o.tile_h : out_h;
    } else {
        sr_choose_tiles(out_w, out_h, nframes, (double)num / (double)den, psf,
                        o.ram_budget, &tw, &th);
    }
    *tile_w = tw < 1 ? 1 : tw;
    *tile_h = th < 1 ? 1 : th;
    return 0;
}

float sl_sr_frame_noise(const sl_sr_frame *frame) {
    sr_mem mem;
    float gain;
    if (!frame || (!frame->image && (!frame->reader || !frame->reader->read_row)))
        return -1.0f;
    if (sr_frame_w(frame) <= 0 || sr_frame_h(frame) <= 0) return -1.0f;
    sl_color_init();
    memset(&mem, 0, sizeof(mem));
    gain = frame->gain > 0.0f ? frame->gain : 1.0f;
    return sr_estimate_noise(frame, gain, &mem);
}

typedef struct {
    sl_image *img;
    int out_w, out_h;
} sr_image_sink;

static int sr_image_tile_cb(void *user, int x, int y, int w, int h,
                            const uint8_t *rgb) {
    sr_image_sink *sink = (sr_image_sink *)user;
    int row;
    if (!sink || !sink->img || x < 0 || y < 0 || w < 0 || h < 0 ||
        x + w > sink->img->w || y + h > sink->img->h) return -1;
    for (row = 0; row < h; row++) {
        memcpy(sink->img->data + ((size_t)(y + row) * (size_t)sink->img->w +
                                  (size_t)x) * 3,
               rgb + (size_t)row * (size_t)w * 3,
               (size_t)w * 3);
    }
    return 0;
}

sl_image *sl_sr_reconstruct_image(const sl_sr_frame *frames, int nframes,
                                  sl_sr_scale scale, const sl_sr_opts *opts,
                                  sl_sr_stats *stats) {
    sl_image *img;
    sr_image_sink sink;
    int ow, oh;
    if (!frames || nframes < 1) return NULL;
    if (sl_sr_out_size(sr_frame_w(&frames[0]), sr_frame_h(&frames[0]), scale,
                       &ow, &oh) != 0)
        return NULL;
    img = sl_image_new(ow, oh);
    if (!img) return NULL;
    sink.img = img;
    sink.out_w = ow;
    sink.out_h = oh;
    if (sl_sr_reconstruct(frames, nframes, scale, opts, sr_image_tile_cb, &sink,
                          stats) != 0) {
        sl_image_free(img);
        return NULL;
    }
    return img;
}
