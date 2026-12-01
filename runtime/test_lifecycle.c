/* test_lifecycle.c -- normal-operation lifecycle of Silver Lantern as a guest of Canon's
 * shooting application (docs/COEXISTENCE_ARCHITECTURE.md R1-R7).
 *
 * This is the lifecycle conformance test over the *normal-operation* 30D adapter
 * (runtime/sl_30d.c over runtime/sl_30d_emu.c + the emulated CF volume) and the real policy
 * (runtime/sl_coexist.c, with the SL-015..SL-018 corrections) and runtime (runtime/sl_runtime.c).
 * It exercises what the modelled 1 ms scheduler in test_coexist.c does not: event ordering at
 * the policy boundary, event arrival inside sl_rt_init, resource ownership across repeated
 * sessions, and synchronous termination.
 *
 * The Canon side is a set of notifications from the test (CANON_READY, CANON_GUI, TOGGLE,
 * SHOOT_BEGIN/END, POWER_OFF), which is the documented integration contract (K8, K10, R-32);
 * the platform below the policy is emulated, so this is [SRC][HOST], never camera evidence.
 *
 * Gates:
 *   L1  capability gate: storage and capture services are withheld, whatever the base claims
 *   L2  event order: readiness is latched; shots before start-up never open a session
 *   L3  hidden idle: BACKGROUND makes no platform call and no ownership transition
 *   L4  resource ownership: one session arena per session, released on hide or yield
 *   L5  preemption inside sl_rt_init: no step for a Canon event that outranks SL
 *   L6  termination: synchronous power-off releases everything, is idempotent and final
 *   L7  Canon photography: no card call in any concurrent path
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <string.h>

#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_cf_emu.h"
#include "sl_coexist.h"

static int g_checks, g_fails;
#define CHECK(c) do { \
    g_checks++; \
    if (c) printf("ok   %s\n", #c); \
    else { printf("FAIL %s  (line %d)\n", #c, __LINE__); g_fails++; } \
} while (0)
#define CHECK_MSG(c, m) do { \
    g_checks++; \
    if (c) printf("ok   %s\n", m); \
    else { printf("FAIL %s  (line %d)\n", m, __LINE__); g_fails++; } \
} while (0)

/* ---- emulated world ------------------------------------------------------------------- */

#define CARD_BLOCKS 256u

static sl_30d_emu_t g_emu;
static sl_cf_emu_t g_cf;
static sl_30d_t g_ad;
static sl_platform_t g_adpf;      /* the adapter's own table (never wrapped by itself) */
static sl_platform_t g_base;      /* what the policy sees: g_adpf + call counting/hooks */
static sl_gui_display_t g_disp;
static sl_cx_t g_cx;

static unsigned long g_calls;     /* every platform call the policy makes */
static enum { INJ_NONE, INJ_SHOOT, INJ_GUI, INJ_POWER } g_inject;

static size_t card_calls(void) {
    return g_cf.opens + g_cf.creates + g_cf.reads + g_cf.writes + g_cf.seeks +
           g_cf.closes + g_cf.sizes + g_cf.removes + g_cf.rejects + g_cf.blocked;
}

static int clean(void) {
    return !g_cx.rt.running && g_ad.grants_live == 0 && g_ad.used == 0 &&
           sl_cf_emu_open_handles(&g_cf) == 0 &&
           g_emu.lock_depth == 0 && g_emu.lock_errors == 0 &&
           g_emu.display_begin_calls == g_emu.display_end_calls;
}

static void world_up(void) {
    sl_30d_services_t svc;
    memset(&g_emu, 0, sizeof(g_emu));
    memset(&g_cf, 0, sizeof(g_cf));
    memset(&g_ad, 0, sizeof(g_ad));
    memset(&g_adpf, 0, sizeof(g_adpf));
    memset(&g_base, 0, sizeof(g_base));
    memset(&g_disp, 0, sizeof(g_disp));
    memset(&g_cx, 0, sizeof(g_cx));
    sl_30d_emu_init(&g_emu);
    sl_30d_emu_stock_pattern(&g_emu);
    (void)sl_cf_emu_init(&g_cf, CARD_BLOCKS);
    svc = sl_30d_emu_services(&g_emu);
    svc.fio = sl_cf_emu_services(&g_cf);          /* a mounted card below the policy */
    (void)sl_30d_init(&g_ad, &svc);
    g_adpf = sl_30d_platform(&g_ad);
    sl_gui_display_init(&g_disp);
    sl_cx_init_with_display(&g_cx, &g_base, &g_disp);
    g_calls = 0;
    g_inject = INJ_NONE;
}

