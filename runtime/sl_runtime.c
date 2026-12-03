/* sl_runtime.c -- the portable runtime over Platform Contract v0.2. See sl_runtime.h.
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_runtime.h"
#include "color.h"
#include "profile_io.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>    /* vsnprintf/snprintf only: no file I/O */
#include <string.h>

#define ALIGN8(n) (((size_t)(n) + 7u) & ~(size_t)7u)
#define ARENA_SLACK 64u   /* worst-case alignment padding across the carved buffers */

/* The CR2 header is read into the session scratch buffer. */
typedef char sl_rt_hdr_fits_scratch[SL_CR2SRC_HEADER <= SL_CONFIG_MAX_BYTES ? 1 : -1];

/* Same order as OPT_PROFILES in gui/sl_gui_model.c (checked by test_runtime). */
static const char *const PROFILE_FILES[] = {
    "provia100f.film", "velvia50.film", "portra160.film", "portra400.film",
    "ektar100.film", "gold200.film", "superia400.film", "ultramax400.film",
    "cinestill800t.film", "hp5plus.film", "trix400.film", "delta3200.film",
    "tmax3200.film"
};
#define PROFILE_COUNT ((int)(sizeof(PROFILE_FILES) / sizeof(PROFILE_FILES[0])))

static const char *const CFG_SLOT[2] = { "SLCFG.A", "SLCFG.B" };

/* GUI item <-> config field. Option orders are gui/sl_gui_model.c's; EV and NR values are
 * host_alpha's (EV in milli-stops, NR 0/25/50/80 % in Q16). test_runtime checks each entry. */
static const int32_t EV_MILLI[] = { -2000, -1000, -500, 0, 500, 1000, 2000 };
static const int32_t NR_Q16[] = { 0, 16384, 32768, 52428 };
#define FIELD(f) offsetof(sl_config_t, f)
#define LUT(a) a, (int)(sizeof(a) / sizeof(a[0]))
const sl_rt_setting_t sl_rt_settings[] = {
    { "emulsion",  "grain",          FIELD(grain_level),     0, NULL, 0 },
    { "emulsion",  "halation",       FIELD(halation),        0, NULL, 0 },
    { "emulsion",  "bloom",          FIELD(bloom),           0, NULL, 0 },
    { "emulsion",  "push_pull",      FIELD(push_pull_ev),   -2, NULL, 0 },
    { "exposure",  "ev_comp",        FIELD(ev_comp_milli),   0, LUT(EV_MILLI) },
    { "exposure",  "highlight_tone", FIELD(highlight_tone),  0, NULL, 0 },
    { "exposure",  "zebra",          FIELD(zebra),           0, NULL, 0 },
    { "low_light", "nr_strength",    FIELD(nr_strength),     0, LUT(NR_Q16) },
    { "low_light", "chroma_nr",      FIELD(chroma_nr),       0, NULL, 0 },
    { "low_light", "hot_pixel",      FIELD(hot_pixel),       0, NULL, 0 },
    { "develop",   "white_balance",  FIELD(wb_preset),       0, NULL, 0 },
    { "develop",   "contrast",       FIELD(contrast_step),  -2, NULL, 0 },
    { "develop",   "saturation",     FIELD(saturation_step),-2, NULL, 0 },
    { "develop",   "tone_curve",     FIELD(tone_curve),      0, NULL, 0 },
};
const int sl_rt_setting_count = (int)(sizeof(sl_rt_settings) / sizeof(sl_rt_settings[0]));

const char *sl_rt_profile_file(int index) {
    return (index >= 0 && index < PROFILE_COUNT) ? PROFILE_FILES[index] : NULL;
}

/* ---- arena ---- */

void *sl_arena_alloc(SlArena *a, size_t bytes, size_t align) {
    if (!a || !a->base || align == 0 || (align & (align - 1)) != 0) return NULL;
    uintptr_t base = (uintptr_t)a->base;
    uintptr_t p = (base + a->used + (align - 1)) & ~(uintptr_t)(align - 1);
    size_t off = (size_t)(p - base);
    if (off > a->size || bytes > a->size - off) return NULL;
    a->used = off + bytes;
    if (a->used > a->high_water) a->high_water = a->used;
    return (void *)p;
}

void sl_arena_reset(SlArena *a) { if (a) a->used = 0; }

/* ---- helpers ---- */

static void logf_(sl_runtime_t *rt, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    rt->pf->log(rt->pf->ctx, buf);
}

static int platform_complete(const sl_platform_t *pf) {
    return pf && pf->contract_version && pf->get_capabilities && pf->arena_init &&
           pf->arena_release && pf->display_present_rect && pf->poll_input_event &&
           pf->file_open && pf->file_close && pf->file_read && pf->file_write &&
           pf->file_read_at && pf->file_sync && pf->file_exists && pf->file_remove && pf->log;
}
#ifdef SL_UI_RUNTIME
static int platform_complete_headless(const sl_platform_t *pf) {
    return pf && pf->contract_version && pf->get_capabilities && pf->arena_init &&
           pf->arena_release &&
           pf->file_open && pf->file_close && pf->file_read && pf->file_write &&
           pf->file_read_at && pf->file_sync && pf->file_exists && pf->file_remove && pf->log;
}
#endif

/* Reading needs the file read capability and a mounted filesystem. Writing needs the write
 * capability and a namespace confined to the SL root; concurrency and durability are separate
 * properties (SL-030) and are not folded into this test. Creating an output additionally needs
 * atomic create-if-absent, checked where the output is opened (SL-029). */
