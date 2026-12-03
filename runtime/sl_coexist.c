/* sl_coexist.c -- guest policy over the runtime. See sl_coexist.h and
 * docs/COEXISTENCE_ARCHITECTURE.md. GPLv2. Part of Silver Lantern.
 *
 * Display ownership is one sl_gui_display_t (gui/sl_gui_display.h), shared with the GUI
 * coexistence model when sl_cx_init_with_display is used. The per-row gate and the key
 * dispatch both read that authority. Field ownership (which context writes what) is listed
 * in sl_coexist.h; every function below says which context runs it.
 */
#include <string.h>
#include "sl_coexist.h"

/* Orders plain (non-volatile) memory accesses around the rt_busy hand-over. Single core:
 * a compiler barrier is the whole fence. */
#if defined(__GNUC__)
#define CX_BARRIER() __asm__ __volatile__("" ::: "memory")
#else
#error "sl_coexist.c needs a compiler barrier for its cross-task hand-over"
#endif

#ifdef SL_CX_TEST_SEAMS
#define CX_SEAM(cx, p) sl_cx_test_seam((cx), (p))
#else
#define CX_SEAM(cx, p) ((void)0)
#endif

/* ---- the platform SL's runtime sees: the adapter's, with input and display gated ---- */
#define CX(c)   ((sl_cx_t *)(c))
#define BASE(c) (CX(c)->base)

/* After power-off SL's runtime reaches no Canon service except arena_release, which returns
 * memory it already holds; everything else refuses without calling the base platform. */
static sl_contract_version_t fw_version(void *c) {
    sl_contract_version_t none = { 0, 0 };
    return CX(c)->power_off ? none : BASE(c)->contract_version(BASE(c)->ctx);
}
static void fw_caps(void *c, SlCapabilitySet *o) {
    if (CX(c)->power_off) {
        size_t n = o->struct_size;
        memset(o, 0, sizeof(*o));
        o->struct_size = n;
        return;
    }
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
static sl_status_t fw_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) {
    if (CX(c)->power_off) return SL_ERR_BUSY;
    return BASE(c)->arena_init(BASE(c)->ctx, a, n, k);
}
static void fw_arena_release(void *c, SlArena *a) { BASE(c)->arena_release(BASE(c)->ctx, a); }

/* Every file entry point refuses without touching the base platform, so a caller that ignores
 * the capability set still cannot reach Canon's card. */
#define FW_REFUSE(c, body) do { CX(c)->storage_refused++; body; return SL_ERR_UNSUPPORTED; } while (0)
static sl_file_t fw_open(void *c, const char *p, SlFileMode m) { (void)p; (void)m; FW_REFUSE(c, (void)0); }
static sl_status_t fw_close(void *c, sl_file_t f) { (void)f; FW_REFUSE(c, (void)0); }
static sl_status_t fw_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) { (void)f; (void)b; (void)n; if (r) *r = 0; FW_REFUSE(c, (void)0); }
static sl_status_t fw_write(void *c, sl_file_t f, const void *b, size_t n, size_t *w) { (void)f; (void)b; (void)n; if (w) *w = 0; FW_REFUSE(c, (void)0); }
static sl_status_t fw_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) { (void)f; (void)o; (void)b; (void)n; if (r) *r = 0; FW_REFUSE(c, (void)0); }
static sl_status_t fw_sync(void *c, sl_file_t f) { (void)f; FW_REFUSE(c, (void)0); }
static sl_status_t fw_exists(void *c, const char *p) { (void)p; FW_REFUSE(c, (void)0); }
static sl_status_t fw_remove(void *c, const char *p) { (void)p; FW_REFUSE(c, (void)0); }
static void fw_log(void *c, const char *m) {
    if (!CX(c)->power_off) BASE(c)->log(BASE(c)->ctx, m);
}

/* The one ownership predicate. Canon-side state is not consulted: if the authority says
 * Canon owns the LCD, SL must not draw, whatever its session state still says. */
static int cx_guest_owns(const sl_cx_t *cx) {
    return cx && cx->display &&
           sl_gui_display_owner(cx->display) == SL_GUI_OWNER_SL;
}

/* The one ownership writer. grant() is idempotent, so a repeated request is not a
 * transition. SL itself only ever passes 0. */
static void cx_set_owner(sl_cx_t *cx, int slot) {
    if (cx && cx->display)
        (void)sl_gui_display_grant(cx->display,
                                   slot ? SL_GUI_OWNER_SL : SL_GUI_OWNER_STOCK);
}