static void world_down(void) {
    if (g_cx.rt.running) (void)sl_rt_shutdown(&g_cx.rt);
    if (g_ad.running) (void)sl_30d_shutdown(&g_ad);
    sl_cf_emu_free(&g_cf);
}

static void ready(void) { sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY); }

static int open_session(void) {
    sl_cx_notify(&g_cx, SL_CX_EV_TOGGLE);
    return sl_cx_iterate(&g_cx);
}

static int close_session(void) {
    sl_cx_notify(&g_cx, SL_CX_EV_TOGGLE);
    return sl_cx_iterate(&g_cx);
}

/* ---- wrapping: count every base call, and inject a Canon event from the arena grant ---- */

static void maybe_inject(void) {
    int inj = g_inject;
    if (inj == INJ_NONE) return;
    g_inject = INJ_NONE;                           /* one shot; never recurse */
    switch (inj) {
    case INJ_SHOOT: sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN); break;
    case INJ_GUI:   sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);   break;
    case INJ_POWER: (void)sl_cx_power_off(&g_cx);              break;
    default: break;
    }
}

static sl_contract_version_t w_version(void *c) { g_calls++; return g_adpf.contract_version(g_adpf.ctx); }
static void w_caps(void *c, SlCapabilitySet *o) { g_calls++; g_adpf.get_capabilities(g_adpf.ctx, o); }
static void w_release(void *c, SlArena *a) { g_calls++; g_adpf.arena_release(g_adpf.ctx, a); }
static sl_status_t w_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    g_calls++; return g_adpf.display_present_rect(g_adpf.ctx, f, x, y, w, h);
}
static sl_status_t w_poll(void *c, SlInputEvent *e, uint32_t *ts) {
    g_calls++; return g_adpf.poll_input_event(g_adpf.ctx, e, ts);
}
static sl_file_t w_open(void *c, const char *p, SlFileMode m) {
    g_calls++; return g_adpf.file_open(g_adpf.ctx, p, m);
}
static sl_status_t w_close(void *c, sl_file_t f) { g_calls++; return g_adpf.file_close(g_adpf.ctx, f); }
static sl_status_t w_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) {
    g_calls++; return g_adpf.file_read(g_adpf.ctx, f, b, n, r);
}
static sl_status_t w_write(void *c, sl_file_t f, const void *b, size_t n, size_t *r) {
    g_calls++; return g_adpf.file_write(g_adpf.ctx, f, b, n, r);
}
static sl_status_t w_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) {
    g_calls++; return g_adpf.file_read_at(g_adpf.ctx, f, o, b, n, r);
}
static sl_status_t w_sync(void *c, sl_file_t f) { g_calls++; return g_adpf.file_sync(g_adpf.ctx, f); }
static sl_status_t w_exists(void *c, const char *p) { g_calls++; return g_adpf.file_exists(g_adpf.ctx, p); }
static sl_status_t w_remove(void *c, const char *p) { g_calls++; return g_adpf.file_remove(g_adpf.ctx, p); }
static void w_log(void *c, const char *m) { g_calls++; g_adpf.log(g_adpf.ctx, m); }

/* The session arena is the first grant sl_rt_init makes; inject there, as a Canon task would
 * preempt SL between two of the runtime's own instructions. */
static sl_status_t w_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) {
    sl_status_t st = g_adpf.arena_init(g_adpf.ctx, a, n, k);
    g_calls++;
    maybe_inject();
    return st;
}

static void wrap_base(void) {
    g_base = g_adpf;
    g_base.contract_version = w_version;
    g_base.get_capabilities = w_caps;
    g_base.arena_init = w_arena_init;
    g_base.arena_release = w_release;
    g_base.display_present_rect = w_present;
    g_base.poll_input_event = w_poll;
    g_base.file_open = w_open;
    g_base.file_close = w_close;
    g_base.file_read = w_read;
    g_base.file_write = w_write;
    g_base.file_read_at = w_read_at;
    g_base.file_sync = w_sync;
    g_base.file_exists = w_exists;
    g_base.file_remove = w_remove;
    g_base.log = w_log;
}

