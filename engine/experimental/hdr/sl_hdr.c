/* sl_hdr.c — experimental linear-light HDR reconstruction. See sl_hdr.h.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_hdr.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HDR_DEFAULT_TILE_W 96
#define HDR_DEFAULT_TILE_H 64
#define HDR_DEFAULT_BUDGET ((size_t)16u * 1024u * 1024u)
#define HDR_BYTES_PER_PIXEL 128u
#define HDR_SOURCE_BYTES_PER_PIXEL 8u
#define HDR_FIXED_BYTES 4096u
#define HDR_MIN_WEIGHT 1e-30
#define HDR_TINY_WEIGHT 1e-12

typedef struct {
    const sl_hdr_config_t *cfg;
    const sl_hdr_frame_t *frames;
    int nframes;
    int ref_idx;
    const sl_hdr_source_t *source;
    int hx, hy;
    int src_stride;
    uint16_t *src;
} hdr_ctx;

typedef struct {
    double *ref_l;      /* 3 per pixel */
    double *ref_var;    /* 1 per pixel */
    double *acc;        /* 4 per pixel: weight, r, g, b */
    double *fb;         /* 4 per pixel: fallback weight, r, g, b */
    uint8_t *ref_valid;
    uint8_t *motion;
} hdr_tile;

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

static int frame_usable(const sl_hdr_frame_t *f)
{
    return f && f->accepted && f->weight > 0 && f->exposure > 0.0 &&
           f->white_level > f->black_level;
}

static double frame_confidence(const sl_hdr_frame_t *f)
{
    double w = (double)f->weight / (double)FX_ONE;
    return clampd(w, 0.0, 1.0);
}

/* ---- public defaults --------------------------------------------------- */

void sl_hdr_config_init(sl_hdr_config_t *cfg, int w, int h, int n)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->width = w;
    cfg->height = h;
    cfg->frames = n;
    cfg->tile_w = 0;
    cfg->tile_h = 0;
    cfg->ram_budget = 0;
    cfg->policy = SL_HDR_POLICY_DESKTOP;
    cfg->ref_frame = -1;

    cfg->enable_alignment = 1;
    cfg->enable_saturation = 1;
    cfg->enable_shadow = 1;
    cfg->enable_noise = 1;
    cfg->enable_deghost = 1;
    cfg->enable_motion_tiles = 1;

    cfg->read_noise = 2.0 / 4096.0;
    cfg->shot_noise = 1.0 / 4096.0;
    cfg->shadow_floor = 8.0 / 4096.0;
    cfg->saturation_start = 0.94;
    cfg->saturation_end = 1.0;
    cfg->deghost_k = 4.0;
    cfg->deghost_rel = 0.12;

    cfg->tonemap = SL_HDR_TONEMAP_REINHARD;
    cfg->tonemap_exposure = 1.0;
    cfg->tonemap_white = 16.0;
    cfg->tonemap_gamma = 2.2;
    cfg->output_display = 1;
}

void sl_hdr_frame_init(sl_hdr_frame_t *frame)
{
    if (!frame) return;
    memset(frame, 0, sizeof(*frame));
    frame->exposure = 1.0;
    frame->black_level = 0.0;
    frame->white_level = 65535.0;
    frame->weight = FX_ONE;
    frame->accepted = 1;
}

int sl_hdr_max_frames(sl_hdr_policy_t policy)
{
    switch (policy) {
    case SL_HDR_POLICY_CAMERA:  return SL_HDR_CAMERA_MAX_FRAMES;
    case SL_HDR_POLICY_DESKTOP: return SL_HDR_MAX_FRAMES;
    default:                    return 0;
    }
}

int sl_hdr_frame_from_registration(sl_hdr_frame_t *frame,
                                   const sl_reg_result *reg,
                                   const sl_reg_tile_info *tiles,
                                   int tile_count)
{
    int64_t w;
    if (!frame || !reg) return -1;

    frame->dx = (double)reg->dx_milli / 1000.0;
    frame->dy = (double)reg->dy_milli / 1000.0;
    w = (int64_t)reg->confidence * FX_ONE / 1000;
    if (w < 0) w = 0;
    if (w > FX_ONE) w = FX_ONE;
    frame->weight = (fx_t)w;
    frame->accepted = reg->accepted ? 1 : 0;
    frame->tiles = tiles;
    frame->tile_count = (tiles && tile_count > 0) ? tile_count : 0;
    return 0;
}