/* SL may draw and step: Canon's state says FOREGROUND, the authority names SL, and no
 * capture or power-off is in progress. */
static int cx_foreground(const sl_cx_t *cx) {
    return cx->state == SL_CX_FOREGROUND && !cx->shooting && !cx->power_off && cx_guest_owns(cx);
}

sl_cx_state_t sl_cx_state(const sl_cx_t *cx) {
    sl_cx_state_t s;
    if (!cx) return SL_CX_STOPPED;
    s = cx->state;
    return s == SL_CX_FOREGROUND && !cx_guest_owns(cx) ? SL_CX_BACKGROUND : s;
}

/* SL draws only while it owns the LCD. Canon's GUI task (priority 24) preempts SL (30) at any
 * instruction, so the check is per row, not per call: a multi-row rect is split, the
 * revocation epoch is re-read and the shared display authority re-checked before every row.
 * A revocation that lands after this check and before the base writes the row is refused by
 * the base itself when it is bound to the same authority (sl_30d_bind_display). SL task. */
static sl_status_t cx_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    sl_cx_t *cx = CX(c);
    unsigned epoch;
    if (!cx) return SL_ERR_INVALID_ARG;
    epoch = cx->revoke_epoch;
    if (!cx_foreground(cx)) {
        cx->refused_presents++;
        return SL_ERR_BUSY;
    }
    for (int row = 0; row < h; row++) {
        sl_status_t st;
        if (cx->revoke_epoch != epoch || !cx_foreground(cx)) {
            cx->refused_presents++;
            return SL_ERR_BUSY;
        }
        CX_SEAM(cx, SL_CX_SEAM_ROW);
        st = cx->base->display_present_rect(cx->base->ctx, f, x, y + row, w, 1);
        if (st != SL_OK) return st;
    }
    return SL_OK;
}

/* SL's runtime sees only the keys MainCtrl handed over (sl_cx_filter_key). SL task: the
 * consumer of a single-producer/single-consumer ring. head, tail and the slots are all
 * volatile, so the slot is read after the head that published it and before the tail that
 * frees it. */