static void world_start(void) {
    world_up();
    wrap_base();
}

/* ---- L1: unverified storage and capture services are withheld ------------------------- */

/* A base platform that claims everything, including services the 30D does not have. */
static void hostile_caps(void *ctx, SlCapabilitySet *o) {
    (void)ctx;
    g_adpf.get_capabilities(g_adpf.ctx, o);
    o->flags |= SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO |
                SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_CREATE_EXCL;
    o->storage_flags |= SL_STORAGE_FS_MOUNTED | SL_STORAGE_NAMESPACE_SAFE |
                        SL_STORAGE_CAPTURE_ARBITRATED | SL_STORAGE_EXCLUSIVE_CREATE;
    o->has_live_view = 1;
    o->has_full_field_preview = 1;
    o->max_preview_fps = 30;
    o->raw_width = 3504;
    o->raw_height = 2336;
    o->max_path_bytes = 255;
}

static void gate_capabilities(void) {
    SlCapabilitySet seen;
    sl_cx_t hx;
    sl_gui_display_t hd;
    sl_platform_t hostile;
    sl_file_t fd;
    size_t writes0;
    printf("L1 capability gate (storage and capture withheld)\n");
    world_start();
    memset(&seen, 0, sizeof(seen));
    seen.struct_size = sizeof(seen);
    g_cx.pf.get_capabilities(g_cx.pf.ctx, &seen);
    CHECK((seen.flags & (SL_CAP_DISPLAY | SL_CAP_INPUT)) == (SL_CAP_DISPLAY | SL_CAP_INPUT));
    CHECK((seen.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |
                         SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC | SL_CAP_FILE_CREATE_EXCL)) == 0);
    CHECK((seen.flags & (SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO)) == 0);
    CHECK(seen.has_live_view == 0 && seen.has_full_field_preview == 0 &&
          seen.max_preview_fps == 0 && seen.raw_width == 0 && seen.raw_height == 0);
    CHECK(seen.max_path_bytes == 0 &&
          (seen.storage_flags & (SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                                 SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED |
                                 SL_STORAGE_EXCLUSIVE_CREATE | SL_STORAGE_DURABLE_SYNC |
                                 SL_STORAGE_ATOMIC_RENAME)) == 0);

    /* The base below the policy *does* have a card and does claim capture: the gate must
     * strip both rather than trust the context. */
    world_down();
    world_start();
    g_adpf.get_capabilities(g_adpf.ctx, &seen);
    CHECK((seen.flags & SL_CAP_FILE_WRITE) && (seen.storage_flags & SL_STORAGE_FS_MOUNTED));
    hostile = g_adpf;
    hostile.get_capabilities = hostile_caps;
    sl_gui_display_init(&hd);
    sl_cx_init_with_display(&hx, &hostile, &hd);
    memset(&seen, 0, sizeof(seen));
    seen.struct_size = sizeof(seen);
    hx.pf.get_capabilities(hx.pf.ctx, &seen);
    CHECK((seen.flags & (SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO)) == 0);
    CHECK(seen.has_live_view == 0 && seen.has_full_field_preview == 0 &&
          seen.max_preview_fps == 0 && seen.raw_width == 0 && seen.max_path_bytes == 0);
    CHECK((seen.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_CREATE_EXCL)) == 0 &&
          (seen.storage_flags & (SL_STORAGE_FS_MOUNTED | SL_STORAGE_NAMESPACE_SAFE)) == 0);

    /* A caller that ignores the capability set still cannot reach the card. */
    writes0 = card_calls();
    fd = hx.pf.file_open(hx.pf.ctx, "A:/OUT.JPG", SL_FILE_WRITE);
    CHECK(fd < 0 && hx.pf.file_write(hx.pf.ctx, fd, "x", 1, NULL) == SL_ERR_UNSUPPORTED);
    CHECK(hx.pf.file_exists(hx.pf.ctx, "A:/OUT.JPG") == SL_ERR_UNSUPPORTED);
    CHECK(hx.pf.file_remove(hx.pf.ctx, "A:/OUT.JPG") == SL_ERR_UNSUPPORTED);
    CHECK(hx.pf.file_sync(hx.pf.ctx, fd) == SL_ERR_UNSUPPORTED);
    CHECK(card_calls() == writes0 && hx.storage_refused >= 4);
    world_down();
}

