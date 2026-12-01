/* sl_30d.c -- EOS 30D Platform Contract v0.2 adapter.  See sl_30d.h for the evidence trail.
 * Portable C: no libc file I/O, no allocator, no printf; the reserve comes from the
 * service.  File calls are refused unless the service supplies a mounted CF filesystem, in
 * which case they go through the sl_fio.h adapter.  GPLv2. Part of Silver Lantern.
 */
#include "sl_30d.h"

#include <string.h>

#include "sl_input.h"   /* payload/text: hardware-tested 30D MPU key decode */
#include "sl_menu.h"    /* SL_BTN_* */

#define ALIGN8(n) (((size_t)(n) + 7u) & ~(size_t)7u)

/* The packed 4bpp pixel is an index into Canon's live 16-entry palette, not a luma level
 * (header and docs/handover/NATIVE_GUI_NORMAL.md).  Pick the nearest entry in a
 * perceptually weighted RGB metric: 2R + 5G + 1B, the usual integer approximation of
 * luminance sensitivity.  The palette comes from the service on every draw; this function
 * never assumes a fixed palette.  Ties go to the lower index, so the result is stable. */
static unsigned nearest_palette(const uint8_t *pal, unsigned r, unsigned g, unsigned b) {
    unsigned best = 0, bestd = 0xFFFFFFFFu;
    for (unsigned i = 0; i < SL_30D_PALETTE_ENTRIES; i++) {
        int dr = (int)r - pal[i * 3 + 0];
        int dg = (int)g - pal[i * 3 + 1];
        int db = (int)b - pal[i * 3 + 2];
        unsigned d = 2u * (unsigned)(dr * dr) + 5u * (unsigned)(dg * dg) +
                     (unsigned)(db * db);
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}

static void a_log(void *ctx, const char *msg) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    if (!a) return;
    a->log_lines++;
    if (a->svc.log) a->svc.log(a->svc.ctx, msg);
}

/* ---- capabilities ---- */

/* A filesystem service is present when any part of it was supplied; a partial table then
 * fails sl_fio_init instead of being half-used. */
static int fio_present(const sl_fio_services_t *s) {
    return s && (s->root || s->open || s->create || s->read || s->write || s->seek ||
                 s->close || s->size || s->remove);
}

static sl_contract_version_t a_version(void *ctx) {
    sl_contract_version_t v;
    (void)ctx;
    v.major = SL_CONTRACT_MAJOR;
    v.minor = SL_CONTRACT_MINOR;
    return v;
}

static void a_caps(void *ctx, SlCapabilitySet *out) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    uint32_t size;
    if (!a || !out) return;
    size = out->struct_size;
    if (size < sizeof(*out)) return;          /* older layout: report nothing */
    memset(out, 0, sizeof(*out));
    out->struct_size = size;
    if (!a->running) return;                  /* stopped: every capability is withdrawn */

    /* Enabled: display (RGB888 in, packed 4bpp out), logical input, logging. */
    out->flags = SL_CAP_DISPLAY | SL_CAP_INPUT | SL_CAP_LOGGING;
    out->display_width = SL_30D_LCD_W;
    out->display_height = SL_30D_LCD_H;
    out->display_formats = SL_FMT_RGB888;     /* the only format the engine produces */
    out->display_can_present_partial = 1;     /* rows, as the GUI renders them */

    /* Disabled: no Live View, no full-field preview, no frame rate. */
    out->has_live_view = 0;
    out->has_full_field_preview = 0;
    out->max_preview_fps = 0;

    /* Sensor nominal [DOC] (HARDWARE_MAP.md); not a readout capability. */
    out->raw_width = 3504;
    out->raw_height = 2336;

    /* Storage: the physical slot, and the filesystem only if one is really mounted. The
     * capabilities are reported one property at a time (SL-030): the SL namespace is confined
     * to the root, capture arbitration is the arbiter's modelled quiesce (not an interlock),
     * exclusive create needs the service's create-if-absent wrapper, and durability is never
     * claimed because the evidenced interface has no sync. */
    out->has_cf = a->has_cf;
    if (a->has_fs) {
        out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK | SL_CAP_FILE_READ_AT;
        if (a->svc.fio.create_excl) out->flags |= SL_CAP_FILE_CREATE_EXCL;
        out->storage_flags = SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                             SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED;
        if (a->svc.fio.create_excl) out->storage_flags |= SL_STORAGE_EXCLUSIVE_CREATE;
        out->max_path_bytes = SL_FIO_NAME_MAX;
    } else if (!fio_present(&a->svc.fio)) {
        out->storage_flags = SL_STORAGE_UPDATER_CONTEXT;   /* no filesystem in this context */
        out->max_path_bytes = 0;
    } else {
        out->storage_flags = 0;                            /* service exists, no card mounted */
        out->max_path_bytes = 0;
    }

    /* Memory: exactly what the service grants, and nothing else. */
    out->ram_budget_bytes = a->reserve ? a->reserve_size : 0;
    out->ram_budget_largest_block = a->reserve ? a->reserve_size : 0;
    out->allocator_mode = a->reserve ? SL_ALLOC_STATIC_ARENA : SL_ALLOC_NONE;

    /* Logical events this context can produce: UP/DOWN from the Quick Control Dial, SET. */
    out->input_flags = (1u << SL_INPUT_UP) | (1u << SL_INPUT_DOWN) | (1u << SL_INPUT_SET);
    out->tick_ms_resolution = 0;              /* no timer service is claimed */
}

