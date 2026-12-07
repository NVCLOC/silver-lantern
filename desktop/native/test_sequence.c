/* test_sequence.c - host tests for the sequence adapters (sequence.h).
 *
 *   transforms   seq_sr_transform agrees with seq_src_pos to 1e-9 px; the
 *                multiframe translation follows out(p) = frame(p + d); the
 *                rotation-extent switch; negative controls with the rotation
 *                sign and the boundary-coordinate shift wrong.
 *   known warps  a developed genuine EOS 30D frame (SL_TEST_CR2, else a
 *                synthetic scene) is warped by known translation + rotation,
 *                registered on a ds-downsampled luma plane exactly as
 *                sequence.c does, and the induced source map is compared with
 *                the truth over the frame. Negative control: the same
 *                measurement converted without the ds scaling.
 *   fusion       four warped (one rotated), noisy copies of the developed
 *                genuine frame run through seq_run itself (frame store,
 *                registration, source adapters, denoise / super-resolution,
 *                journal, TIFF encode) via the test frame source; the output
 *                is compared with the clean frame. Negative control: the
 *                unaligned mean of the same frames.
 *
 * [HOST] evidence only. GPLv2. Part of Silver Lantern.
 */
#define _POSIX_C_SOURCE 200809L   /* mkdtemp, rmdir */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "color.h"
#include "image.h"
#include "cr2_frame.h"
#include "raw_dev.h"
#include "sequence.h"
#include "sl_register.h"
#include "sln_format.h"

static int g_pass, g_fail;
#define CHECK(cond, msg) do { if (cond) g_pass++; else { g_fail++; \
    printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } } while (0)

/* ------------------------------------------------------------ transforms */

static double sr_map_error(const seq_frame_reg_t *r, const sl_sr_transform *t, int w, int h) {
    double worst = 0.0;
    int i, j;
    for (j = 0; j <= 8; j++)
        for (i = 0; i <= 8; i++) {
            double px = (w - 1) * i / 8.0, py = (h - 1) * j / 8.0, fx, fy, qx, qy, e;
            seq_src_pos(r, px, py, &fx, &fy);
            /* frame boundary coords (f + 0.5) must land on reference p + 0.5 */
            qx = t->a * (fx + 0.5) + t->b * (fy + 0.5) + t->tx;
            qy = t->c * (fx + 0.5) + t->d * (fy + 0.5) + t->ty;
            e = hypot(qx - (px + 0.5), qy - (py + 0.5));
            if (e > worst) worst = e;
        }
    return worst;
}

static void test_transforms(void) {
    seq_frame_reg_t r;
    sl_sr_transform t, bad;
    sl_mf_frame_t f;
    double sx, sy, ext;
    int warp = -1;
    printf("transforms\n");

    memset(&r, 0, sizeof r);
    r.cx = 1798.0; r.cy = 1180.5; r.tx = 3.25; r.ty = -1.75; r.theta = 0.004;
    t = seq_sr_transform(&r);
    CHECK(sr_map_error(&r, &t, 3596, 2360) < 1e-9, "super-resolution map inverts the registration map");
    bad = t; bad.b = -t.b; bad.c = -t.c;            /* rotation sign wrong */
    CHECK(sr_map_error(&r, &bad, 3596, 2360) > 1.0, "control: wrong rotation sign is detected");
    {   /* control: the same transform built in pixel-index instead of boundary coords */
        double c = cos(r.theta), s = sin(r.theta), ux = r.cx + r.tx, uy = r.cy + r.ty;
        bad = t;
        bad.tx = r.cx - (c * ux + s * uy);
        bad.ty = r.cy - (-s * ux + c * uy);
        CHECK(sr_map_error(&r, &bad, 3596, 2360) > 1e-6, "control: index-coordinate transform is detected");
    }

    /* Pure translation: multiframe reads frame(p + d) with d = t, no resampling. */
    r.theta = 0.0;
    seq_mf_frame(&r, 3596, 2360, &f, &warp);
    seq_src_pos(&r, 100.0, 200.0, &sx, &sy);
    CHECK(warp == 0, "translation-only frame is not resampled");
    CHECK(f.dx == (fx_t)llround(3.25 * 65536.0) && f.dy == (fx_t)llround(-1.75 * 65536.0),
          "multiframe offset is the registration translation in Q16");
    CHECK(fabs(f.dx / 65536.0 - (sx - 100.0)) < 1e-12 && fabs(f.dy / 65536.0 - (sy - 200.0)) < 1e-12,
          "multiframe convention out(p) = frame(p + d) matches the source map");

    /* Rotation switch: extent is the largest displacement rotation alone causes. */
    r.theta = 1e-6;
    ext = seq_rotation_extent(&r, 3596, 2360);
    CHECK(fabs(ext - 1e-6 * hypot(1798.0, 1180.5)) < 1e-9, "rotation extent at the far corner");
    seq_mf_frame(&r, 3596, 2360, &f, &warp);
    CHECK(warp == 0, "rotation below 0.02 px keeps translation-only merging");
    r.theta = 2.0 * SEQ_ROT_EPS_PX / hypot(1798.0, 1180.5);
    seq_mf_frame(&r, 3596, 2360, &f, &warp);
    CHECK(warp == 1, "rotation above 0.02 px is resampled by the source adapter");
}