/* ---- weighting --------------------------------------------------------- */

static double physical_inv_variance(const sl_hdr_config_t *cfg, double sample,
                                    double exposure)
{
    double var;
    var = cfg->read_noise * cfg->read_noise + cfg->shot_noise * sample;
    if (var < 1e-12) var = 1e-12;
    var = exposure * exposure / var;
    if (var > 1e18) var = 1e18;
    return var;
}

static double inv_variance(const sl_hdr_config_t *cfg, double sample,
                           double exposure)
{
    if (!cfg->enable_noise) return 1.0;
    return physical_inv_variance(cfg, sample, exposure);
}

double sl_hdr_sample_weight(const sl_hdr_config_t *cfg, double sample,
                            double exposure)
{
    double s, w = 1.0;
    if (!cfg || !(exposure > 0.0)) return 0.0;
    s = clampd(sample, 0.0, 1.0);

    if (cfg->enable_saturation) {
        double start = clampd(cfg->saturation_start, 0.0, 1.0);
        double end = clampd(cfg->saturation_end, 0.0, 1.0);
        if (s >= end) return 0.0;
        if (s > start && end > start) {
            double t = (s - start) / (end - start);
            w *= 1.0 - t * t * (3.0 - 2.0 * t);
        }
    }
    if (cfg->enable_shadow && cfg->shadow_floor > 0.0)
        w *= s / (s + cfg->shadow_floor);
    w *= inv_variance(cfg, s, exposure);
    return w;
}

/* ---- geometry and planning --------------------------------------------- */

static void decode_sample(const sl_hdr_config_t *cfg,
                          const sl_hdr_frame_t *f,
                          const uint16_t raw[3], double lin[3], double *smax)
{
    double range = f->white_level - f->black_level;
    double r = 0.0;
    int c;
    (void)cfg;
    for (c = 0; c < 3; c++) {
        double s = ((double)raw[c] - f->black_level) / range;
        s = clampd(s, 0.0, 1.0);
        lin[c] = s / f->exposure;
        if (s > r) r = s;
    }
    *smax = r;
}

static void halo_for(const sl_hdr_config_t *cfg,
                     const sl_hdr_frame_t *frames, int n,
                     int *hx, int *hy)
{
    int x = 2, y = 2, i;
    if (cfg->enable_alignment) {
        for (i = 0; i < n; i++) {
            int ax = (int)ceil(fabs(frames[i].dx)) + 2;
            int ay = (int)ceil(fabs(frames[i].dy)) + 2;
            if (ax > x) x = ax;
            if (ay > y) y = ay;
        }
    }
    *hx = x;
    *hy = y;
}

size_t sl_hdr_working_set_bytes(const sl_hdr_config_t *cfg,
                                const sl_hdr_frame_t *frames,
                                int tile_w, int tile_h)
{
    int hx, hy;
    size_t npix, srcpix;
    if (!cfg || !frames || tile_w <= 0 || tile_h <= 0) return 0;
    halo_for(cfg, frames, cfg->frames, &hx, &hy);
    npix = (size_t)tile_w * (size_t)tile_h;
    srcpix = (size_t)(tile_w + 2 * hx) * (size_t)(tile_h + 2 * hy);
    if (npix > ((size_t)-1 - HDR_FIXED_BYTES) / HDR_BYTES_PER_PIXEL ||
        srcpix > ((size_t)-1 - HDR_FIXED_BYTES) / HDR_SOURCE_BYTES_PER_PIXEL)
        return 0;
    return (size_t)HDR_BYTES_PER_PIXEL * npix +
           (size_t)HDR_SOURCE_BYTES_PER_PIXEL * srcpix +
           HDR_FIXED_BYTES;
}

