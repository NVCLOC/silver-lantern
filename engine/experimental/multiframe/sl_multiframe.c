/* sl_multiframe.c — see sl_multiframe.h. GPLv2. Part of Silver Lantern. */
#include "sl_multiframe.h"

#include <stdlib.h>
#include <string.h>

#define MF_DEFAULT_TILE    16
#define MF_MAX_TILE        256
#define MF_SEED_FRAMES     5
#define MF_BYTES_PER_PIXEL 112u

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static fx_t fx_abs(fx_t v) { return v < 0 ? -v : v; }

void sl_mf_config_init(sl_mf_config_t *cfg, int w, int h, int n)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->width = w;
    cfg->height = h;
    cfg->frames = n;
    cfg->tile_height = 0;
    cfg->ram_budget = 0;
    cfg->policy = SL_MF_POLICY_DESKTOP;
    cfg->mode = SL_MF_MODE_ROBUST;
    cfg->noise_sigma = fx_from_num_den(1, 128);
    cfg->motion_k = fx_from_int(3);
    cfg->reject_k = fx_from_int(6);
    cfg->hot_threshold = fx_from_num_den(15, 100);
    cfg->highlight_start = fx_from_num_den(85, 100);
    cfg->highlight_full = FX_ONE;
}

void sl_mf_frame_init(sl_mf_frame_t *frame)
{
    if (!frame) return;
    frame->dx = 0;
    frame->dy = 0;
    frame->gain = FX_ONE;
    frame->weight = FX_ONE;
}

int sl_mf_max_frames(sl_mf_policy_t policy)
{
    switch (policy) {
    case SL_MF_POLICY_CAMERA:  return SL_MF_CAMERA_MAX_FRAMES;
    case SL_MF_POLICY_DESKTOP: return SL_MF_MAX_FRAMES;
    default:                   return 0;
    }
}

int sl_mf_tile_height_for_ram(int width, size_t ram_budget)
{
    size_t per_row, fixed, th;
    if (width <= 0) return 1;
    if (ram_budget == 0) return MF_DEFAULT_TILE;

    per_row = (size_t)MF_BYTES_PER_PIXEL * (size_t)width;
    fixed = 4096u + 64u * (size_t)(width + 2);
    if (ram_budget <= fixed + per_row) return 1;
    th = (ram_budget - fixed) / per_row;
    if (th < 1) th = 1;
    if (th > MF_MAX_TILE) th = MF_MAX_TILE;
    while (th > 1 && sl_mf_working_set_bytes(width, (int)th) > ram_budget) th--;
    return (int)th;
}

size_t sl_mf_working_set_bytes(int width, int tile_height)
{
    size_t npix, blockpix;
    if (width <= 0 || tile_height <= 0) return 0;
    npix = (size_t)width * (size_t)tile_height;
    blockpix = (size_t)(width + 2) * (size_t)(tile_height + 3);
    /* five seed tiles + median + robust sum + weight sum + max, plus the source
     * block, the three-row hot-pixel window and the output row. */
    return 108u * npix + 12u * blockpix + 64u * (size_t)(width + 2) + 4096u;
}

/* ---- geometry ---------------------------------------------------------- */

/* Source columns needed for output x in [0,width-1] with sample at x + dx.
 * One column of margin each side feeds the hot-pixel median; the bilinear tap
 * past the image edge is clamped by the sampler. */
static void x_bounds(fx_t dx, int width, int *bx0, int *bw)
{
    fx_t maxs = fx_from_int(width - 1);
    fx_t s0 = dx;
    fx_t s1 = maxs + dx;
    int i0, i1;
    if (s0 < 0) s0 = 0; else if (s0 > maxs) s0 = maxs;
    if (s1 < 0) s1 = 0; else if (s1 > maxs) s1 = maxs;
    i0 = fx_to_int(s0) - 1;
    i1 = fx_to_int(s1) + 2;
    if (i0 < 0) i0 = 0;
    if (i1 > width - 1) i1 = width - 1;
    if (i1 < i0) i1 = i0;
    *bx0 = i0;
    *bw = i1 - i0 + 1;
}