/* ---- L2: event ordering ---------------------------------------------------------------- */

static void gate_event_order(void) {
    unsigned long calls;
    printf("L2 event ordering\n");

    /* Nothing before Canon's start-up: a pre-ready shot cannot promote SL. */
    world_start();
    calls = g_calls;
    CHECK(g_cx.state == SL_CX_WAIT_CANON);
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_calls == calls && !g_cx.rt.running);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(g_cx.state == SL_CX_YIELD && g_cx.shooting);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);
    CHECK(g_cx.state == SL_CX_WAIT_CANON && !g_cx.shooting);   /* not "Canon ready" */
    sl_cx_notify(&g_cx, SL_CX_EV_TOGGLE);
    CHECK(g_cx.state == SL_CX_WAIT_CANON);
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_calls == calls && !g_cx.rt.running);
    ready();
    CHECK(g_cx.state == SL_CX_BACKGROUND && g_cx.canon_ready);
    ready();                                                   /* duplicate: harmless */
    CHECK(g_cx.state == SL_CX_BACKGROUND);
    CHECK(open_session() == SL_CX_FG_PERIOD_MS && g_cx.rt.running && g_ad.grants_live == 1);
    world_down();

    /* Readiness arriving while a shot is already running keeps SL in YIELD, and the end of
     * the shot lands in BACKGROUND because start-up is now known to be complete. */
    world_start();
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
    ready();
    CHECK(g_cx.state == SL_CX_YIELD && g_cx.shooting && g_cx.canon_ready);
    sl_cx_notify(&g_cx, SL_CX_EV_TOGGLE);
    CHECK(g_cx.state == SL_CX_YIELD);                           /* never open during a shot */
    calls = g_calls;
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_calls == calls);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);
    CHECK(g_cx.state == SL_CX_BACKGROUND);
    world_down();

    /* Out-of-order and duplicate events do not invent state. */
    world_start();
    ready();
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);                   /* end without a begin */
    CHECK(g_cx.state == SL_CX_BACKGROUND && !g_cx.shooting);
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);                   /* dialog while hidden */
    CHECK(g_cx.state == SL_CX_BACKGROUND);
    CHECK(open_session() == SL_CX_FG_PERIOD_MS);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);                   /* duplicate while open */
    CHECK(g_cx.state == SL_CX_FOREGROUND && !g_cx.shooting);   /* notify alone: no reconcile */
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS);       /* next pass reconciles */
    CHECK(sl_cx_state(&g_cx) == SL_CX_BACKGROUND && clean());  /* SL never writes state */
    /* A shutter key while hidden only passes; it never changes ownership or state. */
    {
        unsigned changes = sl_gui_display_changes(&g_disp);
        CHECK(sl_cx_filter_key(&g_cx, SL_INPUT_SHUTTER_FULL) == 0 &&
              sl_cx_filter_key(&g_cx, SL_INPUT_SHUTTER_HALF) == 0);
        CHECK(g_cx.state == SL_CX_BACKGROUND && !g_cx.shooting &&
              sl_gui_display_changes(&g_disp) == changes);
    }
    world_down();
}

/* ---- L3: hidden means inert ------------------------------------------------------------ */

static void gate_hidden_idle(void) {
    unsigned long calls;
    unsigned changes;
    int ok = 1;
    printf("L3 hidden idle\n");
    world_start();
    ready();
    calls = g_calls;
    changes = sl_gui_display_changes(&g_disp);
    for (int i = 0; i < 50 && ok; i++) {
        if (sl_cx_iterate(&g_cx) != SL_CX_IDLE_PERIOD_MS) ok = 0;
        if (g_cx.rt.running || g_ad.grants_live != 0 || g_ad.used != 0) ok = 0;
        if (g_emu.display_begin_calls != 0 || card_calls() != 0) ok = 0;
    }
    CHECK_MSG(ok, "50 hidden steps make no platform call and hold no resource");
    CHECK(g_calls == calls && sl_gui_display_changes(&g_disp) == changes);
    CHECK(sl_gui_display_owner(&g_disp) == SL_GUI_OWNER_STOCK);
    /* Keys that are not SL's navigation still pass while hidden. */
    CHECK(sl_cx_filter_key(&g_cx, SL_INPUT_MENU) == 0 &&
          sl_cx_filter_key(&g_cx, SL_INPUT_INFO) == 0 &&
          sl_cx_filter_key(&g_cx, SL_INPUT_PLAY) == 0 && g_cx.state == SL_CX_BACKGROUND);
    world_down();
}

