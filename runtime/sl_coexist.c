/* sl_coexist.c -- guest policy over the runtime. See sl_coexist.h and
 * docs/COEXISTENCE_ARCHITECTURE.md. GPLv2. Part of Silver Lantern.
 *
 * Display ownership is one sl_gui_display_t (gui/sl_gui_display.h), shared with the GUI
 * coexistence model when sl_cx_init_with_display is used. The per-row gate and the key
 * dispatch both read that authority; the policy reconciles its session state to it.
 */
#include <string.h>
#include "sl_coexist.h"

/* ---- the platform SL's runtime sees: the adapter's, with input and display gated ---- */
#define BASE(c) (((sl_cx_t *)(c))->base)

static sl_contract_version_t fw_version(void *c) { return BASE(c)->contract_version(BASE(c)->ctx); }
static void fw_caps(void *c, SlCapabilitySet *o) {
    BASE(c)->get_capabilities(BASE(c)->ctx, o);
    /* Concurrent mode withholds storage. Canon's SRec_Cf writes the card at priority 25 and
     * shares no file-level lock with SL; a job that opened an output could be interrupted by a
     * shot, and a power cut could leave a half-written file. Until an interlock is proven, the
     * policy reports no file API at all (R-29). The sequential/updater context has none either
     * (R-23). */
    o->flags &= ~(SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |
                  SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC | SL_CAP_FILE_CREATE_EXCL);
    /* One bit per property (SL-030): none of namespace confinement, capture arbitration,
     * exclusive create or durability is proven alongside Canon's capture path, so every
     * storage property is withheld rather than a composite "write safe" flag. */
    o->storage_flags &= ~(SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                          SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED |
                          SL_STORAGE_EXCLUSIVE_CREATE | SL_STORAGE_DURABLE_SYNC |
                          SL_STORAGE_ATOMIC_RENAME);
    o->max_path_bytes = 0;
    /* Capture-side services are unproven on the 30D (Live View, full-field preview, frame
     * acquire, RAW capture, exposure info: PROJECT_STATE.md Phase 1/4). A base that claims
     * them cannot make SL use them: the guest gate clears the flags and the dimensions, so
     * the runtime sees a display-only, storage-free platform. */
    o->flags &= ~(SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO);
    o->has_live_view = 0;
    o->has_full_field_preview = 0;
    o->max_preview_fps = 0;
    o->raw_width = o->raw_height = 0;
}
static sl_status_t fw_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) { return BASE(c)->arena_init(BASE(c)->ctx, a, n, k); }
static void fw_arena_release(void *c, SlArena *a) { BASE(c)->arena_release(BASE(c)->ctx, a); }

/* Every file entry point refuses without touching the base platform, so a caller that ignores
 * the capability set still cannot reach Canon's card. */
#define FW_REFUSE(c, body) do { ((sl_cx_t *)(c))->storage_refused++; body; return SL_ERR_UNSUPPORTED; } while (0)
static sl_file_t fw_open(void *c, const char *p, SlFileMode m) { (void)p; (void)m; FW_REFUSE(c, (void)0); }
static sl_status_t fw_close(void *c, sl_file_t f) { (void)f; FW_REFUSE(c, (void)0); }
static sl_status_t fw_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) { (void)f; (void)b; (void)n; if (r) *r = 0; FW_REFUSE(c, (void)0); }
static sl_status_t fw_write(void *c, sl_file_t f, const void *b, size_t n, size_t *w) { (void)f; (void)b; (void)n; if (w) *w = 0; FW_REFUSE(c, (void)0); }
static sl_status_t fw_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) { (void)f; (void)o; (void)b; (void)n; if (r) *r = 0; FW_REFUSE(c, (void)0); }
static sl_status_t fw_sync(void *c, sl_file_t f) { (void)f; FW_REFUSE(c, (void)0); }
static sl_status_t fw_exists(void *c, const char *p) { (void)p; FW_REFUSE(c, (void)0); }
static sl_status_t fw_remove(void *c, const char *p) { (void)p; FW_REFUSE(c, (void)0); }
static void fw_log(void *c, const char *m) { BASE(c)->log(BASE(c)->ctx, m); }

/* The one ownership predicate. Canon-side state is not consulted: if the authority says
 * Canon owns the LCD, SL must not draw, whatever its session state still says. */
static int cx_guest_owns(const sl_cx_t *cx) {
    return cx && cx->display &&
           sl_gui_display_owner(cx->display) == SL_GUI_OWNER_SL;
}

/* The one ownership writer. grant() is idempotent, so a repeated request is not a
 * transition. */
static void cx_set_owner(sl_cx_t *cx, int slot) {
    if (cx && cx->display)
        (void)sl_gui_display_grant(cx->display,
                                   slot ? SL_GUI_OWNER_SL : SL_GUI_OWNER_STOCK);
}

/* SL draws only while it owns the LCD. Canon's GUI task (priority 24) preempts SL (30) at any
 * instruction, so the check is per row, not per call: a multi-row rect is split, the
 * revocation epoch is re-read and the shared display authority re-checked before every row.
 * An event that lands inside one base call can still leave that one row in flight; the next
 * row is refused. */