int sl_hdr_tile_plan(const sl_hdr_config_t *cfg,
                     const sl_hdr_frame_t *frames,
                     int *tile_w, int *tile_h)
{
    int tw, th;
    size_t budget;

    if (!cfg || !frames || !tile_w || !tile_h) return -1;
    if (cfg->width <= 0 || cfg->height <= 0) return -1;

    tw = cfg->tile_w > 0 ? cfg->tile_w : HDR_DEFAULT_TILE_W;
    th = cfg->tile_h > 0 ? cfg->tile_h : HDR_DEFAULT_TILE_H;
    tw = imin(imax(tw, 1), imin(cfg->width, SL_HDR_MAX_TILE));
    th = imin(imax(th, 1), imin(cfg->height, SL_HDR_MAX_TILE));

    if (cfg->tile_w > 0 || cfg->tile_h > 0) {
        *tile_w = tw;
        *tile_h = th;
        return 0;
    }

    budget = cfg->ram_budget ? cfg->ram_budget : HDR_DEFAULT_BUDGET;
    while ((sl_hdr_working_set_bytes(cfg, frames, tw, th) > budget) &&
           (tw > 1 || th > 1)) {
        if (tw >= th && tw > 1) tw = imax(1, tw / 2);
        else if (th > 1) th = imax(1, th / 2);
    }
    *tile_w = tw;
    *tile_h = th;
    return 0;
}

/* ---- tone mapping ------------------------------------------------------ */

static double hable_curve(double x)
{
    const double A = 0.15, B = 0.50, C = 0.10;
    const double D = 0.20, E = 0.02, F = 0.30;
    return ((x * (A * x + C * B) + D * E) /
            (x * (A * x + B) + D * F)) - E / F;
}

double sl_hdr_tonemap_linear(const sl_hdr_config_t *cfg, double radiance)
{
    double x, white, y;
    if (!cfg || !(radiance > 0.0)) return 0.0;
    if (!isfinite(radiance)) return 1.0;
    x = radiance * (cfg->tonemap_exposure > 0.0 ? cfg->tonemap_exposure : 1.0);
    white = cfg->tonemap_white > 0.0 ? cfg->tonemap_white : 1.0;

    switch (cfg->tonemap) {
    case SL_HDR_TONEMAP_LINEAR:
        y = x / white;
        break;
    case SL_HDR_TONEMAP_FILMIC: {
        double denom = hable_curve(white);
        y = denom > 0.0 ? hable_curve(x) / denom : x / white;
        break;
    }
    case SL_HDR_TONEMAP_REINHARD:
    default:
        y = x * (1.0 + x / (white * white)) / (1.0 + x);
        break;
    }
    return clampd(y, 0.0, 1.0);
}

double sl_hdr_tonemap_channel(const sl_hdr_config_t *cfg, double radiance)
{
    double y = sl_hdr_tonemap_linear(cfg, radiance);
    if (cfg && cfg->tonemap_gamma > 0.0 && y > 0.0)
        y = pow(y, 1.0 / cfg->tonemap_gamma);
    return clampd(y, 0.0, 1.0);
}

void sl_hdr_tonemap_pixel(const sl_hdr_config_t *cfg, const double rgb[3],
                          uint16_t out[3])
{
    int c;
    if (!cfg || !rgb || !out) return;
    for (c = 0; c < 3; c++) {
        double v = sl_hdr_tonemap_channel(cfg, rgb[c]);
        out[c] = (uint16_t)floor(v * 65535.0 + 0.5);
    }
}

/* ---- source and sampling ----------------------------------------------- */

