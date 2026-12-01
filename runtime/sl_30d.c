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

/* Worst-case 4-bit luma of an RGB888 pixel: Y ~= (77R + 150G + 29B) / 256, then the high
 * nibble.  This is the adapter's blit convention, NOT a proven 30D palette (see header). */
static unsigned luma4(const uint8_t *p) {
    unsigned y = (77u * p[0] + 150u * p[1] + 29u * p[2] + 128u) >> 8;
    return y >> 4;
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

    /* Storage: the physical slot, and the filesystem only if one is really mounted. */
    out->has_cf = a->has_cf;
    if (a->has_fs) {
        out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK | SL_CAP_FILE_READ_AT;
        out->storage_flags = SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE | SL_STORAGE_WRITE_SAFE;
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
    int slot = -1, moved;
    if (!a || !ar || bytes == 0) return SL_ERR_INVALID_ARG;
    memset(ar, 0, sizeof(*ar));
    if (!a->running) return SL_ERR_UNSUPPORTED;
    if (!a->reserve || a->reserve_size == 0) return SL_ERR_NOMEM;
    want = ALIGN8(bytes);
    if (want < bytes || want > a->reserve_size) return SL_ERR_NOMEM;

    /* Lowest free offset: step past every live grant that covers the candidate. */
    do {
        moved = 0;
        for (int i = 0; i < SL_30D_MAX_GRANTS; i++) {
            const sl_30d_grant_t *g = &a->grants[i];
            if (g->live && off >= g->off && off < g->off + g->size) {
                off = g->off + g->size;
                moved = 1;
            }
        }
    } while (moved);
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

static sl_status_t a_present_rect(void *ctx, const SlFrame *f, int x, int y, int w, int h) {
    sl_30d_t *a = (sl_30d_t *)ctx;
    uint8_t *fb = NULL;
    int stride = 0;
    sl_status_t st;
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

    /* The Canon GUI context is only valid inside a draw callback; ask every time. */
    st = a->svc.display_begin(a->svc.ctx, &fb, &stride);
    if (st != SL_OK) {
        a->present_busy++;
        return st;
    }
    if (!fb || stride != SL_30D_LCD_STRIDE) {
        a->svc.display_end(a->svc.ctx);
        a->present_rejects++;
        a_log(a, "display context bounds do not match the 320x240 packed LCD");
        return SL_ERR_INVALID_ARG;
    }

    for (int r = 0; r < h; r++) {
        const uint8_t *src = (const uint8_t *)f->pixels + (size_t)r * (size_t)f->stride_bytes;
        uint8_t *row = fb + (size_t)(y + r) * (size_t)SL_30D_LCD_ROW_BYTES;
        for (int i = 0; i < w; i++) {
            size_t px = (size_t)(x + i);
            uint8_t *b = row + (px >> 1);
            unsigned v = luma4(src + (size_t)i * 3u);
            /* Even x is the low nibble, odd x the high nibble (NATIVE_DISPLAY.md S6.2). */
            if (px & 1u) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(v << 4));
            else         *b = (uint8_t)((*b & 0xF0u) | (uint8_t)v);
        }
    }
    a->svc.display_end(a->svc.ctx);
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
    if (!svc || !svc->display_begin || !svc->display_end || !svc->input_pop ||
        !svc->card_present || !svc->log)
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

void sl_30d_capture_signal(sl_30d_t *a, int active) {
    if (!a || !a->running || !a->has_fs) return;  /* nothing mounted: nothing to arbitrate */
    sl_store_set_capture(&a->store, active);      /* O(1): a word store, no card call */
}
