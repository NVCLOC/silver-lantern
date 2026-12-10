/* sl_register.c — see sl_register.h.
 *
 * Pipeline
 *   1. integer power-of-two downsample to a bounded working resolution,
 *   2. 2x2 luma pyramid,
 *   3. exposure-normalised SAD, coarse exhaustive search then per-level
 *      refinement and parabolic subpixel interpolation,
 *   4. level-0 motion tiles with their own subpixel search, robust
 *      rotation+translation fit (outliers are moving-subject tiles),
 *   5. confidence from post-warp normalised residual and inlier fraction,
 *      frame acceptance from the caller's thresholds.
 *
 * All arithmetic is integer. The only storage is the caller arena.
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_register.h"
#include "../../src/fixed.h"
#include <string.h>
#ifdef SL_REG_DEBUG
#include <stdio.h>
#endif

#define SL_REG_MIN_LEVEL_DIM 80
#define SL_REG_MOTION_RESIDUAL 600
#define SL_REG_MIN_WORK_W    32
#define SL_REG_MIN_WORK_H    24
#define SL_REG_MAX_ROT      fx_from_num_den(12, 100) /* 0.12 rad ~ 6.9 deg */

typedef struct {
    int32_t rx, ry;      /* tile centre relative to the image centre, level-0 px */
    int32_t dx, dy;      /* measured displacement, level-0 Q16.16 */
    int32_t contrast;    /* tile mean absolute deviation */
    int32_t score;       /* normalised SAD, diagnostic */
    int32_t resid;       /* residual to the fitted model, level-0 Q16.16 */
    int32_t x, y, w, h;  /* tile rectangle, level-0 px */
    uint8_t valid;       /* textured enough to measure */
    uint8_t moving;      /* outlier to the fitted global model */
} tile_t;

typedef struct {
    int w0, h0, scale, levels;
    int lw[SL_REG_MAX_LEVELS], lh[SL_REG_MAX_LEVELS];
    size_t off_ref[SL_REG_MAX_LEVELS], off_src[SL_REG_MAX_LEVELS];
    size_t off_tiles, total;
} plan_t;

static int32_t iabs32(int32_t v) { return v < 0 ? -v : v; }
static int32_t max32(int32_t a, int32_t b) { return a > b ? a : b; }
static int32_t min32(int32_t a, int32_t b) { return a < b ? a : b; }
static size_t align8(size_t v) { return (v + 7u) & ~(size_t)7u; }

static void normalize_params(sl_reg_params *p) {
    if (p->max_dim != 0 && p->max_dim < 64) p->max_dim = 64;
    if (p->max_dim > 4096) p->max_dim = 4096;
    if (p->levels < 0) p->levels = 0;
    if (p->levels > SL_REG_MAX_LEVELS) p->levels = SL_REG_MAX_LEVELS;
    if (p->search < 1) p->search = 1;
    if (p->search > 32) p->search = 32;
    if (p->refine_search < 1) p->refine_search = 1;
    if (p->refine_search > 8) p->refine_search = 8;
    if (p->tile < 16) p->tile = 16;
    if (p->tile > 256) p->tile = 256;
    if (p->tile_search < 1) p->tile_search = 1;
    if (p->tile_search > 16) p->tile_search = 16;
    if (p->min_tile_contrast < 0) p->min_tile_contrast = 0;
    if (p->min_tile_contrast > 64) p->min_tile_contrast = 64;
    if (p->min_confidence < 0) p->min_confidence = 0;
    if (p->min_confidence > 1000) p->min_confidence = 1000;
    if (p->max_motion_milli < 0) p->max_motion_milli = 0;
    if (p->max_motion_milli > 1000) p->max_motion_milli = 1000;
    if (p->inlier_milli_px < 100) p->inlier_milli_px = 100;
    if (p->inlier_milli_px > 10000) p->inlier_milli_px = 10000;
}

void sl_reg_params_default(sl_reg_params *p) {
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->max_dim = 640;
    p->levels = 0;
    p->search = 8;
    p->refine_search = 2;
    p->tile = 64;
    p->tile_search = 3;
    p->min_tile_contrast = 4;
    p->min_confidence = 450;
    p->max_motion_milli = 250;
    p->inlier_milli_px = 1500;
}

