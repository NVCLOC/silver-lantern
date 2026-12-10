/* preview_reg.c - see preview_reg.h. GPLv2. Part of Silver Lantern. */
#include "preview_reg.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_util.h"
#include "color.h"

#define SL_PREVIEW_TILE_PAD_MIN 2

/* ------------------------------------------------------------------ helpers */

static int prev_fail(char *err, size_t cap, const char *message) {
    if (err && cap) {
        strncpy(err, message, cap - 1);
        err[cap - 1] = 0;
    }
    return -1;
}

static uint64_t hash_bytes(uint64_t h, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static uint64_t hash_image_ex(const sl_image *img, const double *exposure) {
    uint64_t h = 1469598103934665603ull;
    int dims[2];
    if (!img || !img->data) return 0;
    dims[0] = img->w;
    dims[1] = img->h;
    h = hash_bytes(h, dims, sizeof dims);
    h = hash_bytes(h, img->data, (size_t)img->w * (size_t)img->h * 3u);
    if (exposure) {
        long long eq = llround(*exposure * 1e6);
        h = hash_bytes(h, "hdr", 3);
        h = hash_bytes(h, &eq, sizeof eq);
    }
    return h;
}

static uint8_t *luma_plane_ex(const sl_image *img, const double *exposure) {
    uint8_t *p;
    int i, n;
    if (!img || !img->data) return NULL;
    n = img->w * img->h;
    p = (uint8_t *)malloc((size_t)n);
    if (!p) return NULL;
    if (!exposure || fabs(*exposure - 1.0) < 1e-9) {
        for (i = 0; i < n; i++) {
            int r = img->data[3 * i + 0];
            int g = img->data[3 * i + 1];
            int b = img->data[3 * i + 2];
            p[i] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
        }
    } else {
        double inv = (*exposure > 0.0) ? (1.0 / *exposure) : 1.0;
        for (i = 0; i < n; i++) {
            double r = (double)sl_srgb8_to_linear(img->data[3 * i + 0]) / 65536.0;
            double g = (double)sl_srgb8_to_linear(img->data[3 * i + 1]) / 65536.0;
            double b = (double)sl_srgb8_to_linear(img->data[3 * i + 2]) / 65536.0;
            double lum = (0.299 * r + 0.587 * g + 0.114 * b) * inv;
            if (lum < 0.0) lum = 0.0;
            if (lum > 1.0) lum = 1.0;
            p[i] = sl_linear_to_srgb8((fx_t)llround(lum * 65536.0));
        }
    }
    return p;
}

static int sample_linear(const sl_image *img, double sx, double sy, double out[3]) {
    int x0, y0;
    double fx, fy;
    int c;
    if (!img || !img->data) return 0;
    x0 = (int)floor(sx);
    y0 = (int)floor(sy);
    if (x0 < 0 || y0 < 0 || x0 + 1 >= img->w || y0 + 1 >= img->h) return 0;
    fx = sx - (double)x0;
    fy = sy - (double)y0;
    for (c = 0; c < 3; c++) {
        double v00 = (double)sl_srgb8_to_linear(img->data[(y0 * img->w + x0) * 3 + c]) / 65536.0;
        double v10 = (double)sl_srgb8_to_linear(img->data[(y0 * img->w + x0 + 1) * 3 + c]) / 65536.0;
        double v01 = (double)sl_srgb8_to_linear(img->data[((y0 + 1) * img->w + x0) * 3 + c]) / 65536.0;
        double v11 = (double)sl_srgb8_to_linear(img->data[((y0 + 1) * img->w + x0 + 1) * 3 + c]) / 65536.0;
        double top = v00 + (v10 - v00) * fx;
        double bottom = v01 + (v11 - v01) * fx;
        out[c] = top + (bottom - top) * fy;
    }
    return 1;
}

static uint8_t to_srgb8(double linear) {
    fx_t v;
    if (linear < 0.0) linear = 0.0;
    if (linear > 1.0) linear = 1.0;
    v = (fx_t)llround(linear * 65536.0);
    return sl_linear_to_srgb8(v);
}

/* ------------------------------------------------------------- cache format */

static int cache_read_int(FILE *f, const char *tag, int *value) {
    char line[256], fmt[64];
    if (!fgets(line, sizeof line, f)) return -1;
    snprintf(fmt, sizeof fmt, "%s %%d", tag);
    return sscanf(line, fmt, value) == 1 ? 0 : -1;
}

static int cache_load(const char *path, sl_image **proxies, int n,
                      int reference, int max_dim, const double *exposures,
                      sl_preview_regs_t *out) {
    FILE *f;
    char line[512];
    int version, hn, hw, hh, href, hmax, hused, i;
    uint64_t *hashes;
    if (!path || !path[0]) return 0;
    f = fopen(path, "rb");
    if (!f) return 0;
    if (!fgets(line, sizeof line, f) ||
        sscanf(line, SL_PREVIEW_REG_CACHE_MAGIC " %d", &version) != 1 ||
        version != SL_PREVIEW_REG_CACHE_VERSION) {
        fclose(f);
        return 0;
    }
    if (cache_read_int(f, "n", &hn) != 0 ||
        cache_read_int(f, "width", &hw) != 0 ||
        cache_read_int(f, "height", &hh) != 0 ||
        cache_read_int(f, "reference", &href) != 0 ||
        cache_read_int(f, "maxdim", &hmax) != 0 ||
        cache_read_int(f, "used", &hused) != 0) {
        fclose(f);
        return 0;
    }
    if (hn != n || hw != out->width || hh != out->height ||
        href != reference || hmax != max_dim || hused < 0 || hused > n) {
        fclose(f);
        return 0;
    }
    hashes = (uint64_t *)calloc((size_t)n, sizeof(uint64_t));
    if (!hashes) {
        fclose(f);
        return 0;
    }
    for (i = 0; i < n; i++) {
        char tag[16];
        unsigned long long hash = 0;
        int used, isref, conf, motion, textured, inliers, ntiles;
        double tx, ty, theta, cx, cy;
        int k;
        if (!fgets(line, sizeof line, f)) goto bad;
        if (sscanf(line, "%15s %d %d %lf %lf %lf %lf %lf %d %d %d %d %llu %d",
                   tag, &used, &isref, &tx, &ty, &theta, &cx, &cy,
                   &conf, &motion, &textured, &inliers, &hash, &ntiles) != 14 ||
            strcmp(tag, "frame") != 0 || ntiles < 0 || ntiles > SL_REG_MAX_TILES ||
            !isfinite(tx) || !isfinite(ty) || !isfinite(theta) ||
            !isfinite(cx) || !isfinite(cy)) {
            goto bad;
        }
        out->frames[i].used = used ? 1 : 0;
        out->frames[i].is_reference = isref ? 1 : 0;
        out->frames[i].tx = tx;
        out->frames[i].ty = ty;
        out->frames[i].theta = theta;
        out->frames[i].cx = cx;
        out->frames[i].cy = cy;
        out->frames[i].confidence = conf;
        out->frames[i].motion_milli = motion;
        out->frames[i].textured = textured;
        out->frames[i].inliers = inliers;
        out->frames[i].ntiles = ntiles;
        hashes[i] = (uint64_t)hash;
        for (k = 0; k < ntiles; k++) {
            char ttag[16];
            int frame, x, y, w, h, moving;
            if (!fgets(line, sizeof line, f)) goto bad;
            if (sscanf(line, "%15s %d %d %d %d %d %d",
                       ttag, &frame, &x, &y, &w, &h, &moving) != 7 ||
                strcmp(ttag, "tile") != 0 || frame != i || w <= 0 || h <= 0) {
                goto bad;
            }
            out->frames[i].tiles[k].x = x;
            out->frames[i].tiles[k].y = y;
            out->frames[i].tiles[k].w = w;
            out->frames[i].tiles[k].h = h;
            out->frames[i].tiles[k].moving = moving ? 1 : 0;
        }
    }
    for (i = 0; i < n; i++) {
        if (hash_image_ex(proxies[i], exposures ? &exposures[i] : NULL) != hashes[i]) goto bad;
    }
    free(hashes);
    fclose(f);
    out->frames_used = hused;
    out->cached = 1;
    return 1;

bad:
    free(hashes);
    fclose(f);
    for (i = 0; i < n; i++) out->frames[i].ntiles = 0;
    return 0;
}

static int cache_write(const char *path, sl_preview_regs_t *regs) {
    FILE *f;
    char *part;
    int i, k;
    if (!path || !path[0]) return 0;
    part = bu_part_path(path);
    if (!part) return 0;
    f = fopen(part, "wb");
    if (!f) {
        free(part);
        return 0;
    }
    fprintf(f, SL_PREVIEW_REG_CACHE_MAGIC " %d\n", SL_PREVIEW_REG_CACHE_VERSION);
    fprintf(f, "n %d\n", regs->n);
    fprintf(f, "width %d\n", regs->width);
    fprintf(f, "height %d\n", regs->height);
    fprintf(f, "reference %d\n", regs->reference);
    fprintf(f, "maxdim %d\n", regs->max_dim);
    fprintf(f, "used %d\n", regs->frames_used);
    for (i = 0; i < regs->n; i++) {
        const sl_preview_frame_reg_t *r = &regs->frames[i];
        fprintf(f, "frame %d %d %.9f %.9f %.11f %.6f %.6f %d %d %d %d %llu %d\n",
                r->used, r->is_reference, r->tx, r->ty, r->theta, r->cx, r->cy,
                r->confidence, r->motion_milli, r->textured, r->inliers,
                (unsigned long long)regs->hashes[i], r->ntiles);
        for (k = 0; k < r->ntiles; k++) {
            const sl_reg_tile_info *t = &r->tiles[k];
            fprintf(f, "tile %d %d %d %d %d %d\n", i, t->x, t->y, t->w, t->h,
                    t->moving ? 1 : 0);
        }
    }
    if (fclose(f) != 0) {
        remove(part);
        free(part);
        return 0;
    }
    if (!bu_commit_file(part, path)) {
        remove(part);
        free(part);
        return 0;
    }
    free(part);
    return 1;
}

/* ------------------------------------------------------------------- public */

void sl_preview_regs_init(sl_preview_regs_t *regs) {
    if (regs) memset(regs, 0, sizeof *regs);
}

void sl_preview_regs_free(sl_preview_regs_t *regs) {
    if (!regs) return;
    free(regs->frames);
    free(regs->hashes);
    memset(regs, 0, sizeof *regs);
}

int sl_preview_register_ex(sl_image **proxies, int n, int reference, int max_dim,
                           const double *exposures, const char *cache_path,
                           sl_preview_regs_t *out, char *err, size_t errcap) {
    sl_reg_params prm;
    sl_reg_result res;
    sl_reg_tile_info tiles[SL_REG_MAX_TILES];
    void *arena = NULL;
    size_t arena_bytes;
    uint8_t *ref_luma = NULL, *src_luma = NULL;
    int w, h, i, k;

    if (!proxies || !out || n < 1) return prev_fail(err, errcap, "no preview proxies");
    w = proxies[0]->w;
    h = proxies[0]->h;
    if (w < 64 || h < 48) return prev_fail(err, errcap, "preview proxy is too small to register");
    for (i = 1; i < n; i++) {
        if (proxies[i]->w != w || proxies[i]->h != h)
            return prev_fail(err, errcap, "preview proxies have different dimensions");
    }
    if (reference < 0) reference = 0;
    if (reference >= n) reference = n - 1;
    if (max_dim < 64) max_dim = 64;

    memset(out, 0, sizeof *out);
    out->n = n;
    out->width = w;
    out->height = h;
    out->reference = reference;
    out->max_dim = max_dim;
    out->frames = (sl_preview_frame_reg_t *)calloc((size_t)n, sizeof(*out->frames));
    out->hashes = (uint64_t *)calloc((size_t)n, sizeof(uint64_t));
    if (!out->frames || !out->hashes) {
        sl_preview_regs_free(out);
        return prev_fail(err, errcap, "out of memory for preview registration");
    }
    for (i = 0; i < n; i++)
        out->hashes[i] = hash_image_ex(proxies[i], exposures ? &exposures[i] : NULL);

    if (cache_load(cache_path, proxies, n, reference, max_dim, exposures, out)) {
        int used = 0;
        for (i = 0; i < n; i++) if (out->frames[i].used) used++;
        out->frames_used = used;
        return 0;
    }

    sl_reg_params_default(&prm);
    prm.max_dim = max_dim;
    /* Small proxies cannot fit enough default 64 px tiles for the estimator's
     * 8-tile confidence floor; shrink the tile instead of rejecting frames. */
    while (prm.tile > 16 && (w / prm.tile) * (h / prm.tile) < 12)
        prm.tile /= 2;
    arena_bytes = sl_reg_arena_bytes(w, h, &prm, NULL, NULL);
    if (arena_bytes == 0) {
        sl_preview_regs_free(out);
        return prev_fail(err, errcap, "registration parameters are invalid for this proxy size");
    }
    arena = malloc(arena_bytes);
    ref_luma = luma_plane_ex(proxies[reference], exposures ? &exposures[reference] : NULL);
    src_luma = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!arena || !ref_luma || !src_luma) {
        free(arena);
        free(ref_luma);
        free(src_luma);
        sl_preview_regs_free(out);
        return prev_fail(err, errcap, "out of memory for preview registration");
    }

    out->frames_used = 0;
    for (i = 0; i < n; i++) {
        sl_preview_frame_reg_t *r = &out->frames[i];
        memset(r, 0, sizeof *r);
        r->cx = (double)w * 0.5;
        r->cy = (double)h * 0.5;
        if (i == reference) {
            r->used = 1;
            r->is_reference = 1;
            r->confidence = 1000;
            out->frames_used++;
            continue;
        }
        {
            uint8_t *p = luma_plane_ex(proxies[i], exposures ? &exposures[i] : NULL);
            if (!p) {
                free(arena); free(ref_luma); free(src_luma);
                sl_preview_regs_free(out);
                return prev_fail(err, errcap, "out of memory for preview registration");
            }
            memcpy(src_luma, p, (size_t)w * (size_t)h);
            free(p);
        }
        memset(&res, 0, sizeof res);
        memset(tiles, 0, sizeof tiles);
        if (sl_reg_estimate(ref_luma, w, src_luma, w, w, h, &prm,
                            arena, arena_bytes, &res, tiles, SL_REG_MAX_TILES) != 0) {
            r->used = 0;
            continue;
        }
        r->tx = (double)res.dx_milli / 1000.0;
        r->ty = (double)res.dy_milli / 1000.0;
        r->theta = (double)res.rot_microrad * 1e-6;
        r->confidence = res.confidence;
        r->motion_milli = res.motion_milli;
        r->textured = res.textured;
        r->inliers = res.inliers;
        /* HDR proxies carry moving content and clipped highlights that inflate
         * the whole-plane residual; accept a frame whose robust geometric fit
         * has enough tile support and let sl_hdr deghost the moving tiles. */
        if (!res.accepted && exposures && res.textured >= 8 && res.inliers >= 8)
            res.accepted = 1;
        r->used = res.accepted ? 1 : 0;
        if (r->used) out->frames_used++;
        for (k = 0; k < SL_REG_MAX_TILES && tiles[k].w > 0; k++) {
            if (!tiles[k].moving) continue;
            if (r->ntiles >= SL_REG_MAX_TILES) break;
            r->tiles[r->ntiles++] = tiles[k];
        }
    }
    free(arena);
    free(ref_luma);
    free(src_luma);

    if (cache_path) cache_write(cache_path, out);
    return 0;
}