/* ---- L4: resource ownership across sessions ------------------------------------------- */

static void gate_resource_ownership(void) {
    size_t session = 0;
    int ok = 1;
    unsigned changes;
    printf("L4 resource ownership\n");
    world_start();
    ready();
    changes = sl_gui_display_changes(&g_disp);
    for (int i = 0; i < 32 && ok; i++) {
        if (open_session() != SL_CX_FG_PERIOD_MS) ok = 0;
        if (!g_cx.rt.running || g_ad.grants_live != 1) ok = 0;
        if (i == 0) session = g_cx.rt.session_bytes;
        if (g_cx.rt.session_bytes != session || g_ad.used != session) ok = 0;
        if (sl_cx_filter_key(&g_cx, SL_INPUT_DOWN) != 1) ok = 0;
        if (sl_cx_iterate(&g_cx) != SL_CX_FG_PERIOD_MS) ok = 0;
        if (close_session() != SL_CX_IDLE_PERIOD_MS || !clean()) ok = 0;
        if (sl_gui_display_owner(&g_disp) != SL_GUI_OWNER_STOCK) ok = 0;
    }
    CHECK_MSG(ok, "32 visit/step/exit cycles release every arena and handle");
    CHECK(session > 0 && session == g_cx.rt.session_bytes && g_ad.high_water == session);
    CHECK(sl_gui_display_changes(&g_disp) == changes + 2u * 32u);
    CHECK(g_cx.faults == 0);

    /* Storage is withheld even with a mounted card and a live session: a develop job is
     * refused before any file call. */
    CHECK(open_session() == SL_CX_FG_PERIOD_MS);
    {
        unsigned long calls = card_calls();
        CHECK(sl_rt_submit_develop(&g_cx.rt, "A.PPM", "A.JPG") == SL_ERR_UNSUPPORTED);
        CHECK(card_calls() == calls && g_cf.writes == 0);
    }
    CHECK(close_session() == SL_CX_IDLE_PERIOD_MS && clean());
    world_down();
}

/* ---- L5: a Canon event inside sl_rt_init ------------------------------------------------ */

static void gate_init_preemption(void) {
    printf("L5 preemption inside sl_rt_init\n");

    /* A capture that starts during the session arena grant: the resumed init must not step
     * the runtime, draw, or free the arena under Canon's shot. */
    world_start();
    ready();
    g_inject = INJ_SHOOT;
    {
        unsigned long steps = g_cx.rt.steps;
        unsigned long begins = g_emu.display_begin_calls;
        CHECK(open_session() == SL_CX_IDLE_PERIOD_MS);
        CHECK(g_cx.state == SL_CX_YIELD && g_cx.shooting && g_cx.rt.running);
        CHECK(g_cx.rt.steps == steps && g_emu.display_begin_calls == begins);
        CHECK(g_ad.grants_live == 1 && sl_gui_display_owner(&g_disp) == SL_GUI_OWNER_STOCK);
        CHECK(g_cx.sessions == 1 && !g_cx.faults);
        CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS &&
              g_cx.rt.steps == steps && g_emu.display_begin_calls == begins);
    }
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean());
    world_down();

    /* A Canon dialog revokes the display during the grant: no step, and the session is
     * released on the next pass. */
    world_start();
    ready();
    g_inject = INJ_GUI;
    CHECK(open_session() == SL_CX_IDLE_PERIOD_MS);
    CHECK(g_cx.state == SL_CX_BACKGROUND && g_cx.rt.running && g_cx.rt.steps == 0);
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean());
    world_down();

    /* Power-off during the grant: STOPPED at once, display returned, no step. The handler
     * found SL inside the runtime (rt_busy), so it deferred the release; the same SL pass
     * releases the suspended init's arena before it returns (SL-015/SL-016). */
    world_start();
    ready();
    g_inject = INJ_POWER;
    CHECK(open_session() == -1);
    CHECK(g_cx.state == SL_CX_STOPPED && g_cx.power_off && g_cx.rt.steps == 0);
    CHECK(g_cx.deferred_releases == 1 && clean());
    CHECK(sl_gui_display_owner(&g_disp) == SL_GUI_OWNER_STOCK);
    CHECK(sl_cx_iterate(&g_cx) == -1);
    world_down();
}