static int plan_build(int w, int h, const sl_reg_params *p, plan_t *pl) {
    int maxd, scale, levels, k;
    size_t off = 0;
    if (!p || w < 64 || h < 48) return -1;
    maxd = p->max_dim > 0 ? p->max_dim : (w > h ? w : h);
    if (maxd < 64) maxd = 64;
    scale = 1;
    while (w / scale > maxd || h / scale > maxd) scale <<= 1;
    if (scale > 64) scale = 64;
    pl->scale = scale;
    pl->w0 = w / scale;
    pl->h0 = h / scale;
    if (pl->w0 < SL_REG_MIN_WORK_W || pl->h0 < SL_REG_MIN_WORK_H) return -1;
    /* Keep Q16 pixel coordinates inside int32 arithmetic. */
    if (pl->w0 > 8192 || pl->h0 > 8192) return -1;
    if (pl->w0 > maxd || pl->h0 > maxd) return -1;

    levels = 1;
    while (levels < SL_REG_MAX_LEVELS &&
           (pl->w0 >> levels) >= SL_REG_MIN_WORK_W &&
           (pl->h0 >> levels) >= SL_REG_MIN_LEVEL_DIM) {
        levels++;
    }
    if (p->levels > 0 && p->levels < levels) levels = p->levels;
    if (levels < 1) levels = 1;
    pl->levels = levels;
    for (k = 0; k < levels; k++) {
        pl->lw[k] = pl->w0 >> k;
        pl->lh[k] = pl->h0 >> k;
    }
    for (k = 0; k < levels; k++) {
        off = align8(off);
        pl->off_ref[k] = off;
        off += (size_t)pl->lw[k] * (size_t)pl->lh[k];
    }
    for (k = 0; k < levels; k++) {
        off = align8(off);
        pl->off_src[k] = off;
        off += (size_t)pl->lw[k] * (size_t)pl->lh[k];
    }
    off = align8(off);
    pl->off_tiles = off;
    off += (size_t)SL_REG_MAX_TILES * sizeof(tile_t);
    pl->total = align8(off);
    return 0;
}

size_t sl_reg_arena_bytes(int w, int h, const sl_reg_params *params,
                          int *scale_out, int *levels_out) {
    sl_reg_params prm;
    plan_t pl;
    if (!params) {
        sl_reg_params_default(&prm);
        params = &prm;
    }
    prm = *params;
    normalize_params(&prm);
    if (plan_build(w, h, &prm, &pl) != 0) return 0;
    if (scale_out) *scale_out = pl.scale;
    if (levels_out) *levels_out = pl.levels;
    return pl.total;
}

static void block_avg(const uint8_t *in, int stride, int scale,
                      uint8_t *out, int ow, int oh) {
    int x, y, sx, sy, den = scale * scale;
    for (y = 0; y < oh; y++) {
        for (x = 0; x < ow; x++) {
            int sum = 0;
            for (sy = 0; sy < scale; sy++) {
                const uint8_t *row = in + (size_t)(y * scale + sy) * stride + x * scale;
                for (sx = 0; sx < scale; sx++) sum += row[sx];
            }
            out[(size_t)y * ow + x] = (uint8_t)((sum + den / 2) / den);
        }
    }
}

static void down2(const uint8_t *in, int iw,
                  uint8_t *out, int ow, int oh) {
    int x, y;
    for (y = 0; y < oh; y++) {
        const uint8_t *r0 = in + (size_t)(2 * y) * iw;
        const uint8_t *r1 = r0 + iw;
        uint8_t *d = out + (size_t)y * ow;
        for (x = 0; x < ow; x++) {
            int x0 = 2 * x;
            d[x] = (uint8_t)((r0[x0] + r0[x0 + 1] + r1[x0] + r1[x0 + 1] + 2) >> 2);
        }
    }
}

static void plane_stats(const uint8_t *p, int w, int h, int *mean, int *mad) {
    int64_t sum = 0, ad = 0;
    int n = w * h, i, m;
    for (i = 0; i < n; i++) sum += p[i];
    m = (int)((sum + n / 2) / n);
    for (i = 0; i < n; i++) ad += iabs32((int32_t)p[i] - m);
    *mean = m;
    *mad = (int)((ad + n / 2) / n);
}

/* Exposure-normalised SAD over a rectangle. The source is mapped into the
 * reference's mean/contrast domain, so a gain+offset exposure difference does
 * not bias the match. All samples must be in bounds; callers reserve margins. */
static int64_t region_sad(const uint8_t *ref, int rs,
                          const uint8_t *src, int ss,
                          int x0, int y0, int x1, int y1,
                          int dx, int dy,
                          int mean_r, int mean_s, int gain_q8,
                          int step, int *count) {
    int64_t sad = 0;
    int x, y, n = 0;
    for (y = y0; y < y1; y += step) {
        const uint8_t *rp = ref + (size_t)y * rs;
        const uint8_t *sp = src + (size_t)(y + dy) * ss + dx;
        for (x = x0; x < x1; x += step) {
            int rn = (int)rp[x] - mean_r;
            int sn = (((int)sp[x] - mean_s) * gain_q8) >> 8;
            sad += iabs32(sn - rn);
            n++;
        }
    }
    if (count) *count = n;
    return sad;
}

