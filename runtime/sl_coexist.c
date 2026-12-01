/* sl_coexist.c -- guest policy over the runtime. See sl_coexist.h and
 * docs/COEXISTENCE_ARCHITECTURE.md. GPLv2. Part of Silver Lantern. */
#include <string.h>
#include "sl_coexist.h"

/* ---- the platform SL's runtime sees: the adapter's, with input and display gated ---- */
#define BASE(c) (((sl_cx_t *)(c))->base)

static sl_contract_version_t fw_version(void *c) { return BASE(c)->contract_version(BASE(c)->ctx); }
static void fw_caps(void *c, SlCapabilitySet *o) { BASE(c)->get_capabilities(BASE(c)->ctx, o); }
static sl_status_t fw_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) { return BASE(c)->arena_init(BASE(c)->ctx, a, n, k); }
static void fw_arena_release(void *c, SlArena *a) { BASE(c)->arena_release(BASE(c)->ctx, a); }
static sl_file_t fw_open(void *c, const char *p, SlFileMode m) { return BASE(c)->file_open(BASE(c)->ctx, p, m); }
static sl_status_t fw_close(void *c, sl_file_t f) { return BASE(c)->file_close(BASE(c)->ctx, f); }
static sl_status_t fw_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) { return BASE(c)->file_read(BASE(c)->ctx, f, b, n, r); }
static sl_status_t fw_write(void *c, sl_file_t f, const void *b, size_t n, size_t *w) { return BASE(c)->file_write(BASE(c)->ctx, f, b, n, w); }
static sl_status_t fw_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) { return BASE(c)->file_read_at(BASE(c)->ctx, f, o, b, n, r); }
static sl_status_t fw_sync(void *c, sl_file_t f) { return BASE(c)->file_sync(BASE(c)->ctx, f); }
static sl_status_t fw_exists(void *c, const char *p) { return BASE(c)->file_exists(BASE(c)->ctx, p); }
static sl_status_t fw_remove(void *c, const char *p) { return BASE(c)->file_remove(BASE(c)->ctx, p); }
static void fw_log(void *c, const char *m) { BASE(c)->log(BASE(c)->ctx, m); }

/* SL draws only while it owns the LCD; checked per row, so a preempting Canon event stops
 * SL's drawing within one row. */
static sl_status_t cx_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    sl_cx_t *cx = (sl_cx_t *)c;
    if (cx->state != SL_CX_FOREGROUND || cx->shooting) { cx->refused_presents++; return SL_ERR_BUSY; }
    return cx->base->display_present_rect(cx->base->ctx, f, x, y, w, h);
}

/* SL's runtime sees only the keys MainCtrl handed over (sl_cx_filter_key). */
static sl_status_t cx_poll(void *c, SlInputEvent *out, uint32_t *ts) {
    sl_cx_t *cx = (sl_cx_t *)c;
    if (ts) *ts = 0;
    if (cx->keyq_tail == cx->keyq_head) { *out = SL_INPUT_NONE; return SL_OK; }
    *out = cx->keyq[cx->keyq_tail % SL_CX_KEYQ];
    cx->keyq_tail++;
    return SL_OK;
}

void sl_cx_init(sl_cx_t *cx, const sl_platform_t *pf) {
    memset(cx, 0, sizeof(*cx));
    cx->base = pf;
    cx->state = SL_CX_WAIT_CANON;
    cx->pf = (sl_platform_t){
        .ctx = cx, .contract_version = fw_version, .get_capabilities = fw_caps,
        .arena_init = fw_arena_init, .arena_release = fw_arena_release,
        .display_present_rect = cx_present, .poll_input_event = cx_poll,
        .file_open = fw_open, .file_close = fw_close, .file_read = fw_read, .file_write = fw_write,
        .file_read_at = fw_read_at, .file_sync = fw_sync, .file_exists = fw_exists,
        .file_remove = fw_remove, .log = fw_log };
}