static int fill_source(hdr_ctx *c, int f, int tx, int ty, int bw, int bh)
{
    const sl_hdr_config_t *cfg = c->cfg;
    int origin_x = tx - c->hx;
    int origin_y = ty - c->hy;
    int j;

    for (j = 0; j < bh; j++) {
        int sy = origin_y + j;
        int c0, c1, lo, ro, x;
        uint16_t *row = c->src + (size_t)j * (size_t)c->src_stride * 3;

        if (sy < 0) sy = 0;
        if (sy >= cfg->height) sy = cfg->height - 1;

        c0 = imax(origin_x, 0);
        c1 = imin(origin_x + bw, cfg->width);
        if (c1 <= c0) {
            memset(row, 0, (size_t)bw * 3 * sizeof(uint16_t));
            continue;
        }
        if (c->source->read_raw_row(c->source->ctx, f, sy, c0, c1 - c0,
                                    row + (size_t)(c0 - origin_x) * 3))
            return SL_HDR_ERR_IO;

        lo = c0 - origin_x;
        ro = c1 - origin_x;
        for (x = 0; x < lo; x++) {
            row[(size_t)x * 3 + 0] = row[(size_t)lo * 3 + 0];
            row[(size_t)x * 3 + 1] = row[(size_t)lo * 3 + 1];
            row[(size_t)x * 3 + 2] = row[(size_t)lo * 3 + 2];
        }
        for (x = ro; x < bw; x++) {
            row[(size_t)x * 3 + 0] = row[(size_t)(ro - 1) * 3 + 0];
            row[(size_t)x * 3 + 1] = row[(size_t)(ro - 1) * 3 + 1];
            row[(size_t)x * 3 + 2] = row[(size_t)(ro - 1) * 3 + 2];
        }
    }
    return SL_HDR_OK;
}

static void sample_bilinear(const hdr_ctx *c, int bw, int bh,
                            double bx, double by, uint16_t out[3])
{
    int x0 = (int)floor(bx);
    int y0 = (int)floor(by);
    double fx, fy;
    int ch;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x0 > bw - 2) x0 = bw - 2;
    if (y0 > bh - 2) y0 = bh - 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    fx = bx - (double)x0;
    fy = by - (double)y0;

    for (ch = 0; ch < 3; ch++) {
        const uint16_t *p00 = c->src + ((size_t)y0 * (size_t)c->src_stride +
                                        (size_t)x0) * 3 + ch;
        const uint16_t *p01 = c->src + ((size_t)(y0 + 1) *
                                        (size_t)c->src_stride + (size_t)x0) * 3 + ch;
        double a = (double)p00[0] + ((double)p00[3] - (double)p00[0]) * fx;
        double b = (double)p01[0] + ((double)p01[3] - (double)p01[0]) * fx;
        double v = a + (b - a) * fy;
        out[ch] = (uint16_t)(v < 0.0 ? 0.0 : (v > 65535.0 ? 65535.0 : v));
    }
}

static void sample_frame(const hdr_ctx *c, const sl_hdr_frame_t *f,
                         int tx, int ty, int bw, int bh, int px, int py,
                         double lin[3], double *smax)
{
    double sx = (double)px + (c->cfg->enable_alignment ? f->dx : 0.0);
    double sy = (double)py + (c->cfg->enable_alignment ? f->dy : 0.0);
    double bx = sx - (double)(tx - c->hx);
    double by = sy - (double)(ty - c->hy);
    uint16_t raw[3];
    sample_bilinear(c, bw, bh, bx, by, raw);
    decode_sample(c->cfg, f, raw, lin, smax);
}

static void fill_motion(const sl_hdr_config_t *cfg, const sl_hdr_frame_t *f,
                        int tx, int ty, int tw, int th, uint8_t *motion)
{
    int i;
    memset(motion, 0, (size_t)tw * (size_t)th);
    if (!cfg->enable_motion_tiles || !f->tiles || f->tile_count <= 0) return;

    for (i = 0; i < f->tile_count; i++) {
        const sl_reg_tile_info *t = &f->tiles[i];
        int x0, x1, y0, y1, x, y;
        if (!t->moving || t->w <= 0 || t->h <= 0) continue;
        x0 = imax(t->x, tx);
        x1 = imin(t->x + t->w, tx + tw);
        y0 = imax(t->y, ty);
        y1 = imin(t->y + t->h, ty + th);
        for (y = y0; y < y1; y++)
            for (x = x0; x < x1; x++)
                motion[(size_t)(y - ty) * (size_t)tw + (size_t)(x - tx)] = 1;
    }
}