static int32_t parabola(int64_t sm, int64_t s0, int64_t sp) {
    int64_t den = sm - 2 * s0 + sp;
    int64_t num = sm - sp;
    int64_t f;
    /* An exact integer match has no sub-pixel residual; the one-sided SAD
     * windows would otherwise bias the vertex by up to ~0.03 px. */
    if (s0 == 0) return 0;
    if (den <= 0) return 0;
    f = (num * FX_ONE) / (2 * den);
    if (f > FX_HALF) f = FX_HALF;
    if (f < -FX_HALF) f = -FX_HALF;
    return (int32_t)f;
}

static int64_t search_level(const uint8_t *ref, int rs,
                            const uint8_t *src, int ss,
                            int w, int h, int mean_r, int mean_s, int gain_q8,
                            int radius, int cx, int cy,
                            int *out_dx, int *out_dy, int *boundary) {
    int border = max32(iabs32(cx), iabs32(cy)) + radius + 2;
    int x0 = border, y0 = border, x1 = w - border, y1 = h - border;
    int dx, dy, bx = 0, by = 0, bd = 0;
    int64_t best = -1;
    if (x1 - x0 < 8 || y1 - y0 < 8) return -1;
    for (dy = -radius; dy <= radius; dy++) {
        for (dx = -radius; dx <= radius; dx++) {
            int64_t sad = region_sad(ref, rs, src, ss, x0, y0, x1, y1,
                                     cx + dx, cy + dy, mean_r, mean_s, gain_q8, 1, 0);
            if (best < 0 || sad < best) {
                best = sad;
                bx = cx + dx;
                by = cy + dy;
                bd = (dx == -radius || dx == radius ||
                      dy == -radius || dy == radius);
            }
        }
    }
    *out_dx = bx;
    *out_dy = by;
    if (boundary) *boundary = bd;
    return best;
}

static void subpixel_level(const uint8_t *ref, int rs,
                           const uint8_t *src, int ss,
                           int w, int h, int mean_r, int mean_s, int gain_q8,
                           int dx, int dy, int32_t *dxq, int32_t *dyq) {
    int border = max32(iabs32(dx), iabs32(dy)) + 2;
    int x0 = border, y0 = border, x1 = w - border, y1 = h - border;
    int64_t s0, sm, sp;
    if (x1 - x0 < 8 || y1 - y0 < 8) {
        *dxq = dx * FX_ONE;
        *dyq = dy * FX_ONE;
        return;
    }
    s0 = region_sad(ref, rs, src, ss, x0, y0, x1, y1, dx, dy,
                    mean_r, mean_s, gain_q8, 1, 0);
    sm = region_sad(ref, rs, src, ss, x0, y0, x1, y1, dx - 1, dy,
                    mean_r, mean_s, gain_q8, 1, 0);
    sp = region_sad(ref, rs, src, ss, x0, y0, x1, y1, dx + 1, dy,
                    mean_r, mean_s, gain_q8, 1, 0);
    *dxq = dx * FX_ONE + parabola(sm, s0, sp);
    sm = region_sad(ref, rs, src, ss, x0, y0, x1, y1, dx, dy - 1,
                    mean_r, mean_s, gain_q8, 1, 0);
    sp = region_sad(ref, rs, src, ss, x0, y0, x1, y1, dx, dy + 1,
                    mean_r, mean_s, gain_q8, 1, 0);
    *dyq = dy * FX_ONE + parabola(sm, s0, sp);
}

/* Small-angle displacement field: d = (R - I)(p - c) with the second-order
 * radial term, so the model is accurate to O(theta^3) while staying Q16.16. */
static void rot_disp(int32_t theta, int rx, int ry, int32_t *ddx, int32_t *ddy) {
    int32_t c1 = -fx_mul(fx_mul(theta, theta), FX_HALF);
    int32_t rxf = rx * FX_ONE;
    int32_t ryf = ry * FX_ONE;
    int32_t tx = fx_mul(theta, rxf);
    int32_t ty = fx_mul(theta, ryf);
    int32_t cx = fx_mul(c1, rxf);
    int32_t cy = fx_mul(c1, ryf);
    *ddx = cx - ty;
    *ddy = tx + cy;
}