int sl_preview_register(sl_image **proxies, int n, int reference, int max_dim,
                        const char *cache_path, sl_preview_regs_t *out,
                        char *err, size_t errcap) {
    return sl_preview_register_ex(proxies, n, reference, max_dim, NULL,
                                  cache_path, out, err, errcap);
}

static int row_has_motion(const sl_preview_frame_reg_t *r, int y, int w,
                          uint8_t *row_mask) {
    int k, any = 0;
    memset(row_mask, 0, (size_t)w);
    for (k = 0; k < r->ntiles; k++) {
        const sl_reg_tile_info *t = &r->tiles[k];
        int pad, y0, y1, x0, x1;
        if (!t->moving) continue;
        pad = t->w / 16;
        if (pad < SL_PREVIEW_TILE_PAD_MIN) pad = SL_PREVIEW_TILE_PAD_MIN;
        y0 = t->y - pad;
        y1 = t->y + t->h + pad;
        if (y < y0 || y >= y1) continue;
        x0 = t->x - pad;
        x1 = t->x + t->w + pad;
        if (x0 < 0) x0 = 0;
        if (x1 > w) x1 = w;
        if (x1 > x0) {
            memset(row_mask + x0, 1, (size_t)(x1 - x0));
            any = 1;
        }
    }
    return any;
}

