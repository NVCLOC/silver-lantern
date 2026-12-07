/* hdr_seq.c — see hdr_seq.h. GPLv2. Part of Silver Lantern. */
#include "hdr_seq.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_util.h"
#include "color.h"
#include "cr2_meta.h"
#include "image.h"
#include "jpeg.h"
#include "raw_dev.h"
#include "sequence.h"
#include "sl_scratch.h"
#include "sl_seq_policy.h"
#include "sl_store_file.h"
#include "sln_format.h"
#include "tiff_writer.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <direct.h>
#define hdr_mkdir(p) _mkdir(p)
#define hdr_rmdir(p) _rmdir(p)
#define hdr_getpid() ((unsigned long)GetCurrentProcessId())
#else
#include <sys/stat.h>
#include <unistd.h>
#define hdr_mkdir(p) mkdir((p), 0777)
#define hdr_rmdir(p) rmdir(p)
#define hdr_getpid() ((unsigned long)getpid())
#endif

#define HDR_RAW_TILE_ROWS    16
#define HDR_BAND_ROWS        64
#define HDR_FIXED_OVERHEAD   (8u * 1024u * 1024u)
#define HDR_DEVELOP_RESERVE  (20u * 1024u * 1024u) /* one transient CR2 raw frame */
#define HDR_BAYER_INSTANCE   0x5E11u

static int hdr_fail(char *err, size_t cap, const char *fmt, ...) {
    va_list ap;
    if (err && cap) {
        va_start(ap, fmt);
        vsnprintf(err, cap, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static void hdr_progress(const hdr_seq_job_t *job, double p, const char *stage) {
    if (job && job->progress) job->progress(p, stage);
}

static double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int iclampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static size_t hdr_peak_rss(void) {
#if defined(__linux__)
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "VmHWM:", 6) == 0) {
                unsigned long kb = strtoul(line + 6, NULL, 10);
                fclose(f);
                return (size_t)kb * 1024u;
            }
        }
        fclose(f);
    }
#endif
    return seq_peak_rss();
}

static void hdr_src_pos(const hdr_seq_frame_t *r, double x, double y,
                        double *sx, double *sy) {
    double c = cos(r->theta), s = sin(r->theta);
    double dx = x - r->cx, dy = y - r->cy;
    *sx = r->cx + r->tx + c * dx - s * dy;
    *sy = r->cy + r->ty + s * dx + c * dy;
}

static double hdr_rot_extent(const hdr_seq_frame_t *r, int w, int h) {
    double rx = r->cx > (double)w - r->cx ? r->cx : (double)w - r->cx;
    double ry = r->cy > (double)h - r->cy ? r->cy : (double)h - r->cy;
    return 2.0 * fabs(sin(r->theta * 0.5)) * sqrt(rx * rx + ry * ry);
}

/* --------------------------------------------------- 16-bit Bayer tile store */

typedef struct {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    int w, h, n, rows;
    size_t row_bytes;
    int io_error;
} bayer_store_t;

static int bs_open(bayer_store_t *b, const char *dir, int w, int h, int n, size_t window) {
    sl_scratch_cfg cfg;
    size_t tile_bytes;
    int tiles_per_frame, total;
    memset(b, 0, sizeof *b);
    if (sl_file_store_init(&b->fs, dir) != SL_SCR_OK) return -1;
    b->st = sl_file_store_ops(&b->fs);
    b->w = w; b->h = h; b->n = n; b->rows = HDR_RAW_TILE_ROWS;
    b->row_bytes = (size_t)w * sizeof(uint16_t);
    tile_bytes = b->row_bytes * (size_t)b->rows;
    tiles_per_frame = (h + b->rows - 1) / b->rows;
    total = tiles_per_frame * n;
    memset(&cfg, 0, sizeof cfg);
    cfg.image_w = w;
    cfg.image_h = h;
    cfg.tile_w = w;
    cfg.tile_h = b->rows;
    cfg.channels = 2;               /* 16-bit Bayer CFA sample = 2 bytes */
    cfg.layers = n;
    cfg.ram_budget_bytes = window;
    cfg.max_files = SL_SCRATCH_MAX_FILES;
    cfg.max_file_bytes = (uint64_t)((total + SL_SCRATCH_MAX_FILES - 1) / SL_SCRATCH_MAX_FILES) *
                         (uint64_t)tile_bytes;
    cfg.prefetch_depth = 0;
    cfg.instance_id = HDR_BAYER_INSTANCE;
    return sl_scratch_open(&b->st, &cfg, &b->c) == SL_SCR_OK ? 0 : -1;
}

static void bs_close(bayer_store_t *b) {
    if (b->c) sl_scratch_close(b->c, 1);
    b->c = NULL;
}

static int bs_put_row(bayer_store_t *b, int frame, int y, const uint16_t *raw) {
    int idx = sl_scratch_index(b->c, frame, 0, y / b->rows);
    uint8_t *px = NULL;
    if (idx < 0 || sl_scratch_tile(b->c, idx, SL_TILE_WRITE, &px) != SL_SCR_OK) return -1;
    memcpy(px + (size_t)(y % b->rows) * b->row_bytes, raw, b->row_bytes);
    return sl_scratch_release(b->c, idx) == SL_SCR_OK ? 0 : -1;
}

static int bs_get(bayer_store_t *b, int frame, int y, int x0, int count, uint16_t *dst) {
    int idx;
    uint8_t *px = NULL;
    if (y < 0 || y >= b->h || x0 < 0 || count < 0 || x0 + count > b->w) return -1;
    idx = sl_scratch_index(b->c, frame, 0, y / b->rows);
    if (idx < 0 || sl_scratch_tile(b->c, idx, SL_TILE_READ, &px) != SL_SCR_OK) {
        b->io_error = 1;
        return -1;
    }
    memcpy(dst, px + (size_t)(y % b->rows) * b->row_bytes + (size_t)x0 * sizeof(uint16_t),
           (size_t)count * sizeof(uint16_t));
    return sl_scratch_release(b->c, idx) == SL_SCR_OK ? 0 : -1;
}

/* Bilinear RGGB demosaic at a single Bayer pixel (x, y) using rows prev/curr/next
 * spanning columns [col0 .. col0 + span - 1]. Outputs raw sensor DN (no WB). */
static void demosaic_px(const uint16_t *prev, const uint16_t *curr, const uint16_t *next,
                        int x, int y, int col0, int imgw, uint16_t out[3]) {
    int xl = (x > 0 ? x - 1 : 0) - col0;
    int xc = x - col0;
    int xr = (x + 1 < imgw ? x + 1 : imgw - 1) - col0;
    int is_even_row = (y % 2 == 0);
    int is_even_col = (x % 2 == 0);
    int rv, gv, bv;
    if (is_even_row && is_even_col) {
        rv = curr[xc];
        gv = ((curr[xl] + curr[xr]) / 2 + (prev[xc] + next[xc]) / 2) / 2;
        bv = (prev[xl] + prev[xr] + next[xl] + next[xr]) / 4;
    } else if (is_even_row && !is_even_col) {
        gv = curr[xc];
        rv = (curr[xl] + curr[xr]) / 2;
        bv = (prev[xc] + next[xc]) / 2;
    } else if (!is_even_row && is_even_col) {
        gv = curr[xc];
        bv = (curr[xl] + curr[xr]) / 2;
        rv = (prev[xc] + next[xc]) / 2;
    } else {
        bv = curr[xc];
        gv = ((curr[xl] + curr[xr]) / 2 + (prev[xc] + next[xc]) / 2) / 2;
        rv = (prev[xl] + prev[xr] + next[xl] + next[xr]) / 4;
    }
    out[0] = (uint16_t)iclampi(rv, 0, 65535);
    out[1] = (uint16_t)iclampi(gv, 0, 65535);
    out[2] = (uint16_t)iclampi(bv, 0, 65535);
}