static int collect_tiles(const uint8_t *ref, int rs,
                         const uint8_t *src, int ss,
                         int lw, int lh, int k,
                         int dxk, int dyk, int32_t theta,
                         int w0, int h0,
                         int tile0, int tile_search, int min_contrast,
                         int mean_r, int mean_s, int gain_q8,
                         tile_t *tiles, int max_tiles) {
    int T = tile0 >> k;
    int Rk = (tile_search + (1 << k) - 1) >> k;
    int rotmax, mx, my, availx, availy, nx, ny, ix, iy, n = 0;
    int tstep;
    int cx_img = w0 >> 1, cy_img = h0 >> 1;
    int scale_k = 1 << k;
    if (T < 16) T = 16;
    if (Rk < 1) Rk = 1;
    rotmax = (int)(((int64_t)iabs32(theta) * (w0 > h0 ? w0 : h0)) >> 16) / scale_k + 1;
    mx = iabs32(dxk) + Rk + rotmax + 2;
    my = iabs32(dyk) + Rk + rotmax + 2;
    availx = lw - 2 * mx;
    availy = lh - 2 * my;
    if (availx < T || availy < T) return 0;
    while (1) {
        nx = availx / T;
        ny = availy / T;
        if (nx < 1 || ny < 1) return 0;
        if (nx * ny <= max_tiles) break;
        T += T / 2;
        if (T < 16) T = 16;
        availx = lw - 2 * mx;
        availy = lh - 2 * my;
        if (availx < T || availy < T) return 0;
    }
    tstep = (T >= 32) ? 2 : 1;

    for (iy = 0; iy < ny; iy++) {
        int ty = my + iy * T;
        for (ix = 0; ix < nx; ix++) {
            int tx = mx + ix * T;
            tile_t *t = &tiles[n];
            int64_t mad = 0, tsum = 0;
            int ns = 0, xx, yy, tmean;
            t->x = tx * scale_k;
            t->y = ty * scale_k;
            t->w = T * scale_k;
            t->h = T * scale_k;
            t->rx = (tx + T / 2) * scale_k - cx_img;
            t->ry = (ty + T / 2) * scale_k - cy_img;
            for (yy = ty; yy < ty + T; yy += tstep)
                for (xx = tx; xx < tx + T; xx += tstep) {
                    tsum += ref[(size_t)yy * rs + xx];
                    ns++;
                }
            tmean = ns ? (int)((tsum + ns / 2) / ns) : mean_r;
            for (yy = ty; yy < ty + T; yy += tstep)
                for (xx = tx; xx < tx + T; xx += tstep)
                    mad += iabs32((int32_t)ref[(size_t)yy * rs + xx] - tmean);
            mad = ns ? (mad + ns / 2) / ns : 0;
            t->contrast = (int32_t)mad;
            t->score = 0;
            t->resid = 0;
            t->moving = 0;
            t->valid = (mad >= min_contrast);
            t->dx = 0;
            t->dy = 0;
            if (t->valid) {
                int32_t rdx, rdy;
                int32_t predx, predy;
                int px, py, ddx, ddy, bx = 0, by = 0, nb = 0, have = 0;
                int64_t best = -1;
                rot_disp(theta, t->rx, t->ry, &rdx, &rdy);
                predx = dxk * FX_ONE + (rdx >> k);
                predy = dyk * FX_ONE + (rdy >> k);
                px = fx_round(predx);
                py = fx_round(predy);
                for (ddy = -Rk; ddy <= Rk; ddy++) {
                    for (ddx = -Rk; ddx <= Rk; ddx++) {
                        int cnt;
                        int64_t sad = region_sad(ref, rs, src, ss, tx, ty,
                                                 tx + T, ty + T,
                                                 px + ddx, py + ddy,
                                                 mean_r, mean_s, gain_q8,
                                                 tstep, &cnt);
                        if (!have || sad < best) {
                            have = 1;
                            best = sad;
                            bx = px + ddx;
                            by = py + ddy;
                            nb = cnt;
                        }
                    }
                }
                if (have) {
                    int64_t s0, sm, sp;
                    int32_t fx, fy;
                    s0 = region_sad(ref, rs, src, ss, tx, ty, tx + T, ty + T,
                                    bx, by, mean_r, mean_s, gain_q8, tstep, 0);
                    sm = region_sad(ref, rs, src, ss, tx, ty, tx + T, ty + T,
                                    bx - 1, by, mean_r, mean_s, gain_q8, tstep, 0);
                    sp = region_sad(ref, rs, src, ss, tx, ty, tx + T, ty + T,
                                    bx + 1, by, mean_r, mean_s, gain_q8, tstep, 0);
                    fx = parabola(sm, s0, sp);
                    sm = region_sad(ref, rs, src, ss, tx, ty, tx + T, ty + T,
                                    bx, by - 1, mean_r, mean_s, gain_q8, tstep, 0);
                    sp = region_sad(ref, rs, src, ss, tx, ty, tx + T, ty + T,
                                    bx, by + 1, mean_r, mean_s, gain_q8, tstep, 0);
                    fy = parabola(sm, s0, sp);
                    t->dx = (int32_t)((int64_t)(bx * FX_ONE + fx) * scale_k);
                    t->dy = (int32_t)((int64_t)(by * FX_ONE + fy) * scale_k);
                    t->score = (int32_t)((best * 1000) /
                                         ((int64_t)nb * (mad + 1)));
#ifdef SL_REG_DEBUG
                    if ((k == 3 || k == 2) && n < 8)
                        printf("      k%d tile %d rx=%d ry=%d mad=%lld -> bx=%d by=%d dx=%.3f dy=%.3f score=%d\n",
                               k, n, t->rx, t->ry, (long long)mad, bx, by,
                               t->dx / 65536.0, t->dy / 65536.0, t->score);
#endif
                }
            }
            n++;
        }
    }
    return n;
}