static int storage_ok(const sl_runtime_t *rt, int write) {
    uint32_t caps = SL_CAP_FILE_READ | (write ? SL_CAP_FILE_WRITE : 0u);
    uint32_t fs = SL_STORAGE_FS_MOUNTED | (write ? SL_STORAGE_NAMESPACE_SAFE : 0u);
    return (rt->caps.flags & caps) == caps && (rt->caps.storage_flags & fs) == fs;
}

static int output_create_ok(const sl_runtime_t *rt) {
    return storage_ok(rt, 1) && (rt->caps.flags & SL_CAP_FILE_CREATE_EXCL) != 0;
}

static int valid_name(const sl_runtime_t *rt, const char *name) {
    size_t n = name ? strlen(name) : 0;
    return n > 0 && n < SL_RT_NAME_MAX && n < rt->caps.max_path_bytes;
}

/* Read a whole file of at most cap bytes; a longer file is SL_ERR_CORRUPT. */
static sl_status_t read_file(sl_runtime_t *rt, const char *name, uint8_t *buf, size_t cap, size_t *n) {
    const sl_platform_t *pf = rt->pf;
    sl_file_t fd = pf->file_open(pf->ctx, name, SL_FILE_READ);
    sl_status_t st = SL_OK, cst;
    *n = 0;
    if (fd < 0) return fd;
    for (;;) {
        size_t got = 0;
        if (*n == cap) {
            uint8_t extra;
            st = pf->file_read(pf->ctx, fd, &extra, 1, &got);
            if (st == SL_OK && got) st = SL_ERR_CORRUPT;
            break;
        }
        st = pf->file_read(pf->ctx, fd, buf + *n, cap - *n, &got);
        if (st != SL_OK || got == 0) break;
        *n += got;
    }
    cst = pf->file_close(pf->ctx, fd);
    return st != SL_OK ? st : cst;
}

static sl_status_t read_full(sl_runtime_t *rt, sl_file_t fd, uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t got = 0;
        sl_status_t st = rt->pf->file_read(rt->pf->ctx, fd, buf + off, len - off, &got);
        if (st != SL_OK) return st;
        if (got == 0) return SL_ERR_CORRUPT;   /* truncated input */
        off += got;
    }
    return SL_OK;
}

static sl_status_t write_full(sl_runtime_t *rt, sl_file_t fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t put = 0;
        sl_status_t st = rt->pf->file_write(rt->pf->ctx, fd, buf + off, len - off, &put);
        if (st != SL_OK) return st;
        if (put == 0) return SL_ERR_IO;
        off += put;
    }
    return SL_OK;
}

/* ---- configuration (v0.2 S7: dual slot, checksum-validated, defaults on any failure) ---- */

/* A close that failed but kept the handle is retryable. OK and UNTRUSTED mean the platform
 * released it: UNTRUSTED is a released output whose bytes may have raced (SL-027), and
 * INVALID_ARG means it no longer owns the handle (spent), so the runtime must not hold the
 * slot forever. */
static int close_done(sl_status_t st) {
    return st == SL_OK || st == SL_ERR_UNTRUSTED || st == SL_ERR_INVALID_ARG;
}

static int active_profile(const sl_runtime_t *rt) {
    return sl_rt_profile_file(rt->cfg.profile_index) ? rt->cfg.profile_index : 0;
}

static void config_load(sl_runtime_t *rt) {
    sl_config_t best, tmp;
    int found = -1;
    sl_config_defaults(&rt->cfg);
    if (!storage_ok(rt, 0)) {
        logf_(rt, "storage unavailable: default configuration, no file access");
        return;
    }
    for (int i = 0; i < 2; i++) {
        size_t n = 0;
        sl_status_t st = read_file(rt, CFG_SLOT[i], rt->scratch, SL_CONFIG_MAX_BYTES, &n);
        if (st == SL_ERR_NOT_FOUND) continue;
        if (st == SL_OK && sl_config_parse(&tmp, rt->scratch, n, NULL) != SL_CFG_OK) st = SL_ERR_CORRUPT;
        if (st != SL_OK) { logf_(rt, "config %s rejected (%d)", CFG_SLOT[i], (int)st); continue; }
        if (found < 0 || tmp.sequence > best.sequence) { best = tmp; found = i; }
    }
    if (found < 0) { logf_(rt, "no valid configuration: defaults"); return; }
    rt->cfg = best;
    rt->cfg_slot = found;
    logf_(rt, "config %s loaded (sequence %lu)", CFG_SLOT[found], (unsigned long)best.sequence);
}