/* ----------------------------------------------------------- known warps */

typedef struct { int w, h; uint8_t *p; } plane_t;

static plane_t plane_new(int w, int h) {
    plane_t p;
    p.w = w; p.h = h;
    p.p = (uint8_t *)calloc((size_t)w * h, 1);
    return p;
}

static plane_t luma_of(const sl_image *img) {
    plane_t p = plane_new(img->w, img->h);
    size_t i;
    for (i = 0; i < (size_t)img->w * img->h; i++) {
        const uint8_t *s = img->data + i * 3;
        p.p[i] = (uint8_t)((77u * s[0] + 150u * s[1] + 29u * s[2] + 128u) >> 8);
    }
    return p;
}

/* Aperiodic texture: 3x3-box-smoothed LCG noise over a few soft blobs. */
static plane_t synthetic(int w, int h) {
    plane_t p = plane_new(w, h), n = plane_new(w, h);
    uint32_t seed = 12345u;
    int x, y, i, j;
    for (i = 0; i < w * h; i++) { seed = seed * 1664525u + 1013904223u; n.p[i] = (uint8_t)(seed >> 24); }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int sum = 0, cnt = 0;
            double base = 90 + 60 * exp(-((x - w * 0.3) * (x - w * 0.3) + (y - h * 0.4) * (y - h * 0.4)) / (2.0 * 200 * 200)) +
                          50 * exp(-((x - w * 0.7) * (x - w * 0.7) + (y - h * 0.6) * (y - h * 0.6)) / (2.0 * 150 * 150));
            for (j = -1; j <= 1; j++)
                for (i = -1; i <= 1; i++) {
                    int xx = x + i, yy = y + j;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    sum += n.p[(size_t)yy * w + xx];
                    cnt++;
                }
            base += (sum / (double)cnt - 128.0) * 0.6;
            p.p[(size_t)y * w + x] = (uint8_t)(base < 0 ? 0 : base > 255 ? 255 : base);
        }
    free(n.p);
    return p;
}

/* Truth: src(c + t + R(p - c)) = ref(p), c = image centre, R clockwise on screen. */
typedef struct { double tx, ty, theta, cx, cy; } warp_t;

static void truth_pos(const warp_t *w, double x, double y, double *sx, double *sy) {
    double c = cos(w->theta), s = sin(w->theta), dx = x - w->cx, dy = y - w->cy;
    *sx = w->cx + w->tx + c * dx - s * dy;
    *sy = w->cy + w->ty + s * dx + c * dy;
}