static int32_t fit_rotation(tile_t *tiles, int n,
                            int32_t tx0, int32_t ty0,
                            int32_t theta_prev, int32_t tol0,
                            int32_t maxrot, int *out_inliers) {
    int32_t theta = theta_prev;
    int32_t crx = 0, cry = 0;
    int i, iter, cnt = 0;
    int64_t sx = 0, sy = 0, sw = 0;

    /* Centre the lever arms on the tile centroid so a constant measurement
     * bias cannot masquerade as rotation when the grid is not exactly
     * symmetric about the image centre. */
    for (i = 0; i < n; i++) {
        tile_t *t = &tiles[i];
        if (!t->valid) continue;
        sx += (int64_t)t->contrast * t->rx;
        sy += (int64_t)t->contrast * t->ry;
        sw += t->contrast;
    }
    if (sw > 0) {
        crx = (int32_t)(sx / sw);
        cry = (int32_t)(sy / sw);
    }

    for (iter = 0; iter < 3; iter++) {
        int64_t num = 0, den = 0;
        cnt = 0;
        for (i = 0; i < n; i++) {
            tile_t *t = &tiles[i];
            int32_t rdx, rdy, ex, ey, res, rx, ry;
            if (!t->valid) continue;
            rot_disp(theta, t->rx, t->ry, &rdx, &rdy);
            ex = t->dx - tx0 - rdx;
            ey = t->dy - ty0 - rdy;
            res = max32(iabs32(ex), iabs32(ey));
            if (res > tol0) continue;
            rx = t->rx - crx;
            ry = t->ry - cry;
            num += (int64_t)t->contrast * ((int64_t)rx * ey - (int64_t)ry * ex);
            den += (int64_t)t->contrast * ((int64_t)rx * rx + (int64_t)ry * ry);
            cnt++;
        }
        if (cnt < 8 || den <= 0) break;
        theta += (int32_t)(num / den);
#ifdef SL_REG_DEBUG
        printf("        fit iter=%d cnt=%d num=%lld den=%lld theta=%.5f\n",
               iter, cnt, (long long)num, (long long)den, theta / 65536.0);
#endif
        if (theta > maxrot) theta = maxrot;
        if (theta < -maxrot) theta = -maxrot;
    }
    cnt = 0;
    for (i = 0; i < n; i++) {
        tile_t *t = &tiles[i];
        int32_t rdx, rdy, ex, ey, res;
        if (!t->valid) {
            t->moving = 0;
            t->resid = 0;
            continue;
        }
        rot_disp(theta, t->rx, t->ry, &rdx, &rdy);
        ex = t->dx - tx0 - rdx;
        ey = t->dy - ty0 - rdy;
        res = max32(iabs32(ex), iabs32(ey));
        t->resid = res;
        t->moving = (res > tol0);
        if (!t->moving) cnt++;
    }
    *out_inliers = cnt;
    return theta;
}

