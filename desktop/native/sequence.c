/* sequence.c - see sequence.h. GPLv2. Part of Silver Lantern. */
#include "sequence.h"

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
#include "sha256.h"
#include "sl_journal.h"
#include "sl_scratch.h"
#include "sl_seq_policy.h"
#include "sl_store_file.h"
#include "sln_format.h"
#include "tiff_writer.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <direct.h>
#define seq_mkdir(p) _mkdir(p)
#define seq_rmdir(p) _rmdir(p)
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#define seq_mkdir(p) mkdir((p), 0777)
#define seq_rmdir(p) rmdir(p)
#endif

#define SEQ_FRAME_TILE_ROWS 16
#define SEQ_MF_BAND_ROWS    64
#define SEQ_FIXED_OVERHEAD  (8u * 1024u * 1024u)  /* binary, libc, film LUTs, stacks */
#define SEQ_DEVELOP_RESERVE (8u * 1024u * 1024u)  /* engine streaming developer + CR2 reader */
#define SEQ_FRAMES_INSTANCE 0x5E01u
#define SEQ_OUTPUT_INSTANCE 0x5E02u
#define SEQ_JOB_ID          1
#define SEQ_VERSION         "sl-seq-v2"  /* v2: slice-correct CR2 frames */

/* ------------------------------------------------------------------ helpers */