static void y_bounds(fx_t dy, int height, int y0, int rows, int *by0, int *bh)
{
    fx_t maxs = fx_from_int(height - 1);
    fx_t s0 = fx_from_int(y0) + dy;
    fx_t s1 = fx_from_int(y0 + rows - 1) + dy;
    int i0, i1;
    if (s0 < 0) s0 = 0; else if (s0 > maxs) s0 = maxs;
    if (s1 < 0) s1 = 0; else if (s1 > maxs) s1 = maxs;
    i0 = fx_to_int(s0) - 1;
    i1 = fx_to_int(s1) + 2;
    if (i0 < 0) i0 = 0;
    if (i1 > height - 1) i1 = height - 1;
    if (i1 < i0) i1 = i0;
    *by0 = i0;
    *bh = i1 - i0 + 1;
}

/* ---- hot-pixel rejection ----------------------------------------------- */

static fx_t median5(fx_t a, fx_t b, fx_t c, fx_t d, fx_t e)
{
    fx_t v[5];
    int i, j;
    v[0] = a; v[1] = b; v[2] = c; v[3] = d; v[4] = e;
    for (i = 0; i < 5; i++) {
        for (j = i + 1; j < 5; j++) {
            if (v[j] < v[i]) {
                fx_t t = v[i]; v[i] = v[j]; v[j] = t;
            }
        }
    }
    return v[2];
}

/* Replace isolated spikes with the 4-neighbour median. The window holds
 * originals, so a repaired pixel cannot cascade into its neighbour's test. */
static void hot_repair(fx_t *block, int bw, int bh, fx_t *win, fx_t thresh)
{
    int y, x, c, r;
    for (y = 0; y < bh; y++) {
        int sy[3];
        sy[0] = y > 0 ? y - 1 : 0;
        sy[1] = y;
        sy[2] = y + 1 < bh ? y + 1 : y;
        for (r = 0; r < 3; r++) {
            memcpy(win + (size_t)r * (size_t)bw * 3,
                   block + (size_t)sy[r] * (size_t)bw * 3,
                   (size_t)bw * 3 * sizeof(fx_t));
        }
        for (x = 0; x < bw; x++) {
            int xl = x > 0 ? x - 1 : x;
            int xr = x + 1 < bw ? x + 1 : x;
            for (c = 0; c < 3; c++) {
                fx_t v  = win[((size_t)bw + (size_t)x) * 3 + (size_t)c];
                fx_t up = win[(size_t)x * 3 + (size_t)c];
                fx_t dn = win[((size_t)2 * (size_t)bw + (size_t)x) * 3 + (size_t)c];
                fx_t lf = win[((size_t)bw + (size_t)xl) * 3 + (size_t)c];
                fx_t rt = win[((size_t)bw + (size_t)xr) * 3 + (size_t)c];
                fx_t m = median5(v, up, dn, lf, rt);
                if (fx_abs(v - m) > thresh)
                    block[((size_t)y * (size_t)bw + (size_t)x) * 3 + (size_t)c] = m;
            }
        }
    }
}

/* ---- source tile fetch ------------------------------------------------- */

static int fetch_block(const sl_mf_config_t *cfg,
                       const sl_mf_source_t *src,
                       const sl_mf_frame_t *fr, int frame,
                       int bx0, int bw, int y0, int rows,
                       fx_t *block, int *by0, int *bh, fx_t *win)
{
    int r;
    y_bounds(fr->dy, cfg->height, y0, rows, by0, bh);
    for (r = 0; r < *bh; r++) {
        if (src->read_row(src->ctx, frame, *by0 + r, bx0, bw,
                          block + (size_t)r * (size_t)bw * 3) != 0)
            return SL_MF_ERR_IO;
    }
    if (cfg->mode == SL_MF_MODE_ROBUST)
        hot_repair(block, bw, *bh, win, cfg->hot_threshold);
    return SL_MF_OK;
}

/* ---- bilinear aligned sample ------------------------------------------- */

static fx_t lerp(fx_t a, fx_t b, fx_t t)
{
    return a + fx_mul(b - a, t);
}