static sl_status_t cx_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    sl_cx_t *cx = (sl_cx_t *)c;
    unsigned epoch;
    if (!cx) return SL_ERR_INVALID_ARG;
    epoch = cx->revoke_epoch;
    if (cx->state != SL_CX_FOREGROUND || cx->shooting || cx->power_off || !cx_guest_owns(cx)) {
        cx->refused_presents++;
        return SL_ERR_BUSY;
    }
    for (int row = 0; row < h; row++) {
        sl_status_t st;
        if (cx->state != SL_CX_FOREGROUND || cx->shooting || cx->power_off ||
            cx->revoke_epoch != epoch || !cx_guest_owns(cx)) {
            cx->refused_presents++;
            return SL_ERR_BUSY;
        }
        st = cx->base->display_present_rect(cx->base->ctx, f, x, y + row, w, 1);
        if (st != SL_OK) return st;
    }
    return SL_OK;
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

void sl_cx_init_with_display(sl_cx_t *cx, const sl_platform_t *pf,
                             sl_gui_display_t *display) {
    if (!cx) return;
    memset(cx, 0, sizeof(*cx));
    cx->base = pf;
    cx->state = SL_CX_WAIT_CANON;
    sl_gui_display_init(&cx->own_display);
    cx->display = display ? display : &cx->own_display;
    cx->pf = (sl_platform_t){
        .ctx = cx, .contract_version = fw_version, .get_capabilities = fw_caps,
        .arena_init = fw_arena_init, .arena_release = fw_arena_release,
        .display_present_rect = cx_present, .poll_input_event = cx_poll,
        .file_open = fw_open, .file_close = fw_close, .file_read = fw_read, .file_write = fw_write,
        .file_read_at = fw_read_at, .file_sync = fw_sync, .file_exists = fw_exists,
        .file_remove = fw_remove, .log = fw_log };
}

void sl_cx_init(sl_cx_t *cx, const sl_platform_t *pf) {
    sl_cx_init_with_display(cx, pf, NULL);
}

sl_gui_display_t *sl_cx_display(sl_cx_t *cx) {
    return cx ? cx->display : NULL;
}

void sl_cx_notify(sl_cx_t *cx, sl_cx_event_t ev) {
    sl_cx_state_t s;
    if (!cx) return;
    s = cx->state;
    if (s == SL_CX_STOPPED) return;
    cx->revoke_epoch++;                                /* invalidates an in-flight row */
    switch (ev) {
    case SL_CX_EV_CANON_READY:
        /* Latched: a capture that ended before this signal must not leave SL believing Canon
         * is up (R1.1: no platform call before start-up completed). */
        cx->canon_ready = 1;
        if (s == SL_CX_WAIT_CANON) {
            cx->state = cx->shooting ? SL_CX_YIELD : SL_CX_BACKGROUND;
            cx_set_owner(cx, 0);
        }
        break;
    case SL_CX_EV_TOGGLE:
        if (s == SL_CX_BACKGROUND && cx->canon_ready && !cx->shooting && !cx->power_off) {
            cx->state = SL_CX_FOREGROUND;
            cx_set_owner(cx, 1);
        } else if (s == SL_CX_FOREGROUND) {
            cx->state = SL_CX_BACKGROUND;
            cx_set_owner(cx, 0);
        }
        break;
    case SL_CX_EV_CANON_GUI:
        if (s == SL_CX_FOREGROUND) {
            cx->state = SL_CX_BACKGROUND;
            cx_set_owner(cx, 0);
        }
        break;
    case SL_CX_EV_SHOOT_BEGIN:
        cx->shooting = 1;
        cx->state = SL_CX_YIELD;                 /* from any live state, including WAIT_CANON */
        cx_set_owner(cx, 0);                     /* photography first, always */
        break;
    case SL_CX_EV_SHOOT_END:
        cx->shooting = 0;
        /* Before readiness a finished shot returns to WAIT_CANON: it is not evidence that
         * Canon's start-up finished. */
        if (s == SL_CX_YIELD && !cx->power_off)
            cx->state = cx->canon_ready ? SL_CX_BACKGROUND : SL_CX_WAIT_CANON;
        cx_set_owner(cx, 0);                     /* Canon keeps the LCD */
        break;
    case SL_CX_EV_POWER_OFF:
        cx->power_off = 1;
        cx_set_owner(cx, 0);                     /* no draw while powering off */
        break;
    }
}

/* Keeps the compiler from moving session accesses across an in_step store. Single core: a
 * Canon task that preempts SL sees in_step as SL last wrote it. */
#if defined(__GNUC__)
#define CX_BARRIER() __asm__ __volatile__("" ::: "memory")
#else
#define CX_BARRIER() ((void)0)
#endif

/* The one session-lifetime rule (SL-015): the session is released by whichever side holds
 * the CPU while SL is outside a step. Canon's handler releases it when SL is asleep between
 * steps; when the handler preempted SL inside a step, SL's own task releases it on its next
 * pass, after the step has returned. Either way the display goes back to Canon before the
 * handler returns (SL-016), and every gated entry refuses from then on. */