/* ---- memory: grants inside the service reserve ---- */

static sl_status_t a_arena_init(void *ctx, SlArena *ar, size_t bytes, SlAllocClass cls) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    size_t off = 0, want;
    int slot = -1, clear = 0;
    if (!a || !ar || bytes == 0) return SL_ERR_INVALID_ARG;
    memset(ar, 0, sizeof(*ar));
    if (!a->running) return SL_ERR_UNSUPPORTED;
    if (!a->reserve || a->reserve_size == 0) return SL_ERR_NOMEM;
    want = ALIGN8(bytes);
    if (want < bytes || want > a->reserve_size) return SL_ERR_NOMEM;

    /* Lowest free offset: the whole candidate range [off, off+want) must be clear, not just
     * its first byte. Any live grant that overlaps the range moves the candidate past that
     * grant; the range is re-tested, so a hole smaller than the request is skipped rather
     * than overlapped. Each iteration passes at least one grant, so the loop is bounded. */
    for (int step = 0; step <= SL_30D_MAX_GRANTS; step++) {
        const sl_30d_grant_t *hit = NULL;
        size_t oend = (want > SIZE_MAX - off) ? SIZE_MAX : off + want;
        for (int i = 0; i < SL_30D_MAX_GRANTS; i++) {
            const sl_30d_grant_t *g = &a->grants[i];
            if (!g->live || !(g->off < oend && off < g->off + g->size)) continue;
            if (!hit || g->off + g->size > hit->off + hit->size) hit = g;
        }
        if (!hit) { clear = 1; break; }
        off = hit->off + hit->size;
    }
    if (!clear) return SL_ERR_NOMEM;              /* no clear range within the step bound */
    if (off > a->reserve_size || want > a->reserve_size - off) return SL_ERR_NOMEM;

    for (int i = 0; i < SL_30D_MAX_GRANTS; i++) {
        if (!a->grants[i].live) { slot = i; break; }
    }
    if (slot < 0) return SL_ERR_NOMEM;

    a->grants[slot].off = off;
    a->grants[slot].size = want;
    a->grants[slot].live = 1;
    a->grants_live++;
    a->used += want;
    if (a->used > a->high_water) a->high_water = a->used;

    ar->base = a->reserve + off;
    ar->size = want;
    ar->cls = cls;
    return SL_OK;
}

static void a_arena_release(void *ctx, SlArena *ar) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    if (!a || !ar) return;
    for (int i = 0; i < SL_30D_MAX_GRANTS; i++) {
        sl_30d_grant_t *g = &a->grants[i];
        if (g->live && a->reserve + g->off == (uint8_t *)ar->base) {
            g->live = 0;
            a->grants_live--;
            a->used -= g->size;
            memset(ar, 0, sizeof(*ar));
            return;
        }
    }
    /* Not ours: an unknown or already released arena is ignored, never double-counted. */
}

/* ---- display: RGB888 rect -> packed 4bpp LCD ---- */

/* The bound authority names SL (always true when none is bound). */
static int guest_permitted(const sl_30d_t *a) {
    return !a->authority || sl_gui_display_owner(a->authority) == SL_GUI_OWNER_SL;
}

void sl_30d_bind_display(sl_30d_t *a, const sl_gui_display_t *d) {
    if (a) a->authority = d;
}