/* ---- fusion passes ----------------------------------------------------- */

static int reference_pass(hdr_ctx *c, int tx, int ty, int tw, int th,
                          int bw, int bh, hdr_tile *b)
{
    const sl_hdr_config_t *cfg = c->cfg;
    size_t npix = (size_t)tw * (size_t)th;
    double *best = b->fb;   /* first npix entries, reused before fusion */
    int f, y, x;

    memset(best, 0, npix * sizeof(double));
    memset(b->ref_valid, 0, npix);
    memset(b->ref_var, 0, npix * sizeof(double));
    memset(b->ref_l, 0, npix * 3 * sizeof(double));

    for (f = 0; f < c->nframes; f++) {
        const sl_hdr_frame_t *fr = &c->frames[f];
        double conf;
        int anchor = (f == c->ref_idx);
        if (!frame_usable(fr)) continue;
        conf = frame_confidence(fr);
        fill_motion(cfg, fr, tx, ty, tw, th, b->motion);
        if (fill_source(c, f, tx, ty, bw, bh) != SL_HDR_OK)
            return SL_HDR_ERR_IO;

        for (y = 0; y < th; y++) {
            for (x = 0; x < tw; x++) {
                size_t idx = (size_t)y * (size_t)tw + (size_t)x;
                double lin[3], smax, w;
                int take = 0, ch;
                sample_frame(c, fr, tx, ty, bw, bh, tx + x, ty + y,
                             lin, &smax);
                w = conf * sl_hdr_sample_weight(cfg, smax, fr->exposure);
                if (b->motion[idx]) w = 0.0;
                if (w <= 0.0) continue;

                if (anchor) take = 1;
                else if (!b->ref_valid[idx]) take = 1;
                else if (best[idx] >= 0.0 && w > best[idx]) take = 1;
                if (!take) continue;

                for (ch = 0; ch < 3; ch++)
                    b->ref_l[idx * 3 + (size_t)ch] = lin[ch];
                b->ref_var[idx] = 1.0 /
                    physical_inv_variance(cfg, smax, fr->exposure);
                b->ref_valid[idx] = 1;
                best[idx] = anchor ? -1.0 : w;
            }
        }
    }
    return SL_HDR_OK;
}

static double deghost_factor(const sl_hdr_config_t *cfg,
                             const double lin[3], double smax,
                             const double ref_l[3], double ref_var,
                             double exposure)
{
    double ref_max = ref_l[0] > ref_l[1] ? ref_l[0] : ref_l[1];
    double diff = 0.0, var_i, tol, d;
    int ch;
    if (ref_l[2] > ref_max) ref_max = ref_l[2];
    for (ch = 0; ch < 3; ch++) {
        double dch = fabs(lin[ch] - ref_l[ch]);
        if (dch > diff) diff = dch;
    }
    {
        double inv = physical_inv_variance(cfg, smax, exposure);
        var_i = inv > 0.0 ? 1.0 / inv : 0.0;
    }
    tol = cfg->deghost_k * sqrt(var_i + ref_var) +
          cfg->deghost_rel * (ref_max > cfg->shadow_floor
                              ? ref_max : cfg->shadow_floor);
    if (!(tol > 0.0)) return 1.0;
    d = diff / tol;
    if (d <= 1.0) return 1.0;
    if (d >= 2.0) return 0.0;
    return 2.0 - d;
}