static sl_status_t cx_poll(void *c, SlInputEvent *out, uint32_t *ts) {
    sl_cx_t *cx = CX(c);
    unsigned tail = cx->keyq_tail;
    if (ts) *ts = 0;
    if (tail == cx->keyq_head) { *out = SL_INPUT_NONE; return SL_OK; }
    CX_SEAM(cx, SL_CX_SEAM_POLL);
    *out = cx->keyq[tail % SL_CX_KEYQ];
    cx->keyq_tail = tail + 1;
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

/* Release the session. Runs in exactly one context: SL's (rt_busy set by sl_cx_iterate) or
 * Canon's sl_cx_power_off when it found rt_busy clear. */
static void cx_release(sl_cx_t *cx) {
    if (cx->rt.running) sl_rt_shutdown(&cx->rt);
}

/* Canon context. */
int sl_cx_power_off(sl_cx_t *cx) {
    if (!cx || cx->state == SL_CX_STOPPED) return -1;
    cx->power_off = 1;                           /* fences every gated service first */
    cx->revoke_epoch++;
    cx_set_owner(cx, 0);                         /* Canon's screen, with or without notify */
    CX_BARRIER();
    /* Storage is withheld in concurrent mode, so shutdown closes no file and writes no card,
     * including while Canon is recording. The arena is the only resource left to release, and
     * only the side that holds the runtime may release it: freeing it under a suspended
     * sl_rt_step would hand SL released memory when it resumes. */
    if (!cx->rt_busy) cx_release(cx);
    else cx->deferred_releases++;
    cx->state = SL_CX_STOPPED;
    return 0;
}

/* Canon context. */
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
        case SL_INPUT_SET: case SL_INPUT_MENU: {
            unsigned head = cx->keyq_head;          /* single producer */
            if (head - cx->keyq_tail < SL_CX_KEYQ) {
                cx->keyq[head % SL_CX_KEYQ] = ev;   /* slot before the head that publishes it */
                cx->keyq_head = head + 1;
            } else {
                cx->dropped++;
            }
            cx->consumed++;
            return 1;
        }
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

/* Canon context. The JUMP key: SL's one open/close gesture (sl_coexist.h). */
int sl_cx_jump(sl_cx_t *cx, int canon_playback) {
    sl_cx_state_t s;
    if (!cx) return 0;
    /* The effective state: after a silent revocation (SL's own fault, a bare authority
     * grant) SL is not on screen, so this press opens it rather than closing it (R-58). */
    s = sl_cx_state(cx);
    if (s == SL_CX_FOREGROUND) {
        cx->revoke_epoch++;
        cx->state = SL_CX_BACKGROUND;
        cx_set_owner(cx, 0);                       /* close: Canon's screen again */
    } else if (s == SL_CX_BACKGROUND && !canon_playback && cx->canon_ready &&
               !cx->shooting && !cx->power_off) {
        cx->revoke_epoch++;
        cx->state = SL_CX_FOREGROUND;
        cx_set_owner(cx, 1);                       /* open */
    } else {
        return 0;                                  /* playback, start-up, shooting, stopped */
    }
    return 1;                                      /* Canon never sees a JUMP SL used */
}

/* SL task: give the LCD back after SL's own fault. A Canon event since the step began has
 * already decided ownership and is left alone; if one lands between the check and the
 * grant, the grant still only ever names STOCK (fail closed). */
static void cx_yield(sl_cx_t *cx, unsigned epoch) {
    CX_SEAM(cx, SL_CX_SEAM_YIELD);
    if (cx->revoke_epoch == epoch) cx_set_owner(cx, 0);
}

/* SL task, rt_busy set: the runtime is SL's for the whole call. */
static int cx_step_owned(sl_cx_t *cx) {
    sl_status_t st;
    unsigned epoch;
    CX_SEAM(cx, SL_CX_SEAM_ENTERED);
    if (cx->power_off || cx->state == SL_CX_STOPPED) {
        cx_release(cx);                            /* deferred from sl_cx_power_off, or missed */
        cx->state = SL_CX_STOPPED;                 /* SL's only state write; power_off is sticky */
        return -1;
    }
    if (cx->shooting) return SL_CX_IDLE_PERIOD_MS; /* YIELD: touch nothing */

    epoch = cx->revoke_epoch;
    if (!cx_foreground(cx)) {
        /* BACKGROUND, WAIT_CANON, or a FOREGROUND whose display Canon took back: close the
         * session. Canon wrote the authority when it decided; SL does not write it here. */
        CX_SEAM(cx, SL_CX_SEAM_DECIDED);
        cx_release(cx);                            /* releases the session arena */
        return SL_CX_IDLE_PERIOD_MS;
    }
    CX_SEAM(cx, SL_CX_SEAM_DECIDED);
    if (!cx->rt.running) {
        cx->keyq_tail = cx->keyq_head;            /* keys from before this session */
        if ((st = sl_rt_init(&cx->rt, &cx->pf)) != SL_OK) {
            cx->last = st;
            cx->faults++;
            cx_yield(cx, epoch);
            return SL_CX_IDLE_PERIOD_MS;
        }
        cx->sessions++;
        /* Canon can preempt inside sl_rt_init (the session arena grant, a config read): it may
         * have yielded the screen, started a capture or cut the power. Do not step a runtime
         * that Canon now outranks; the next pass releases the session (SL-015). */
        if (!cx_foreground(cx)) return SL_CX_IDLE_PERIOD_MS;
    }
    CX_SEAM(cx, SL_CX_SEAM_STEP);
    if ((st = sl_rt_step(&cx->rt)) != SL_OK) {
        cx->last = st;
        cx->faults++;
        /* A step error is a guest fault: give the LCD back; the session closes next pass. A
         * row refused after a Canon revocation needs nothing: Canon already took the LCD. */
        cx_yield(cx, epoch);
    }
    return SL_CX_FG_PERIOD_MS;
}

/* SL task. rt_busy brackets every use of cx->rt, so sl_cx_power_off never releases the
 * session under a suspended step (SL-015). */
int sl_cx_iterate(sl_cx_t *cx) {
    int r;
    if (!cx) return -1;
    cx->rt_busy = 1;
    CX_BARRIER();
    r = cx_step_owned(cx);
    CX_BARRIER();
    cx->rt_busy = 0;
    CX_SEAM(cx, SL_CX_SEAM_LEFT);
    /* A power-off that found SL inside the runtime left the release to SL. Re-entering is
     * bounded: power_off is sticky, so the inner call releases, stops and returns -1. */
    if (r >= 0 && cx->power_off) return sl_cx_iterate(cx);
    return r;
}