static sl_status_t a_present_rect(void *ctx, const SlFrame *f, int x, int y, int w, int h) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_30d_view_t v;
    sl_status_t st;
    int rx, ry, rw, rh;
    if (!a) return SL_ERR_INVALID_ARG;
    a->present_calls++;
    if (!a->running) {
        a->present_rejects++;
        return SL_ERR_UNSUPPORTED;
    }
    if (!f || !f->pixels || f->format != SL_PIXEL_FMT_RGB888 || w <= 0 || h <= 0 ||
        w > f->width || h > f->height || f->stride_bytes < w * 3 ||
        x < 0 || y < 0 || x > SL_30D_LCD_W - w || y > SL_30D_LCD_H - h) {
        a->present_rejects++;
        return (f && f->format != SL_PIXEL_FMT_RGB888) ? SL_ERR_UNSUPPORTED : SL_ERR_INVALID_ARG;
    }

    /* The Canon GUI context is only valid inside a draw callback; ask every time and keep
     * nothing after display_end. */
    memset(&v, 0, sizeof(v));
    st = a->svc.display_begin(a->svc.ctx, &v);
    if (st != SL_OK) {
        a->present_busy++;
        return st;
    }
    if (!guest_permitted(a)) {               /* revoked before the lock was taken */
        a->svc.display_end(a->svc.ctx, v.generation);
        a->present_busy++;
        return SL_ERR_BUSY;
    }
    if (!v.fb || v.stride != SL_30D_LCD_STRIDE || v.width != SL_30D_LCD_W ||
        v.height != SL_30D_LCD_H || v.w <= 0 || v.h <= 0 ||
        v.x < 0 || v.y < 0 || v.x > v.width - v.w || v.y > v.height - v.h) {
        a->svc.display_end(a->svc.ctx, v.generation);
        a->present_rejects++;
        a_log(a, "display context bounds do not match the 320x240 packed LCD");
        return SL_ERR_INVALID_ARG;
    }

    /* Clip to the draw window, the context and the LCD.  The guest owns the window, not
     * the screen: anything outside it is Canon's and is never written. */
    rx = x > v.x ? x : v.x;
    ry = y > v.y ? y : v.y;
    {
        int right = x + w, wright = v.x + v.w;
        int bottom = y + h, wbottom = v.y + v.h;
        if (right > wright) right = wright;
        if (bottom > wbottom) bottom = wbottom;
        if (right > v.width) right = v.width;
        if (bottom > v.height) bottom = v.height;
        rw = right - rx;
        rh = bottom - ry;
    }
    if (rw <= 0 || rh <= 0) {                       /* fully outside: nothing to draw */
        a->svc.display_end(a->svc.ctx, v.generation);
        a->present_clipped++;
        return SL_OK;
    }
    if (rw != w || rh != h || rx != x || ry != y) a->present_clipped++;

    for (int r = 0; r < rh; r++) {
        /* Canon's GUI task has a lower priority number and preempts SL mid-frame.  Ask
         * before every row; if the window is no longer current, stop and report it. */
        if (!a->svc.display_owned(a->svc.ctx, v.generation) || !guest_permitted(a)) {
            a->svc.display_end(a->svc.ctx, v.generation);
            a->present_busy++;
            a_log(a, "display ownership lost mid-frame; stock redraw will repaint");
            return SL_ERR_BUSY;
        }
        {
            const uint8_t *src = (const uint8_t *)f->pixels +
                                 (size_t)(ry - y + r) * (size_t)f->stride_bytes +
                                 (size_t)(rx - x) * 3u;
            uint8_t *row = v.fb + (size_t)(ry + r) * (size_t)SL_30D_LCD_ROW_BYTES;
            for (int i = 0; i < rw; i++) {
                size_t px = (size_t)(rx + i);
                uint8_t *b = row + (px >> 1);
                unsigned idx = nearest_palette(v.palette, src[i * 3 + 0], src[i * 3 + 1],
                                               src[i * 3 + 2]);
                /* Even x is the low nibble, odd x the high nibble (fast fill 0xFF926CB0). */
                if (px & 1u) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(idx << 4));
                else         *b = (uint8_t)((*b & 0xF0u) | (uint8_t)idx);
            }
        }
    }
    a->svc.display_end(a->svc.ctx, v.generation);
    return SL_OK;
}

/* ---- input: MPU key messages -> decoded logical events ---- */

/* sl_input.c reports through this global hook.  sl_simpf.c is the host simulator's other
 * client of sl_input.c; the two are never linked into the same binary. */