static int bilinear_norm(const uint8_t *p, int w, int h,
                         int32_t xq, int32_t yq,
                         int mean_s, int gain_q8, int mean_r) {
    int ix = xq >> 16, iy = yq >> 16;
    int fx = (xq >> 8) & 255, fy = (yq >> 8) & 255;
    int a, b, c, d, top, bot, v;
    if (ix < 0 || iy < 0 || ix + 1 >= w || iy + 1 >= h) return -1;
    a = p[(size_t)iy * w + ix];
    b = p[(size_t)iy * w + ix + 1];
    c = p[(size_t)(iy + 1) * w + ix];
    d = p[(size_t)(iy + 1) * w + ix + 1];
    top = a * (256 - fx) + b * fx;
    bot = c * (256 - fx) + d * fx;
    v = (top * (256 - fy) + bot * fy) >> 16;
    v = (((v - mean_s) * gain_q8) >> 8) + mean_r;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return v;
}

static void eval_residual(const uint8_t *ref, const uint8_t *src,                          int w, int h,
                          int32_t tx, int32_t ty, int32_t theta,
                          int mean_r, int mean_s, int gain_q8, int mad_r,
                          int *out_mae, int *out_ratio) {
    int cx = w >> 1, cy = h >> 1;
    int maxr = w > h ? w : h;
    int maxd = ((iabs32(tx) + iabs32(ty)) >> 16) +
               (int)(((int64_t)iabs32(theta) * maxr) >> 16) + 4;
    int minwh = w < h ? w : h;
    int margin = maxd + 2;
    int step = ((int64_t)w * h > 250000) ? 2 : 1;
    int64_t sum = 0;
    int n = 0, x, y;
    if (margin * 2 >= minwh - 8) margin = (minwh - 8) / 2;
    if (margin < 1) margin = 1;
    for (y = margin; y < h - margin; y += step) {
        int ry = y - cy;
        for (x = margin; x < w - margin; x += step) {
            int rx = x - cx;
            int32_t ddx, ddy;
            int v;
            rot_disp(theta, rx, ry, &ddx, &ddy);
            v = bilinear_norm(src, w, h,
                              x * FX_ONE + tx + ddx,
                              y * FX_ONE + ty + ddy,
                              mean_s, gain_q8, mean_r);
            if (v < 0) continue;
            sum += iabs32(v - (int)ref[(size_t)y * w + x]);
            n++;
        }
    }
    if (n < 16) {
        *out_mae = -1;
        *out_ratio = 1000;
        return;
    }
    *out_mae = (int)((sum + n / 2) / n);
    *out_ratio = (int)((sum * 1000) / ((int64_t)n * (mad_r + 1)));
}

static int tile_has_local_motion(const uint8_t *ref, const uint8_t *src,
                                 int w, int h,
                                 int32_t tx, int32_t ty, int32_t theta,
                                 int mean_r, int mean_s, int gain_q8,
                                 const tile_t *t) {
    int cx = w >> 1, cy = h >> 1;
    int64_t sum = 0;
    int n = 0, x, y;
    for (y = t->y; y < t->y + t->h; y += 2) {
        int ry = y - cy;
        for (x = t->x; x < t->x + t->w; x += 2) {
            int rx = x - cx;
            int32_t ddx, ddy;
            int v;
            rot_disp(theta, rx, ry, &ddx, &ddy);
            v = bilinear_norm(src, w, h,
                              x * FX_ONE + tx + ddx,
                              y * FX_ONE + ty + ddy,
                              mean_s, gain_q8, mean_r);
            if (v < 0) continue;
            sum += iabs32(v - (int)ref[(size_t)y * w + x]);
            n++;
        }
    }
    if (n < 16) return 0;
    return ((sum * 1000) / ((int64_t)n * (t->contrast + 1))) >
           SL_REG_MOTION_RESIDUAL;
}