/* ---- L6: termination ------------------------------------------------------------------- */

static void gate_termination(void) {
    unsigned long calls;
    sl_file_t fd;
    SlFrame f;
    printf("L6 termination\n");

    /* Synchronous power-off from the foreground. */
    world_start();
    ready();
    CHECK(open_session() == SL_CX_FG_PERIOD_MS && g_cx.rt.running);
    CHECK(sl_cx_power_off(&g_cx) == 0);
    CHECK(g_cx.state == SL_CX_STOPPED && !g_cx.rt.running && g_ad.grants_live == 0 &&
          g_ad.used == 0 && sl_gui_display_owner(&g_disp) == SL_GUI_OWNER_STOCK);
    CHECK(sl_cx_iterate(&g_cx) == -1 && sl_cx_power_off(&g_cx) == -1);
    CHECK(card_calls() == 0);
    /* Nothing reaches Canon after STOPPED. */
    calls = g_calls;
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    sl_cx_notify(&g_cx, SL_CX_EV_TOGGLE);
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);
    CHECK(sl_cx_filter_key(&g_cx, SL_INPUT_SET) == 0 &&
          sl_cx_filter_key(&g_cx, SL_INPUT_SHUTTER_FULL) == 0);
    f = (SlFrame){ g_emu.fb, 1, 1, 1, SL_PIXEL_FMT_RGB888 };
    CHECK(g_cx.pf.display_present_rect(g_cx.pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_BUSY);
    fd = g_cx.pf.file_open(g_cx.pf.ctx, "X.JPG", SL_FILE_WRITE);
    CHECK(fd < 0 && g_cx.state == SL_CX_STOPPED && g_calls == calls);
    CHECK(sl_30d_shutdown(&g_ad) == SL_OK && sl_30d_shutdown(&g_ad) == SL_OK);
    world_down();

    /* Power-off while Canon records: no card call, display already Canon's. */
    world_start();
    ready();
    CHECK(open_session() == SL_CX_FG_PERIOD_MS);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(g_cx.state == SL_CX_YIELD && g_cx.shooting);
    CHECK(sl_cx_power_off(&g_cx) == 0);
    CHECK(g_cx.state == SL_CX_STOPPED && g_ad.grants_live == 0 && g_ad.used == 0);
    CHECK(sl_gui_display_owner(&g_disp) == SL_GUI_OWNER_STOCK && card_calls() == 0);
    CHECK(sl_cx_iterate(&g_cx) == -1 && clean());
    world_down();

    /* Power-off while hidden: no session existed, no platform call is made. */
    world_start();
    ready();
    calls = g_calls;
    CHECK(sl_cx_power_off(&g_cx) == 0 && g_cx.state == SL_CX_STOPPED && g_calls == calls);
    CHECK(sl_cx_iterate(&g_cx) == -1 && clean());
    world_down();
}

/* ---- L7: Canon's card is never touched ------------------------------------------------- */

static void gate_photography(void) {
    unsigned long calls;
    printf("L7 Canon photography\n");
    world_start();
    ready();
    calls = card_calls();
    /* Open, shoot, exit, and a job request in one sequence. Every path is concurrent. */
    CHECK(open_session() == SL_CX_FG_PERIOD_MS);
    CHECK(sl_rt_submit_develop(&g_cx.rt, "A.PPM", "A.JPG") == SL_ERR_UNSUPPORTED);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(g_cx.state == SL_CX_YIELD && sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS);
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);
    CHECK(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean());
    CHECK(card_calls() == calls && g_cf.writes == 0 && g_cf.creates == 0);
    world_down();
}

int main(void) {
    printf("normal-operation lifecycle over the 30D adapter, real policy and real runtime;\n");
    printf("SIMULATED Canon services, host only, not camera evidence\n");
    gate_capabilities();
    gate_event_order();
    gate_hidden_idle();
    gate_resource_ownership();
    gate_init_preemption();
    gate_termination();
    gate_photography();
    printf("%s: %d checks, %d failing\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