/* ----------------------------------------------------- exposure-norm luma */

static int build_norm_luma(bayer_store_t *b, int layer, int ds, int black, int white,
                           double exposure, uint8_t *plane, int pw, int ph,
                           uint16_t *rows) {
    int py, px, k, j;
    double inv_range = (white > black) ? (1.0 / (double)(white - black)) : 1.0;
    double inv_exp = exposure > 0.0 ? (1.0 / exposure) : 1.0;

    if (ds == 1) {
        for (py = 0; py < ph; py++) {
            int yprev = py > 0 ? py - 1 : 0;
            int ynext = py + 1 < b->h ? py + 1 : b->h - 1;
            if (bs_get(b, layer, yprev, 0, b->w, rows) != 0 ||
                bs_get(b, layer, py, 0, b->w, rows + (size_t)b->w) != 0 ||
                bs_get(b, layer, ynext, 0, b->w, rows + (size_t)2u * (size_t)b->w) != 0)
                return -1;
            for (px = 0; px < pw; px++) {
                uint16_t rgb[3];
                double r, g, bl, lum;
                demosaic_px(rows, rows + b->w, rows + 2u * (size_t)b->w,
                            px, py, 0, b->w, rgb);
                r = clampd(((double)rgb[0] - black) * inv_range, 0.0, 1.0);
                g = clampd(((double)rgb[1] - black) * inv_range, 0.0, 1.0);
                bl = clampd(((double)rgb[2] - black) * inv_range, 0.0, 1.0);
                lum = clampd((0.25 * r + 0.50 * g + 0.25 * bl) * inv_exp, 0.0, 1.0);
                plane[(size_t)py * (size_t)pw + (size_t)px] =
                    sl_linear_to_srgb8((fx_t)llround(lum * 65536.0));
            }
        }
        return 0;
    }

    for (py = 0; py < ph; py++) {
        for (k = 0; k < ds; k++) {
            if (bs_get(b, layer, py * ds + k, 0, b->w,
                       rows + (size_t)k * (size_t)b->w) != 0)
                return -1;
        }
        for (px = 0; px < pw; px++) {
            double sum = 0.0;
            int cnt = ds * ds;
            for (k = 0; k < ds; k++) {
                const uint16_t *p = rows + (size_t)k * (size_t)b->w + (size_t)px * (size_t)ds;
                for (j = 0; j < ds; j++) {
                    double s = ((double)p[j] - black) * inv_range;
                    if (s < 0.0) s = 0.0;
                    if (s > 1.0) s = 1.0;
                    sum += s;
                }
            }
            {
                double lum = clampd((sum / (double)cnt) * inv_exp, 0.0, 1.0);
                plane[(size_t)py * (size_t)pw + (size_t)px] =
                    sl_linear_to_srgb8((fx_t)llround(lum * 65536.0));
            }
        }
    }
    return 0;
}

/* ----------------------------------------------------- runtime job context */

typedef struct {
    const hdr_seq_job_t *job;
    hdr_seq_report_t *rep;
    int w, h;
    bayer_store_t bayer;
    int nused;
    int *used;
    /* Scratch row buffers for HDR source adapter */
    uint16_t *row_prev;
    uint16_t *row_curr;
    uint16_t *row_next;
    /* Reference WB + CCM in double linear */
    double wb[3];
    double ccm[9];
    /* Band output state */
    sl_hdr_config_t hcfg;
    int band_y0;
    int band_h;
    int fmt_kind;            /* 0=jpeg, 1=tiff8, 2=tiff16, 3=dng */
    double dng_scale;
    uint8_t *band8;
    uint16_t *band16;
} hdr_run_ctx_t;

static int hdr_read_raw_warped(hdr_run_ctx_t *c, int layer, const hdr_seq_frame_t *r,
                               int y, int x0, int count, uint16_t *dst) {
    int x, ch;
    uint16_t b4[4][4];
    for (x = 0; x < count; x++) {
        double sx, sy, fx, fy;
        int ix, iy, ix1, iy1, cy0, cy1, cx0, cx1, ry;
        uint16_t c00[3], c10[3], c01[3], c11[3];
        hdr_src_pos(r, (double)(x0 + x), (double)y, &sx, &sy);
        sx = clampd(sx, 0.0, (double)(c->w - 1));
        sy = clampd(sy, 0.0, (double)(c->h - 1));
        ix = (int)floor(sx);
        iy = (int)floor(sy);
        fx = sx - (double)ix;
        fy = sy - (double)iy;
        ix1 = ix + 1 < c->w ? ix + 1 : ix;
        iy1 = iy + 1 < c->h ? iy + 1 : iy;

        cx0 = ix > 0 ? ix - 1 : 0;
        cx1 = ix1 + 1 < c->w ? ix1 + 1 : c->w - 1;
        cy0 = iy > 0 ? iy - 1 : 0;
        cy1 = iy1 + 1 < c->h ? iy1 + 1 : c->h - 1;
        {
            int span = cx1 - cx0 + 1;
            int rows_n = cy1 - cy0 + 1;
            if (span > 4) span = 4;
            if (rows_n > 4) rows_n = 4;
            for (ry = 0; ry < rows_n; ry++) {
                if (bs_get(&c->bayer, layer, cy0 + ry, cx0, span, b4[ry]) != 0)
                    return -1;
            }
            {
                int r_prev0 = (iy > 0 ? iy - 1 : 0) - cy0;
                int r_curr0 = iy - cy0;
                int r_next0 = (iy + 1 < c->h ? iy + 1 : c->h - 1) - cy0;
                int r_prev1 = (iy1 > 0 ? iy1 - 1 : 0) - cy0;
                int r_curr1 = iy1 - cy0;
                int r_next1 = (iy1 + 1 < c->h ? iy1 + 1 : c->h - 1) - cy0;
                demosaic_px(b4[r_prev0], b4[r_curr0], b4[r_next0], ix, iy, cx0, c->w, c00);
                demosaic_px(b4[r_prev0], b4[r_curr0], b4[r_next0], ix1, iy, cx0, c->w, c10);
                demosaic_px(b4[r_prev1], b4[r_curr1], b4[r_next1], ix, iy1, cx0, c->w, c01);
                demosaic_px(b4[r_prev1], b4[r_curr1], b4[r_next1], ix1, iy1, cx0, c->w, c11);
            }
        }
        for (ch = 0; ch < 3; ch++) {
            double top = (double)c00[ch] + ((double)c10[ch] - (double)c00[ch]) * fx;
            double bot = (double)c01[ch] + ((double)c11[ch] - (double)c01[ch]) * fx;
            double v = top + (bot - top) * fy;
            dst[(size_t)x * 3u + (size_t)ch] = (uint16_t)iclampi((int)floor(v + 0.5), 0, 65535);
        }
    }
    return 0;
}