static sl_status_t config_save(sl_runtime_t *rt) {
    const sl_platform_t *pf = rt->pf;
    sl_config_t c;
    int slot, n;
    sl_file_t fd;
    sl_status_t st, cst;
    if (!rt->cfg_dirty && !rt->cfg_pending && rt->cfg_fd < 0) return SL_OK;
    if (!storage_ok(rt, 1)) { logf_(rt, "configuration not saved: storage unavailable"); return SL_ERR_UNSUPPORTED; }
    if (rt->cfg_pending) {                    /* resume the same record, never a new sequence */
        slot = rt->cfg_pending_slot;
    } else {
        slot = rt->cfg_slot == 0 ? 1 : 0;     /* never overwrite the slot holding the live config */
        rt->cfg_pending_seq = rt->cfg.sequence + 1;
        rt->cfg_pending_slot = slot;
        rt->cfg_pending = 1;
    }
    /* A retained handle from a previous attempt is closed first; until that succeeds nothing
     * else is opened, so the slot cannot be truncated under a handle we still own (SL-031). */
    if (rt->cfg_fd >= 0) {
        st = pf->file_close(pf->ctx, rt->cfg_fd);
        if (!close_done(st)) return st;
        rt->cfg_fd = -1;
        if (st != SL_OK) return st;           /* released, but the save still has to be retried */
    }
    c = rt->cfg;
    c.sequence = rt->cfg_pending_seq;
    n = sl_config_serialize(&c, rt->scratch, SL_CONFIG_MAX_BYTES);
    if (n <= 0) return SL_ERR_CORRUPT;
    fd = pf->file_open(pf->ctx, CFG_SLOT[slot], SL_FILE_WRITE);
    if (fd < 0) return fd;                    /* nothing retained, the record is still pending */
    st = write_full(rt, fd, rt->scratch, (size_t)n);
    if (st == SL_OK && (rt->caps.flags & SL_CAP_FILE_SYNC)) st = pf->file_sync(pf->ctx, fd);
    cst = pf->file_close(pf->ctx, fd);
    if (!close_done(cst)) {                   /* retained: retry the close before anything new */
        rt->cfg_fd = fd;
        return cst;
    }
    if (st == SL_OK) st = cst;
    if (st != SL_OK) {
        logf_(rt, "config save to %s failed (%d); previous slot kept", CFG_SLOT[slot], (int)st);
        return st;
    }
    if (!(rt->caps.flags & SL_CAP_FILE_SYNC)) logf_(rt, "config saved without sync: durability degraded");
    rt->cfg = c;
    rt->cfg_slot = slot;
    rt->cfg_dirty = 0;
    rt->cfg_pending = 0;
    return SL_OK;
}

static int32_t *setting_field(sl_config_t *c, const sl_rt_setting_t *s) {
    return (int32_t *)(void *)((char *)c + s->offset);
}

static int setting_options(const sl_gui_item_t *it, const sl_rt_setting_t *s) {
    int n = it->kind == SL_GUI_ITEM_TOGGLE ? 2 : it->option_count;
    return s->lut && s->lut_n < n ? s->lut_n : n;
}

static int32_t setting_value(const sl_rt_setting_t *s, int i) { return s->lut ? s->lut[i] : i + s->bias; }

/* The option showing value v: exact, else the nearest (a clamped or older stored value). */
static int setting_index(const sl_rt_setting_t *s, int n, int32_t v) {
    int best = 0;
    for (int i = 1; i < n; i++) {
        int64_t d = (int64_t)setting_value(s, i) - v, db = (int64_t)setting_value(s, best) - v;
        if ((d < 0 ? -d : d) < (db < 0 ? -db : db)) best = i;
    }
    return best;
}

static void config_to_gui(sl_runtime_t *rt) {
    sl_gui_item_t *it = sl_gui_find_item_mut(rt->gui, "emulsion", "profile");
    int idx = active_profile(rt);
    if (it && idx < it->option_count) it->value_index = idx;
    for (int k = 0; k < sl_rt_setting_count; k++) {
        const sl_rt_setting_t *s = &sl_rt_settings[k];
        it = sl_gui_find_item_mut(rt->gui, s->tile, s->key);
        if (it && setting_options(it, s) > 0)
            it->value_index = setting_index(s, setting_options(it, s), *setting_field(&rt->cfg, s));
    }
}

/* Called after every GUI event: copies only the items whose shown option changed. */
static void config_from_gui(sl_runtime_t *rt) {
    const sl_gui_item_t *it = sl_gui_find_item(rt->gui, "emulsion", "profile");
    if (it && it->value_index != rt->cfg.profile_index && sl_rt_profile_file(it->value_index)) {
        rt->cfg.profile_index = it->value_index;
        rt->cfg.use_custom_recipe = 0;
        snprintf(rt->cfg.profile_name, sizeof(rt->cfg.profile_name), "%s", it->options[it->value_index]);
        rt->cfg_dirty = 1;
    }
    for (int k = 0; k < sl_rt_setting_count; k++) {
        const sl_rt_setting_t *s = &sl_rt_settings[k];
        int32_t *f = setting_field(&rt->cfg, s);
        int n;
        it = sl_gui_find_item(rt->gui, s->tile, s->key);
        if (!it || (n = setting_options(it, s)) <= 0 || it->value_index < 0 || it->value_index >= n) continue;
        if (setting_index(s, n, *f) == it->value_index) continue;
        *f = setting_value(s, it->value_index);
        rt->cfg_dirty = 1;
    }
}

/* ---- display: GUI callbacks -> one-row present_rect calls (no framebuffer) ---- */

static void present_row(sl_runtime_t *rt, const uint8_t *px, int x, int y, int w) {
    SlFrame f;
    sl_status_t st;
    f.pixels = (void *)px;
    f.width = w;
    f.height = 1;
    f.stride_bytes = w * 3;
    f.format = SL_PIXEL_FMT_RGB888;
    st = rt->pf->display_present_rect(rt->pf->ctx, &f, x, y, w, 1);
    if (st != SL_OK && rt->disp_err == SL_OK) rt->disp_err = st;
}

static void be_fill(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    sl_runtime_t *rt = (sl_runtime_t *)ctx;
    int w = x1 - x0 + 1;
    if (w <= 0 || w > SL_GUI_WIDTH || y1 < y0) return;
    for (int i = 0; i < w; i++) {
        rt->disp_row[3 * i] = c.r;
        rt->disp_row[3 * i + 1] = c.g;
        rt->disp_row[3 * i + 2] = c.b;
    }
    for (int y = y0; y <= y1; y++) present_row(rt, rt->disp_row, x0, y, w);
}