static void sample_block(const fx_t *block, int bw, int bx0, int by0,
                         int x, int y, const sl_mf_frame_t *fr,
                         int width, int height, fx_t out[3])
{
    fx_t sx = fx_from_int(x) + fr->dx;
    fx_t sy = fx_from_int(y) + fr->dy;
    fx_t maxx = fx_from_int(width - 1);
    fx_t maxy = fx_from_int(height - 1);
    fx_t fx, fy;
    int ix, iy, ix2, iy2, bx, by, c;

    if (sx < 0) sx = 0; else if (sx > maxx) sx = maxx;
    if (sy < 0) sy = 0; else if (sy > maxy) sy = maxy;

    ix = fx_to_int(sx);
    iy = fx_to_int(sy);
    fx = sx - fx_from_int(ix);
    fy = sy - fx_from_int(iy);
    ix2 = ix + 1 < width ? ix + 1 : ix;
    iy2 = iy + 1 < height ? iy + 1 : iy;
    bx = ix - bx0;
    by = iy - by0;

    for (c = 0; c < 3; c++) {
        fx_t p00 = block[((size_t)by * (size_t)bw + (size_t)bx) * 3 + (size_t)c];
        fx_t p01 = block[((size_t)by * (size_t)bw + (size_t)(ix2 - bx0)) * 3 + (size_t)c];
        fx_t p10 = block[((size_t)(iy2 - by0) * (size_t)bw + (size_t)bx) * 3 + (size_t)c];
        fx_t p11 = block[((size_t)(iy2 - by0) * (size_t)bw + (size_t)(ix2 - bx0)) * 3 + (size_t)c];
        out[c] = lerp(lerp(p00, p01, fx), lerp(p10, p11, fx), fy);
    }
}

static void sample_scaled(const fx_t *block, int bw, int bx0, int by0,
                          int x, int y, const sl_mf_frame_t *fr,
                          int width, int height, fx_t out[3])
{
    int c;
    sample_block(block, bw, bx0, by0, x, y, fr, width, height, out);
    if (fr->gain != FX_ONE) {
        for (c = 0; c < 3; c++) out[c] = fx_clamp01(fx_mul(out[c], fr->gain));
    }
}

/* ---- robust weight ----------------------------------------------------- */

/* Cauchy weight on the deviation from the seed median, scaled by the expected
 * noise. Deviations beyond reject_k sigma contribute nothing. */
static fx_t robust_weight(fx_t sample, fx_t ref, const sl_mf_config_t *cfg)
{
    fx_t d = sample > ref ? sample - ref : ref - sample;
    fx_t scale = fx_mul(cfg->noise_sigma, cfg->motion_k);
    fx_t r, r2;

    if (scale <= 0) return d == 0 ? FX_ONE : 0;
    if (d >= fx_mul(scale, cfg->reject_k)) return 0;
    r = fx_div(d, scale);
    r2 = fx_mul(r, r);
    return fx_div(FX_ONE, FX_ONE + r2);
}

static void accum_sample(const sl_mf_config_t *cfg, fx_t sample, fx_t ref,
                         fx_t base, fx_t *rsum, fx_t *rwsum, fx_t *maxv,
                         size_t idx)
{
    fx_t w = fx_mul(base, robust_weight(sample, ref, cfg));
    if (w > 0) {
        rsum[idx] += fx_mul(sample, w);
        rwsum[idx] += w;
        if (sample > maxv[idx]) maxv[idx] = sample;
    }
}

/* ---- median seed ------------------------------------------------------- */

static int seed_index(int k, int kc, int n)
{
    if (kc <= 1) return 0;
    return (int)(((int64_t)k * (int64_t)(n - 1)) / (int64_t)(kc - 1));
}

static fx_t median_of(const fx_t *v, int n)
{
    fx_t a[MF_SEED_FRAMES];
    int i, j;
    for (i = 0; i < n; i++) a[i] = v[i];
    for (i = 0; i < n; i++) {
        for (j = i + 1; j < n; j++) {
            if (a[j] < a[i]) { fx_t t = a[i]; a[i] = a[j]; a[j] = t; }
        }
    }
    if (n <= 0) return 0;
    if (n == 1) return a[0];
    if (n & 1) return a[n / 2];
    return a[n / 2 - 1] + (a[n / 2] - a[n / 2 - 1]) / 2;
}

/* ---- finalize ---------------------------------------------------------- */

static fx_t highlight_ramp(fx_t v, const sl_mf_config_t *cfg)
{
    fx_t span;
    if (v < cfg->highlight_start) return 0;
    if (cfg->highlight_full <= cfg->highlight_start) return FX_ONE;
    span = cfg->highlight_full - cfg->highlight_start;
    {
        fx_t t = fx_div(v - cfg->highlight_start, span);
        return t > FX_ONE ? FX_ONE : t;
    }
}