static int hdr_read_raw_row(void *vctx, int frame, int y, int x0, int count,
                            uint16_t *dst) {
    hdr_run_ctx_t *c = (hdr_run_ctx_t *)vctx;
    int layer = c->used[frame];
    const hdr_seq_frame_t *r = &c->rep->frames[layer];
    int col0, col1, span, yprev, ynext, x;

    if (r->warp) return hdr_read_raw_warped(c, layer, r, y, x0, count, dst);

    col0 = x0 > 0 ? x0 - 1 : 0;
    col1 = (x0 + count < c->w) ? (x0 + count) : (c->w - 1);
    span = col1 - col0 + 1;
    yprev = y > 0 ? y - 1 : 0;
    ynext = y + 1 < c->h ? y + 1 : c->h - 1;

    if (bs_get(&c->bayer, layer, yprev, col0, span, c->row_prev) != 0 ||
        bs_get(&c->bayer, layer, y,     col0, span, c->row_curr) != 0 ||
        bs_get(&c->bayer, layer, ynext, col0, span, c->row_next) != 0)
        return -1;

    for (x = 0; x < count; x++) {
        demosaic_px(c->row_prev, c->row_curr, c->row_next,
                    x0 + x, y, col0, c->w, dst + (size_t)x * 3u);
    }
    return 0;
}

static int hdr_write_radiance(void *vctx, int tx, int ty, int tw, int th,
                              const double *rad) {
    hdr_run_ctx_t *c = (hdr_run_ctx_t *)vctx;
    int y, x;
    for (y = 0; y < th; y++) {
        int by = ty + y - c->band_y0;
        if (by < 0 || by >= c->band_h) return -1;
        for (x = 0; x < tw; x++) {
            const double *p = rad + ((size_t)y * (size_t)tw + (size_t)x) * 3u;
            size_t di = ((size_t)by * (size_t)c->w + (size_t)(tx + x)) * 3u;
            if (c->fmt_kind == 3) {
                /* Linear DNG: un-white-balanced scene radiance scaled by dng_scale */
                double inv = c->dng_scale > 0.0 ? (1.0 / c->dng_scale) : 1.0;
                int ch;
                for (ch = 0; ch < 3; ch++) {
                    double v = clampd(p[ch] * inv, 0.0, 1.0);
                    c->band16[di + (size_t)ch] = (uint16_t)floor(v * 65535.0 + 0.5);
                }
            } else {
                /* Display output: ref WB + CCM in linear radiance -> tonemap_linear -> C2 sRGB */
                double r = p[0] * c->wb[0];
                double g = p[1] * c->wb[1];
                double b = p[2] * c->wb[2];
                double rr = c->ccm[0] * r + c->ccm[1] * g + c->ccm[2] * b;
                double gg = c->ccm[3] * r + c->ccm[4] * g + c->ccm[5] * b;
                double bb = c->ccm[6] * r + c->ccm[7] * g + c->ccm[8] * b;
                double tr = sl_hdr_tonemap_linear(&c->hcfg, rr > 0.0 ? rr : 0.0);
                double tg = sl_hdr_tonemap_linear(&c->hcfg, gg > 0.0 ? gg : 0.0);
                double tb = sl_hdr_tonemap_linear(&c->hcfg, bb > 0.0 ? bb : 0.0);
                fx_t fr = (fx_t)llround(tr * 65536.0);
                fx_t fg = (fx_t)llround(tg * 65536.0);
                fx_t fb = (fx_t)llround(tb * 65536.0);
                if (c->fmt_kind == 2) {
                    c->band16[di + 0] = sl_fx16_linear_to_srgb16(fr);
                    c->band16[di + 1] = sl_fx16_linear_to_srgb16(fg);
                    c->band16[di + 2] = sl_fx16_linear_to_srgb16(fb);
                } else {
                    c->band8[di + 0] = sl_linear_to_srgb8(fr);
                    c->band8[di + 1] = sl_linear_to_srgb8(fg);
                    c->band8[di + 2] = sl_linear_to_srgb8(fb);
                }
            }
        }
    }
    return 0;
}

/* ----------------------------------------------------- output streaming */

typedef struct {
    sl_jpeg_encoder_t *jpeg;
    sl_tiff_writer_t *tiff8;
    sl_hidpi_writer_t *hidpi;
    int w, h;
    sl_image *pv;
    uint32_t *rsum;
    uint32_t *rcnt;
    int pw, ph, cur_py;
    int failed;
} hdr_emit_t;

static void pv_flush(hdr_emit_t *e) {
    int x, ch;
    uint8_t *dst;
    if (!e->pv || e->cur_py < 0) return;
    dst = e->pv->data + (size_t)e->cur_py * (size_t)e->pw * 3u;
    for (x = 0; x < e->pw; x++) {
        uint32_t n = e->rcnt[x] ? e->rcnt[x] : 1u;
        for (ch = 0; ch < 3; ch++)
            dst[(size_t)x * 3u + (size_t)ch] = (uint8_t)((e->rsum[(size_t)x * 3u + (size_t)ch] + n / 2u) / n);
    }
    memset(e->rsum, 0, sizeof(uint32_t) * 3u * (size_t)e->pw);
    memset(e->rcnt, 0, sizeof(uint32_t) * (size_t)e->pw);
}

static void pv_accum8(hdr_emit_t *e, int y, const uint8_t *rgb, int w) {
    int x, py;
    if (!e->pv) return;
    py = (int)((long long)y * e->ph / e->h);
    if (py != e->cur_py) { pv_flush(e); e->cur_py = py; }
    for (x = 0; x < w; x++) {
        int px = (int)((long long)x * e->pw / e->w);
        e->rsum[(size_t)px * 3u + 0] += rgb[(size_t)x * 3u + 0];
        e->rsum[(size_t)px * 3u + 1] += rgb[(size_t)x * 3u + 1];
        e->rsum[(size_t)px * 3u + 2] += rgb[(size_t)x * 3u + 2];
        e->rcnt[px]++;
    }
}

static void pv_accum16(hdr_emit_t *e, int y, const uint16_t *rgb16, int w) {
    int x, py;
    if (!e->pv) return;
    py = (int)((long long)y * e->ph / e->h);
    if (py != e->cur_py) { pv_flush(e); e->cur_py = py; }
    for (x = 0; x < w; x++) {
        int px = (int)((long long)x * e->pw / e->w);
        e->rsum[(size_t)px * 3u + 0] += (uint32_t)((rgb16[(size_t)x * 3u + 0] + 128u) / 257u);
        e->rsum[(size_t)px * 3u + 1] += (uint32_t)((rgb16[(size_t)x * 3u + 1] + 128u) / 257u);
        e->rsum[(size_t)px * 3u + 2] += (uint32_t)((rgb16[(size_t)x * 3u + 2] + 128u) / 257u);
        e->rcnt[px]++;
    }
}

static int hdr_emit_row8(int y, const uint8_t *rgb, int width, void *user) {
    hdr_emit_t *e = (hdr_emit_t *)user;
    if (width != e->w) { e->failed = 1; return -1; }
    if (e->jpeg) sl_jpeg_row(e->jpeg, rgb);
    else if (sl_tiff_row(e->tiff8, rgb) != 0) { e->failed = 1; return -1; }
    pv_accum8(e, y, rgb, width);
    return 0;
}

static int hdr_emit_row16(int y, const uint16_t *rgb16, int width, void *user) {
    hdr_emit_t *e = (hdr_emit_t *)user;
    if (width != e->w) { e->failed = 1; return -1; }
    if (sl_hidpi_row(e->hidpi, rgb16) != 0) { e->failed = 1; return -1; }
    pv_accum16(e, y, rgb16, width);
    return 0;
}

/* ----------------------------------------------------- source path helper */