static plane_t warp_plane(const plane_t *ref, const warp_t *w) {
    plane_t out = plane_new(ref->w, ref->h);
    double c = cos(w->theta), s = sin(w->theta);
    int x, y;
    for (y = 0; y < ref->h; y++)
        for (x = 0; x < ref->w; x++) {
            /* p = c + R^T (q - c - t) */
            double qx = x - w->cx - w->tx, qy = y - w->cy - w->ty;
            double px = w->cx + c * qx + s * qy, py = w->cy - s * qx + c * qy;
            int ix = (int)floor(px), iy = (int)floor(py), ix1, iy1;
            double fx, fy, v;
            if (px < 0) { px = 0; ix = 0; }
            if (py < 0) { py = 0; iy = 0; }
            if (ix > ref->w - 1) ix = ref->w - 1;
            if (iy > ref->h - 1) iy = ref->h - 1;
            ix1 = ix + 1 < ref->w ? ix + 1 : ix;
            iy1 = iy + 1 < ref->h ? iy + 1 : iy;
            fx = px - ix; fy = py - iy;
            if (fx > 1) fx = 1;
            if (fy > 1) fy = 1;
            v = (ref->p[(size_t)iy * ref->w + ix] * (1 - fx) + ref->p[(size_t)iy * ref->w + ix1] * fx) * (1 - fy) +
                (ref->p[(size_t)iy1 * ref->w + ix] * (1 - fx) + ref->p[(size_t)iy1 * ref->w + ix1] * fx) * fy;
            out.p[(size_t)y * ref->w + x] = (uint8_t)(v + 0.5);
        }
    return out;
}

/* Box downsample as sequence.c's build_luma does (on luma, rounded). */
static plane_t box_down(const plane_t *in, int ds) {
    plane_t out = plane_new(in->w / ds, in->h / ds);
    int x, y, i, j;
    for (y = 0; y < out.h; y++)
        for (x = 0; x < out.w; x++) {
            unsigned sum = 0;
            for (j = 0; j < ds; j++)
                for (i = 0; i < ds; i++) sum += in->p[(size_t)(y * ds + j) * in->w + x * ds + i];
            out.p[(size_t)y * out.w + x] = (uint8_t)((sum + (unsigned)(ds * ds) / 2) / (unsigned)(ds * ds));
        }
    return out;
}

/* Largest |estimated - true| source position over an interior grid. */
static double map_error(const seq_frame_reg_t *r, const warp_t *w, int fw, int fh) {
    double worst = 0.0;
    int i, j;
    for (j = 1; j < 10; j++)
        for (i = 1; i < 10; i++) {
            double x = fw * i / 10.0, y = fh * j / 10.0, ex, ey, tx, ty, e;
            seq_src_pos(r, x, y, &ex, &ey);
            truth_pos(w, x, y, &tx, &ty);
            e = hypot(ex - tx, ey - ty);
            if (e > worst) worst = e;
        }
    return worst;
}

static int measure(const plane_t *ref, const plane_t *src, int ds, int max_dim,
                   seq_frame_reg_t *out, seq_frame_reg_t *as_ds1, double *ms) {
    plane_t a = ds > 1 ? box_down(ref, ds) : *ref, b = ds > 1 ? box_down(src, ds) : *src;
    sl_reg_params prm;
    sl_reg_result res;
    size_t bytes;
    void *arena;
    clock_t t0;
    int rc;
    sl_reg_params_default(&prm);
    prm.max_dim = max_dim;
    bytes = sl_reg_arena_bytes(a.w, a.h, &prm, NULL, NULL);
    arena = malloc(bytes);
    t0 = clock();
    rc = arena ? sl_reg_estimate(a.p, a.w, b.p, b.w, a.w, a.h, &prm, arena, bytes, &res, NULL, 0) : -1;
    *ms = 1000.0 * (double)(clock() - t0) / CLOCKS_PER_SEC;
    if (rc == 0) {
        memset(out, 0, sizeof *out);
        memset(as_ds1, 0, sizeof *as_ds1);
        seq_reg_from_result(out, &res, NULL, 0, a.w, a.h, ds);
        seq_reg_from_result(as_ds1, &res, NULL, 0, a.w, a.h, 1);   /* control: ds ignored */
        out->used = res.accepted;
    }
    free(arena);
    if (ds > 1) { free(a.p); free(b.p); }
    printf("    ds=%d max_dim=%d plane %dx%d arena %.1f MiB  %.0f ms  conf=%d accepted=%d\n", ds, max_dim, a.w, a.h,
           bytes / 1048576.0, *ms, rc == 0 ? res.confidence : -1, rc == 0 ? res.accepted : 0);
    return rc;
}