static sl_30d_t *event_target;

void sl_input_event(int btn) {
    sl_30d_t *a = event_target;
    SlInputEvent ev;
    if (!a) return;
    switch (btn) {
    case SL_BTN_UP:   ev = SL_INPUT_UP;   break;
    case SL_BTN_DOWN: ev = SL_INPUT_DOWN; break;
    case SL_BTN_SET:  ev = SL_INPUT_SET;  break;
    default:          return;   /* SL_BTN_BACK (MENU) is not advertised here: R-17 */
    }
    if (a->ev_len >= SL_30D_EVENT_QUEUE) {
        a->events_dropped++;
        return;
    }
    a->eventq[(a->ev_head + a->ev_len) % SL_30D_EVENT_QUEUE] = ev;
    a->ev_len++;
    a->events_emitted++;
}

static sl_status_t a_poll_input(void *ctx, SlInputEvent *out, uint32_t *out_timestamp_ms) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    int drained = 0;
    if (!a || !out) return SL_ERR_INVALID_ARG;
    *out = SL_INPUT_NONE;
    if (out_timestamp_ms) *out_timestamp_ms = 0;   /* no timing service is claimed */

    if (a->ev_len > 0) {
        *out = a->eventq[a->ev_head];
        a->ev_head = (a->ev_head + 1) % SL_30D_EVENT_QUEUE;
        a->ev_len--;
        return SL_OK;
    }
    if (!a->running) return SL_ERR_UNSUPPORTED;

    /* Decode raw messages until one yields an event or the queue is empty.  Many MPU codes
     * decode to nothing, so a single message per poll would stall.  Bounded per call. */
    while (drained++ < SL_30D_KEY_DRAIN_MAX) {
        int code = 0, param = 0;
        if (!a->svc.input_pop(a->svc.ctx, &code, &param)) break;
        a->key_messages++;
        event_target = a;
        sl_input_key(code, param);
        event_target = NULL;
        if (a->ev_len > 0) {
            *out = a->eventq[a->ev_head];
            a->ev_head = (a->ev_head + 1) % SL_30D_EVENT_QUEUE;
            a->ev_len--;
            break;
        }
    }
    return SL_OK;
}

/* ---- storage: served by the evidenced CF filesystem, arbitrated, or disabled ---- */

/* One place for the refusal, so every entry point is identical and the reason stays in one
 * comment: without a mounted filesystem (the updater context, or no card) there is nothing
 * to call. */
static sl_status_t storage_ready(sl_30d_t *a) {
    if (!a) return SL_ERR_INVALID_ARG;
    a->file_calls++;
    if (!a->running || !a->has_fs) {
        a->unsupported_calls++;
        return SL_ERR_UNSUPPORTED;
    }
    return SL_OK;
}

static sl_file_t a_file_open(void *ctx, const char *path, SlFileMode mode) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) return st;
    return sl_store_file_open(&a->store, path, mode);
}

static sl_status_t a_file_close(void *ctx, sl_file_t fd) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) return st;
    return sl_store_file_close(&a->store, fd);
}

static sl_status_t a_file_read(void *ctx, sl_file_t fd, void *buf, size_t len, size_t *out_read) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) {
        if (out_read) *out_read = 0;
        return st;
    }
    return sl_store_file_read(&a->store, fd, buf, len, out_read);
}

static sl_status_t a_file_write(void *ctx, sl_file_t fd, const void *buf, size_t len, size_t *out_written) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) {
        if (out_written) *out_written = 0;
        return st;
    }
    return sl_store_file_write(&a->store, fd, buf, len, out_written);
}

static sl_status_t a_file_read_at(void *ctx, sl_file_t fd, uint64_t offset, void *buf, size_t len, size_t *out_read) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) {
        if (out_read) *out_read = 0;
        return st;
    }
    return sl_store_file_read_at(&a->store, fd, offset, buf, len, out_read);
}

static sl_status_t a_file_sync(void *ctx, sl_file_t fd) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) return st;
    return sl_store_file_sync(&a->store, fd);  /* no sync in the evidenced interface */
}

static sl_status_t a_file_exists(void *ctx, const char *path) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) return st;
    return sl_store_file_exists(&a->store, path);
}

static sl_status_t a_file_remove(void *ctx, const char *path) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    sl_status_t st = storage_ready(a);
    if (st != SL_OK) return st;
    return sl_store_file_remove(&a->store, path);
}

/* ---- lifecycle ---- */