int sl_preview_composite_registered(sl_image *dst, sl_image **proxies,
                                    const sl_preview_regs_t *regs,
                                    sl_image *mask) {
    double *sum;
    int *count;
    uint8_t *row_mask;
    int w, h, x, y, i, c;
    if (!dst || !proxies || !regs || !regs->frames || regs->n < 1) return -1;
    w = dst->w;
    h = dst->h;
    if (regs->width != w || regs->height != h) return -1;
    for (i = 0; i < regs->n; i++) {
        if (!proxies[i] || proxies[i]->w != w || proxies[i]->h != h) return -1;
    }
    if (mask && (mask->w != w || mask->h != h)) return -1;

    sum = (double *)calloc((size_t)w * 3u, sizeof(double));
    count = (int *)calloc((size_t)w, sizeof(int));
    row_mask = (uint8_t *)malloc((size_t)w);
    if (!sum || !count || !row_mask) {
        free(sum); free(count); free(row_mask);
        return -1;
    }

    for (y = 0; y < h; y++) {
        uint8_t *mout = mask ? mask->data + (size_t)y * (size_t)w * 3u : NULL;
        memset(sum, 0, (size_t)w * 3u * sizeof(double));
        memset(count, 0, (size_t)w * sizeof(int));
        if (mout) memset(mout, 0, (size_t)w * 3u);

        for (i = 0; i < regs->n; i++) {
            const sl_preview_frame_reg_t *r = &regs->frames[i];
            const sl_image *img = proxies[i];
            double co, si;
            if (!r->used) continue;
            if (r->is_reference) {
                for (x = 0; x < w; x++) {
                    const uint8_t *p = img->data + ((size_t)y * (size_t)w + (size_t)x) * 3u;
                    for (c = 0; c < 3; c++)
                        sum[x * 3 + c] += (double)sl_srgb8_to_linear(p[c]) / 65536.0;
                    count[x]++;
                }
                continue;
            }
            co = cos(r->theta);
            si = sin(r->theta);
            (void)row_has_motion(r, y, w, row_mask);
            for (x = 0; x < w; x++) {
                double dx, dy, sx, sy, rgb[3];
                if (row_mask[x]) {
                    if (mout) {
                        mout[x * 3 + 0] = 255;
                        mout[x * 3 + 1] = 255;
                        mout[x * 3 + 2] = 255;
                    }
                    continue;
                }
                dx = (double)x - r->cx;
                dy = (double)y - r->cy;
                sx = r->cx + r->tx + co * dx - si * dy;
                sy = r->cy + r->ty + si * dx + co * dy;
                if (!sample_linear(img, sx, sy, rgb)) continue;
                for (c = 0; c < 3; c++) sum[x * 3 + c] += rgb[c];
                count[x]++;
            }
        }

        for (x = 0; x < w; x++) {
            uint8_t *out = dst->data + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            if (count[x] <= 1) {
                /* Only the reference covers this pixel (motion-masked or
                 * out-of-bounds in every other frame): keep its exact bytes. */
                const uint8_t *p = proxies[regs->reference]->data +
                                   ((size_t)y * (size_t)w + (size_t)x) * 3u;
                out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
            } else {
                double inv = 1.0 / (double)count[x];
                for (c = 0; c < 3; c++) out[c] = to_srgb8(sum[x * 3 + c] * inv);
            }
        }
    }

    free(sum);
    free(count);
    free(row_mask);
    return 0;
}