static int hdr_source_path(const hdr_seq_job_t *job, const char *dir, int i,
                           char *out, size_t cap, int *is_temp) {
    *is_temp = 0;
    if (!job->sln_path) {
        if (strlen(job->cr2_paths[i]) >= cap) return -1;
        strcpy(out, job->cr2_paths[i]);
        return 0;
    }
    if (snprintf(out, cap, "%s/hdr-src-%d.cr2", dir, i) >= (int)cap) return -1;
    remove(out);
    if (sln_extract(job->sln_path, job->sln_entries[i], out, NULL) != SLN_OK) return -2;
    *is_temp = 1;
    return 0;
}

/* ----------------------------------------------------- public entry point */

void hdr_seq_report_free(hdr_seq_report_t *rep) {
    if (!rep) return;
    free(rep->frames);
    rep->frames = NULL;
    rep->nframes = 0;
}

int hdr_seq_run(const hdr_seq_job_t *job, hdr_seq_report_t *rep,
                char *err, size_t errcap) {
    hdr_run_ctx_t c;
    hdr_emit_t e;
    sl_cr2_exif_t *exifs = NULL;
    int *blacks = NULL, *whites = NULL;
    fx_t (*wbs)[3] = NULL;
    sl_ccm_t *ccms = NULL;
    double *rel_exp = NULL;
    sl_hdr_frame_t *hf = NULL;
    uint8_t *ref_luma = NULL, *src_luma = NULL;
    uint16_t *luma_rows = NULL;
    void *reg_arena = NULL;
    sl_reg_tile_info *tiles = NULL;
    sl_fx_stream_t *fx8s = NULL;
    sl_film_stream_t *leg8s = NULL;
    sl_fx16_stream_t *fx16s = NULL;
    char work_dir[1100], src_path[1200];
    char *part = NULL;
    size_t B, reg_mem, hdr_mem, band_mem, emit_mem, phase, frame_window;
    int ds, i, k, ref, pw, ph, rc = -1, ok = 0;
    int work_dir_made = 0;
    static unsigned long g_hdr_seq_counter = 0;

    memset(&c, 0, sizeof c);
    memset(&e, 0, sizeof e);
    if (!rep) return hdr_fail(err, errcap, "missing HDR report");
    memset(rep, 0, sizeof *rep);
    if (err && errcap) err[0] = 0;
    sl_color_init();

    /* ---- policy & colour-space contract checks --------------------------- */
    if (!job || !job->out_path || !job->format || !job->work_root)
        return hdr_fail(err, errcap, "HDR reconstruction needs output path, format and work directory");
    if (job->n < SL_HDR_MIN_FRAMES || job->n > SL_HDR_MAX_FRAMES)
        return hdr_fail(err, errcap, "HDR reconstruction requires %d..%d exposures",
                        SL_HDR_MIN_FRAMES, SL_HDR_MAX_FRAMES);
    if (job->camera) {
        int pst;
        if (job->sln_path)
            return hdr_fail(err, errcap, "camera policy takes CR2 sources, not an SLN container");
        pst = sl_seq_check(job->n, SL_SEQ_OUT_CAMERA_DEVELOP);
        if (pst != SL_SEQ_OK) return hdr_fail(err, errcap, "%s", sl_seq_error_text(pst));
    }
    if (strcmp(job->format, "jpeg") == 0) c.fmt_kind = 0;
    else if (strcmp(job->format, "tiff") == 0) c.fmt_kind = 1;
    else if (strcmp(job->format, "tiff16") == 0) c.fmt_kind = 2;
    else if (strcmp(job->format, "dng") == 0) c.fmt_kind = 3;
    else return hdr_fail(err, errcap, "HDR output format must be jpeg, tiff, tiff16 or dng");

    if (c.fmt_kind == 3) {
        if (job->lut)
            return hdr_fail(err, errcap,
                            "a LUT grades display sRGB; a linear DNG stores scene-linear camera data");
        if (job->fx || job->legacy_film)
            return hdr_fail(err, errcap,
                            "film processing grades display sRGB; a linear DNG stores scene-linear camera data");
    }
    if (c.fmt_kind == 2 && job->legacy_film)
        return hdr_fail(err, errcap,
                        "the legacy film renderer is 8-bit; use the advanced film engine for 16-bit TIFF");
    if (!job->test_raw_source && !job->sln_path && !job->cr2_paths)
        return hdr_fail(err, errcap, "HDR reconstruction needs CR2 or SLN sources");
    if (job->sln_path && !job->sln_entries)
        return hdr_fail(err, errcap, "SLN HDR reconstruction needs entry numbers");

    c.job = job;
    c.rep = rep;
    ds = (job->reg_downsample == 2 || job->reg_downsample == 4) ? job->reg_downsample : 1;

    rep->frames = (hdr_seq_frame_t *)calloc((size_t)job->n, sizeof(hdr_seq_frame_t));
    rep->nframes = job->n;
    exifs = (sl_cr2_exif_t *)calloc((size_t)job->n, sizeof(sl_cr2_exif_t));
    blacks = (int *)calloc((size_t)job->n, sizeof(int));
    whites = (int *)calloc((size_t)job->n, sizeof(int));
    wbs = (fx_t (*)[3])calloc((size_t)job->n, sizeof(*wbs));
    ccms = (sl_ccm_t *)calloc((size_t)job->n, sizeof(sl_ccm_t));
    rel_exp = (double *)calloc((size_t)job->n, sizeof(double));
    c.used = (int *)calloc((size_t)job->n, sizeof(int));
    if (!rep->frames || !exifs || !blacks || !whites || !wbs || !ccms || !rel_exp || !c.used) {
        hdr_fail(err, errcap, "out of memory");
        goto done;
    }

    /* ---- transient work directory ---------------------------------------- */
    if (hdr_mkdir(job->work_root) != 0 && errno != EEXIST) {
        hdr_fail(err, errcap, "cannot create HDR work directory under %s", job->work_root);
        goto done;
    }
    snprintf(work_dir, sizeof work_dir, "%s/hdr-%lu-%lu",
             job->work_root, hdr_getpid(), ++g_hdr_seq_counter);
    if (hdr_mkdir(work_dir) != 0 && errno != EEXIST) {
        hdr_fail(err, errcap, "cannot create transient HDR directory");
        goto done;
    }
    work_dir_made = 1;

    /* ---- probe dimensions from exposure 0 -------------------------------- */
    if (job->test_raw_source) {
        uint16_t *probe_raw = NULL;
        sl_cr2_exif_t ex0;
        fx_t wb0[3];
        int b0 = 0, w0 = 4095;
        memset(&ex0, 0, sizeof ex0);
        if (job->test_raw_source(job->test_raw_user, 0, &c.w, &c.h, &b0, &w0, wb0, &ex0,
                                 &probe_raw) != 0 || !probe_raw || c.w < 4 || c.h < 4) {
            free(probe_raw);
            hdr_fail(err, errcap, "test RAW source 1 failed");
            goto done;
        }
        free(probe_raw);
        snprintf(rep->meta.model, sizeof rep->meta.model, "Synthetic HDR Sensor");
        rep->meta.source_bits = 12;
    } else {
        int is_temp = 0;
        sl_cr2_meta_t m0;
        if (job->sln_path) {
            sln_index_t idx;
            if (sln_validate(job->sln_path, &idx) != SLN_OK) {
                hdr_fail(err, errcap, "the SLN container is not complete and valid; recover it first");
                goto done;
            }
        }
        if (hdr_source_path(job, work_dir, 0, src_path, sizeof src_path, &is_temp) != 0 ||
            sl_cr2_parse_metadata(src_path, &m0) != 0 ||
            sl_cr2f_dims(src_path, job->cal, &c.w, &c.h) != 0) {
            if (is_temp) remove(src_path);
            hdr_fail(err, errcap, "exposure 1 is not a readable CR2");
            goto done;
        }
        if (is_temp) remove(src_path);
        rep->meta.source_bits = m0.bits_per_sample > 0 ? m0.bits_per_sample : 12;
        snprintf(rep->meta.model, sizeof rep->meta.model, "%.*s",
                 (int)sizeof m0.model - 1, m0.model);
        if (strncmp(m0.model, "Canon", 5) == 0)
            snprintf(rep->meta.make, sizeof rep->meta.make, "Canon");
    }
    rep->width = c.w;
    rep->height = c.h;

    /* ---- memory plan ----------------------------------------------------- */
    B = job->ram_budget ? job->ram_budget : (size_t)512u * 1024u * 1024u;
    pw = c.w / ds;
    ph = c.h / ds;
    if (pw < 64 || ph < 48) { ds = 1; pw = c.w; ph = c.h; }
    {
        sl_reg_params prm;
        sl_reg_params_default(&prm);
        prm.max_dim = 0;
        reg_mem = 2u * (size_t)pw * (size_t)ph +
                  sl_reg_arena_bytes(pw, ph, &prm, NULL, NULL) +
                  (size_t)(ds == 1 ? 3 : ds) * (size_t)c.w * sizeof(uint16_t) +
                  sizeof(sl_reg_tile_info) * SL_REG_MAX_TILES;
    }
    c.band_h = HDR_BAND_ROWS < c.h ? HDR_BAND_ROWS : c.h;
    hdr_mem = (B / 8u < (size_t)16u * 1024u * 1024u) ? (B / 8u) : ((size_t)16u * 1024u * 1024u);
    if (hdr_mem < 256u * 1024u) hdr_mem = 256u * 1024u;
    band_mem = (size_t)c.w * (size_t)c.band_h * (c.fmt_kind >= 2 ? 6u : 3u) +
               3u * (size_t)(c.w + 4) * sizeof(uint16_t);
    {
        int pvw = 0, pvh = 0;
        if (job->preview_path && c.fmt_kind != 3)
            bu_fit_dims(c.w, c.h, job->preview_w, job->preview_h, &pvw, &pvh);
        emit_mem = (c.fmt_kind == 2 && job->fx ? sl_fx16_stream_footprint(c.w, c.h, job->fx) : 0) +
                   (c.fmt_kind < 2 && job->fx ? sl_fx_stream_footprint(c.w, c.h, job->fx) : 0) +
                   (c.fmt_kind < 2 && !job->fx && job->legacy_film
                        ? sl_film_stream_footprint(c.w, c.h, job->legacy_film) : 0) +
                   (c.fmt_kind == 0 ? sl_jpeg_footprint(c.w) : 0) +
                   (size_t)pvw * (size_t)pvh * 3u + (size_t)pvw * 16u + 65536u;
    }
    phase = reg_mem;
    if (HDR_DEVELOP_RESERVE > phase) phase = HDR_DEVELOP_RESERVE;
    if (hdr_mem + band_mem + emit_mem > phase) phase = hdr_mem + band_mem + emit_mem;
    if (B <= HDR_FIXED_OVERHEAD + phase) {
        hdr_fail(err, errcap,
                 "RAM budget of %zu MiB is too small for HDR (needs more than %zu MiB)",
                 B >> 20, (HDR_FIXED_OVERHEAD + phase) >> 20);
        goto done;
    }
    frame_window = B - HDR_FIXED_OVERHEAD - phase;
    {
        size_t strip = (size_t)c.w * sizeof(uint16_t) * HDR_RAW_TILE_ROWS;
        size_t need = (size_t)job->n * 3u * strip + 65536u;
        if (frame_window < need) {
            hdr_fail(err, errcap,
                     "RAM budget of %zu MiB is too small for %d HDR exposures (needs at least %zu MiB)",
                     B >> 20, job->n,
                     (HDR_FIXED_OVERHEAD + phase + need + (1u << 20) - 1u) >> 20);
            goto done;
        }
    }
    rep->mem_frame_window = frame_window;
    rep->mem_registration = reg_mem;
    rep->mem_film = emit_mem;

    if (bs_open(&c.bayer, work_dir, c.w, c.h, job->n, frame_window) != 0) {
        hdr_fail(err, errcap, "cannot open HDR Bayer tile cache");
        goto done;
    }

    /* ---- stage 16-bit sensor frames into bounded Bayer tile store -------- */
    hdr_progress(job, 0.02, "decode");
    for (i = 0; i < job->n; i++) {
        int y;
        if (job->test_raw_source) {
            uint16_t *bayer_buf = NULL;
            int w2 = 0, h2 = 0;
            if (job->test_raw_source(job->test_raw_user, i, &w2, &h2,
                                     &blacks[i], &whites[i], wbs[i], &exifs[i],
                                     &bayer_buf) != 0 || !bayer_buf || w2 != c.w || h2 != c.h) {
                free(bayer_buf);
                hdr_fail(err, errcap, "test RAW source %d failed or mismatched dimensions", i + 1);
                goto done;
            }
            for (k = 0; k < 9; k++) ccms[i].m[k] = (k % 4 == 0) ? FX_ONE : 0;
            for (y = 0; y < c.h; y++) {
                if (bs_put_row(&c.bayer, i, y, bayer_buf + (size_t)y * (size_t)c.w) != 0) {
                    free(bayer_buf);
                    hdr_fail(err, errcap, "failed writing Bayer tile cache");
                    goto done;
                }
            }
            free(bayer_buf);
        } else {
            sl_cr2f_t cf;
            sl_raw_dev_opts_t ro;
            char cerr[256];
            int is_temp = 0, prc;
            prc = hdr_source_path(job, work_dir, i, src_path, sizeof src_path, &is_temp);
            if (prc != 0) {
                hdr_fail(err, errcap, prc == -2
                         ? "SLN entry %u failed its checksum or could not be extracted"
                         : "source path too long",
                         job->sln_path ? job->sln_entries[i] : (unsigned)i);
                goto done;
            }
            (void)sl_cr2_exif_read(src_path, &exifs[i]);
            if (sl_cr2f_load(src_path, job->cal, &cf, cerr, sizeof cerr) != 0) {
                if (is_temp) remove(src_path);
                hdr_fail(err, errcap, "exposure %d decode failed: %s", i + 1, cerr);
                goto done;
            }
            if (is_temp) remove(src_path);
            if (cf.width != c.w || cf.height != c.h) {
                sl_cr2f_free(&cf);
                hdr_fail(err, errcap, "exposure %d has different dimensions", i + 1);
                goto done;
            }
            blacks[i] = cf.black;
            whites[i] = cf.white;
            sl_raw_dev_defaults(&ro, &cf.meta);
            wbs[i][0] = ro.wb_r; wbs[i][1] = ro.wb_g; wbs[i][2] = ro.wb_b;
            ccms[i] = ro.ccm;
            for (y = 0; y < c.h; y++) {
                if (bs_put_row(&c.bayer, i, y, sl_cr2f_row(&cf, y)) != 0) {
                    sl_cr2f_free(&cf);
                    hdr_fail(err, errcap, "failed writing Bayer tile cache");
                    goto done;
                }
            }
            sl_cr2f_free(&cf);
        }
        hdr_progress(job, 0.02 + 0.28 * (double)(i + 1) / (double)job->n, "decode");
    }

    /* ---- exposure ratios & reference selection --------------------------- */
    if (job->explicit_exposures) {
        rep->explicit_exposures_used = 1;
        for (i = 0; i < job->n; i++) {
            if (!(job->explicit_exposures[i] > 0.0) || !isfinite(job->explicit_exposures[i])) {
                hdr_fail(err, errcap, "explicit exposure #%d must be positive and finite", i + 1);
                goto done;
            }
        }
        if (job->reference >= 0 && job->reference < job->n) {
            ref = job->reference;
        } else {
            double sum_log = 0.0, mean_log, best_d = 1e99;
            for (i = 0; i < job->n; i++)
                sum_log += log(job->explicit_exposures[i]);
            mean_log = sum_log / (double)job->n;
            ref = 0;
            for (i = 0; i < job->n; i++) {
                double d = fabs(log(job->explicit_exposures[i]) - mean_log);
                if (d < best_d) { best_d = d; ref = i; }
            }
        }
        for (i = 0; i < job->n; i++)
            rel_exp[i] = (i == ref) ? 1.0 : (job->explicit_exposures[i] / job->explicit_exposures[ref]);
    } else {
        if (job->reference >= 0 && job->reference < job->n) {
            ref = job->reference;
        } else {
            /* Pick middle-exposed frame using EXIF exposure values. */
            double tmp_e[SL_HDR_MAX_FRAMES];
            if (sl_cr2_exif_relative_exposures(exifs, job->n, 0, tmp_e,
                                               &rep->aperture_assumed, err, errcap) != 0)
                goto done;
            /* Pick frame closest to geometric mean of bracket exposures. */
            double sum_log = 0.0, mean_log, best_d = 1e99;
            for (i = 0; i < job->n; i++) sum_log += log(tmp_e[i]);
            mean_log = sum_log / (double)job->n;
            ref = 0;
            for (i = 0; i < job->n; i++) {
                double d = fabs(log(tmp_e[i]) - mean_log);
                if (d < best_d) { best_d = d; ref = i; }
            }
        }
        if (sl_cr2_exif_relative_exposures(exifs, job->n, ref, rel_exp,
                                           &rep->aperture_assumed, err, errcap) != 0)
            goto done;
    }
    rep->reference = ref;
    for (i = 0; i < job->n; i++) {
        rep->frames[i].exposure = rel_exp[i];
        rep->frames[i].ev = log(rel_exp[i]) / log(2.0);
        rep->frames[i].exposure_seconds = exifs[i].has_shutter ? exifs[i].exposure_seconds : 0.0;
        rep->frames[i].fnumber = exifs[i].has_fnumber ? exifs[i].fnumber : 0.0;
        rep->frames[i].iso = exifs[i].has_iso ? exifs[i].iso : 0;
    }

    /* Reference WB, CCM & EXIF metadata */
    c.wb[0] = (double)wbs[ref][0] / (double)FX_ONE;
    c.wb[1] = (double)wbs[ref][1] / (double)FX_ONE;
    c.wb[2] = (double)wbs[ref][2] / (double)FX_ONE;
    for (k = 0; k < 9; k++) c.ccm[k] = (double)ccms[ref].m[k] / (double)FX_ONE;
    rep->meta.black_level = blacks[ref];
    rep->meta.white_level = whites[ref];
    rep->meta.wb_r_q16 = (unsigned)wbs[ref][0];
    rep->meta.wb_g_q16 = (unsigned)wbs[ref][1];
    rep->meta.wb_b_q16 = (unsigned)wbs[ref][2];
    rep->meta.exposure_seconds = exifs[ref].has_shutter ? exifs[ref].exposure_seconds : 0.0;
    rep->meta.fnumber = exifs[ref].has_fnumber ? exifs[ref].fnumber : 0.0;
    rep->meta.iso = exifs[ref].has_iso ? exifs[ref].iso : 0;
    if (exifs[ref].captured_at[0])
        snprintf(rep->meta.captured_at, sizeof rep->meta.captured_at, "%s", exifs[ref].captured_at);
    if (!job->sln_path && job->cr2_paths && job->cr2_paths[ref]) {
        const char *base = job->cr2_paths[ref];
        const char *s1 = strrchr(base, '/');
        const char *s2 = strrchr(base, '\\');
        if (s1 && s1 + 1 > base) base = s1 + 1;
        if (s2 && s2 + 1 > base) base = s2 + 1;
        snprintf(rep->meta.source_name, sizeof rep->meta.source_name, "%s", base);
    }

    /* ---- exposure-normalized registration -------------------------------- */
    hdr_progress(job, 0.32, "register");
    {
        sl_reg_params prm;
        size_t arena_bytes;
        sl_reg_params_default(&prm);
        prm.max_dim = 0;
        /* sl_reg_estimate needs >= 8 textured tiles to fit rotation and
         * confidence, and a denser grid keeps a moving subject from dominating
         * the motion fraction. Shrink the tile on small registration planes
         * (proxy sequences, tests) so the tile grid still covers the image. */
        while (prm.tile > 16 &&
               (pw / prm.tile) * (ph / prm.tile) < 32)
            prm.tile /= 2;
        arena_bytes = sl_reg_arena_bytes(pw, ph, &prm, NULL, NULL);
        ref_luma = (uint8_t *)malloc((size_t)pw * (size_t)ph);
        src_luma = (uint8_t *)malloc((size_t)pw * (size_t)ph);
        luma_rows = (uint16_t *)malloc((size_t)(ds == 1 ? 3 : ds) * (size_t)c.w * sizeof(uint16_t));
        reg_arena = malloc(arena_bytes ? arena_bytes : 1u);
        tiles = (sl_reg_tile_info *)malloc(sizeof(sl_reg_tile_info) * SL_REG_MAX_TILES);
        if (!arena_bytes || !ref_luma || !src_luma || !luma_rows || !reg_arena || !tiles) {
            hdr_fail(err, errcap, "out of memory for HDR registration");
            goto done;
        }
        if (build_norm_luma(&c.bayer, ref, ds, blacks[ref], whites[ref], rel_exp[ref],
                            ref_luma, pw, ph, luma_rows) != 0) {
            hdr_fail(err, errcap, "Bayer tile cache read failed during registration");
            goto done;
        }
        for (i = 0; i < job->n; i++) {
            hdr_seq_frame_t *fr = &rep->frames[i];
            sl_reg_result res;
            seq_frame_reg_t tmp_reg;
            memset(&tmp_reg, 0, sizeof tmp_reg);
            if (i == ref) {
                memset(&res, 0, sizeof res);
                res.confidence = 1000;
                res.accepted = 1;
                seq_reg_from_result(&tmp_reg, &res, NULL, 0, pw, ph, ds);
                fr->tx = tmp_reg.tx; fr->ty = tmp_reg.ty;
                fr->theta = tmp_reg.theta; fr->cx = tmp_reg.cx; fr->cy = tmp_reg.cy;
                fr->confidence = 1000;
                fr->is_reference = 1;
                fr->used = 1;
                continue;
            }
            if (build_norm_luma(&c.bayer, i, ds, blacks[i], whites[i], rel_exp[i],
                                src_luma, pw, ph, luma_rows) != 0) {
                hdr_fail(err, errcap, "Bayer tile cache read failed during registration");
                goto done;
            }
            memset(tiles, 0, sizeof(sl_reg_tile_info) * SL_REG_MAX_TILES);
            if (sl_reg_estimate(ref_luma, pw, src_luma, pw, pw, ph, &prm,
                                reg_arena, arena_bytes, &res, tiles, SL_REG_MAX_TILES) != 0) {
                fr->reason = "registration failed";
                continue;
            }
            /* In an exposure bracket, local moving content and clipped
             * highlights inflate the whole-plane residual, so the estimator's
             * confidence can fall below its normal-sequence threshold even
             * when the geometric fit is well supported. Accept such frames on
             * the robust tile evidence; sl_hdr deghosts the moving tiles and
             * weights each frame's samples. */
            if (!res.accepted && res.textured >= 8 && res.inliers >= 8)
                res.accepted = 1;
            for (k = 0; k < SL_REG_MAX_TILES && tiles[k].w > 0; k++) {}
            seq_reg_from_result(&tmp_reg, &res, tiles, k, pw, ph, ds);
            fr->tx = tmp_reg.tx; fr->ty = tmp_reg.ty;
            fr->theta = tmp_reg.theta; fr->cx = tmp_reg.cx; fr->cy = tmp_reg.cy;
            fr->confidence = tmp_reg.confidence;
            fr->motion_milli = tmp_reg.motion_milli;
            fr->textured = tmp_reg.textured;
            fr->inliers = tmp_reg.inliers;
            fr->ntiles = tmp_reg.ntiles;
            fr->moving_tiles = 0;
            for (k = 0; k < tmp_reg.ntiles; k++) {
                fr->tiles[k] = tmp_reg.tiles[k];
                if (fr->tiles[k].moving) fr->moving_tiles++;
            }
            if (!res.accepted) {
                fr->reason = res.confidence < prm.min_confidence ? "low registration confidence"
                           : res.motion_milli > prm.max_motion_milli ? "too much local motion"
                           : "too little texture to register";
                continue;
            }
            fr->used = 1;
            hdr_progress(job, 0.32 + 0.12 * (double)(i + 1) / (double)job->n, "register");
        }
        free(ref_luma); ref_luma = NULL;
        free(src_luma); src_luma = NULL;
        free(luma_rows); luma_rows = NULL;
        free(reg_arena); reg_arena = NULL;
        free(tiles); tiles = NULL;
    }

    c.used[c.nused++] = ref;
    for (i = 0; i < job->n; i++)
        if (i != ref && rep->frames[i].used) c.used[c.nused++] = i;
    rep->frames_used = c.nused;
    rep->meta.frames = c.nused;
    if (c.nused < SL_HDR_MIN_FRAMES) {
        hdr_fail(err, errcap,
                 "HDR registration accepted %d of %d exposures; at least %d matching frames are needed",
                 c.nused, job->n, SL_HDR_MIN_FRAMES);
        goto done;
    }

    /* ---- configure sl_hdr frames and DNG headroom scale ------------------ */
    hf = (sl_hdr_frame_t *)calloc((size_t)c.nused, sizeof(sl_hdr_frame_t));
    if (!hf) { hdr_fail(err, errcap, "out of memory"); goto done; }
    {
        double min_exp = 1.0;
        for (k = 0; k < c.nused; k++) {
            int idx = c.used[k];
            hdr_seq_frame_t *fr = &rep->frames[idx];
            int64_t wq;
            sl_hdr_frame_init(&hf[k]);
            hf[k].exposure = fr->exposure;
            hf[k].black_level = (double)blacks[idx];
            hf[k].white_level = (double)whites[idx];
            wq = (int64_t)fr->confidence * FX_ONE / 1000;
            /* A frame accepted on geometric tile evidence still carries valid
             * shadow detail when moving content or clipping depresses its
             * whole-plane confidence; keep a substantial weight floor so the
             * bracket's exposure range is actually used. */
            if (wq < FX_ONE / 2) wq = FX_ONE / 2;
            if (wq > FX_ONE) wq = FX_ONE;
            hf[k].weight = (fx_t)wq;
            hf[k].accepted = 1;
            hf[k].tiles = fr->ntiles > 0 ? fr->tiles : NULL;
            hf[k].tile_count = fr->ntiles;
            if (k > 0 && hdr_rot_extent(fr, c.w, c.h) > SEQ_ROT_EPS_PX) {
                fr->warp = 1;
                hf[k].dx = 0.0;
                hf[k].dy = 0.0;
            } else {
                fr->warp = 0;
                hf[k].dx = fr->tx;
                hf[k].dy = fr->ty;
            }
            if (fr->exposure < min_exp) min_exp = fr->exposure;
        }
        c.dng_scale = (min_exp > 0.0 && min_exp < 1.0) ? (1.0 / min_exp) : 1.0;
        rep->dng_scale = c.dng_scale;
        rep->dng_baseline_ev = (log(c.dng_scale) / log(2.0)) + job->push_ev;
        rep->meta.exposure_bias_ev = (c.fmt_kind == 3) ? rep->dng_baseline_ev : job->push_ev;
    }

    sl_hdr_config_init(&c.hcfg, c.w, c.h, c.nused);
    c.hcfg.policy = job->camera ? SL_HDR_POLICY_CAMERA : SL_HDR_POLICY_DESKTOP;
    c.hcfg.ref_frame = 0;
    c.hcfg.ram_budget = hdr_mem;
    c.hcfg.enable_alignment = 1;
    c.hcfg.enable_deghost = job->enable_deghost ? 1 : 0;
    c.hcfg.enable_motion_tiles = job->enable_motion_tiles ? 1 : 0;
    if (job->deghost_k > 0.0) c.hcfg.deghost_k = job->deghost_k;
    if (job->deghost_rel > 0.0) c.hcfg.deghost_rel = job->deghost_rel;
    c.hcfg.tonemap = job->tonemap;
    c.hcfg.tonemap_exposure = pow(2.0, clampd(job->tonemap_exposure_ev, -6.0, 6.0));
    c.hcfg.tonemap_white = (job->tonemap_white > 0.0 && isfinite(job->tonemap_white))
                           ? job->tonemap_white : 4.0;
    c.hcfg.tonemap_gamma = 1.0;
    c.hcfg.output_display = 0;

    /* ---- allocate row/band scratch and open output streams --------------- */
    c.row_prev = (uint16_t *)malloc((size_t)(c.w + 4) * sizeof(uint16_t));
    c.row_curr = (uint16_t *)malloc((size_t)(c.w + 4) * sizeof(uint16_t));
    c.row_next = (uint16_t *)malloc((size_t)(c.w + 4) * sizeof(uint16_t));
    if (c.fmt_kind >= 2)
        c.band16 = (uint16_t *)malloc((size_t)c.w * (size_t)c.band_h * 3u * sizeof(uint16_t));
    else
        c.band8 = (uint8_t *)malloc((size_t)c.w * (size_t)c.band_h * 3u);
    part = bu_part_path(job->out_path);
    if (!c.row_prev || !c.row_curr || !c.row_next || (!c.band8 && !c.band16) || !part) {
        hdr_fail(err, errcap, "out of memory for HDR output buffers");
        goto done;
    }

    e.w = c.w; e.h = c.h; e.cur_py = -1;
    if (job->preview_path && c.fmt_kind != 3) {
        bu_fit_dims(c.w, c.h, job->preview_w, job->preview_h, &e.pw, &e.ph);
        e.pv = sl_image_new(e.pw, e.ph);
        e.rsum = (uint32_t *)calloc((size_t)e.pw * 3u, sizeof(uint32_t));
        e.rcnt = (uint32_t *)calloc((size_t)e.pw, sizeof(uint32_t));
        if (!e.pv || !e.rsum || !e.rcnt) {
            hdr_fail(err, errcap, "out of memory for HDR output preview");
            goto done;
        }
    }

    if (c.fmt_kind == 0) {
        int q = iclampi(job->quality > 0 ? job->quality : 92, 1, 100);
        e.jpeg = sl_jpeg_begin(part, c.w, c.h, q, NULL);
        if (!e.jpeg) { hdr_fail(err, errcap, "cannot open JPEG output"); goto done; }
    } else if (c.fmt_kind == 1) {
        e.tiff8 = sl_tiff_begin(part, c.w, c.h);
        if (!e.tiff8) { hdr_fail(err, errcap, "cannot open TIFF output"); goto done; }
    } else {
        e.hidpi = sl_hidpi_begin(part, c.w, c.h,
                                 c.fmt_kind == 3 ? SL_HIDPI_DNG : SL_HIDPI_TIFF16,
                                 &rep->meta);
        if (!e.hidpi) { hdr_fail(err, errcap, "cannot open 16-bit HDR output"); goto done; }
    }

    if (c.fmt_kind == 2 && job->fx) {
        fx16s = sl_fx16_stream_new(c.w, c.h, job->fx, job->seed, hdr_emit_row16, &e);
        if (!fx16s) { hdr_fail(err, errcap, "cannot start 16-bit advanced film stream"); goto done; }
    } else if (c.fmt_kind < 2 && job->fx) {
        fx8s = sl_fx_stream_new(c.w, c.h, job->fx, job->seed, hdr_emit_row8, &e);
        if (!fx8s) { hdr_fail(err, errcap, "cannot start advanced film stream"); goto done; }
    } else if (c.fmt_kind < 2 && job->legacy_film) {
        leg8s = sl_film_stream_new(c.w, c.h, job->legacy_film, job->seed, hdr_emit_row8, &e);
        if (!leg8s) { hdr_fail(err, errcap, "cannot start film stream"); goto done; }
    }

    /* ---- band-by-band sl_hdr_process -> LUT -> film -> encode ------------ */
    hdr_progress(job, 0.46, "hdr");
    {
        sl_hdr_source_t hsrc;
        sl_hdr_sink_t hsink;
        int y0;
        hsrc.ctx = &c;
        hsrc.read_raw_row = hdr_read_raw_row;
        hsink.ctx = &c;
        hsink.write_radiance = hdr_write_radiance;
        hsink.write_display = NULL;

        for (y0 = 0; y0 < c.h; y0 += c.band_h) {
            int y1 = y0 + c.band_h < c.h ? y0 + c.band_h : c.h;
            int row, hrc;
            sl_hdr_stats_t bstats;
            c.band_y0 = y0;
            c.hcfg.y_begin = y0;
            c.hcfg.y_end = y1;
            hrc = sl_hdr_process(&c.hcfg, hf, &hsrc, &hsink, &bstats);
            if (hrc != SL_HDR_OK) {
                hdr_fail(err, errcap, "HDR reconstruction failed: %s", sl_hdr_error_text(hrc));
                goto done;
            }
            rep->hdr_samples += bstats.samples;
            rep->hdr_saturated += bstats.saturated;
            rep->hdr_rejected += bstats.rejected;
            rep->hdr_tiles += bstats.tiles;
            if (bstats.peak_working_bytes > rep->mem_hdr_working)
                rep->mem_hdr_working = bstats.peak_working_bytes;

            for (row = 0; row < y1 - y0; row++) {
                int y = y0 + row;
                int st;
                if (c.fmt_kind == 3) {
                    st = hdr_emit_row16(y, c.band16 + (size_t)row * (size_t)c.w * 3u, c.w, &e);
                } else if (c.fmt_kind == 2) {
                    uint16_t *r16 = c.band16 + (size_t)row * (size_t)c.w * 3u;
                    if (job->lut) sl_lutf_apply_u16(job->lut, r16, c.w);
                    st = fx16s ? sl_fx16_stream_push(fx16s, y, r16, c.w)
                               : hdr_emit_row16(y, r16, c.w, &e);
                } else {
                    uint8_t *r8 = c.band8 + (size_t)row * (size_t)c.w * 3u;
                    if (job->lut) sl_lutf_apply_u8(job->lut, r8, c.w);
                    if (fx8s) st = sl_fx_stream_push(fx8s, y, r8, c.w);
                    else if (leg8s) st = sl_film_stream_push(leg8s, y, r8, c.w);
                    else st = hdr_emit_row8(y, r8, c.w, &e);
                }
                if (st != 0 || e.failed) {
                    hdr_fail(err, errcap, "HDR output encode failed");
                    goto done;
                }
            }
            hdr_progress(job, 0.46 + 0.50 * (double)y1 / (double)c.h, "hdr");
        }
    }

    if (fx16s && (sl_fx16_stream_finish(fx16s) != 0 || e.failed)) {
        hdr_fail(err, errcap, "16-bit advanced film finish failed");
        goto done;
    }
    if (fx8s && (sl_fx_stream_finish(fx8s) != 0 || e.failed)) {
        hdr_fail(err, errcap, "advanced film finish failed");
        goto done;
    }
    if (leg8s && (sl_film_stream_finish(leg8s) != 0 || e.failed)) {
        hdr_fail(err, errcap, "film finish failed");
        goto done;
    }

    if (e.jpeg) { ok = sl_jpeg_end(e.jpeg); sl_jpeg_free(e.jpeg); e.jpeg = NULL; }
    else if (e.tiff8) { ok = sl_tiff_end(e.tiff8); e.tiff8 = NULL; }
    else if (e.hidpi) { ok = sl_hidpi_end(e.hidpi); e.hidpi = NULL; }
    if (!ok) {
        hdr_fail(err, errcap, "%s encode failed", job->format);
        goto done;
    }

    if (e.pv) {
        pv_flush(&e);
        if (bu_write_ppm_atomic(e.pv, job->preview_path) != 0) {
            hdr_fail(err, errcap, "cannot write HDR output preview");
            goto done;
        }
    }
    if (!bu_commit_file(part, job->out_path)) {
        hdr_fail(err, errcap, "cannot commit HDR output file");
        goto done;
    }
    rc = 0;

done:
    if (fx16s) sl_fx16_stream_free(fx16s);
    if (fx8s) sl_fx_stream_free(fx8s);
    if (leg8s) sl_film_stream_free(leg8s);
    if (e.jpeg) sl_jpeg_free(e.jpeg);
    if (e.tiff8) sl_tiff_abort(e.tiff8);
    if (e.hidpi) sl_hidpi_abort(e.hidpi);
    if (rc != 0 && part) remove(part);
    free(part);
    if (e.pv) sl_image_free(e.pv);
    free(e.rsum);
    free(e.rcnt);
    free(c.row_prev); free(c.row_curr); free(c.row_next);
    free(c.band8); free(c.band16);
    free(hf);
    free(ref_luma); free(src_luma); free(luma_rows); free(reg_arena); free(tiles);
    bs_close(&c.bayer);
    if (work_dir_made) hdr_rmdir(work_dir);
    free(exifs); free(blacks); free(whites); free(wbs); free(ccms);
    free(rel_exp); free(c.used);
    rep->peak_rss = hdr_peak_rss();
    return rc;
}