static void test_known_warps(void) {
    static const double cases[][3] = {   /* tx px, ty px, rotation deg */
        { 7.30, -4.60, 0.00 }, { -12.25, 5.50, 0.15 }, { 3.00, 2.00, -0.30 }, { 0.40, -0.35, 0.05 }
    };
    /* The configuration sequence.c uses: ds = 2 plane, no further working-size
     * bound. Tolerance is the measured precision of engine/experimental/registration
     * on textured genuine 30D content (worst corner of the frame, VERIFICATION.md). */
    static const int dss[] = { 2 };
    static const int dims[] = { 0 };
    static const double tol[] = { 2.0 };
    const char *cr2 = getenv("SL_TEST_CR2");
    sl_image *img = NULL;
    plane_t ref;
    size_t ci, di;

    if (cr2) {
        if (sl_raw_develop_file(cr2, &img) != 0) {
            CHECK(0, "SL_TEST_CR2 is readable and develops");
            return;
        }
        printf("known warps on genuine content: %s (%dx%d)\n", cr2, img->w, img->h);
        ref = luma_of(img);
        sl_image_free(img);
    } else {
        printf("known warps on a synthetic scene (set SL_TEST_CR2 for genuine content)\n");
        ref = synthetic(1800, 1200);
    }
    for (ci = 0; ci < sizeof cases / sizeof cases[0]; ci++) {
        warp_t w;
        plane_t src;
        w.tx = cases[ci][0]; w.ty = cases[ci][1];
        w.theta = cases[ci][2] * 3.14159265358979323846 / 180.0;
        w.cx = ref.w / 2.0; w.cy = ref.h / 2.0;
        src = warp_plane(&ref, &w);
        printf("  t=(%.2f, %.2f) rot=%.2f deg\n", w.tx, w.ty, cases[ci][2]);
        for (di = 0; di < sizeof dss / sizeof dss[0]; di++) {
            seq_frame_reg_t r, r1;
            double ms, err, err1;
            if (measure(&ref, &src, dss[di], dims[di], &r, &r1, &ms) != 0) { CHECK(0, "registration ran"); continue; }
            err = map_error(&r, &w, ref.w, ref.h);
            err1 = map_error(&r1, &w, ref.w, ref.h);
            printf("    est t=(%.3f, %.3f) rot=%.4f deg; worst map error %.3f px (control without ds scaling %.2f px)\n",
                   r.tx, r.ty, r.theta * 180.0 / 3.14159265358979323846, err, err1);
            CHECK(r.used, "warped frame accepted");
            CHECK(err < tol[di], "registered source map within tolerance");
            if (dss[di] > 1 && hypot(w.tx, w.ty) > 2.0)
                CHECK(err1 > err + 2.0, "control: ignoring the plane scale is detected");
        }
        free(src.p);
    }
    free(ref.p);
}

/* ------------------------------------------------ fusion on genuine content */

#define FUSION_FRAMES 4
#define FUSION_MARGIN 24          /* border excluded: warps clamp at the frame edge */

typedef struct {
    const sl_image *clean;
    warp_t w[FUSION_FRAMES];
    double sigma;                 /* added noise, 8-bit sRGB units */
} fusion_src_t;

static uint32_t hash32(uint32_t a) {
    a ^= a >> 16; a *= 0x7feb352du; a ^= a >> 15; a *= 0x846ca68bu; a ^= a >> 16;
    return a;
}

/* Deterministic, order-independent noise of unit variance (sum of 4 uniforms). */
static double noise_at(int frame, int x, int y, int ch) {
    uint32_t h = hash32((uint32_t)frame * 0x9e3779b9u ^ hash32((uint32_t)y * 7919u + (uint32_t)x * 4u + (uint32_t)ch));
    double s = 0.0;
    int k;
    for (k = 0; k < 4; k++) { h = hash32(h + 0x632be5abu); s += (double)(h >> 8) / 16777216.0; }
    return (s - 2.0) * sqrt(3.0);
}

/* Row y of frame f: frame(q) = clean(p), q = c + t + R(p - c) (the registration
 * truth convention), bilinear on the 8-bit values, plus noise. */