/* ----------------------------------------------------- HDR proxy composite */

typedef struct {
    sl_image **proxies;
    const sl_preview_regs_t *regs;
    const int *used;
    const int *warp;
    sl_image *dst;
    sl_hdr_config_t hcfg;
} pv_hdr_ctx_t;

static double pv_rot_extent(const sl_preview_frame_reg_t *r, int w, int h) {
    double rx = r->cx > (double)w - r->cx ? r->cx : (double)w - r->cx;
    double ry = r->cy > (double)h - r->cy ? r->cy : (double)h - r->cy;
    return 2.0 * fabs(sin(r->theta * 0.5)) * sqrt(rx * rx + ry * ry);
}

static int pv_hdr_read_row(void *vctx, int frame, int y, int x0, int count,
                           uint16_t *dst) {
    pv_hdr_ctx_t *c = (pv_hdr_ctx_t *)vctx;
    int idx = c->used[frame];
    const sl_image *img = c->proxies[idx];
    const sl_preview_frame_reg_t *r = &c->regs->frames[idx];
    int x, ch;

    if (c->warp[frame]) {
        double co = cos(r->theta), si = sin(r->theta);
        for (x = 0; x < count; x++) {
            double dx = (double)(x0 + x) - r->cx;
            double dy = (double)y - r->cy;
            double sx = r->cx + r->tx + co * dx - si * dy;
            double sy = r->cy + r->ty + si * dx + co * dy;
            double rgb[3];
            if (sx < 0.0) sx = 0.0;
            if (sy < 0.0) sy = 0.0;
            if (sx > (double)(img->w - 1) - 1e-6) sx = (double)(img->w - 1) - 1e-6;
            if (sy > (double)(img->h - 1) - 1e-6) sy = (double)(img->h - 1) - 1e-6;
            if (!sample_linear(img, sx, sy, rgb)) {
                int ix = sx < 0.0 ? 0 : (sx >= img->w ? img->w - 1 : (int)sx);
                int iy = sy < 0.0 ? 0 : (sy >= img->h ? img->h - 1 : (int)sy);
                const uint8_t *p = img->data + ((size_t)iy * (size_t)img->w + (size_t)ix) * 3u;
                for (ch = 0; ch < 3; ch++)
                    rgb[ch] = (double)sl_srgb8_to_linear(p[ch]) / 65536.0;
            }
            for (ch = 0; ch < 3; ch++) {
                double v = rgb[ch] * 65535.0;
                dst[(size_t)x * 3u + (size_t)ch] = (uint16_t)(v < 0.0 ? 0 : (v > 65535.0 ? 65535 : floor(v + 0.5)));
            }
        }
        return 0;
    }

    for (x = 0; x < count; x++) {
        const uint8_t *p = img->data + ((size_t)y * (size_t)img->w + (size_t)(x0 + x)) * 3u;
        for (ch = 0; ch < 3; ch++) {
            int64_t v = ((int64_t)sl_srgb8_to_linear(p[ch]) * 65535 + 32768) >> 16;
            dst[(size_t)x * 3u + (size_t)ch] = (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v));
        }
    }
    return 0;
}