static void finalize_row(const sl_mf_config_t *cfg, int yy,
                         const fx_t *avg, const fx_t *median,
                         const fx_t *rsum, const fx_t *rwsum,
                         const fx_t *maxv, fx_t *row)
{
    int x, c;
    for (x = 0; x < cfg->width; x++) {
        size_t p = (size_t)yy * (size_t)cfg->width + (size_t)x;
        for (c = 0; c < 3; c++) {
            size_t idx = p * 3 + (size_t)c;
            fx_t v;
            if (cfg->mode == SL_MF_MODE_AVERAGE) {
                v = avg[idx];
            } else {
                fx_t m = rwsum[idx] > 0 ? fx_div(rsum[idx], rwsum[idx]) : median[idx];
                fx_t mx = maxv[idx];
                fx_t t = highlight_ramp(mx, cfg);
                v = m + fx_mul(mx - m, t);
            }
            row[(size_t)x * 3 + (size_t)c] = fx_clamp01(v);
        }
    }
}

/* ---- one tile ---------------------------------------------------------- */

static int process_tile_avg(const sl_mf_config_t *cfg,
                            const sl_mf_frame_t *frames,
                            const sl_mf_source_t *src,
                            const sl_mf_sink_t *sink,
                            int y0, int rows,
                            const int *bxs, const int *bws,
                            fx_t *block, fx_t *win, fx_t *row)
{
    size_t npix = (size_t)cfg->width * (size_t)rows;
    fx_t *sum = NULL, *wsum = NULL, *mean = NULL;
    int rc = SL_MF_ERR_MEMORY, f, yy, x, c;

    sum = (fx_t *)calloc(npix * 3, sizeof(fx_t));
    wsum = (fx_t *)calloc(npix, sizeof(fx_t));
    mean = (fx_t *)calloc(npix * 3, sizeof(fx_t));
    if (!sum || !wsum || !mean) goto done;

    for (f = 0; f < cfg->frames; f++) {
        int by0 = 0, bh = 0;
        rc = fetch_block(cfg, src, &frames[f], f, bxs[f], bws[f], y0, rows,
                         block, &by0, &bh, win);
        if (rc != SL_MF_OK) goto done;
        for (yy = 0; yy < rows; yy++) {
            int gy = y0 + yy;
            for (x = 0; x < cfg->width; x++) {
                fx_t s[3];
                size_t p = (size_t)yy * (size_t)cfg->width + (size_t)x;
                sample_scaled(block, bws[f], bxs[f], by0, x, gy, &frames[f],
                              cfg->width, cfg->height, s);
                for (c = 0; c < 3; c++)
                    sum[p * 3 + (size_t)c] += s[c];
                wsum[p] += FX_ONE;
            }
        }
    }
    {
        size_t i;
        for (i = 0; i < npix * 3; i++)
            mean[i] = wsum[i / 3] > 0 ? fx_div(sum[i], wsum[i / 3]) : 0;
    }
    for (yy = 0; yy < rows; yy++) {
        finalize_row(cfg, yy, mean, NULL, NULL, NULL, NULL, row);
        if (sink->write_row(sink->ctx, y0 + yy, 0, cfg->width, row) != 0) {
            rc = SL_MF_ERR_IO;
            goto done;
        }
    }
    rc = SL_MF_OK;

done:
    free(sum);
    free(wsum);
    free(mean);
    return rc;
}