static int fusion_pass(hdr_ctx *c, int tx, int ty, int tw, int th,
                       int bw, int bh, hdr_tile *b, sl_hdr_stats_t *stats)
{
    const sl_hdr_config_t *cfg = c->cfg;
    size_t npix = (size_t)tw * (size_t)th;
    int f, y, x, ch;

    memset(b->acc, 0, npix * 4 * sizeof(double));
    memset(b->fb, 0, npix * 4 * sizeof(double));

    for (f = 0; f < c->nframes; f++) {
        const sl_hdr_frame_t *fr = &c->frames[f];
        double conf;
        if (!frame_usable(fr)) continue;
        conf = frame_confidence(fr);
        fill_motion(cfg, fr, tx, ty, tw, th, b->motion);
        if (fill_source(c, f, tx, ty, bw, bh) != SL_HDR_OK) return SL_HDR_ERR_IO;

        for (y = 0; y < th; y++) {
            for (x = 0; x < tw; x++) {
                size_t idx = (size_t)y * (size_t)tw + (size_t)x;
                double lin[3], smax, base, w, dg = 1.0;
                sample_frame(c, fr, tx, ty, bw, bh, tx + x, ty + y, lin, &smax);
                base = conf * sl_hdr_sample_weight(cfg, smax, fr->exposure);

                stats->samples++;
                if (smax >= cfg->saturation_end) stats->saturated++;

                if (cfg->enable_deghost && b->ref_valid[idx]) {
                    dg = deghost_factor(cfg, lin, smax,
                                        &b->ref_l[idx * 3], b->ref_var[idx],
                                        fr->exposure);
                    if (dg < 1.0) stats->rejected++;
                }
                w = base;
                if (b->motion[idx]) w = 0.0;
                w *= dg;

                if (w > 0.0) {
                    b->acc[idx * 4 + 0] += w;
                    b->acc[idx * 4 + 1] += w * lin[0];
                    b->acc[idx * 4 + 2] += w * lin[1];
                    b->acc[idx * 4 + 3] += w * lin[2];
                }
                {
                    double fw = base + HDR_TINY_WEIGHT;
                    b->fb[idx * 4 + 0] += fw;
                    b->fb[idx * 4 + 1] += fw * lin[0];
                    b->fb[idx * 4 + 2] += fw * lin[1];
                    b->fb[idx * 4 + 3] += fw * lin[2];
                }
            }
        }
    }

    for (y = 0; y < th; y++) {
        for (x = 0; x < tw; x++) {
            size_t idx = (size_t)y * (size_t)tw + (size_t)x;
            double w = b->acc[idx * 4 + 0];
            if (w > HDR_MIN_WEIGHT) {
                for (ch = 0; ch < 3; ch++)
                    b->ref_l[idx * 3 + (size_t)ch] =
                        b->acc[idx * 4 + 1 + (size_t)ch] / w;
            } else {
                double fw = b->fb[idx * 4 + 0];
                if (fw > HDR_MIN_WEIGHT) {
                    for (ch = 0; ch < 3; ch++)
                        b->ref_l[idx * 3 + (size_t)ch] =
                            b->fb[idx * 4 + 1 + (size_t)ch] / fw;
                } else {
                    for (ch = 0; ch < 3; ch++)
                        b->ref_l[idx * 3 + (size_t)ch] = 0.0;
                }
            }
        }
    }
    return SL_HDR_OK;
}

/* ---- validation and process -------------------------------------------- */

static int select_reference(const sl_hdr_config_t *cfg,
                            const sl_hdr_frame_t *frames)
{
    int i, best = -1;
    double best_dist = 0.0;
    if (cfg->ref_frame >= 0) return cfg->ref_frame;
    for (i = 0; i < cfg->frames; i++) {
        double dist;
        if (!frame_usable(&frames[i])) continue;
        dist = fabs(log(frames[i].exposure) / log(2.0));
        if (best < 0 || dist < best_dist - 1e-12 ||
            (fabs(dist - best_dist) <= 1e-12 &&
             frames[i].weight > frames[best].weight)) {
            best = i;
            best_dist = dist;
        }
    }
    return best < 0 ? 0 : best;
}