static void fusion_row(const fusion_src_t *s, int f, int y, int noisy, unsigned char *out) {
    const sl_image *img = s->clean;
    const warp_t *w = &s->w[f];
    double c = cos(w->theta), sn = sin(w->theta);
    int x, ch;
    for (x = 0; x < img->w; x++) {
        double qx = x - w->cx - w->tx, qy = y - w->cy - w->ty;
        double px = w->cx + c * qx + sn * qy, py = w->cy - sn * qx + c * qy, fx, fy;
        int ix, iy, ix1, iy1;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        if (px > img->w - 1) px = img->w - 1;
        if (py > img->h - 1) py = img->h - 1;
        ix = (int)floor(px); iy = (int)floor(py);
        ix1 = ix + 1 < img->w ? ix + 1 : ix;
        iy1 = iy + 1 < img->h ? iy + 1 : iy;
        fx = px - ix; fy = py - iy;
        for (ch = 0; ch < 3; ch++) {
            const uint8_t *d = img->data;
            double a = d[((size_t)iy * img->w + ix) * 3 + ch], b = d[((size_t)iy * img->w + ix1) * 3 + ch];
            double e = d[((size_t)iy1 * img->w + ix) * 3 + ch], g = d[((size_t)iy1 * img->w + ix1) * 3 + ch];
            double v = (a + (b - a) * fx) * (1 - fy) + (e + (g - e) * fx) * fy;
            if (noisy) v += s->sigma * noise_at(f, x, y, ch);
            out[x * 3 + ch] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5);
        }
    }
}

static int fusion_frame_source(void *user, int frame, sl_raw_rgb_row_cb row, void *row_user) {
    fusion_src_t *s = (fusion_src_t *)user;
    unsigned char *buf = (unsigned char *)malloc((size_t)s->clean->w * 3);
    int y, rc = 0;
    if (!buf) return -1;
    for (y = 0; y < s->clean->h && rc == 0; y++) {
        fusion_row(s, frame, y, 1, buf);
        rc = row(y, buf, s->clean->w, row_user);
    }
    free(buf);
    return rc;
}

/* The bridge's TIFF: one uncompressed RGB strip (tiff_writer.c). */
static uint8_t *read_tiff_rgb(const char *path, int *w, int *h) {
    FILE *f = fopen(path, "rb");
    uint8_t hdr[8], e[12];
    uint32_t ifd, off = 0;
    uint16_t n, i;
    uint8_t *px = NULL;
    *w = *h = 0;
    if (!f) return NULL;
    if (fread(hdr, 1, 8, f) != 8 || memcmp(hdr, "II*\0", 4) != 0) goto out;
    ifd = hdr[4] | hdr[5] << 8 | hdr[6] << 16 | (uint32_t)hdr[7] << 24;
    if (fseek(f, (long)ifd, SEEK_SET) != 0 || fread(e, 1, 2, f) != 2) goto out;
    n = (uint16_t)(e[0] | e[1] << 8);
    for (i = 0; i < n; i++) {
        uint32_t tag, val;
        if (fread(e, 1, 12, f) != 12) goto out;
        tag = e[0] | e[1] << 8;
        val = (e[2] | e[3] << 8) == 3 ? (uint32_t)(e[8] | e[9] << 8)
                                       : (e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24);
        if (tag == 256) *w = (int)val;
        if (tag == 257) *h = (int)val;
        if (tag == 273) off = val;
    }
    if (*w <= 0 || *h <= 0 || !off) goto out;
    px = (uint8_t *)malloc((size_t)*w * *h * 3);
    if (px && (fseek(f, (long)off, SEEK_SET) != 0 ||
               fread(px, 1, (size_t)*w * *h * 3, f) != (size_t)*w * *h * 3)) { free(px); px = NULL; }
out:
    fclose(f);
    return px;
}

static double psnr_interior(const uint8_t *a, const uint8_t *b, int w, int h) {
    double se = 0.0;
    size_t cnt = 0;
    int x, y, ch;
    for (y = FUSION_MARGIN; y < h - FUSION_MARGIN; y++)
        for (x = FUSION_MARGIN; x < w - FUSION_MARGIN; x++)
            for (ch = 0; ch < 3; ch++) {
                double d = (double)a[((size_t)y * w + x) * 3 + ch] - b[((size_t)y * w + x) * 3 + ch];
                se += d * d;
                cnt++;
            }
    return se > 0 ? 10.0 * log10(255.0 * 255.0 * (double)cnt / se) : 99.0;
}