static int process_tile_robust(const sl_mf_config_t *cfg,
                               const sl_mf_frame_t *frames,
                               const sl_mf_source_t *src,
                               const sl_mf_sink_t *sink,
                               int y0, int rows,
                               const int *bxs, const int *bws,
                               fx_t *block, fx_t *win, fx_t *row)
{
    size_t npix = (size_t)cfg->width * (size_t)rows;
    fx_t *seed[MF_SEED_FRAMES];
    fx_t *median = NULL, *rsum = NULL, *rwsum = NULL, *maxv = NULL;
    int seed_idx[MF_SEED_FRAMES], is_seed[SL_MF_MAX_FRAMES];
    int eligible[SL_MF_MAX_FRAMES];
    int ne = 0, kc;
    int rc = SL_MF_ERR_MEMORY, k, f, yy, x, c;

    memset(seed, 0, sizeof(seed));
    memset(is_seed, 0, sizeof(is_seed));

    for (f = 0; f < cfg->frames; f++)
        if (frames[f].weight > 0) eligible[ne++] = f;
    kc = ne < MF_SEED_FRAMES ? ne : MF_SEED_FRAMES;

    for (k = 0; k < kc; k++) {
        seed_idx[k] = eligible[seed_index(k, kc, ne)];
        is_seed[seed_idx[k]] = 1;
        seed[k] = (fx_t *)malloc(npix * 3 * sizeof(fx_t));
        if (!seed[k]) goto done;
        {
            int by0 = 0, bh = 0;
            f = seed_idx[k];
            rc = fetch_block(cfg, src, &frames[f], f, bxs[f], bws[f], y0, rows,
                             block, &by0, &bh, win);
            if (rc != SL_MF_OK) goto done;
            for (yy = 0; yy < rows; yy++) {
                int gy = y0 + yy;
                for (x = 0; x < cfg->width; x++) {
                    size_t p = (size_t)yy * (size_t)cfg->width + (size_t)x;
                    sample_scaled(block, bws[f], bxs[f], by0, x, gy, &frames[f],
                                  cfg->width, cfg->height,
                                  seed[k] + p * 3);
                }
            }
        }
    }

    median = (fx_t *)calloc(npix * 3, sizeof(fx_t));
    rsum = (fx_t *)calloc(npix * 3, sizeof(fx_t));
    rwsum = (fx_t *)calloc(npix * 3, sizeof(fx_t));
    maxv = (fx_t *)calloc(npix * 3, sizeof(fx_t));
    if (!median || !rsum || !rwsum || !maxv) goto done;

    for (yy = 0; yy < rows; yy++) {
        for (x = 0; x < cfg->width; x++) {
            size_t p = (size_t)yy * (size_t)cfg->width + (size_t)x;
            fx_t vals[MF_SEED_FRAMES];
            for (c = 0; c < 3; c++) {
                size_t idx = p * 3 + (size_t)c;
                for (k = 0; k < kc; k++) vals[k] = seed[k][idx];
                median[idx] = median_of(vals, kc);
                maxv[idx] = median[idx];
                for (k = 0; k < kc; k++)
                    accum_sample(cfg, vals[k], median[idx], frames[seed_idx[k]].weight,
                                 rsum, rwsum, maxv, idx);
            }
        }
    }
    for (k = 0; k < kc; k++) { free(seed[k]); seed[k] = NULL; }

    for (f = 0; f < cfg->frames; f++) {
        int by0 = 0, bh = 0;
        if (is_seed[f]) continue;
        if (frames[f].weight <= 0) continue;
        rc = fetch_block(cfg, src, &frames[f], f, bxs[f], bws[f], y0, rows,
                         block, &by0, &bh, win);
        if (rc != SL_MF_OK) goto done;
        for (yy = 0; yy < rows; yy++) {
            int gy = y0 + yy;
            for (x = 0; x < cfg->width; x++) {
                size_t p = (size_t)yy * (size_t)cfg->width + (size_t)x;
                fx_t s[3];
                sample_scaled(block, bws[f], bxs[f], by0, x, gy, &frames[f],
                              cfg->width, cfg->height, s);
                for (c = 0; c < 3; c++) {
                    size_t idx = p * 3 + (size_t)c;
                    accum_sample(cfg, s[c], median[idx], frames[f].weight,
                                 rsum, rwsum, maxv, idx);
                }
            }
        }
    }

    for (yy = 0; yy < rows; yy++) {
        finalize_row(cfg, yy, NULL, median, rsum, rwsum, maxv, row);
        if (sink->write_row(sink->ctx, y0 + yy, 0, cfg->width, row) != 0) {
            rc = SL_MF_ERR_IO;
            goto done;
        }
    }
    rc = SL_MF_OK;

done:
    for (k = 0; k < MF_SEED_FRAMES; k++) free(seed[k]);
    free(median);
    free(rsum);
    free(rwsum);
    free(maxv);
    return rc;
}

/* ---- validation and driver --------------------------------------------- */