static int seq_fail(char *err, size_t cap, const char *fmt, ...) {
    va_list ap;
    if (err && cap) {
        va_start(ap, fmt);
        vsnprintf(err, cap, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static void seq_progress(const seq_job_t *job, double p, const char *stage) {
    if (job->progress) job->progress(p, stage);
}

size_t seq_peak_rss(void) {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return (size_t)pmc.PeakWorkingSetSize;
    return 0;
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) return (size_t)ru.ru_maxrss * 1024u;
    return 0;
#endif
}

static uint64_t fnv1a(uint64_t h, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

static uint64_t fnv_int(uint64_t h, long long v) { return fnv1a(h, &v, sizeof v); }

/* Developed frame size, as the darkroom bridge reports it (slice-correct,
 * active-area crop, calibration). */
static int cr2_frame_dims(const seq_job_t *job, const char *path, int *w, int *h) {
    return sl_cr2f_dims(path, job->cal, w, h);
}

/* ----------------------------------------------------------------- adapters */

void seq_src_pos(const seq_frame_reg_t *r, double x, double y, double *sx, double *sy) {
    double c = cos(r->theta), s = sin(r->theta);
    double dx = x - r->cx, dy = y - r->cy;
    *sx = r->cx + r->tx + c * dx - s * dy;
    *sy = r->cy + r->ty + s * dx + c * dy;
}

double seq_rotation_extent(const seq_frame_reg_t *r, int w, int h) {
    double rx = r->cx > (double)w - r->cx ? r->cx : (double)w - r->cx;
    double ry = r->cy > (double)h - r->cy ? r->cy : (double)h - r->cy;
    /* |(R - I) v| = 2 |sin(theta/2)| |v| */
    return 2.0 * fabs(sin(r->theta * 0.5)) * sqrt(rx * rx + ry * ry);
}

void seq_mf_frame(const seq_frame_reg_t *r, int w, int h, sl_mf_frame_t *f, int *warp) {
    sl_mf_frame_init(f);
    if (seq_rotation_extent(r, w, h) <= SEQ_ROT_EPS_PX) {
        f->dx = (fx_t)llround(r->tx * 65536.0);
        f->dy = (fx_t)llround(r->ty * 65536.0);
        *warp = 0;
    } else {
        *warp = 1;  /* the source adapter applies the full transform */
    }
}

sl_sr_transform seq_sr_transform(const seq_frame_reg_t *r) {
    /* Frame point f (boundary coords) = cb + t + R(p - cb), so
     * p = R^T f + cb - R^T (cb + t), with cb = c + 0.5. */
    double c = cos(r->theta), s = sin(r->theta);
    double cbx = r->cx + 0.5, cby = r->cy + 0.5;
    double ux = cbx + r->tx, uy = cby + r->ty;
    sl_sr_transform t;
    t.a = c;  t.b = s;
    t.c = -s; t.d = c;
    t.tx = cbx - (c * ux + s * uy);
    t.ty = cby - (-s * ux + c * uy);
    return t;
}

void seq_reg_from_result(seq_frame_reg_t *r, const sl_reg_result *res,
                         const sl_reg_tile_info *tiles, int ntiles,
                         int pw, int ph, int ds) {
    int i;
    double half = (double)(ds - 1) * 0.5;
    r->tx = (double)res->dx_milli / 1000.0 * (double)ds;
    r->ty = (double)res->dy_milli / 1000.0 * (double)ds;
    r->theta = (double)res->rot_microrad * 1e-6;
    r->cx = (double)pw * 0.5 * (double)ds + half;
    r->cy = (double)ph * 0.5 * (double)ds + half;
    r->confidence = res->confidence;
    r->motion_milli = res->motion_milli;
    r->textured = res->textured;
    r->inliers = res->inliers;
    r->ntiles = 0;
    for (i = 0; i < ntiles && i < SL_REG_MAX_TILES; i++) {
        sl_reg_tile_info t = tiles[i];
        t.x *= ds; t.y *= ds; t.w *= ds; t.h *= ds;
        r->tiles[r->ntiles++] = t;
    }
}

/* ------------------------------------------------------- frame tile store */

typedef struct {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    int w, h, n, rows;
    size_t row_bytes;
    int io_error;
} frame_store_t;

static int fs_open(frame_store_t *f, const char *dir, int w, int h, int n, size_t window) {
    sl_scratch_cfg cfg;
    size_t tile_bytes;
    int tiles_per_frame, total;
    memset(f, 0, sizeof(*f));
    if (sl_file_store_init(&f->fs, dir) != SL_SCR_OK) return -1;
    f->st = sl_file_store_ops(&f->fs);
    f->w = w; f->h = h; f->n = n; f->rows = SEQ_FRAME_TILE_ROWS;
    f->row_bytes = (size_t)w * 3;
    tile_bytes = f->row_bytes * (size_t)f->rows;
    tiles_per_frame = (h + f->rows - 1) / f->rows;
    total = tiles_per_frame * n;
    memset(&cfg, 0, sizeof(cfg));
    cfg.image_w = w;
    cfg.image_h = h;
    cfg.tile_w = w;                 /* full-width strips: rows are contiguous */
    cfg.tile_h = f->rows;
    cfg.channels = 3;
    cfg.layers = n;
    cfg.ram_budget_bytes = window;
    cfg.max_files = SL_SCRATCH_MAX_FILES;
    cfg.max_file_bytes = (uint64_t)((total + SL_SCRATCH_MAX_FILES - 1) / SL_SCRATCH_MAX_FILES) *
                         (uint64_t)tile_bytes;
    cfg.prefetch_depth = 0;
    cfg.instance_id = SEQ_FRAMES_INSTANCE;
    return sl_scratch_open(&f->st, &cfg, &f->c) == SL_SCR_OK ? 0 : -1;
}

static void fs_close(frame_store_t *f) {
    if (f->c) sl_scratch_close(f->c, 1);
    f->c = NULL;
}

static int fs_put_row(frame_store_t *f, int frame, int y, const uint8_t *rgb) {
    int idx = sl_scratch_index(f->c, frame, 0, y / f->rows);
    uint8_t *px = NULL;
    if (idx < 0 || sl_scratch_tile(f->c, idx, SL_TILE_WRITE, &px) != SL_SCR_OK) return -1;
    memcpy(px + (size_t)(y % f->rows) * f->row_bytes, rgb, f->row_bytes);
    return sl_scratch_release(f->c, idx) == SL_SCR_OK ? 0 : -1;
}

static int fs_get(frame_store_t *f, int frame, int y, int x0, int count, uint8_t *rgb) {
    int idx;
    uint8_t *px = NULL;
    if (y < 0 || y >= f->h || x0 < 0 || count < 0 || x0 + count > f->w) return -1;
    idx = sl_scratch_index(f->c, frame, 0, y / f->rows);
    if (idx < 0 || sl_scratch_tile(f->c, idx, SL_TILE_READ, &px) != SL_SCR_OK) {
        f->io_error = 1;
        return -1;
    }
    memcpy(rgb, px + (size_t)(y % f->rows) * f->row_bytes + (size_t)x0 * 3, (size_t)count * 3);
    return sl_scratch_release(f->c, idx) == SL_SCR_OK ? 0 : -1;
}

/* ------------------------------------------------------------ the job ctx */

typedef struct {
    const seq_job_t *job;
    seq_report_t *rep;
    char *err;
    size_t errcap;
    int w, h, out_w, out_h;
    frame_store_t frames;
    int nused;
    int *used;                      /* used[k] = source index; used[0] = reference */
    /* fusion */
    sl_mf_config_t mf;
    sl_mf_frame_t *mff;
    sl_sr_frame *srf;
    sl_sr_reader *srr;
    struct sr_reader_ctx *srx;
    sl_sr_opts sro;
    int band_rows;
    uint8_t *band;                  /* pinned output tile while rendering */
    int band_y0;
    int band_index;
    int tile_done, tile_total;
    double last_progress;
    int force_cpu;                  /* a GPU tile failed; keep later bands on CPU */
    volatile int *cancel;           /* set only while a band is rendering */
    int cancelled;
    fx_t *warp_buf;                 /* source adapter scratch */
    uint8_t *row8;
    /* output */
    sl_file_store ofs;
    sl_store ost;
    sl_scratch *outc;
    sl_job *jnl;
} seq_ctx;

typedef struct sr_reader_ctx {
    seq_ctx *ctx;
    int layer;
    const seq_frame_reg_t *reg;
} sr_reader_ctx;

/* Bilinear sample of a frame at source position (sx, sy), linear Q16, edge-clamped
 * like the multiframe module. Reads two row segments from the store. */
static int warp_row(seq_ctx *c, int layer, const seq_frame_reg_t *r, int y, int x0,
                    int count, fx_t *dst) {
    int x;
    int w = c->w, h = c->h;
    uint8_t *a = c->row8, *b = c->row8 + 6;
    for (x = 0; x < count; x++) {
        double sx, sy, fx, fy;
        int ix, iy, ix1, iy1, ch;
        seq_src_pos(r, (double)(x0 + x), (double)y, &sx, &sy);
        if (sx < 0.0) sx = 0.0;
        if (sy < 0.0) sy = 0.0;
        if (sx > (double)(w - 1)) sx = (double)(w - 1);
        if (sy > (double)(h - 1)) sy = (double)(h - 1);
        ix = (int)floor(sx); iy = (int)floor(sy);
        fx = sx - ix; fy = sy - iy;
        ix1 = ix + 1 < w ? ix + 1 : ix;
        iy1 = iy + 1 < h ? iy + 1 : iy;
        if (fs_get(&c->frames, layer, iy, ix, ix1 - ix + 1, a) != 0) return -1;
        if (fs_get(&c->frames, layer, iy1, ix, ix1 - ix + 1, b) != 0) return -1;
        if (ix1 == ix) { memcpy(a + 3, a, 3); memcpy(b + 3, b, 3); }
        for (ch = 0; ch < 3; ch++) {
            double p00 = sl_srgb8_to_linear(a[ch]), p10 = sl_srgb8_to_linear(a[3 + ch]);
            double p01 = sl_srgb8_to_linear(b[ch]), p11 = sl_srgb8_to_linear(b[3 + ch]);
            double top = p00 + (p10 - p00) * fx, bot = p01 + (p11 - p01) * fx;
            dst[x * 3 + ch] = (fx_t)llround(top + (bot - top) * fy);
        }
    }
    return 0;
}

static int mf_read_row(void *vctx, int frame, int y, int x0, int count, fx_t *dst) {
    seq_ctx *c = (seq_ctx *)vctx;
    int layer = c->used[frame];
    const seq_frame_reg_t *r = &c->rep->regs[layer];
    int i;
    if (r->warp) return warp_row(c, layer, r, y, x0, count, dst);
    if (fs_get(&c->frames, layer, y, x0, count, c->row8) != 0) return -1;
    for (i = 0; i < count * 3; i++) dst[i] = sl_srgb8_to_linear(c->row8[i]);
    return 0;
}

static int mf_write_row(void *vctx, int y, int x0, int count, const fx_t *src) {
    seq_ctx *c = (seq_ctx *)vctx;
    uint8_t *row = c->band + ((size_t)(y - c->band_y0) * (size_t)c->out_w + (size_t)x0) * 3;
    int i;
    for (i = 0; i < count * 3; i++) row[i] = sl_linear_to_srgb8(src[i]);
    return 0;
}

/* Super-resolution reader: frame pixels from the store, confidence 0 inside the
 * registration's moving tiles (mapped to the reference grid), 255 elsewhere. */
static int sr_read_row(void *user, int y, int x0, int count, uint8_t *rgb, uint8_t *conf) {
    sr_reader_ctx *s = (sr_reader_ctx *)user;
    int x, i;
    if (fs_get(&s->ctx->frames, s->layer, y, x0, count, rgb) != 0) return -1;
    if (!conf) return 0;
    for (x = 0; x < count; x++) {
        /* frame -> reference: invert src(c + t + R(p - c)) */
        double cth = cos(s->reg->theta), sth = sin(s->reg->theta);
        double fx = (double)(x0 + x) - s->reg->cx - s->reg->tx;
        double fy = (double)y - s->reg->cy - s->reg->ty;
        double px = s->reg->cx + cth * fx + sth * fy;
        double py = s->reg->cy - sth * fx + cth * fy;
        uint8_t v = 255;
        for (i = 0; i < s->reg->ntiles; i++) {
            const sl_reg_tile_info *t = &s->reg->tiles[i];
            if (t->moving && px >= t->x && px < t->x + t->w && py >= t->y && py < t->y + t->h) {
                v = 0;
                break;
            }
        }
        conf[x] = v;
    }
    return 0;
}

static int sr_tile_cb(void *user, int x, int y, int w, int h, const uint8_t *rgb) {
    seq_ctx *c = (seq_ctx *)user;
    int row;
    if (c->cancel && *c->cancel) {
        c->cancelled = 1;
        return 1;
    }
    for (row = 0; row < h; row++)
        memcpy(c->band + ((size_t)(y - c->band_y0 + row) * (size_t)c->out_w + (size_t)x) * 3,
               rgb + (size_t)row * (size_t)w * 3, (size_t)w * 3);
    c->tile_done++;
    if (c->tile_total > 0 && c->rep->bands_total > 0) {
        double p = 0.45 + 0.43 *
                   (((double)c->band_index + (double)c->tile_done / (double)c->tile_total) /
                    (double)c->rep->bands_total);
        if (p >= c->last_progress + 0.01 || c->tile_done == c->tile_total) {
            char stage[64];
            c->last_progress = p;
            snprintf(stage, sizeof stage, "%s band %d/%d",
                     c->job->fusion == SEQ_FUSION_DENOISE ? "denoise" : "superres",
                     c->band_index + 1, c->rep->bands_total);
            seq_progress(c->job, p, stage);
        }
    }
    return 0;
}

static int render_band(void *vctx, sl_job *job, sl_scratch *cache, int tile, int *cancel) {
    seq_ctx *c = (seq_ctx *)vctx;
    uint8_t *px = NULL;
    int y0 = tile * c->band_rows;
    int y1 = y0 + c->band_rows < c->out_h ? y0 + c->band_rows : c->out_h;
    int rc;
    char stage[64];
    (void)job;
    if (cancel && *cancel) return SL_SCR_ECANCEL;
    if (sl_scratch_tile(cache, tile, SL_TILE_WRITE, &px) != SL_SCR_OK) return SL_SCR_EIO;
    c->band = px;
    c->band_y0 = y0;
    c->band_index = tile;
    c->tile_done = 0;
    c->tile_total = 0;
    c->last_progress = 0.45 + 0.43 * (double)tile / (double)(c->rep->bands_total > 0
                                                                 ? c->rep->bands_total
                                                                 : 1);
    if (c->job->fusion == SEQ_FUSION_DENOISE) {
        c->mf.y_begin = y0;
        c->mf.y_end = y1;
        rc = sl_mf_process(&c->mf, c->mff, &(sl_mf_source_t){c, mf_read_row},
                           &(sl_mf_sink_t){c, mf_write_row}) == SL_MF_OK ? 0 : -1;
    } else {
        sl_sr_stats st;
        int tw = c->sro.tile_w > 0 ? c->sro.tile_w : c->out_w;
        int th = c->sro.tile_h > 0 ? c->sro.tile_h : c->band_rows;
        c->sro.out_y0 = y0;
        c->sro.out_y1 = y1;
        if (c->force_cpu) c->sro.backend = SL_SR_BACKEND_CPU;
        c->tile_total = ((c->out_w + tw - 1) / tw) * ((y1 - y0 + th - 1) / th);
        c->cancelled = 0;
        c->cancel = cancel;
        memset(&st, 0, sizeof st);
        rc = sl_sr_reconstruct(c->srf, c->nused, c->job->scale, &c->sro,
                               sr_tile_cb, c, &st);
        c->cancel = NULL;
        if (st.backend[0]) {
            if (!c->rep->sr_backend[0] ||
                (!strcmp(st.backend, "cpu") && strcmp(c->rep->sr_backend, "cpu") != 0)) {
                snprintf(c->rep->sr_backend, sizeof c->rep->sr_backend, "%s", st.backend);
                if (st.backend_reason[0])
                    snprintf(c->rep->sr_backend_reason, sizeof c->rep->sr_backend_reason,
                             "%s", st.backend_reason);
            }
            if (st.device[0])
                snprintf(c->rep->sr_device, sizeof c->rep->sr_device, "%s", st.device);
            if (st.device_type[0])
                snprintf(c->rep->sr_device_type, sizeof c->rep->sr_device_type, "%s",
                         st.device_type);
            if (st.device_peak_bytes > c->rep->sr_device_peak)
                c->rep->sr_device_peak = st.device_peak_bytes;
            if (st.device_heap_bytes > c->rep->sr_device_heap)
                c->rep->sr_device_heap = st.device_heap_bytes;
            c->rep->sr_device_budget = st.device_budget_bytes;
            c->rep->sr_transfer_bytes += st.transfer_bytes;
            c->rep->sr_transfer_seconds += st.transfer_seconds;
            if (!strcmp(st.backend, "cpu") && c->job->sr_backend != SL_SR_BACKEND_CPU)
                c->force_cpu = 1;
        }
        if (c->cancelled) rc = -2;
    }
    sl_scratch_release(cache, tile);
    c->band = NULL;
    if (c->cancelled) return SL_SCR_ECANCEL;
    if (rc == -2) return SL_SCR_ECANCEL;
    if (rc != 0) return c->frames.io_error ? SL_SCR_EIO : SL_SCR_EINVAL;
    c->rep->bands_rendered++;
    snprintf(stage, sizeof stage, "%s band %d/%d",
             c->job->fusion == SEQ_FUSION_DENOISE ? "denoise" : "superres",
             tile + 1, c->rep->bands_total);
    {
        double done_p = 0.45 + 0.43 * (double)(tile + 1) / (double)c->rep->bands_total;
        /* The super-resolution tile callback reports finer progress; do not
         * repeat its final value when the band commits. */
        if (done_p > c->last_progress + 1e-9) {
            c->last_progress = done_p;
            seq_progress(c->job, done_p, stage);
        }
    }
    return SL_SCR_OK;
}

/* ------------------------------------------------------- staging + register */

typedef struct {
    frame_store_t *fs;
    int layer;
    int height;
    const seq_job_t *job;
    double lo, hi;
    int last_pct;
    int failed;
} develop_ctx;

static int develop_row(int row, const unsigned char *rgb, int width, void *user) {
    develop_ctx *d = (develop_ctx *)user;
    int pct;
    if (width != d->fs->w || row < 0 || row >= d->fs->h) { d->failed = 1; return -1; }
    if (fs_put_row(d->fs, d->layer, row, rgb) != 0) { d->failed = 1; return -1; }
    pct = (int)((double)(row + 1) * 100.0 / (double)d->height);
    if (pct >= d->last_pct + 5 || row + 1 == d->height) {
        d->last_pct = pct;
        seq_progress(d->job, d->lo + (d->hi - d->lo) * (double)(row + 1) / (double)d->height,
                     "develop");
    }
    return 0;
}

/* Path of source i: the CR2 itself, or a checksum-verified extraction of the
 * SLN entry into the job directory (removed after development). */
static int source_path(const seq_job_t *job, const char *dir, int i, char *out, size_t cap,
                       int *is_temp) {
    *is_temp = 0;
    if (!job->sln_path) {
        if (strlen(job->cr2_paths[i]) >= cap) return -1;
        strcpy(out, job->cr2_paths[i]);
        return 0;
    }
    if (snprintf(out, cap, "%s/src-%d.cr2", dir, i) >= (int)cap) return -1;
    remove(out);
    if (sln_extract(job->sln_path, job->sln_entries[i], out, NULL) != SLN_OK) return -2;
    *is_temp = 1;
    return 0;
}

static int build_luma(frame_store_t *f, int layer, int ds, uint8_t *plane, int pw, int ph,
                      uint8_t *rows) {
    int py, px, k, j;
    for (py = 0; py < ph; py++) {
        for (k = 0; k < ds; k++)
            if (fs_get(f, layer, py * ds + k, 0, f->w, rows + (size_t)k * f->row_bytes) != 0)
                return -1;
        for (px = 0; px < pw; px++) {
            unsigned sum = 0;
            for (k = 0; k < ds; k++) {
                const uint8_t *p = rows + (size_t)k * f->row_bytes + (size_t)px * ds * 3;
                for (j = 0; j < ds; j++, p += 3)
                    sum += (77u * p[0] + 150u * p[1] + 29u * p[2] + 128u) >> 8;
            }
            plane[(size_t)py * pw + px] = (uint8_t)((sum + (unsigned)(ds * ds) / 2) / (unsigned)(ds * ds));
        }
    }
    return 0;
}

static int register_frames(seq_ctx *c) {
    const seq_job_t *job = c->job;
    int ds = job->reg_downsample == 2 || job->reg_downsample == 4 ? job->reg_downsample : 1;
    int pw = c->w / ds, ph = c->h / ds, i, k;
    sl_reg_params prm;
    size_t arena_bytes;
    uint8_t *ref = NULL, *src = NULL, *rows = NULL;
    void *arena = NULL;
    sl_reg_tile_info *tiles = NULL;
    int rc = -1;

    sl_reg_params_default(&prm);
    prm.max_dim = 0;                 /* the plane is already bounded by `ds` */
    arena_bytes = sl_reg_arena_bytes(pw, ph, &prm, NULL, NULL);
    ref = (uint8_t *)malloc((size_t)pw * ph);
    src = (uint8_t *)malloc((size_t)pw * ph);
    rows = (uint8_t *)malloc(c->frames.row_bytes * (size_t)ds);
    arena = malloc(arena_bytes ? arena_bytes : 1);
    tiles = (sl_reg_tile_info *)malloc(sizeof(sl_reg_tile_info) * SL_REG_MAX_TILES);
    if (!arena_bytes || !ref || !src || !rows || !arena || !tiles) {
        seq_fail(c->err, c->errcap, "out of memory for registration");
        goto done;
    }
    if (build_luma(&c->frames, job->reference, ds, ref, pw, ph, rows) != 0) {
        seq_fail(c->err, c->errcap, "frame store read failed during registration");
        goto done;
    }
    for (i = 0; i < job->n; i++) {
        seq_frame_reg_t *r = &c->rep->regs[i];
        sl_reg_result res;
        if (i == job->reference) {
            memset(&res, 0, sizeof res);
            res.confidence = 1000;
            res.accepted = 1;
            seq_reg_from_result(r, &res, NULL, 0, pw, ph, ds);
            r->is_reference = 1;
            r->used = 1;
            continue;
        }
        if (build_luma(&c->frames, i, ds, src, pw, ph, rows) != 0) {
            seq_fail(c->err, c->errcap, "frame store read failed during registration");
            goto done;
        }
        memset(tiles, 0, sizeof(sl_reg_tile_info) * SL_REG_MAX_TILES);
        if (sl_reg_estimate(ref, pw, src, pw, pw, ph, &prm, arena, arena_bytes, &res,
                            tiles, SL_REG_MAX_TILES) != 0) {
            r->reason = "registration failed";
            continue;
        }
        for (k = 0; k < SL_REG_MAX_TILES && (tiles[k].w > 0); k++) {}
        seq_reg_from_result(r, &res, tiles, k, pw, ph, ds);
        if (!res.accepted) {
            r->reason = res.confidence < prm.min_confidence ? "low registration confidence"
                      : res.motion_milli > prm.max_motion_milli ? "too much local motion"
                      : "too little texture to register";
            continue;
        }
        r->used = 1;
        seq_progress(job, 0.36 + 0.08 * (double)(i + 1) / (double)job->n, "register");
    }
    rc = 0;
done:
    free(ref); free(src); free(rows); free(arena); free(tiles);
    return rc;
}

/* ------------------------------------------------------------- film/encode */

typedef struct {
    sl_jpeg_encoder_t *jpeg;
    sl_tiff_writer_t *tiff;
    int out_w, out_h;
    sl_image *pv;                   /* area-averaged preview, filled row by row */
    uint32_t *rsum;                 /* accumulation for preview row cur_py */
    uint32_t *rcnt;
    int pw, ph, cur_py;
    int failed;
    const seq_job_t *job;
} emit_ctx;

static void preview_flush(emit_ctx *e) {
    int x, ch;
    uint8_t *dst;
    if (e->cur_py < 0) return;
    dst = e->pv->data + (size_t)e->cur_py * e->pw * 3;
    for (x = 0; x < e->pw; x++) {
        uint32_t n = e->rcnt[x] ? e->rcnt[x] : 1;
        for (ch = 0; ch < 3; ch++) dst[x * 3 + ch] = (uint8_t)((e->rsum[x * 3 + ch] + n / 2) / n);
    }
    memset(e->rsum, 0, sizeof(uint32_t) * 3 * (size_t)e->pw);
    memset(e->rcnt, 0, sizeof(uint32_t) * (size_t)e->pw);
}

static int emit_row(int y, const unsigned char *rgb, int width, void *user) {
    emit_ctx *e = (emit_ctx *)user;
    int x;
    if (width != e->out_w) { e->failed = 1; return -1; }
    if (e->jpeg) sl_jpeg_row(e->jpeg, rgb);
    else if (sl_tiff_row(e->tiff, rgb) != 0) { e->failed = 1; return -1; }
    if (e->pv) {
        /* Rows arrive in order, so each preview row is complete when the next starts. */
        int py = (int)((long long)y * e->ph / e->out_h);
        if (py != e->cur_py) { preview_flush(e); e->cur_py = py; }
        for (x = 0; x < width; x++) {
            int px = (int)((long long)x * e->pw / e->out_w);
            e->rsum[px * 3] += rgb[x * 3];
            e->rsum[px * 3 + 1] += rgb[x * 3 + 1];
            e->rsum[px * 3 + 2] += rgb[x * 3 + 2];
            e->rcnt[px]++;
        }
    }
    if ((y & 63) == 0 || y + 1 == e->out_h)
        seq_progress(e->job, 0.88 + 0.11 * (double)(y + 1) / (double)e->out_h, "encode");
    return 0;
}

static int finish_output(seq_ctx *c) {
    const seq_job_t *job = c->job;
    emit_ctx e;
    sl_film_stream_t *fsx = NULL;
    sl_fx_stream_t *fxs = NULL;
    uint8_t *band = NULL;
    char *part = NULL;
    size_t band_bytes = sl_job_tile_bytes(c->jnl);
    int b, row, ok = 0, rc = -1;

    memset(&e, 0, sizeof e);
    e.out_w = c->out_w;
    e.out_h = c->out_h;
    e.job = job;
    e.cur_py = -1;
    part = bu_part_path(job->out_path);
    band = (uint8_t *)malloc(band_bytes);
    if (!part || !band) { seq_fail(c->err, c->errcap, "out of memory for output"); goto done; }
    if (job->preview_path) {
        bu_fit_dims(c->out_w, c->out_h, job->preview_w, job->preview_h, &e.pw, &e.ph);
        e.pv = sl_image_new(e.pw, e.ph);
        e.rsum = (uint32_t *)calloc((size_t)e.pw * 3, sizeof(uint32_t));
        e.rcnt = (uint32_t *)calloc((size_t)e.pw, sizeof(uint32_t));
        if (!e.pv || !e.rsum || !e.rcnt) { seq_fail(c->err, c->errcap, "out of memory for preview"); goto done; }
    }
    if (strcmp(job->format, "jpeg") == 0) {
        e.jpeg = sl_jpeg_begin(part, c->out_w, c->out_h, job->quality, NULL);
        if (!e.jpeg) { seq_fail(c->err, c->errcap, "cannot open JPEG output"); goto done; }
    } else {
        e.tiff = sl_tiff_begin(part, c->out_w, c->out_h);
        if (!e.tiff) { seq_fail(c->err, c->errcap, "cannot open TIFF output"); goto done; }
    }
    if (job->fx) {
        fxs = sl_fx_stream_new(c->out_w, c->out_h, job->fx, job->seed, emit_row, &e);
        if (!fxs) { seq_fail(c->err, c->errcap, "cannot start the advanced film renderer"); goto done; }
    } else if (job->film) {
        fsx = sl_film_stream_new(c->out_w, c->out_h, job->film, job->seed, emit_row, &e);
        if (!fsx) { seq_fail(c->err, c->errcap, "cannot start the film renderer"); goto done; }
    }
    seq_progress(job, 0.88, "film");
    for (b = 0; b < c->rep->bands_total; b++) {
        int y0 = b * c->band_rows;
        if (sl_job_read_output(c->jnl, b, band, band_bytes, NULL) != SL_SCR_OK) {
            seq_fail(c->err, c->errcap, "cannot read fused band %d from the journal", b);
            goto done;
        }
        for (row = 0; row < c->band_rows && y0 + row < c->out_h; row++) {
            uint8_t *rgb = band + (size_t)row * (size_t)c->out_w * 3;
            int st;
            if (job->lut) sl_lutf_apply_u8(job->lut, rgb, c->out_w);   /* C2 grade, then film */
            st = fxs ? sl_fx_stream_push(fxs, y0 + row, rgb, c->out_w)
                     : (fsx ? sl_film_stream_push(fsx, y0 + row, rgb, c->out_w)
                            : emit_row(y0 + row, rgb, c->out_w, &e));
            if (st != 0 || e.failed) { seq_fail(c->err, c->errcap, "encode failed"); goto done; }
        }
    }
    if (fxs && (sl_fx_stream_finish(fxs) != 0 || e.failed)) {
        seq_fail(c->err, c->errcap, "advanced film render failed");
        goto done;
    }
    if (fsx && (sl_film_stream_finish(fsx) != 0 || e.failed)) {
        seq_fail(c->err, c->errcap, "film render failed");
        goto done;
    }
    if (e.jpeg) { ok = sl_jpeg_end(e.jpeg); sl_jpeg_free(e.jpeg); e.jpeg = NULL; }
    else { ok = sl_tiff_end(e.tiff); e.tiff = NULL; }
    if (!ok) { seq_fail(c->err, c->errcap, "%s encode failed", job->format); goto done; }
    if (e.pv) {
        preview_flush(&e);
        if (bu_write_ppm_atomic(e.pv, job->preview_path) != 0) {
            seq_fail(c->err, c->errcap, "cannot write output preview");
            goto done;
        }
    }
    if (!bu_commit_file(part, job->out_path)) {
        seq_fail(c->err, c->errcap, "cannot replace output file");
        goto done;
    }
    rc = 0;
done:
    if (fxs) sl_fx_stream_free(fxs);
    if (fsx) sl_film_stream_free(fsx);
    if (e.jpeg) sl_jpeg_free(e.jpeg);
    if (e.tiff) sl_tiff_abort(e.tiff);
    if (rc != 0 && part) remove(part);
    free(part);
    free(band);
    if (e.pv) sl_image_free(e.pv);
    free(e.rsum);
    free(e.rcnt);
    return rc;
}

/* --------------------------------------------------------------- seq_run */

void seq_report_free(seq_report_t *rep) {
    if (!rep) return;
    free(rep->regs);
    rep->regs = NULL;
}

/* The journal and transient source names are shared by retries. Claim their
 * work root before creating either. The OS releases the lock on process exit,
 * including cancellation by the desktop job manager. */
#ifdef _WIN32
typedef HANDLE seq_lock;
#define SEQ_UNLOCKED INVALID_HANDLE_VALUE
#define seq_unlock CloseHandle
static seq_lock lock_root(const char *root) {
    char path[1200];
    if (snprintf(path, sizeof path, "%s/.sequence.lock", root) >= (int)sizeof path)
        return SEQ_UNLOCKED;
    return CreateFileA(path, GENERIC_READ | GENERIC_WRITE | DELETE, 0, NULL,
                       OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
}
#else
typedef int seq_lock;
#define SEQ_UNLOCKED (-1)
#define seq_unlock close
static seq_lock lock_root(const char *root) {
    int fd = open(root, O_RDONLY);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return SEQ_UNLOCKED;
    }
    return fd;
}
#endif

static int make_dirs(const char *root, char *dir, size_t cap, uint64_t sig) {
    if (snprintf(dir, cap, "%s/seq-%016llx", root, (unsigned long long)sig) >= (int)cap) return -1;
    if (seq_mkdir(dir) != 0 && errno != EEXIST) return -1;
    return 0;
}

int seq_run(const seq_job_t *job, seq_report_t *rep, char *err, size_t errcap) {
    seq_ctx c;
    uint64_t sig = 1469598103934665603ull;
    char path[1200];
    seq_lock lock = SEQ_UNLOCKED;
    size_t B, reg_mem, fus_mem, out_win, emit_mem, frame_window, phase;
    int i, k, is_temp, resumed = 0, rc = -1, policy, ds, st;
    sl_sr_opts so;
    sl_job_ops ops;

    memset(&c, 0, sizeof c);
    memset(rep, 0, sizeof(*rep));
    c.job = job; c.rep = rep; c.err = err; c.errcap = errcap;
    if (err && errcap) err[0] = 0;
    sl_color_init();

    if (job) {
        switch (job->sr_backend) {
        case SL_SR_BACKEND_CPU:
            snprintf(rep->sr_backend_requested, sizeof rep->sr_backend_requested, "cpu");
            break;
        case SL_SR_BACKEND_VULKAN:
            snprintf(rep->sr_backend_requested, sizeof rep->sr_backend_requested, "vulkan");
            break;
        default:
            snprintf(rep->sr_backend_requested, sizeof rep->sr_backend_requested, "auto");
            break;
        }
    }

    /* ---- policy ---------------------------------------------------------- */
    if (!job || job->n < 2 || job->n > SL_SEQ_SLN_MAX_EXPOSURES || !job->out_path ||
        !job->format || !job->work_root || job->reference < 0 || job->reference >= job->n)
        return seq_fail(err, errcap, "a sequence job needs 2..%d exposures, a reference, an output "
                        "and a work directory", SL_SEQ_SLN_MAX_EXPOSURES);
    if (job->camera) {
        if (job->sln_path)
            return seq_fail(err, errcap, "camera development takes CR2 sources, not an SLN container");
        policy = sl_seq_check(job->n, SL_SEQ_OUT_CAMERA_DEVELOP);
        if (policy != SL_SEQ_OK) return seq_fail(err, errcap, "%s", sl_seq_error_text(policy));
        if (job->fusion == SEQ_FUSION_SUPERRES)
            return seq_fail(err, errcap, "super-resolution is desktop-only: export an SLN container "
                            "and develop it on the desktop");
    }
    if (job->fusion != SEQ_FUSION_DENOISE && job->fusion != SEQ_FUSION_SUPERRES)
        return seq_fail(err, errcap, "unknown fusion");
    if (job->fusion == SEQ_FUSION_SUPERRES && job->scale == SL_SR_3X_EXPERIMENTAL && !job->allow_3x)
        return seq_fail(err, errcap, "3x super-resolution must be explicitly enabled");
    ds = job->reg_downsample == 2 || job->reg_downsample == 4 ? job->reg_downsample : 1;

    rep->regs = (seq_frame_reg_t *)calloc((size_t)job->n, sizeof(seq_frame_reg_t));
    c.used = (int *)calloc((size_t)job->n, sizeof(int));
    if (!rep->regs || !c.used) { free(c.used); return seq_fail(err, errcap, "out of memory"); }
    rep->nregs = job->n;

    /* ---- identity: content hashes + settings ---------------------------- */
    sig = fnv1a(sig, SEQ_VERSION, strlen(SEQ_VERSION));
    sig = fnv_int(sig, job->n);
    sig = fnv_int(sig, job->reference);
    sig = fnv_int(sig, job->camera);
    sig = fnv_int(sig, job->fusion);
    sig = fnv_int(sig, job->fusion == SEQ_FUSION_SUPERRES ? (int)job->scale : -1);
    sig = fnv_int(sig, job->mf_hot_repair);
    sig = fnv_int(sig, ds);
    sig = fnv_int(sig, job->test_frame_source != NULL);
    if (job->cal) {
        int k;
        sig = fnv_int(sig, job->cal->black);
        sig = fnv_int(sig, job->cal->full_frame);
        sig = fnv_int(sig, job->cal->crop_w > 0 ? job->cal->crop_x : -1);
        sig = fnv_int(sig, job->cal->crop_w > 0 ? job->cal->crop_y : -1);
        sig = fnv_int(sig, job->cal->crop_w);
        sig = fnv_int(sig, job->cal->crop_w > 0 ? job->cal->crop_h : -1);
        for (k = 0; k < 2 * job->cal->ndefects; k++) sig = fnv_int(sig, job->cal->defects[k]);
    }
    if (job->sln_path) {
        sln_index_t idx;
        if (sln_validate(job->sln_path, &idx) != SLN_OK) {
            free(c.used);
            return seq_fail(err, errcap, "the SLN container is not complete and valid; recover it first");
        }
        for (i = 0; i < job->n; i++) {
            const sln_entry_t *e = NULL;
            for (k = 0; k < (int)idx.count; k++)
                if (idx.entries[k].index == job->sln_entries[i]) e = &idx.entries[k];
            if (!e) { free(c.used); return seq_fail(err, errcap, "SLN entry %u does not exist", job->sln_entries[i]); }
            sig = fnv1a(sig, e->sha_data, 32);
        }
    } else {
        for (i = 0; i < job->n; i++) {
            uint8_t sha[32];
            uint64_t size;
            if (sln_sha256_file(job->cr2_paths[i], sha, &size) != 0) {
                free(c.used);
                return seq_fail(err, errcap, "cannot read %s", job->cr2_paths[i]);
            }
            sig = fnv1a(sig, sha, 32);
        }
    }

    /* ---- geometry from the first source ---------------------------------- */
    if (seq_mkdir(job->work_root) != 0 && errno != EEXIST) {
        seq_fail(err, errcap, "cannot create the job directory under %s", job->work_root);
        goto done;
    }
    lock = lock_root(job->work_root);
    if (lock == SEQ_UNLOCKED) {
        seq_fail(err, errcap, "sequence work directory is busy or inaccessible: %s", job->work_root);
        goto done;
    }
    if (make_dirs(job->work_root, rep->work_dir, sizeof rep->work_dir, sig) != 0) {
        seq_fail(err, errcap, "cannot create the job directory under %s", job->work_root);
        goto done;
    }
    if (source_path(job, rep->work_dir, 0, path, sizeof path, &is_temp) != 0 ||
        cr2_frame_dims(job, path, &c.w, &c.h) != 0) {
        if (is_temp) remove(path);
        seq_fail(err, errcap, "exposure 1 is not a readable CR2");
        goto done;
    }
    if (is_temp) remove(path);
    rep->width = c.w; rep->height = c.h;
    if (job->fusion == SEQ_FUSION_SUPERRES) {
        if (sl_sr_out_size(c.w, c.h, job->scale, &c.out_w, &c.out_h) != 0) {
            seq_fail(err, errcap, "invalid super-resolution scale");
            goto done;
        }
    } else {
        c.out_w = c.w; c.out_h = c.h;
    }
    rep->out_w = c.out_w; rep->out_h = c.out_h;

    /* ---- memory plan ------------------------------------------------------ */
    B = job->ram_budget ? job->ram_budget : (size_t)512u * 1024u * 1024u;
    {
        sl_reg_params prm;
        sl_reg_params_default(&prm);
        prm.max_dim = 0;
        reg_mem = 2u * (size_t)(c.w / ds) * (size_t)(c.h / ds) +
                  sl_reg_arena_bytes(c.w / ds, c.h / ds, &prm, NULL, NULL) +
                  (size_t)ds * (size_t)c.w * 3 + sizeof(sl_reg_tile_info) * SL_REG_MAX_TILES;
    }
    if (job->fusion == SEQ_FUSION_DENOISE) {
        size_t share = B / 8;
        int th = sl_mf_tile_height_for_ram(c.w, share);
        if (th > SEQ_MF_BAND_ROWS) th = SEQ_MF_BAND_ROWS;
        c.band_rows = SEQ_MF_BAND_ROWS;
        sl_mf_config_init(&c.mf, c.w, c.h, 2);
        c.mf.tile_height = th;
        fus_mem = sl_mf_working_set_bytes(c.w, th) + 2u * (size_t)c.w * 3 * sizeof(fx_t);
    } else {
        int tw, th;
        sl_sr_defaults(&so);
        so.allow_3x = job->allow_3x;
        so.ram_budget = B / 8;
        so.backend = job->sr_backend;
        so.gpu_index = job->sr_gpu_index;
        so.vram_budget = job->vram_budget;
        if (sl_sr_tile_plan(c.w, c.h, job->n, job->scale, &so, &tw, &th) != 0) {
            seq_fail(err, errcap, "cannot plan super-resolution tiles");
            goto done;
        }
        so.tile_w = tw;
        so.tile_h = th;
        c.band_rows = th;
        fus_mem = so.ram_budget + (size_t)job->n * (sizeof(sl_sr_frame) + sizeof(sl_sr_reader));
    }
    out_win = 3u * (size_t)c.out_w * (size_t)c.band_rows * 3u + 65536u;
    {
        /* film + encode: one journaled band, the film rings, the encoder and the preview */
        int pw = 0, ph = 0;
        if (job->preview_path) bu_fit_dims(c.out_w, c.out_h, job->preview_w, job->preview_h, &pw, &ph);
        emit_mem = (size_t)c.out_w * (size_t)c.band_rows * 3u +
                   (job->fx ? sl_fx_stream_footprint(c.out_w, c.out_h, job->fx)
                            : (job->film ? sl_film_stream_footprint(c.out_w, c.out_h, job->film) : 0)) +
                   (strcmp(job->format, "jpeg") == 0 ? sl_jpeg_footprint(c.out_w) : 0) +
                   (size_t)pw * ph * 3u + (size_t)pw * 16u + 65536u;
    }
    phase = reg_mem;
    if (SEQ_DEVELOP_RESERVE > phase) phase = SEQ_DEVELOP_RESERVE;
    if (fus_mem + out_win > phase) phase = fus_mem + out_win;
    if (emit_mem > phase) phase = emit_mem;
    if (B <= SEQ_FIXED_OVERHEAD + phase) {
        seq_fail(err, errcap, "RAM budget of %zu MiB is too small for this job (needs more than %zu MiB)",
                        B >> 20, (SEQ_FIXED_OVERHEAD + phase) >> 20);
        goto done;
    }
    frame_window = B - SEQ_FIXED_OVERHEAD - phase;
    {
        /* Each frame's strips covering one band must stay resident while a band
         * is fused, otherwise super-resolution re-reads them for every tile. */
        size_t strip = (size_t)c.w * 3u * SEQ_FRAME_TILE_ROWS;
        int in_rows = job->fusion == SEQ_FUSION_SUPERRES
                      ? (int)ceil((double)c.band_rows * c.h / c.out_h) + 16 : c.band_rows + 8;
        size_t need = (size_t)job->n * (size_t)(in_rows / SEQ_FRAME_TILE_ROWS + 2) * strip + 65536u;
        if (frame_window < need) {
            seq_fail(err, errcap, "RAM budget of %zu MiB is too small for %d frames (needs at least %zu MiB)",
                            B >> 20, job->n, (SEQ_FIXED_OVERHEAD + phase + need + (1u << 20) - 1) >> 20);
            goto done;
        }
    }
    rep->mem_frame_window = frame_window;
    rep->mem_registration = reg_mem;
    rep->mem_fusion = fus_mem;
    rep->mem_output_window = out_win;
    rep->mem_film = emit_mem;
    rep->bands_total = (c.out_h + c.band_rows - 1) / c.band_rows;
    sig = fnv_int(sig, c.band_rows);
    sig = fnv_int(sig, job->fusion == SEQ_FUSION_SUPERRES ? so.tile_w : c.mf.tile_height);
    rep->signature = sig;
    /* Re-derive the directory now that the band geometry is part of the identity. */
    seq_rmdir(rep->work_dir);
    if (make_dirs(job->work_root, rep->work_dir, sizeof rep->work_dir, sig) != 0) {
        seq_fail(err, errcap, "cannot create the job directory");
        goto done;
    }

    /* ---- journal (durable fused bands) ------------------------------------ */
    {
        sl_scratch_cfg oc;
        if (sl_file_store_init(&c.ofs, rep->work_dir) != SL_SCR_OK) {
            seq_fail(err, errcap, "cannot open the job directory");
            goto done;
        }
        c.ost = sl_file_store_ops(&c.ofs);
        memset(&oc, 0, sizeof oc);
        oc.image_w = c.out_w;
        oc.image_h = c.out_h;
        oc.tile_w = c.out_w;
        oc.tile_h = c.band_rows;
        oc.channels = 3;
        oc.layers = 1;
        oc.ram_budget_bytes = 2u * (size_t)c.out_w * (size_t)c.band_rows * 3u + 32768u;
        oc.max_files = 1;
        oc.max_file_bytes = (uint64_t)rep->bands_total * (uint64_t)c.out_w * c.band_rows * 3u;
        oc.instance_id = SEQ_OUTPUT_INSTANCE;
        if (sl_scratch_open(&c.ost, &oc, &c.outc) != SL_SCR_OK) {
            seq_fail(err, errcap, "cannot open the output band cache");
            goto done;
        }
        memset(&ops, 0, sizeof ops);
        ops.ctx = &c;
        ops.render = render_band;
        st = sl_job_open(&c.ost, c.outc, SEQ_JOB_ID, sig, &ops, &c.jnl, &resumed);
        if (st != SL_SCR_OK) {
            /* A journal that fails its checks is discarded, never trusted. */
            sl_scratch_close(c.outc, 1);
            c.outc = NULL;
            seq_fail(err, errcap, "the job journal is unreadable (%s); remove %s and retry",
                     sl_scratch_status_name(st), rep->work_dir);
            goto done;
        }
        rep->bands_resumed = resumed;
    }

    /* ---- stage, register, fuse (skipped when every band is journaled) ---- */
    if (resumed < rep->bands_total) {
        if (fs_open(&c.frames, rep->work_dir, c.w, c.h, job->n, frame_window) != 0) {
            seq_fail(err, errcap, "cannot open the frame tile cache");
            goto done;
        }
        for (i = 0; i < job->n; i++) {
            develop_ctx d;
            int w2, h2, prc;
            prc = source_path(job, rep->work_dir, i, path, sizeof path, &is_temp);
            if (prc != 0) {
                seq_fail(err, errcap, prc == -2 ? "SLN entry %u failed its checksum or could not be extracted"
                                                : "source path too long (%u)",
                         job->sln_path ? job->sln_entries[i] : (unsigned)i);
                goto done;
            }
            if (cr2_frame_dims(job, path, &w2, &h2) != 0 || w2 != c.w || h2 != c.h) {
                if (is_temp) remove(path);
                seq_fail(err, errcap, "exposure %d is unreadable or has different dimensions", i + 1);
                goto done;
            }
            memset(&d, 0, sizeof d);
            d.fs = &c.frames; d.layer = i; d.height = c.h; d.job = job; d.last_pct = -5;
            d.lo = 0.02 + 0.32 * (double)i / (double)job->n;
            d.hi = 0.02 + 0.32 * (double)(i + 1) / (double)job->n;
            st = job->test_frame_source
                 ? job->test_frame_source(job->test_frame_user, i, develop_row, &d)
                 : sl_cr2f_develop_stream(path, job->cal, develop_row, &d);
            /* sensor-order frame (u16, stored size) + one RGB row */
            if ((size_t)c.w * (size_t)c.h * 2u + (size_t)c.w * 3u > rep->mem_develop_peak)
                rep->mem_develop_peak = (size_t)c.w * (size_t)c.h * 2u + (size_t)c.w * 3u;
            if (is_temp) remove(path);
            if (st != 0 || d.failed) {
                seq_fail(err, errcap, "exposure %d could not be developed", i + 1);
                goto done;
            }
        }
        seq_progress(job, 0.35, "register");
        if (register_frames(&c) != 0) goto done;

        /* used[0] is the reference, so super-resolution's fallback samples it. */
        c.used[c.nused++] = job->reference;
        for (i = 0; i < job->n; i++)
            if (i != job->reference && rep->regs[i].used) c.used[c.nused++] = i;
        rep->frames_used = c.nused;
        if (c.nused < 2) {
            seq_fail(err, errcap, "registration accepted %d of %d exposures; at least two are needed "
                     "(the other frames do not match the reference)", c.nused, job->n);
            goto done;
        }

        c.row8 = (uint8_t *)malloc((size_t)c.w * 3 + 16);
        if (!c.row8) { seq_fail(err, errcap, "out of memory"); goto done; }
        if (job->fusion == SEQ_FUSION_DENOISE) {
            sl_sr_frame nf;
            sl_sr_reader nr;
            sr_reader_ctx nx;
            float sigma;
            int th = c.mf.tile_height;
            sl_mf_config_init(&c.mf, c.w, c.h, c.nused);
            c.mf.tile_height = th;
            c.mf.policy = job->camera ? SL_MF_POLICY_CAMERA : SL_MF_POLICY_DESKTOP;
            if (!job->mf_hot_repair) c.mf.hot_threshold = FX_ONE;
            /* Noise level of the reference, measured with the super-resolution
             * module's robust estimator, sets the robust-merge scale. */
            nx.ctx = &c; nx.layer = job->reference; nx.reg = &rep->regs[job->reference];
            nr.user = &nx; nr.w = c.w; nr.h = c.h; nr.has_confidence = 0; nr.read_row = sr_read_row;
            memset(&nf, 0, sizeof nf);
            nf.reader = &nr; nf.gain = 1.0f; nf.to_ref = sl_sr_transform_identity();
            sigma = sl_sr_frame_noise(&nf);
            if (sigma < 0.0f) { seq_fail(err, errcap, "frame store read failed"); goto done; }
            if (sigma < 1.0f / 2048.0f) sigma = 1.0f / 2048.0f;
            if (sigma > 1.0f / 16.0f) sigma = 1.0f / 16.0f;
            rep->mf_noise_sigma = sigma;
            c.mf.noise_sigma = (fx_t)lrintf(sigma * 65536.0f);
            c.mff = (sl_mf_frame_t *)calloc((size_t)c.nused, sizeof(sl_mf_frame_t));
            if (!c.mff) { seq_fail(err, errcap, "out of memory"); goto done; }
            for (k = 0; k < c.nused; k++) {
                seq_frame_reg_t *r = &rep->regs[c.used[k]];
                seq_mf_frame(r, c.w, c.h, &c.mff[k], &r->warp);
            }
        } else {
            c.sro = so;
            c.srf = (sl_sr_frame *)calloc((size_t)c.nused, sizeof(sl_sr_frame));
            c.srr = (sl_sr_reader *)calloc((size_t)c.nused, sizeof(sl_sr_reader));
            c.srx = (sr_reader_ctx *)calloc((size_t)c.nused, sizeof(sr_reader_ctx));
            if (!c.srf || !c.srr || !c.srx) { seq_fail(err, errcap, "out of memory"); goto done; }
            for (k = 0; k < c.nused; k++) {
                seq_frame_reg_t *r = &rep->regs[c.used[k]];
                int moving = 0, t;
                for (t = 0; t < r->ntiles; t++) moving |= r->tiles[t].moving;
                c.srx[k].ctx = &c;
                c.srx[k].layer = c.used[k];
                c.srx[k].reg = r;
                c.srr[k].user = &c.srx[k];
                c.srr[k].w = c.w;
                c.srr[k].h = c.h;
                c.srr[k].has_confidence = moving;
                c.srr[k].read_row = sr_read_row;
                c.srf[k].reader = &c.srr[k];
                c.srf[k].to_ref = seq_sr_transform(r);
                c.srf[k].gain = 1.0f;
                c.srf[k].noise_sigma = sl_sr_frame_noise(&c.srf[k]);
                if (c.srf[k].noise_sigma <= 0.0f) { seq_fail(err, errcap, "frame store read failed"); goto done; }
            }
        }
        seq_progress(job, 0.45, job->fusion == SEQ_FUSION_DENOISE ? "denoise" : "superres");
        {
            int cancel_local = 0;
            int *cancel_ptr = job->cancel ? (int *)job->cancel : &cancel_local;
            st = sl_job_run(c.jnl, cancel_ptr);
        }
        if (st != SL_SCR_OK) {
            if (st == SL_SCR_ECANCEL)
                seq_fail(err, errcap,
                         "%s cancelled at band %d of %d; the finished bands are kept "
                         "and the next run resumes there",
                         job->fusion == SEQ_FUSION_DENOISE ? "denoise" : "super-resolution",
                         sl_job_done(c.jnl), rep->bands_total);
            else
                seq_fail(err, errcap, "fusion stopped at band %d of %d (%s); the finished bands are kept "
                         "and the next run resumes there", sl_job_done(c.jnl), rep->bands_total,
                         sl_scratch_status_name(st));
            goto done;
        }
        fs_close(&c.frames);   /* frames are transient; release them before encoding */
    } else {
        for (i = 0; i < job->n; i++) rep->regs[i].reason = "not re-registered: every band was journaled";
        rep->frames_used = -1;
    }

    /* ---- film + encode from the journal ----------------------------------- */
    if (finish_output(&c) != 0) goto done;
    rep->complete = 1;
    rc = 0;

done:
    fs_close(&c.frames);
    if (c.jnl) {
        /* Keep the journal only when it holds finished bands to resume from. */
        if (rc == 0 ? !job->keep_work : sl_job_done(c.jnl) == 0) sl_job_discard(c.jnl);
        else sl_job_close(c.jnl);
    }
    if (c.outc) sl_scratch_close(c.outc, 1);
    /* Frame tiles are transient: never keep them, including a killed run's. */
    if (c.ost.ctx) sl_scratch_cleanup(&c.ost, SEQ_FRAMES_INSTANCE);
    /* Removes the job directory only when nothing durable is left in it. */
    if (rep->work_dir[0]) seq_rmdir(rep->work_dir);
    if (lock != SEQ_UNLOCKED) seq_unlock(lock);
    free(c.used);
    free(c.mff);
    free(c.srf);
    free(c.srr);
    free(c.srx);
    free(c.row8);
    rep->peak_rss = seq_peak_rss();
    return rc;
}