void sl_cx_notify(sl_cx_t *cx, sl_cx_event_t ev) {
    sl_cx_state_t s = cx->state;
    if (s == SL_CX_STOPPED) return;
    switch (ev) {
    case SL_CX_EV_CANON_READY:
        if (s == SL_CX_WAIT_CANON) cx->state = SL_CX_BACKGROUND;
        break;
    case SL_CX_EV_TOGGLE:
        if (s == SL_CX_BACKGROUND && !cx->shooting && !cx->power_off) cx->state = SL_CX_FOREGROUND;
        else if (s == SL_CX_FOREGROUND) cx->state = SL_CX_BACKGROUND;
        break;
    case SL_CX_EV_CANON_GUI:
        if (s == SL_CX_FOREGROUND) cx->state = SL_CX_BACKGROUND;
        break;
    case SL_CX_EV_SHOOT_BEGIN:
        cx->shooting = 1;
        if (s == SL_CX_BACKGROUND || s == SL_CX_FOREGROUND) cx->state = SL_CX_YIELD;
        break;
    case SL_CX_EV_SHOOT_END:
        cx->shooting = 0;
        if (s == SL_CX_YIELD && !cx->power_off) cx->state = SL_CX_BACKGROUND;
        break;
    case SL_CX_EV_POWER_OFF:
        cx->power_off = 1;
        break;
    }
}

int sl_cx_filter_key(sl_cx_t *cx, SlInputEvent ev) {
    if (ev == SL_INPUT_SHUTTER_HALF || ev == SL_INPUT_SHUTTER_FULL) {
        sl_cx_notify(cx, SL_CX_EV_SHOOT_BEGIN);   /* photography first, always */
        cx->passed++;
        return 0;
    }
    if (cx->state == SL_CX_FOREGROUND) {
        switch (ev) {
        case SL_INPUT_UP: case SL_INPUT_DOWN: case SL_INPUT_LEFT: case SL_INPUT_RIGHT:
        case SL_INPUT_SET: case SL_INPUT_MENU:
            if (cx->keyq_head - cx->keyq_tail < SL_CX_KEYQ) {
                cx->keyq[cx->keyq_head % SL_CX_KEYQ] = ev;
                cx->keyq_head++;
            } else {
                cx->dropped++;
            }
            cx->consumed++;
            return 1;
        default:
            cx->state = SL_CX_BACKGROUND;          /* Canon's key: Canon's screen */
            break;
        }
    }
    cx->passed++;
    return 0;
}

int sl_cx_iterate(sl_cx_t *cx) {
    sl_status_t st;
    if (cx->state == SL_CX_STOPPED) return -1;
    if (cx->power_off) {
        if (cx->rt.running) {
            if (cx->shooting) cx->rt.cfg_dirty = 0;   /* no card write while Canon records */
            sl_rt_shutdown(&cx->rt);
        }
        cx->state = SL_CX_STOPPED;
        return -1;
    }
    if (cx->shooting) return SL_CX_IDLE_PERIOD_MS;    /* YIELD: touch nothing */
    switch (cx->state) {
    case SL_CX_FOREGROUND:
        if (!cx->rt.running) {
            cx->keyq_tail = cx->keyq_head;            /* keys from before this session */
            if ((st = sl_rt_init(&cx->rt, &cx->pf)) != SL_OK) {
                cx->last = st;
                if (cx->state == SL_CX_FOREGROUND) cx->state = SL_CX_BACKGROUND;
                return SL_CX_IDLE_PERIOD_MS;
            }
            cx->sessions++;
        }
        if ((st = sl_rt_step(&cx->rt)) != SL_OK) cx->last = st;
        return SL_CX_FG_PERIOD_MS;
    case SL_CX_BACKGROUND:
        if (cx->rt.running) sl_rt_shutdown(&cx->rt);  /* saves SL's settings, Canon idle */
        return SL_CX_IDLE_PERIOD_MS;
    default:
        return SL_CX_IDLE_PERIOD_MS;                  /* WAIT_CANON: Canon still starting */
    }
}