static int validate(const sl_mf_config_t *cfg,
                    const sl_mf_frame_t *frames,
                    const sl_mf_source_t *src,
                    const sl_mf_sink_t *sink)
{
    int f, maxf;
    if (!cfg || !frames || !src || !sink) return SL_MF_ERR_ARG;
    if (!src->read_row || !sink->write_row) return SL_MF_ERR_ARG;
    if (cfg->width <= 0 || cfg->height <= 0) return SL_MF_ERR_ARG;
    if (cfg->tile_height < 0) return SL_MF_ERR_ARG;
    if (cfg->y_begin != 0 || cfg->y_end != 0) {
        if (cfg->y_begin < 0 || cfg->y_end <= cfg->y_begin || cfg->y_end > cfg->height)
            return SL_MF_ERR_ARG;
    }
    if ((size_t)cfg->width > SIZE_MAX / (size_t)cfg->height) return SL_MF_ERR_ARG;
    if (cfg->frames < SL_MF_MIN_FRAMES || cfg->frames > SL_MF_MAX_FRAMES)
        return SL_MF_ERR_FRAMES;

    maxf = sl_mf_max_frames(cfg->policy);
    if (maxf == 0) return SL_MF_ERR_ARG;
    if (cfg->frames > maxf) return SL_MF_ERR_POLICY;

    if (cfg->mode != SL_MF_MODE_ROBUST && cfg->mode != SL_MF_MODE_AVERAGE)
        return SL_MF_ERR_ARG;

    if (cfg->mode == SL_MF_MODE_ROBUST) {
        if (cfg->noise_sigma <= 0 || cfg->noise_sigma > FX_ONE) return SL_MF_ERR_ARG;
        if (cfg->motion_k <= 0 || cfg->motion_k > fx_from_int(16)) return SL_MF_ERR_ARG;
        if (cfg->reject_k < cfg->motion_k || cfg->reject_k > fx_from_int(16))
            return SL_MF_ERR_ARG;
        if (cfg->highlight_start < 0 || cfg->highlight_start > FX_ONE)
            return SL_MF_ERR_ARG;
        if (cfg->highlight_full < cfg->highlight_start || cfg->highlight_full > FX_ONE)
            return SL_MF_ERR_ARG;
    }
    if (cfg->hot_threshold < 0 || cfg->hot_threshold > FX_ONE) return SL_MF_ERR_ARG;

    {
        int positive = 0;
        for (f = 0; f < cfg->frames; f++) {
            if (frames[f].gain < 0) return SL_MF_ERR_ARG;
            if (frames[f].weight < 0 || frames[f].weight > FX_ONE)
                return SL_MF_ERR_ARG;
            if (frames[f].weight > 0) positive++;
        }
        if (cfg->mode == SL_MF_MODE_ROBUST && positive == 0)
            return SL_MF_ERR_ARG;
    }
    return SL_MF_OK;
}

int sl_mf_process(const sl_mf_config_t *cfg,
                  const sl_mf_frame_t *frames,
                  const sl_mf_source_t *src,
                  const sl_mf_sink_t *sink)
{
    int rc, f, th, max_bw = 1, ty, y0, y1;
    int *bxs = NULL, *bws = NULL;
    fx_t *block = NULL, *win = NULL, *row = NULL;

    rc = validate(cfg, frames, src, sink);
    if (rc != SL_MF_OK) return rc;

    th = cfg->tile_height;
    if (th <= 0) {
        th = cfg->ram_budget > 0
             ? sl_mf_tile_height_for_ram(cfg->width, cfg->ram_budget)
             : MF_DEFAULT_TILE;
    }
    th = imin(imax(th, 1), cfg->height);

    bxs = (int *)malloc((size_t)cfg->frames * sizeof(int));
    bws = (int *)malloc((size_t)cfg->frames * sizeof(int));
    if (!bxs || !bws) { rc = SL_MF_ERR_MEMORY; goto done; }

    for (f = 0; f < cfg->frames; f++) {
        x_bounds(frames[f].dx, cfg->width, &bxs[f], &bws[f]);
        if (bws[f] > max_bw) max_bw = bws[f];
    }

    block = (fx_t *)malloc((size_t)max_bw * (size_t)(th + 3) * 3 * sizeof(fx_t));
    win = (fx_t *)malloc((size_t)3 * (size_t)max_bw * 3 * sizeof(fx_t));
    row = (fx_t *)malloc((size_t)cfg->width * 3 * sizeof(fx_t));
    if (!block || !win || !row) { rc = SL_MF_ERR_MEMORY; goto done; }

    y0 = cfg->y_end > 0 ? cfg->y_begin : 0;
    y1 = cfg->y_end > 0 ? cfg->y_end : cfg->height;
    for (ty = y0; ty < y1; ty += th) {
        int rows = imin(th, y1 - ty);
        if (cfg->mode == SL_MF_MODE_AVERAGE)
            rc = process_tile_avg(cfg, frames, src, sink, ty, rows,
                                  bxs, bws, block, win, row);
        else
            rc = process_tile_robust(cfg, frames, src, sink, ty, rows,
                                     bxs, bws, block, win, row);
        if (rc != SL_MF_OK) goto done;
    }
    rc = SL_MF_OK;

done:
    free(bxs);
    free(bws);
    free(block);
    free(win);
    free(row);
    return rc;
}