static int validate(const sl_hdr_config_t *cfg, const sl_hdr_frame_t *frames,
                    const sl_hdr_source_t *source, const sl_hdr_sink_t *sink,
                    int *usable)
{
    int i, count = 0;
    if (!cfg || !frames || !source || !source->read_raw_row || !sink ||
        !sink->write_radiance)
        return SL_HDR_ERR_ARG;
    if (cfg->width <= 0 || cfg->height <= 0) return SL_HDR_ERR_ARG;
    if (cfg->frames < SL_HDR_MIN_FRAMES) return SL_HDR_ERR_FRAMES;
    if (cfg->frames > SL_HDR_MAX_FRAMES) return SL_HDR_ERR_FRAMES;
    if (sl_hdr_max_frames(cfg->policy) == 0) return SL_HDR_ERR_ARG;
    if (cfg->frames > sl_hdr_max_frames(cfg->policy)) return SL_HDR_ERR_POLICY;
    if (cfg->ref_frame < -1 || cfg->ref_frame >= cfg->frames)
        return SL_HDR_ERR_ARG;
    if (cfg->saturation_start < 0.0 || cfg->saturation_end > 1.0 ||
        cfg->saturation_start > cfg->saturation_end)
        return SL_HDR_ERR_ARG;
    if (!(cfg->deghost_k >= 0.0) || !(cfg->deghost_rel >= 0.0) ||
        !(cfg->read_noise >= 0.0) || !(cfg->shot_noise >= 0.0) ||
        !(cfg->shadow_floor >= 0.0))
        return SL_HDR_ERR_ARG;
    if (!(cfg->tonemap_exposure > 0.0) || !(cfg->tonemap_white > 0.0) ||
        !(cfg->tonemap_gamma > 0.0))
        return SL_HDR_ERR_ARG;

    for (i = 0; i < cfg->frames; i++) {
        const sl_hdr_frame_t *f = &frames[i];
        if (!isfinite(f->dx) || !isfinite(f->dy) ||
            !isfinite(f->exposure) || !isfinite(f->black_level) ||
            !isfinite(f->white_level))
            return SL_HDR_ERR_ARG;
        if (fabs(f->dx) > 1.0e6 || fabs(f->dy) > 1.0e6)
            return SL_HDR_ERR_ARG;
        if (f->weight < 0) return SL_HDR_ERR_ARG;
        if (f->white_level <= f->black_level) return SL_HDR_ERR_ARG;
        if (frame_usable(f)) count++;
    }
    if (count == 0) return SL_HDR_ERR_FRAMES;
    *usable = count;
    return SL_HDR_OK;
}