/* PSNR of a against b displaced by dx pixels (the misregistration control). */
static double psnr_interior_shift(const uint8_t *a, const uint8_t *b, int w, int h, int dx) {
    double se = 0.0;
    size_t cnt = 0;
    int x, y, ch;
    for (y = FUSION_MARGIN; y < h - FUSION_MARGIN; y++)
        for (x = FUSION_MARGIN; x < w - FUSION_MARGIN; x++)
            for (ch = 0; ch < 3; ch++) {
                double d = (double)a[((size_t)y * w + x) * 3 + ch] - b[((size_t)y * w + x + dx) * 3 + ch];
                se += d * d;
                cnt++;
            }
    return se > 0 ? 10.0 * log10(255.0 * 255.0 * (double)cnt / se) : 99.0;
}

/* Collect the slice-correct desktop development into a full image. */
typedef struct { sl_image *img; int row; } dev_image_ctx;

static int dev_image_row(int row, const unsigned char *rgb, int width, void *user) {
    dev_image_ctx *d = (dev_image_ctx *)user;
    if (!d || !d->img || width != d->img->w || row != d->row ||
        row < 0 || row >= d->img->h)
        return -1;
    memcpy(d->img->data + (size_t)row * (size_t)d->img->w * 3, rgb,
           (size_t)width * 3);
    d->row++;
    return 0;
}

static int run_fused(const char *cr2, const char *sln, fusion_src_t *src, seq_fusion_t fusion,
                     const char *root, const char *out, seq_report_t *rep) {
    static const uint32_t entries[FUSION_FRAMES] = { 0, 1, 2, 3 };
    const char *cr2s[FUSION_FRAMES];
    seq_job_t job;
    char err[512];
    int i, rc;
    for (i = 0; i < FUSION_FRAMES; i++) cr2s[i] = cr2;
    memset(&job, 0, sizeof job);
    if (sln) { job.sln_path = sln; job.sln_entries = entries; }
    else { job.cr2_paths = cr2s; job.camera = 1; }
    job.n = FUSION_FRAMES;
    job.reference = 0;
    job.fusion = fusion;
    job.scale = SL_SR_NATIVE;
    job.sr_backend = SL_SR_BACKEND_CPU;
    job.sr_gpu_index = -1;
    job.mf_hot_repair = 0;
    job.ram_budget = (size_t)512u << 20;
    job.reg_downsample = 2;
    job.work_root = root;
    job.out_path = out;
    job.format = "tiff";
    job.quality = 90;
    job.seed = 1;
    job.test_frame_source = fusion_frame_source;
    job.test_frame_user = src;
    rc = seq_run(&job, rep, err, sizeof err);
    if (rc != 0) printf("    seq_run failed: %s\n", err);
    return rc;
}