static int pv_hdr_write_rad(void *vctx, int tx, int ty, int tw, int th,
                            const double *rad) {
    pv_hdr_ctx_t *c = (pv_hdr_ctx_t *)vctx;
    int y, x, ch;
    for (y = 0; y < th; y++) {
        for (x = 0; x < tw; x++) {
            const double *p = rad + ((size_t)y * (size_t)tw + (size_t)x) * 3u;
            uint8_t *out = c->dst->data + ((size_t)(ty + y) * (size_t)c->dst->w + (size_t)(tx + x)) * 3u;
            for (ch = 0; ch < 3; ch++) {
                double lin = sl_hdr_tonemap_linear(&c->hcfg, p[ch]);
                out[ch] = to_srgb8(lin);
            }
        }
    }
    return 0;
}

int sl_preview_composite_hdr(sl_image *dst, sl_image **proxies,
                             const sl_preview_regs_t *regs,
                             const double *exposures,
                             sl_hdr_tonemap_t tonemap,
                             double tonemap_exposure_ev,
                             double tonemap_white,
                             int enable_deghost,
                             sl_image *mask,
                             sl_hdr_stats_t *stats_out) {
    pv_hdr_ctx_t ctx;
    sl_hdr_frame_t *hf = NULL;
    int *used = NULL, *warp = NULL;
    sl_hdr_source_t hsrc;
    sl_hdr_sink_t hsink;
    int w, h, i, k, nused = 0, rc = -1;

    if (!dst || !proxies || !regs || !regs->frames || !exposures || regs->n < SL_HDR_MIN_FRAMES)
        return -1;
    w = dst->w; h = dst->h;
    if (regs->width != w || regs->height != h) return -1;
    for (i = 0; i < regs->n; i++) {
        if (!proxies[i] || proxies[i]->w != w || proxies[i]->h != h) return -1;
        if (!(exposures[i] > 0.0) || !isfinite(exposures[i])) return -1;
    }
    if (mask && (mask->w != w || mask->h != h)) return -1;

    used = (int *)calloc((size_t)regs->n, sizeof(int));
    warp = (int *)calloc((size_t)regs->n, sizeof(int));
    if (!used || !warp) goto done;

    used[nused++] = regs->reference;
    for (i = 0; i < regs->n; i++)
        if (i != regs->reference && regs->frames[i].used) used[nused++] = i;
    if (nused < SL_HDR_MIN_FRAMES) goto done;

    hf = (sl_hdr_frame_t *)calloc((size_t)nused, sizeof(sl_hdr_frame_t));
    if (!hf) goto done;
    for (k = 0; k < nused; k++) {
        int idx = used[k];
        const sl_preview_frame_reg_t *r = &regs->frames[idx];
        int64_t wq = (int64_t)r->confidence * FX_ONE / 1000;
        if (wq < FX_ONE / 2) wq = FX_ONE / 2;
        if (wq > FX_ONE) wq = FX_ONE;
        sl_hdr_frame_init(&hf[k]);
        hf[k].exposure = exposures[idx];
        hf[k].black_level = 0.0;
        hf[k].white_level = 65535.0;
        hf[k].weight = (fx_t)wq;
        hf[k].accepted = 1;
        hf[k].tiles = r->ntiles > 0 ? r->tiles : NULL;
        hf[k].tile_count = r->ntiles;
        if (k > 0 && pv_rot_extent(r, w, h) > 0.02) {
            warp[k] = 1;
            hf[k].dx = 0.0;
            hf[k].dy = 0.0;
        } else {
            warp[k] = 0;
            hf[k].dx = r->tx;
            hf[k].dy = r->ty;
        }
    }

    memset(&ctx, 0, sizeof ctx);
    ctx.proxies = proxies;
    ctx.regs = regs;
    ctx.used = used;
    ctx.warp = warp;
    ctx.dst = dst;

    sl_hdr_config_init(&ctx.hcfg, w, h, nused);
    ctx.hcfg.policy = SL_HDR_POLICY_DESKTOP;
    ctx.hcfg.ref_frame = 0;
    ctx.hcfg.enable_alignment = 1;
    ctx.hcfg.enable_deghost = enable_deghost ? 1 : 0;
    ctx.hcfg.enable_motion_tiles = 1;
    ctx.hcfg.tonemap = tonemap;
    ctx.hcfg.tonemap_exposure = pow(2.0, tonemap_exposure_ev < -6.0 ? -6.0 :
                                         (tonemap_exposure_ev > 6.0 ? 6.0 : tonemap_exposure_ev));
    ctx.hcfg.tonemap_white = (tonemap_white > 0.0 && isfinite(tonemap_white)) ? tonemap_white : 4.0;
    ctx.hcfg.tonemap_gamma = 1.0;
    ctx.hcfg.output_display = 0;

    hsrc.ctx = &ctx;
    hsrc.read_raw_row = pv_hdr_read_row;
    hsink.ctx = &ctx;
    hsink.write_radiance = pv_hdr_write_rad;
    hsink.write_display = NULL;

    if (sl_hdr_process(&ctx.hcfg, hf, &hsrc, &hsink, stats_out) != SL_HDR_OK) goto done;

    /* Optional motion mask (same union of moving tiles as registered composite). */
    if (mask) {
        uint8_t *row_mask = (uint8_t *)malloc((size_t)w);
        if (row_mask) {
            int y, x;
            memset(mask->data, 0, (size_t)w * (size_t)h * 3u);
            for (y = 0; y < h; y++) {
                uint8_t *mout = mask->data + (size_t)y * (size_t)w * 3u;
                for (k = 1; k < nused; k++) {
                    if (!row_has_motion(&regs->frames[used[k]], y, w, row_mask)) continue;
                    for (x = 0; x < w; x++) {
                        if (row_mask[x]) {
                            mout[x * 3 + 0] = 255;
                            mout[x * 3 + 1] = 255;
                            mout[x * 3 + 2] = 255;
                        }
                    }
                }
            }
            free(row_mask);
        }
    }
    rc = 0;

done:
    free(hf);
    free(used);
    free(warp);
    return rc;
}