int sl_hdr_process(const sl_hdr_config_t *cfg,
                   const sl_hdr_frame_t *frames,
                   const sl_hdr_source_t *source,
                   const sl_hdr_sink_t *sink,
                   sl_hdr_stats_t *stats)
{
    int usable = 0, rc, hx, hy, tw, th, x0, x1, y0, y1;
    int max_tw, max_th, srcw, srch, bw, bh, tx, ty;
    size_t npix, doff, bytes;
    unsigned char *block = NULL;
    hdr_ctx ctx;
    hdr_tile buf;
    sl_hdr_stats_t local_stats;
    clock_t t0;

    if (!stats) stats = &local_stats;
    memset(stats, 0, sizeof(*stats));
    rc = validate(cfg, frames, source, sink, &usable);
    if (rc != SL_HDR_OK) return rc;

    x0 = 0; x1 = cfg->width;
    y0 = 0; y1 = cfg->height;
    if (!(cfg->x_begin == 0 && cfg->x_end == 0)) {
        if (cfg->x_begin < 0 || cfg->x_end > cfg->width ||
            cfg->x_begin >= cfg->x_end)
            return SL_HDR_ERR_ARG;
        x0 = cfg->x_begin; x1 = cfg->x_end;
    }
    if (!(cfg->y_begin == 0 && cfg->y_end == 0)) {
        if (cfg->y_begin < 0 || cfg->y_end > cfg->height ||
            cfg->y_begin >= cfg->y_end)
            return SL_HDR_ERR_ARG;
        y0 = cfg->y_begin; y1 = cfg->y_end;
    }
    if (sl_hdr_tile_plan(cfg, frames, &tw, &th) != 0) return SL_HDR_ERR_ARG;

    max_tw = imin(tw, x1 - x0);
    max_th = imin(th, y1 - y0);
    if (max_tw <= 0 || max_th <= 0) return SL_HDR_ERR_ARG;

    halo_for(cfg, frames, cfg->frames, &hx, &hy);
    srcw = max_tw + 2 * hx;
    srch = max_th + 2 * hy;
    npix = (size_t)max_tw * (size_t)max_th;

    /* ref_l(3d) + ref_var(1d) + acc(4d) + fb(4d), then bytes, then uint16. */
    doff = npix * 12 * sizeof(double);
    bytes = doff + npix * 2 + npix * 3 * sizeof(uint16_t) +
            (size_t)srcw * (size_t)srch * 3 * sizeof(uint16_t) + 64;
    if (bytes < doff) return SL_HDR_ERR_MEMORY;

    block = (unsigned char *)malloc(bytes);
    if (!block) return SL_HDR_ERR_MEMORY;

    buf.ref_l = (double *)block;
    buf.ref_var = buf.ref_l + npix * 3;
    buf.acc = buf.ref_var + npix;
    buf.fb = buf.acc + npix * 4;
    buf.ref_valid = (uint8_t *)(buf.fb + npix * 4);
    buf.motion = buf.ref_valid + npix;
    {
        uint16_t *u16 = (uint16_t *)(buf.motion + npix);
        u16 = (uint16_t *)(((uintptr_t)u16 + 1u) & ~(uintptr_t)1u);
        {
            /* disp then src share the uint16 tail */
            uint16_t *disp = u16;
            uint16_t *src = disp + npix * 3;
            ctx.cfg = cfg;
            ctx.frames = frames;
            ctx.nframes = cfg->frames;
            ctx.ref_idx = select_reference(cfg, frames);
            ctx.source = source;
            ctx.hx = hx;
            ctx.hy = hy;
            ctx.src_stride = srcw;
            ctx.src = src;
            t0 = clock();

            for (ty = y0; ty < y1; ty += th) {
                int th_tile = imin(th, y1 - ty);
                for (tx = x0; tx < x1; tx += tw) {
                    int tw_tile = imin(tw, x1 - tx);
                    bw = tw_tile + 2 * hx;
                    bh = th_tile + 2 * hy;

                    if (cfg->enable_deghost) {
                        rc = reference_pass(&ctx, tx, ty, tw_tile, th_tile,
                                            bw, bh, &buf);
                        if (rc != SL_HDR_OK) break;
                    } else {
                        memset(buf.ref_valid, 0,
                               (size_t)tw_tile * (size_t)th_tile);
                    }
                    rc = fusion_pass(&ctx, tx, ty, tw_tile, th_tile,
                                     bw, bh, &buf, stats);
                    if (rc != SL_HDR_OK) break;

                    if (sink->write_radiance(sink->ctx, tx, ty, tw_tile,
                                             th_tile, buf.ref_l)) {
                        rc = SL_HDR_ERR_CALLBACK;
                        break;
                    }
                    if (cfg->output_display && sink->write_display) {
                        int i;
                        for (i = 0; i < tw_tile * th_tile; i++)
                            sl_hdr_tonemap_pixel(cfg, &buf.ref_l[i * 3],
                                                 &disp[i * 3]);
                        if (sink->write_display(sink->ctx, tx, ty, tw_tile,
                                                th_tile, disp)) {
                            rc = SL_HDR_ERR_CALLBACK;
                            break;
                        }
                    }
                    stats->tiles++;
                }
                if (rc != SL_HDR_OK) break;
            }
            stats->frames_used = usable;
            stats->peak_working_bytes = bytes;
            stats->seconds = (double)(clock() - t0) / (double)CLOCKS_PER_SEC;
        }
    }

    free(block);
    return rc;
}

const char *sl_hdr_error_text(int code)
{
    switch (code) {
    case SL_HDR_OK:           return "ok";
    case SL_HDR_ERR_ARG:      return "invalid argument or configuration";
    case SL_HDR_ERR_FRAMES:   return "exposure count outside 2..64";
    case SL_HDR_ERR_POLICY:   return "exposure count outside the selected execution policy";
    case SL_HDR_ERR_IO:       return "source read failed";
    case SL_HDR_ERR_MEMORY:   return "working-set allocation failed";
    case SL_HDR_ERR_CALLBACK: return "output callback aborted";
    default:                  return "unknown HDR error";
    }
}