static void be_span(void *ctx, int x, int y, const uint8_t *rgb, int len) {
    if (len > 0) present_row((sl_runtime_t *)ctx, rgb, x, y, len);
}

/* ---- photography jobs: CR2 or PPM (P6, maxval 255) -> film -> grain -> JPEG, streamed ---- */

static sl_status_t rd_byte(sl_runtime_t *rt, sl_file_t fd, int *c) {
    uint8_t b;
    size_t got = 0;
    sl_status_t st = rt->pf->file_read(rt->pf->ctx, fd, &b, 1, &got);
    *c = (st == SL_OK && got) ? b : -1;
    return st;
}

static int is_ws(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* Parse one decimal header field; *c is the lookahead byte. Comments are not accepted. */
static sl_status_t ppm_uint(sl_runtime_t *rt, sl_file_t fd, int *c, int *out) {
    sl_status_t st = SL_OK;
    int v = 0;
    while (st == SL_OK && is_ws(*c)) st = rd_byte(rt, fd, c);
    if (st != SL_OK) return st;
    if (*c < '0' || *c > '9') return SL_ERR_CORRUPT;
    while (*c >= '0' && *c <= '9') {
        v = v * 10 + (*c - '0');
        if (v > 65535) return SL_ERR_CORRUPT;
        if ((st = rd_byte(rt, fd, c)) != SL_OK) return st;
    }
    *out = v;
    return SL_OK;
}

/* The rest of a P6 header after its "P6" magic. */
static sl_status_t ppm_header(sl_runtime_t *rt, sl_file_t fd, int *w, int *h) {
    int c, maxval = 0;
    sl_status_t st;
    if ((st = rd_byte(rt, fd, &c)) != SL_OK) return st;
    if ((st = ppm_uint(rt, fd, &c, w)) != SL_OK || (st = ppm_uint(rt, fd, &c, h)) != SL_OK ||
        (st = ppm_uint(rt, fd, &c, &maxval)) != SL_OK) return st;
    /* ppm_uint consumed the single whitespace byte that ends the header */
    if (!is_ws(c) || maxval != 255) return SL_ERR_CORRUPT;
    return SL_OK;
}

static int jpeg_sink(void *user, const unsigned char *data, size_t len) {
    sl_runtime_t *rt = (sl_runtime_t *)user;
    sl_status_t st = write_full(rt, rt->job.out, data, len);
    if (st != SL_OK && rt->job.io_err == SL_OK) rt->job.io_err = st;
    return st != SL_OK;
}

/* The film stream emits rows in order, after its radius-dependent delay. */
static int stream_emit_jpeg(int y, const unsigned char *rgb, int width, void *user) {
    sl_runtime_t *rt = (sl_runtime_t *)user;
    (void)y;
    (void)width;
    sl_jpeg_row(rt->job.enc, rgb);
    return sl_jpeg_ok(rt->job.enc) ? 0 : -1;
}

/* Teardown of the current job, resumable: every handle and the output name stay owned until the
 * platform confirms the close (and, for a failed or untrusted job, the removal). Returns SL_OK
 * when the job is fully released, the blocking status otherwise. Called again on a later step. */
static sl_status_t job_cleanup(sl_runtime_t *rt) {
    const sl_platform_t *pf = rt->pf;
    sl_rt_job_t *job = &rt->job;
    sl_status_t st;
    if (!job->cleanup) return SL_OK;
    if (job->in >= 0) {
        st = pf->file_close(pf->ctx, job->in);
        if (!close_done(st)) return st;          /* retained: retry, never forget the handle */
        job->in = -1;
    }
    if (job->out >= 0) {
        /* Commit a completed output before closing it; a platform may publish it here (the CF
         * bridge's staged output). BUSY: storage is not granted now, retry on a later step. */
        if (job->result == SL_OK) {
            st = pf->file_sync(pf->ctx, job->out);
            if (st == SL_ERR_BUSY) return st;
            if (st != SL_ERR_UNSUPPORTED) job->result = st;   /* no sync service: not an error */
        }
        st = pf->file_close(pf->ctx, job->out);
        if (!close_done(st)) return st;
        job->out = -1;
        /* A close that reports the output untrustworthy after releasing it (a raced write,
         * SL-027) turns a "successful" job into a failed one. */
        if (st != SL_OK && job->result == SL_OK) job->result = st;
    }
    if (job->out_opened && job->result != SL_OK) {
        st = pf->file_remove(pf->ctx, job->req.out);   /* no partial or failed JPEG */
        if (st != SL_OK && st != SL_ERR_NOT_FOUND) return st;
    }
    job->out_opened = 0;
    job->cleanup = 0;
    job->active = 0;
    job->enc = NULL;
    job->stream = NULL;
    job->dn = NULL;
    job->film = NULL;
    job->profile = NULL;
    job->row = NULL;
    rt->last_job_id = job->req.id;
    rt->last_job_status = job->result;
#ifdef SL_UI_RUNTIME
    if (rt->gui) {
        if (job->result == SL_OK)
            snprintf(rt->gui->status, sizeof(rt->gui->status), "Developed %s", job->req.out);
        else
            snprintf(rt->gui->status, sizeof(rt->gui->status), "Job %d failed (%d)", job->req.id,
                     (int)job->result);
        rt->redraw = 1;
    }
    logf_(rt, "job %d %s -> %s: %d", job->req.id, job->req.in, job->req.out, (int)job->result);
    return SL_OK;
#else
    if (job->result == SL_OK)
        snprintf(rt->gui->status, sizeof(rt->gui->status), "Developed %s", job->req.out);
    else
        snprintf(rt->gui->status, sizeof(rt->gui->status), "Job %d failed (%d)", job->req.id,
                 (int)job->result);
    logf_(rt, "job %d %s -> %s: %d", job->req.id, job->req.in, job->req.out, (int)job->result);
    rt->redraw = 1;
    return SL_OK;
#endif
}

/* Start the teardown. The outcome is recorded now; the resources are released on this or a
 * later step. A platform that cannot close/remove yet (Canon owns the card) leaves the job in
 * cleanup, so sl_rt_idle() stays 0 and no new job can start. */
static sl_status_t job_finish(sl_runtime_t *rt, sl_status_t st) {
    const sl_platform_t *pf = rt->pf;
    sl_rt_job_t *job = &rt->job;
    if (rt->job_aux.base) pf->arena_release(pf->ctx, &rt->job_aux);
    if (rt->job_mem.base) pf->arena_release(pf->ctx, &rt->job_mem);
    job->active = 0;
    job->result = st;
    job->cleanup = 1;
    rt->last_job_id = job->req.id;
    rt->last_job_status = st;
    return job_cleanup(rt);
}

/* Base recipe (custom, or the selected profile file) + the configured develop settings. */
static sl_status_t job_profile(sl_runtime_t *rt, char *text) {
    sl_profile_t base;
    size_t n;
    if (rt->cfg.use_custom_recipe) {
        base = rt->cfg.custom_recipe;
    } else {
        sl_status_t st = read_file(rt, PROFILE_FILES[active_profile(rt)], (uint8_t *)text, SL_RT_PROFILE_MAX, &n);
        if (st != SL_OK) return st;
        text[n] = '\0';
        if (sl_profile_parse(&base, text) != 0) return SL_ERR_CORRUPT;
    }
    sl_config_build_effective_profile(&rt->cfg, &base, rt->job.profile);
    sl_film_compile(rt->job.film, rt->job.profile);
    /* All configured effects are rendered by jobs: NR/hot-pixel in the bounded streaming
     * denoise stage, then per-pixel film, halation, bloom and grain in the film stream. */
    return SL_OK;
}

/* Denoised row -> streaming film pipeline (per-pixel film, halation, bloom, grain).
 * The stream may delay rows; its emit callback drives the JPEG encoder. */
static int job_emit_row(void *user, int y, uint8_t *rgb) {
    sl_runtime_t *rt = (sl_runtime_t *)user;
    sl_rt_job_t *job = &rt->job;
    if (sl_film_stream_push(job->stream, y, rgb, job->w) != 0) {
        if (job->io_err == SL_OK) job->io_err = SL_ERR_IO;
        return -1;
    }
    return 0;
}

static sl_status_t job_start(sl_runtime_t *rt) {
    const sl_platform_t *pf = rt->pf;
    sl_rt_job_t *job = &rt->job;
    size_t enc_bytes, need, stream_bytes, dn_bytes, hdr_len = 0;
    void *enc_mem, *stream_mem, *dn_mem;
    char *text;
    sl_status_t st;
    int c0 = -1, c1 = -1, w = 0, h = 0;
    int nr_hp = rt->cfg.hot_pixel;
    fx_t nr_ch = sl_config_chroma_nr(&rt->cfg);
    fx_t nr_lu = sl_config_luma_nr(&rt->cfg);

    memset(job, 0, sizeof(*job));
    job->in = job->out = -1;
    job->active = 1;
    job->req = rt->queue[rt->q_head];
    rt->q_head = (rt->q_head + 1) % SL_RT_QUEUE;
    rt->q_count--;

    job->in = pf->file_open(pf->ctx, job->req.in, SL_FILE_READ);
    if (job->in < 0) return job->in;
    if ((st = rd_byte(rt, job->in, &c0)) != SL_OK || (st = rd_byte(rt, job->in, &c1)) != SL_OK) return st;
    if (c0 == 'P' && c1 == '6') {
        if ((st = ppm_header(rt, job->in, &w, &h)) != SL_OK) return st;
    } else if (c0 == 'I' && c1 == 'I') {
        if (!(rt->caps.flags & SL_CAP_FILE_READ_AT)) return SL_ERR_UNSUPPORTED;
        st = sl_cr2src_probe(&job->cr2, pf, job->in, rt->scratch, SL_CR2SRC_HEADER, &hdr_len);
        if (st != SL_OK) return st;
        job->is_cr2 = 1;
        w = job->cr2.width;
        h = job->cr2.height;
    } else {
        return SL_ERR_CORRUPT;
    }
    if (w < 1 || h < 1 || w > SL_RT_MAX_DIM || h > SL_RT_MAX_DIM) return SL_ERR_CORRUPT;

    /* Budget: the job arena (encoder, decoder, NR workspace) is granted up front; the
     * film-stream arena is a second grant sized by sl_film_stream_footprint(). */
    enc_bytes = sl_jpeg_footprint(w);
    dn_bytes = sl_denoise_stream_workspace(w, h, nr_hp, nr_ch, nr_lu);
    need = ALIGN8(enc_bytes) + ALIGN8(sizeof(sl_film_t)) + ALIGN8(sizeof(sl_profile_t)) +
           ALIGN8((size_t)w * 3u) + ALIGN8(SL_RT_PROFILE_MAX + 1) + ALIGN8(dn_bytes) +
           (job->is_cr2 ? sl_cr2src_footprint(&job->cr2) : 0) + ARENA_SLACK;
    if ((st = pf->arena_init(pf->ctx, &rt->job_mem, need, SL_ALLOC_CLASS_ARENA)) != SL_OK) {
        logf_(rt, "job %d needs %lu bytes: refused (%d)", job->req.id, (unsigned long)need, (int)st);
        return st;
    }
    if (need > rt->job_bytes_peak) rt->job_bytes_peak = need;
    enc_mem = sl_arena_alloc(&rt->job_mem, enc_bytes, 8);
    job->film = (sl_film_t *)sl_arena_alloc(&rt->job_mem, sizeof(sl_film_t), 8);
    job->profile = (sl_profile_t *)sl_arena_alloc(&rt->job_mem, sizeof(sl_profile_t), 8);
    job->row = (uint8_t *)sl_arena_alloc(&rt->job_mem, (size_t)w * 3u, 8);
    text = (char *)sl_arena_alloc(&rt->job_mem, SL_RT_PROFILE_MAX + 1, 1);
    dn_mem = dn_bytes ? sl_arena_alloc(&rt->job_mem, dn_bytes, 8) : NULL;
    if (!enc_mem || !job->film || !job->profile || !job->row || !text || (dn_bytes && !dn_mem))
        return SL_ERR_NOMEM;
    if (job->is_cr2 && (st = sl_cr2src_start(&job->cr2, &rt->job_mem, rt->scratch, hdr_len)) != SL_OK) return st;

    if ((st = job_profile(rt, text)) != SL_OK) return st;
    if (dn_bytes) {
        job->dn = sl_denoise_stream_init(dn_mem, dn_bytes, w, h, nr_hp, nr_ch, nr_lu,
                                         job_emit_row, rt);
        if (!job->dn) return SL_ERR_NOMEM;
    }

    st = output_create_ok(rt) ? SL_OK : SL_ERR_UNSUPPORTED;
    if (st != SL_OK) return st;                       /* no atomic create-if-absent (SL-029) */
    job->out = pf->file_open(pf->ctx, job->req.out, SL_FILE_CREATE_EXCL);
    if (job->out < 0) return job->out;                /* SL_ERR_EXISTS never overwrites */
    job->out_opened = 1;
    job->enc = sl_jpeg_begin_sink(enc_mem, enc_bytes, jpeg_sink, rt, w, h, SL_RT_JPEG_QUALITY);
    if (!job->enc) return job->io_err != SL_OK ? job->io_err : SL_ERR_IO;
    job->w = w;
    job->h = h;

    /* Streaming film pipeline: per-pixel film -> halation -> bloom -> grain, all from a second
     * arena whose size is exactly sl_film_stream_footprint(). O(width * radius), no full image. */
    stream_bytes = sl_film_stream_footprint(w, h, job->film);
    if (stream_bytes == 0) return SL_ERR_INVALID_ARG;
    if ((st = pf->arena_init(pf->ctx, &rt->job_aux, stream_bytes, SL_ALLOC_CLASS_ARENA)) != SL_OK) {
        logf_(rt, "job %d stream needs %lu bytes: refused (%d)", job->req.id,
              (unsigned long)stream_bytes, (int)st);
        return st;
    }
    stream_mem = sl_arena_alloc(&rt->job_aux, stream_bytes, 8);
    if (!stream_mem) return SL_ERR_NOMEM;
    job->stream = sl_film_stream_init(stream_mem, stream_bytes, w, h, job->film,
                                      SL_RT_GRAIN_SEED, stream_emit_jpeg, rt);
    if (!job->stream) return SL_ERR_NOMEM;
    if (need + stream_bytes > rt->job_bytes_peak) rt->job_bytes_peak = need + stream_bytes;
    logf_(rt, "job %d: job arena %lu B + film stream %lu B", job->req.id,
          (unsigned long)need, (unsigned long)stream_bytes);
    return SL_OK;
}

static void job_step(sl_runtime_t *rt) {
    sl_rt_job_t *job = &rt->job;
    sl_status_t st = SL_OK;
    if (!job->active) {
        if (job->cleanup) { (void)job_cleanup(rt); return; }   /* finish the interrupted job first */
        if (rt->q_count == 0) return;
        if ((st = job_start(rt)) != SL_OK) { (void)job_finish(rt, st); return; }
    }
    for (int k = 0; k < SL_RT_ROWS_PER_STEP && job->y < job->h; k++) {
        uint8_t *p = job->row;
        int produced = 1;
        st = job->is_cr2 ? sl_cr2src_row(&job->cr2, p, &produced)
                         : read_full(rt, job->in, p, (size_t)job->w * 3u);
        if (st != SL_OK) break;
        if (!produced) continue;
        /* Raw row -> optional streaming NR -> streaming film/effects/grain -> JPEG.
         * Both streams may delay rows, so they are finished in pipeline order below. */
        if (job->dn) {
            if (sl_denoise_stream_push(job->dn, job->y, p) != 0) {
                st = job->io_err != SL_OK ? job->io_err : SL_ERR_IO;
                break;
            }
        } else if (sl_film_stream_push(job->stream, job->y, p, job->w) != 0) {
            st = job->io_err != SL_OK ? job->io_err : SL_ERR_IO;
            break;
        }
        if (!sl_jpeg_ok(job->enc)) { st = job->io_err != SL_OK ? job->io_err : SL_ERR_IO; break; }
        job->y++;
    }
    if (st == SL_OK && job->y == job->h) {
        if (job->dn && !job->dn_flushed) {
            if (sl_denoise_stream_finish(job->dn) != 0)
                st = job->io_err != SL_OK ? job->io_err : SL_ERR_IO;
            job->dn_flushed = 1;
        }
        if (st == SL_OK && sl_film_stream_finish(job->stream) != 0)
            st = job->io_err != SL_OK ? job->io_err : SL_ERR_IO;
        if (st == SL_OK && !sl_jpeg_end(job->enc))
            st = job->io_err != SL_OK ? job->io_err : SL_ERR_IO;
    }
    if (st != SL_OK || job->y == job->h) (void)job_finish(rt, st);
}

/* ---- lifecycle ---- */

sl_status_t sl_rt_init(sl_runtime_t *rt, const sl_platform_t *pf) {
    sl_contract_version_t v;
    size_t need;
    sl_status_t st;
    if (!rt) return SL_ERR_INVALID_ARG;
    memset(rt, 0, sizeof(*rt));
    rt->cfg_slot = -1;
    rt->cfg_fd = -1;
    rt->job.in = rt->job.out = -1;
    if (!platform_complete(pf)) return SL_ERR_INVALID_ARG;
    rt->pf = pf;

    v = pf->contract_version(pf->ctx);
    if (v.major != SL_CONTRACT_MAJOR || v.minor < SL_CONTRACT_MINOR) {
        logf_(rt, "contract %u.%u unsupported (need %u.%u)", v.major, v.minor,
              SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);
        return SL_ERR_UNSUPPORTED;
    }
    rt->caps.struct_size = sizeof(rt->caps);
    pf->get_capabilities(pf->ctx, &rt->caps);
    if ((rt->caps.flags & (SL_CAP_DISPLAY | SL_CAP_INPUT)) != (SL_CAP_DISPLAY | SL_CAP_INPUT) ||
        rt->caps.display_width != SL_GUI_WIDTH || rt->caps.display_height != SL_GUI_HEIGHT ||
        !(rt->caps.display_formats & SL_FMT_RGB888) || !rt->caps.display_can_present_partial) {
        logf_(rt, "display/input unavailable or unsupported format: not starting");
        return SL_ERR_UNSUPPORTED;
    }
    if (rt->caps.allocator_mode == SL_ALLOC_NONE || rt->caps.ram_budget_bytes == 0) {
        logf_(rt, "RAM budget unknown: not starting");
        return SL_ERR_NOMEM;
    }

    need = ALIGN8(sizeof(sl_gui_app_t)) + ALIGN8(SL_GUI_WIDTH * 3) + ALIGN8(SL_CONFIG_MAX_BYTES) + ARENA_SLACK;
    if ((st = pf->arena_init(pf->ctx, &rt->session, need, SL_ALLOC_CLASS_ARENA)) != SL_OK) {
        logf_(rt, "session needs %lu bytes, budget %lu: not starting", (unsigned long)need,
              (unsigned long)rt->caps.ram_budget_bytes);
        return st;
    }
    rt->gui = (sl_gui_app_t *)sl_arena_alloc(&rt->session, sizeof(sl_gui_app_t), 8);
    rt->disp_row = (uint8_t *)sl_arena_alloc(&rt->session, SL_GUI_WIDTH * 3, 8);
    rt->scratch = (uint8_t *)sl_arena_alloc(&rt->session, SL_CONFIG_MAX_BYTES, 8);
    if (!rt->gui || !rt->disp_row || !rt->scratch) {
        pf->arena_release(pf->ctx, &rt->session);
        return SL_ERR_NOMEM;
    }
    sl_color_init();   /* sRGB<->linear tables the film pass needs; idempotent, static */
    sl_gui_init(rt->gui);
    config_load(rt);
    config_to_gui(rt);
    rt->session_bytes = need;
    rt->running = 1;
    rt->redraw = 1;
    logf_(rt, "runtime started: session %lu of %lu budget bytes", (unsigned long)need,
          (unsigned long)rt->caps.ram_budget_bytes);
    return SL_OK;
}

#ifdef SL_UI_RUNTIME
sl_status_t sl_rt_init_headless(sl_runtime_t *rt, const sl_platform_t *pf) {
    sl_contract_version_t v;
    size_t need;
    sl_status_t st;
    if (!rt) return SL_ERR_INVALID_ARG;
    memset(rt, 0, sizeof(*rt));
    rt->cfg_slot = -1;
    rt->cfg_fd = -1;
    rt->job.in = rt->job.out = -1;
    if (!platform_complete_headless(pf)) return SL_ERR_INVALID_ARG;
    rt->pf = pf;

    v = pf->contract_version(pf->ctx);
    if (v.major != SL_CONTRACT_MAJOR || v.minor != SL_CONTRACT_MINOR) {
        logf_(rt, "contract %u.%u not %u.%u: not starting", v.major, v.minor, SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);
        return SL_ERR_UNSUPPORTED;
    }
    rt->caps.struct_size = sizeof(rt->caps);
    pf->get_capabilities(pf->ctx, &rt->caps);
    if (rt->caps.allocator_mode == SL_ALLOC_NONE || rt->caps.ram_budget_bytes == 0) {
        logf_(rt, "RAM budget unknown: not starting");
        return SL_ERR_NOMEM;
    }

    need = ALIGN8(SL_CONFIG_MAX_BYTES) + ARENA_SLACK;
    if ((st = pf->arena_init(pf->ctx, &rt->session, need, SL_ALLOC_CLASS_ARENA)) != SL_OK) {
        logf_(rt, "session allocation failed: %d", (int)st);
        return st;
    }
    rt->scratch = (uint8_t *)sl_arena_alloc(&rt->session, SL_CONFIG_MAX_BYTES, 8);
    if (!rt->scratch) {
        pf->arena_release(pf->ctx, &rt->session);
        return SL_ERR_NOMEM;
    }
    sl_color_init();
    config_load(rt);
    rt->session_bytes = need;
    rt->running = 1;
    logf_(rt, "runtime started: session %lu of %lu budget bytes", (unsigned long)need,
          (unsigned long)rt->caps.ram_budget_bytes);
    return SL_OK;
}

sl_status_t sl_rt_set_headless_recipe(sl_runtime_t *rt, const sl_config_t *recipe) {
    if (!rt || !rt->running || rt->gui || !recipe) return SL_ERR_INVALID_ARG;
    if (!sl_rt_idle(rt) || rt->cfg_pending) return SL_ERR_BUSY;
    uint32_t sequence = rt->cfg.sequence;
    rt->cfg = *recipe;
    rt->cfg.sequence = sequence;
    sl_config_validate(&rt->cfg);
    rt->cfg_dirty = 1;
    return SL_OK;
}

sl_status_t sl_rt_cancel_headless(sl_runtime_t *rt) {
    if (!rt || !rt->running || rt->gui) return SL_ERR_INVALID_ARG;
    rt->q_count = 0;
    if (rt->job.active) return job_finish(rt, SL_ERR_BUSY);
    if (rt->job.cleanup && rt->job.result == SL_OK) rt->job.result = SL_ERR_BUSY;
    return job_cleanup(rt);
}
#endif

static int map_input(SlInputEvent e, sl_gui_event_t *out) {
    switch (e) {
    case SL_INPUT_UP:   *out = SL_GUI_UP;   return 1;
    case SL_INPUT_DOWN: *out = SL_GUI_DOWN; return 1;
    case SL_INPUT_SET:  *out = SL_GUI_SET;  return 1;
    case SL_INPUT_MENU: *out = SL_GUI_BACK; return 1;
    default: return 0;   /* other logical events have no GUI meaning yet */
    }
}

sl_status_t sl_rt_step(sl_runtime_t *rt) {
    sl_status_t st = SL_OK;
    if (!rt || !rt->running) return SL_ERR_INVALID_ARG;
    for (int i = 0;
#ifdef SL_UI_RUNTIME
         rt->gui &&
#endif
         i < SL_RT_EVENTS_PER_STEP; i++) {
        SlInputEvent e = SL_INPUT_NONE;
        uint32_t ts = 0;
        sl_gui_event_t g;
        st = rt->pf->poll_input_event(rt->pf->ctx, &e, &ts);
        if (st != SL_OK || e == SL_INPUT_NONE) break;
        rt->events++;
        if (map_input(e, &g)) {
            sl_gui_handle_event(rt->gui, g);
            config_from_gui(rt);
            rt->redraw = 1;
        }
    }
    job_step(rt);
    if (rt->redraw) {
        sl_gui_backend_t be;
        be.ctx = rt;
        be.fill_rect = be_fill;
        be.blit_span = be_span;
        rt->disp_err = SL_OK;
        sl_gui_render(rt->gui, &be);
        rt->frames++;
        rt->redraw = 0;
        if (st == SL_OK) st = rt->disp_err;
    }
    rt->steps++;
    return st;
}

int sl_rt_submit_develop(sl_runtime_t *rt, const char *in_name, const char *out_name) {
    sl_rt_req_t *r;
    if (!rt || !rt->running) return SL_ERR_INVALID_ARG;
    if (!output_create_ok(rt)) return SL_ERR_UNSUPPORTED;   /* no atomic create-if-absent */
    if (!valid_name(rt, in_name) || !valid_name(rt, out_name)) return SL_ERR_INVALID_ARG;
    if (rt->q_count == SL_RT_QUEUE) return SL_ERR_BUSY;
    r = &rt->queue[(rt->q_head + rt->q_count) % SL_RT_QUEUE];
    r->id = ++rt->next_id;
    snprintf(r->in, sizeof(r->in), "%s", in_name);
    snprintf(r->out, sizeof(r->out), "%s", out_name);
    rt->q_count++;
    return r->id;
}

int sl_rt_idle(const sl_runtime_t *rt) {
    return !rt || (!rt->job.active && !rt->job.cleanup && rt->q_count == 0);
}

sl_status_t sl_rt_shutdown(sl_runtime_t *rt) {
    sl_status_t st;
    if (!rt || !rt->running) return SL_OK;
    if (rt->job.active) (void)job_finish(rt, SL_ERR_BUSY);   /* aborted: partial output removed */
    if (rt->job.cleanup) {
        st = job_cleanup(rt);
        if (st != SL_OK) return st;                 /* retained: keep running, retry later */
        if (rt->job.cleanup) return SL_ERR_BUSY;
    }
    rt->q_count = 0;
    st = config_save(rt);
    if (rt->cfg_fd >= 0) return st != SL_OK ? st : SL_ERR_BUSY;  /* retained: retry the close */
    rt->pf->arena_release(rt->pf->ctx, &rt->session);
    rt->gui = NULL;
    rt->disp_row = rt->scratch = NULL;
    rt->running = 0;
    logf_(rt, "runtime stopped (save %d)", (int)st);
    return st;
}