int sl_reg_estimate(const uint8_t *ref, int ref_stride,
                    const uint8_t *src, int src_stride,
                    int w, int h,
                    const sl_reg_params *params,
                    void *arena, size_t arena_bytes,
                    sl_reg_result *out,
                    sl_reg_tile_info *tiles, int tile_capacity) {
    sl_reg_params def, prm;
    plan_t pl;
    uint8_t *base = (uint8_t *)arena;
    const uint8_t *refp[SL_REG_MAX_LEVELS], *srcp[SL_REG_MAX_LEVELS];
    int mean_r[SL_REG_MAX_LEVELS] = {0}, mean_s[SL_REG_MAX_LEVELS] = {0};
    int mad_r[SL_REG_MAX_LEVELS] = {0}, mad_s[SL_REG_MAX_LEVELS] = {0};
    int gain_q8[SL_REG_MAX_LEVELS] = {0};
    tile_t *tile_buf;
    int k, dxk = 0, dyk = 0, ntiles = 0, textured = 0, inliers = 0;
    int32_t dxq = 0, dyq = 0, theta = 0, dx0q = 0, dy0q = 0;
    int32_t tol0 = 0;
    int mae = -1, ratio = 1000, confidence = 0, motion = 0, accepted = 0;

    if (!ref || !src || !out || !arena) return -1;
    if (w <= 0 || h <= 0 || ref_stride < w || src_stride < w) return -1;
    if (!params) {
        sl_reg_params_default(&def);
        params = &def;
    }
    prm = *params;
    normalize_params(&prm);
    if (plan_build(w, h, &prm, &pl) != 0) return -1;
    if (arena_bytes < pl.total) return -1;

    memset(out, 0, sizeof *out);
    out->scale = pl.scale;
    out->levels = pl.levels;

    for (k = 0; k < pl.levels; k++) {
        refp[k] = base + pl.off_ref[k];
        srcp[k] = base + pl.off_src[k];
    }
    tile_buf = (tile_t *)(base + pl.off_tiles);

    if (pl.scale == 1) {
        for (k = 0; k < pl.h0; k++) {
            memcpy(base + pl.off_ref[0] + (size_t)k * pl.w0,
                   ref + (size_t)k * ref_stride, (size_t)pl.w0);
            memcpy(base + pl.off_src[0] + (size_t)k * pl.w0,
                   src + (size_t)k * src_stride, (size_t)pl.w0);
        }
    } else {
        block_avg(ref, ref_stride, pl.scale, base + pl.off_ref[0], pl.w0, pl.h0);
        block_avg(src, src_stride, pl.scale, base + pl.off_src[0], pl.w0, pl.h0);
    }
    for (k = 1; k < pl.levels; k++) {
        down2(refp[k - 1], pl.lw[k - 1],
              base + pl.off_ref[k], pl.lw[k], pl.lh[k]);
        down2(srcp[k - 1], pl.lw[k - 1],
              base + pl.off_src[k], pl.lw[k], pl.lh[k]);
    }
    for (k = 0; k < pl.levels; k++) {
        plane_stats(refp[k], pl.lw[k], pl.lh[k], &mean_r[k], &mad_r[k]);
        plane_stats(srcp[k], pl.lw[k], pl.lh[k], &mean_s[k], &mad_s[k]);
        gain_q8[k] = mad_s[k] > 0 ? (mad_r[k] * 256) / mad_s[k] : 256;
        if (gain_q8[k] < 64) gain_q8[k] = 64;
        if (gain_q8[k] > 1024) gain_q8[k] = 1024;
    }

    /* A flat frame carries no alignment information; reject before searching. */
    if (mad_r[0] < 2 || mad_s[0] < 2) {
        out->confidence = 0;
        out->accepted = 0;
        return 0;
    }

    for (k = pl.levels - 1; k >= 0; k--) {
        int radius, maxr, bd = 0;
        int64_t best;

        /* search_level needs border = |offset| + radius + 2 and >= 8 px inside */
        maxr = (min32(pl.lw[k], pl.lh[k]) - 8) / 2 - 2;
        if (maxr < 1) maxr = 1;
        if (k == pl.levels - 1) {
            radius = prm.search;
            if (radius > maxr) radius = maxr;
            for (;;) {
                best = search_level(refp[k], pl.lw[k], srcp[k], pl.lw[k],
                                    pl.lw[k], pl.lh[k], mean_r[k], mean_s[k],
                                    gain_q8[k], radius, 0, 0,
                                    &dxk, &dyk, &bd);
                if (best < 0) return -1;
                if (bd && radius < maxr && radius < 16) {
                    radius <<= 1;
                    if (radius > maxr) radius = maxr;
                    continue;
                }
                break;
            }
        } else {
            int px = fx_round(dxq * 2), py = fx_round(dyq * 2);
            maxr -= max32(iabs32(px), iabs32(py));
            if (maxr < 1) maxr = 1;
            radius = prm.refine_search;
            if (radius > maxr) radius = maxr;
            best = search_level(refp[k], pl.lw[k], srcp[k], pl.lw[k],
                                pl.lw[k], pl.lh[k], mean_r[k], mean_s[k],
                                gain_q8[k], radius, px, py,
                                &dxk, &dyk, &bd);
            if (best < 0) return -1;
            while (bd && radius < maxr && radius < 16) {
                radius <<= 1;
                if (radius > maxr) radius = maxr;
                best = search_level(refp[k], pl.lw[k], srcp[k], pl.lw[k],
                                    pl.lw[k], pl.lh[k], mean_r[k], mean_s[k],
                                    gain_q8[k], radius, px, py,
                                    &dxk, &dyk, &bd);
                if (best < 0) return -1;
            }
        }
        subpixel_level(refp[k], pl.lw[k], srcp[k], pl.lw[k],
                       pl.lw[k], pl.lh[k], mean_r[k], mean_s[k], gain_q8[k],
                       dxk, dyk, &dxq, &dyq);

        ntiles = collect_tiles(refp[k], pl.lw[k], srcp[k], pl.lw[k],
                               pl.lw[k], pl.lh[k], k, dxk, dyk, theta,
                               pl.w0, pl.h0, prm.tile, prm.tile_search,
                               prm.min_tile_contrast,
                               mean_r[k], mean_s[k], gain_q8[k],
                               tile_buf, SL_REG_MAX_TILES);
        {
            int32_t tx0 = (int32_t)((int64_t)dxq * (1 << k));
            int32_t ty0 = (int32_t)((int64_t)dyq * (1 << k));
            tol0 = (int32_t)(((int64_t)prm.inlier_milli_px *
                              (1 << k) * FX_ONE) / 1000);
            if (k == 0) {
                tx0 = dxq;
                ty0 = dyq;
            }
            if (ntiles > 0) {
                theta = fit_rotation(tile_buf, ntiles, tx0, ty0,
                                     theta, tol0, SL_REG_MAX_ROT, &inliers);
            } else if (k == 0) {
                inliers = 0;
            }
        }
        if (k == 0) {
            dx0q = dxq;
            dy0q = dyq;
            textured = 0;
            inliers = 0;
            for (int i = 0; i < ntiles; i++) {
                tile_t *t = &tile_buf[i];
                if (!t->valid) continue;
                textured++;
                if (tile_has_local_motion(refp[0], srcp[0], pl.w0, pl.h0,
                                          dx0q, dy0q, theta,
                                          mean_r[0], mean_s[0], gain_q8[0], t))
                    t->moving = 1;
                if (!t->moving) inliers++;
            }
        }
#ifdef SL_REG_DEBUG
        printf("  [k=%d %dx%d] dxk=%d dyk=%d dxq=%.3f dyq=%.3f tiles=%d tex=%d inl=%d theta=%.5f\n",
               k, pl.lw[k], pl.lh[k], dxk, dyk,
               dxq / 65536.0, dyq / 65536.0, ntiles, textured, inliers,
               theta / 65536.0);
#endif
    }

    eval_residual(refp[0], srcp[0], pl.w0, pl.h0, dx0q, dy0q, theta,
                  mean_r[0], mean_s[0], gain_q8[0], mad_r[0], &mae, &ratio);
    if (ratio < 0) ratio = 0;
    if (ratio > 1000) ratio = 1000;
    if (textured > 0) motion = ((textured - inliers) * 1000) / textured;
    if (motion < 0) motion = 0;
    if (motion > 1000) motion = 1000;

    if (textured >= 8 && mad_r[0] >= 3 && mae >= 0) {
        int score = 1000 - ratio;
        confidence = (int)(((int64_t)score * inliers) / textured);
        if (confidence < 0) confidence = 0;
        if (confidence > 1000) confidence = 1000;
    }
    accepted = (confidence >= prm.min_confidence &&
                motion <= prm.max_motion_milli &&
                textured >= 8 && mad_r[0] >= 3);

    out->dx_milli = (int32_t)(((int64_t)dx0q * pl.scale * 1000) >> 16);
    out->dy_milli = (int32_t)(((int64_t)dy0q * pl.scale * 1000) >> 16);
    out->rot_microrad = (int32_t)(((int64_t)theta * 1000000) >> 16);
    out->confidence = confidence;
    out->motion_milli = motion;
    out->residual_milli = ratio;
    out->mean_abs_error = mae;
    out->inliers = inliers;
    out->textured = textured;
    out->accepted = accepted;

    if (tiles && tile_capacity > 0) {
        int i, n = min32(ntiles, tile_capacity);
        for (i = 0; i < n; i++) {
            tile_t *t = &tile_buf[i];
            sl_reg_tile_info *o = &tiles[i];
            o->x = t->x * pl.scale;
            o->y = t->y * pl.scale;
            o->w = t->w * pl.scale;
            o->h = t->h * pl.scale;
            o->dx_milli = (int32_t)(((int64_t)t->dx * pl.scale * 1000) >> 16);
            o->dy_milli = (int32_t)(((int64_t)t->dy * pl.scale * 1000) >> 16);
            o->residual_milli = (int32_t)(((int64_t)t->resid * pl.scale * 1000) >> 16);
            o->contrast = t->contrast;
            o->valid = t->valid;
            o->moving = t->moving;
        }
    }
    return 0;
}