sl_status_t sl_30d_init(sl_30d_t *a, const sl_30d_services_t *svc) {
    if (!a) return SL_ERR_INVALID_ARG;
    if (a->running) return SL_ERR_BUSY;
    memset(a, 0, sizeof(*a));
    if (!svc || !svc->display_begin || !svc->display_end || !svc->display_owned ||
        !svc->input_pop || !svc->card_present || !svc->log)
        return SL_ERR_INVALID_ARG;
    if ((svc->reserve_base == NULL) != (svc->reserve_size == NULL))   /* one without the other */
        return SL_ERR_INVALID_ARG;

    a->svc = *svc;
    a->reserve = svc->reserve_base ? (uint8_t *)svc->reserve_base(svc->ctx) : NULL;
    a->reserve_size = a->reserve ? svc->reserve_size(svc->ctx) : 0;
    if (a->reserve) {                              /* grants must be 8-byte aligned */
        uintptr_t b = (uintptr_t)a->reserve;
        size_t pad = (size_t)((8u - (b & 7u)) & 7u);
        if (pad >= a->reserve_size) { a->reserve = NULL; a->reserve_size = 0; }
        else { a->reserve += pad; a->reserve_size -= pad; }
    }
    if (!a->reserve || a->reserve_size == 0) {
        a->reserve = NULL;
        a->reserve_size = 0;
    }
    a->has_cf = svc->card_present(svc->ctx) ? 1 : 0;   /* the one storage probe */
    a->has_fs = 0;
    if (fio_present(&svc->fio) && a->has_cf) {         /* normal operation: mount the FS body */
        sl_status_t fsst = sl_fio_init(&a->fs, &svc->fio);
        if (fsst != SL_OK) {
            memset(a, 0, sizeof(*a));                  /* a failed init retains nothing */
            return fsst;
        }
        fsst = sl_store_init(&a->store, &a->fs);       /* impossible while fs is running */
        if (fsst != SL_OK) {
            sl_fio_shutdown(&a->fs);
            memset(a, 0, sizeof(*a));
            return fsst;
        }
        a->has_fs = 1;
    }
    a->running = 1;
    if (a->has_fs)
        a_log(a, a->reserve ? "adapter ready: display, input, arenas, CF filesystem"
                            : "adapter ready: display, input, CF filesystem; no RAM reserve");
    else if (fio_present(&svc->fio))
        a_log(a, "adapter ready: display, input, no card: storage unavailable");
    else
        a_log(a, a->reserve ? "adapter ready: display, input, arenas; storage disabled"
                            : "adapter ready: display, input; no RAM reserve; storage disabled");
    return SL_OK;
}

sl_platform_t sl_30d_platform(sl_30d_t *a) {
    sl_platform_t p;
    memset(&p, 0, sizeof(p));
    p.ctx = a;
    p.contract_version = a_version;
    p.get_capabilities = a_caps;
    p.arena_init = a_arena_init;
    p.arena_release = a_arena_release;
    p.display_present_rect = a_present_rect;
    p.poll_input_event = a_poll_input;
    p.file_open = a_file_open;
    p.file_close = a_file_close;
    p.file_read = a_file_read;
    p.file_write = a_file_write;
    p.file_read_at = a_file_read_at;
    p.file_sync = a_file_sync;
    p.file_exists = a_file_exists;
    p.file_remove = a_file_remove;
    p.log = a_log;
    return p;
}

sl_status_t sl_30d_shutdown(sl_30d_t *a) {
    if (!a) return SL_ERR_INVALID_ARG;
    if (!a->running) return SL_OK;
    if (a->grants_live > 0) return SL_ERR_BUSY;   /* ownership: the caller still holds memory */
    if (a->has_fs) {
        /* The arbiter refuses while Canon owns the card, while queued bytes cannot be written,
         * and while a handle is live; it flushes what it can and shuts the file adapter down. */
        sl_status_t fsst = sl_store_shutdown(&a->store);
        if (fsst != SL_OK) return fsst;
    }
    a->has_fs = 0;
    a->running = 0;
    a->ev_head = a->ev_len = 0;
    a->svc.log = NULL;                            /* inert after shutdown */
    return SL_OK;
}

int sl_30d_capture_signal(sl_30d_t *a, int active) {
    if (!a || !a->running || !a->has_fs) return 0;  /* nothing mounted: nothing to arbitrate */
    return sl_store_set_capture(&a->store, active); /* O(1): a word store, no card call */
}