static void test_fusion_genuine(void) {
    static const double warps[FUSION_FRAMES][3] = {      /* tx, ty px; rotation deg */
        { 0.0, 0.0, 0.0 }, { 4.0, -3.0, 0.0 }, { -6.5, 2.5, 0.0 }, { 2.0, 5.0, 0.12 }
    };
    const char *cr2 = getenv("SL_TEST_CR2");
    const char *tmp = getenv("TMPDIR");
    char root[512], out[600], sln[600];
    sl_image *clean = NULL;
    fusion_src_t src;
    uint8_t *noisy = NULL, *naive = NULL, *res;
    double p_noisy, p_naive, p_dn, p_sr, p_shift, p_noisy3;
    int i, y, x, k, w, h, rw, rh;
    seq_report_t rep;
    sln_writer_t wr;

    printf("fusion of warped, noisy genuine frames through seq_run\n");
    if (!cr2) {
        printf("  SKIP: set SL_TEST_CR2 to a textured genuine CR2\n");
        return;
    }
    /* The sequence path develops CR2 sources through cr2_frame (slice table and
     * active-area crop), so the fusion reference must come from the same path.
     * sl_raw_develop_file returns the frozen decoder's raster order (R-72) and
     * therefore has different geometry. */
    {
        dev_image_ctx dv;
        int dw = 0, dh = 0;
        if (sl_cr2f_dims(cr2, NULL, &dw, &dh) != 0 || dw <= 0 || dh <= 0) {
            CHECK(0, "SL_TEST_CR2 dimensions are readable");
            return;
        }
        clean = sl_image_new(dw, dh);
        if (!clean) { CHECK(0, "memory for the genuine reference"); return; }
        dv.img = clean;
        dv.row = 0;
        if (sl_cr2f_develop_stream(cr2, NULL, dev_image_row, &dv) != 0 ||
            dv.row != dh) {
            CHECK(0, "SL_TEST_CR2 is readable and develops through cr2_frame");
            sl_image_free(clean);
            return;
        }
    }
    snprintf(root, sizeof root, "%s/sl-seq-fusion-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(root)) { CHECK(0, "temporary directory"); sl_image_free(clean); return; }
    w = clean->w; h = clean->h;
    src.clean = clean;
    src.sigma = 10.0;
    for (i = 0; i < FUSION_FRAMES; i++) {
        src.w[i].tx = warps[i][0]; src.w[i].ty = warps[i][1];
        src.w[i].theta = warps[i][2] * 3.14159265358979323846 / 180.0;
        src.w[i].cx = w / 2.0; src.w[i].cy = h / 2.0;
    }

    /* Reference noisy frame and the control: the unaligned mean of the frames. */
    noisy = (uint8_t *)malloc((size_t)w * h * 3);
    naive = (uint8_t *)malloc((size_t)w * h * 3);
    if (!noisy || !naive) { CHECK(0, "memory"); goto done; }
    {
        unsigned char *row = (unsigned char *)malloc((size_t)w * 3);
        double *acc = (double *)calloc((size_t)w * 3, sizeof(double));
        if (!row || !acc) {
            free(row);
            free(acc);
            CHECK(0, "memory for the unaligned control");
            goto done;
        }
        for (y = 0; y < h; y++) {
            memset(acc, 0, (size_t)w * 3 * sizeof(double));
            for (k = 0; k < FUSION_FRAMES; k++) {
                fusion_row(&src, k, y, 1, row);
                if (k == 0) memcpy(noisy + (size_t)y * w * 3, row, (size_t)w * 3);
                for (x = 0; x < w * 3; x++) acc[x] += sl_srgb8_to_linear(row[x]);
            }
            for (x = 0; x < w * 3; x++)
                naive[(size_t)y * w * 3 + x] = sl_linear_to_srgb8((fx_t)llround(acc[x] / FUSION_FRAMES));
        }
        free(row);
        free(acc);
    }
    p_noisy = psnr_interior(noisy, clean->data, w, h);
    p_naive = psnr_interior(naive, clean->data, w, h);
    printf("  %dx%d, sigma %.0f: reference frame %.2f dB, control (unaligned mean) %.2f dB\n",
           w, h, src.sigma, p_noisy, p_naive);

    /* Camera development: registration + multi-frame denoise of CR2 sources. */
    snprintf(out, sizeof out, "%s/denoise.tif", root);
    if (run_fused(cr2, NULL, &src, SEQ_FUSION_DENOISE, root, out, &rep) == 0) {
        for (i = 1; i < FUSION_FRAMES; i++) {
            const seq_frame_reg_t *r = &rep.regs[i];
            double terr = hypot(r->tx - warps[i][0], r->ty - warps[i][1]);
            double rerr = fabs(r->theta * 180.0 / 3.14159265358979323846 - warps[i][2]);
            printf("    frame %d: est t=(%.3f, %.3f) rot=%.4f deg warp=%d used=%d (|dt| %.3f px)\n",
                   i, r->tx, r->ty, r->theta * 180.0 / 3.14159265358979323846, r->warp, r->used, terr);
            CHECK(r->used, "warped genuine frame registered and used");
            /* Two-to-one registration planes: allow 0.175 plane pixels for
             * the bilinear half-pixel warp with added noise. Measured worst
             * center error for the translation cases is 0.265 input pixels. */
            CHECK(warps[i][2] != 0.0 || terr < 0.35, "translation recovered within 0.35 px");
            CHECK(warps[i][2] == 0.0 || (rerr < 0.02 && r->warp == 1),
                  "rotation recovered and resampled by the source adapter");
        }
        res = read_tiff_rgb(out, &rw, &rh);
        CHECK(res && rw == w && rh == h, "denoise output read back at the frame size");
        if (res && rw == w && rh == h) {
            p_dn = psnr_interior(res, clean->data, w, h);
            printf("    denoise %.2f dB (gain %+.2f dB over the reference frame)\n", p_dn, p_dn - p_noisy);
            CHECK(p_dn > p_noisy + 3.0, "multi-frame denoise gains more than 3 dB on genuine content");
            CHECK(p_dn > p_naive + 3.0, "control: the unaligned mean is at least 3 dB worse");
        }
        free(res);
        remove(out);
    } else {
        CHECK(0, "denoise job ran");
    }
    seq_report_free(&rep);

    /* Desktop development: the same frames as SLN entries, super-resolution.
     * Its back-projection models a 0.55 px sensor PSF and sharpens toward the
     * pre-blur scene. The developed reference is already demosaiced and has
     * no known latent sharp image. Bound RGB error against that reference and
     * demonstrate that moving the comparison by one pixel fails the same
     * fidelity gate. Detail gain has its own known-truth test in sr_test.c. */
    src.sigma = 3.0;
    for (y = 0; y < h; y++) fusion_row(&src, 0, y, 1, noisy + (size_t)y * w * 3);
    p_noisy3 = psnr_interior(noisy, clean->data, w, h);
    snprintf(sln, sizeof sln, "%s/frames.sln", root);
    if (sln_write_begin(&wr, sln) != SLN_OK) { CHECK(0, "SLN writer"); goto done; }
    for (i = 0; i < FUSION_FRAMES; i++)
        if (sln_write_add(&wr, cr2) != SLN_OK) { sln_write_abort(&wr); CHECK(0, "SLN add"); goto done; }
    if (sln_write_finalize(&wr) != SLN_OK) { CHECK(0, "SLN finalize"); goto done; }
    snprintf(out, sizeof out, "%s/superres.tif", root);
    if (run_fused(cr2, sln, &src, SEQ_FUSION_SUPERRES, root, out, &rep) == 0) {
        CHECK(rep.frames_used == FUSION_FRAMES, "every SLN entry registered for super-resolution");
        res = read_tiff_rgb(out, &rw, &rh);
        CHECK(res && rw == w && rh == h, "native super-resolution output at the frame size");
        if (res && rw == w && rh == h) {
            p_sr = psnr_interior(res, clean->data, w, h);
            p_shift = psnr_interior_shift(res, clean->data, w, h, 1);
            printf("    sigma 3: reference frame %.2f dB; super-resolution (native) %.2f dB; "
                   "control displaced 1 px %.2f dB\n", p_noisy3, p_sr, p_shift);
            /* 34 dB is about 5.1 sRGB codes RMS and leaves at least 1 dB
             * below the noisier of the two fixture reconstructions. The
             * displaced control is measured on the slice-correct desktop
             * development, where one pixel still costs ~3 dB. */
            CHECK(p_sr > 34.0, "registered super-resolution exceeds 34 dB against developed reference");
            CHECK(p_shift < 39.0 && p_sr > p_shift + 2.5,
                  "control: a 1 px displacement fails fidelity and costs over 2.5 dB");
        }
        free(res);
        remove(out);
    } else {
        CHECK(0, "super-resolution job ran");
    }
    seq_report_free(&rep);
    remove(sln);

done:
    free(noisy);
    free(naive);
    sl_image_free(clean);
    rmdir(root);
}

int main(void) {
    sl_color_init();
    test_transforms();
    test_known_warps();
    test_fusion_genuine();
    printf("\n== %d passed, %d failed ==\nNOTE: [HOST] evidence only; not EOS 30D camera evidence.\n",
           g_pass, g_fail);
    return g_fail ? 1 : 0;
}