static int cx_stop(sl_cx_t *cx) {
    if (cx->rt.running) sl_rt_shutdown(&cx->rt);
    cx->state = SL_CX_STOPPED;
    return -1;
}

int sl_cx_power_off(sl_cx_t *cx) {
    if (!cx || cx->state == SL_CX_STOPPED) return -1;
    cx->power_off = 1;
    cx->revoke_epoch++;
    cx_set_owner(cx, 0);                             /* Canon's screen before the handler returns */
    /* Storage is withheld in concurrent mode, so shutdown closes no file and writes no card,
     * including while Canon is recording. The arena is the only resource left to release. */
    if (!cx->in_step && cx->rt.running) sl_rt_shutdown(&cx->rt);
    cx->state = SL_CX_STOPPED;
    return 0;
}

int sl_cx_filter_key(sl_cx_t *cx, SlInputEvent ev) {
    if (!cx) return 0;
    if (ev == SL_INPUT_SHUTTER_HALF || ev == SL_INPUT_SHUTTER_FULL) {
        /* Photography first: Canon keeps the key. SL gives up the screen but does not invent
         * a capture, because capture begins in Canon's SCap task, not in this key path (K10).
         * A half press that is released without a shot therefore cannot wedge SL in YIELD. */
        if (cx->state == SL_CX_FOREGROUND) {
            cx->revoke_epoch++;
            cx->state = SL_CX_BACKGROUND;
            cx_set_owner(cx, 0);                   /* one authority: Canon's screen again */
        }
        cx->passed++;
        return 0;
    }
    if (cx->state == SL_CX_FOREGROUND && cx_guest_owns(cx)) {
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
            cx->revoke_epoch++;
            cx->state = SL_CX_BACKGROUND;          /* Canon's key: Canon's screen */
            cx_set_owner(cx, 0);
            break;
        }
    }
    cx->passed++;
    return 0;
}

static int cx_iterate(sl_cx_t *cx);

int sl_cx_iterate(sl_cx_t *cx) {
    int d;
    if (!cx) return -1;
    cx->in_step = 1;                                   /* claim the session before reading state */
    CX_BARRIER();
    d = cx_iterate(cx);
    CX_BARRIER();
    cx->in_step = 0;
    return d;
}

static int cx_iterate(sl_cx_t *cx) {
    sl_status_t st;
    /* STOPPED with a live session: the handler preempted a step and left the release to SL's
     * task. power_off without STOPPED: only the notification arrived (fallback). */
    if (cx->state == SL_CX_STOPPED || cx->power_off) {
        cx_set_owner(cx, 0);                           /* no draw while powering off */
        return cx_stop(cx);
    }
    if (cx->shooting) return SL_CX_IDLE_PERIOD_MS;    /* YIELD: touch nothing */

    /* Canon may have revoked the display without a policy notification (its GUI task
     * preempts SL). Reconcile the session to the one authority before doing anything. */
    if (cx->state == SL_CX_FOREGROUND && !cx_guest_owns(cx)) {
        cx->state = SL_CX_BACKGROUND;
        cx_set_owner(cx, 0);
    }

    switch (cx->state) {
    case SL_CX_FOREGROUND:
        if (!cx->rt.running) {
            cx->keyq_tail = cx->keyq_head;            /* keys from before this session */
            if ((st = sl_rt_init(&cx->rt, &cx->pf)) != SL_OK) {
                cx->last = st;
                cx->faults++;
                if (cx->state == SL_CX_FOREGROUND) {
                    cx->state = SL_CX_BACKGROUND;
                    cx_set_owner(cx, 0);
                }
                return SL_CX_IDLE_PERIOD_MS;
            }
            cx->sessions++;
        }
        /* Canon can preempt inside sl_rt_init (the session arena grant, a config read): the
         * notification may have yielded the screen, started a capture or stopped SL. Do not
         * step a runtime that Canon now outranks; the pass that follows releases the session
         * when SL is outside the runtime (SL-015). */
        if (cx->state != SL_CX_FOREGROUND || cx->shooting || cx->power_off) {
            if (cx->state == SL_CX_FOREGROUND) cx->state = SL_CX_BACKGROUND;
            if (!cx->shooting) cx_set_owner(cx, 0);
            return SL_CX_IDLE_PERIOD_MS;
        }
        if ((st = sl_rt_step(&cx->rt)) != SL_OK) {
            cx->last = st;
            cx->faults++;
            /* A step error (including a row refused after a mid-frame revocation) is a
             * guest fault: give the LCD back and close the session on the next pass. */
            if (!cx->shooting && !cx->power_off) {
                cx->state = SL_CX_BACKGROUND;
                cx_set_owner(cx, 0);
            }
        }
        return SL_CX_FG_PERIOD_MS;
    case SL_CX_BACKGROUND:
        if (cx->rt.running) sl_rt_shutdown(&cx->rt);  /* releases the session arena */
        cx_set_owner(cx, 0);
        return SL_CX_IDLE_PERIOD_MS;
    default:
        return SL_CX_IDLE_PERIOD_MS;                  /* WAIT_CANON: Canon still starting */
    }
}
