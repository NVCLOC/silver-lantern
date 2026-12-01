/* test_coexist.c -- lifecycle emulation of Silver Lantern as a guest of Canon's shooting
 * application (docs/COEXISTENCE_ARCHITECTURE.md).
 *
 * A 1 ms priority-preemptive scheduler runs a model of Canon's EOS 30D tasks with their real
 * priorities and queue depth (sl_coexist.h, checked against the ROM by tools/coexist_check.py)
 * next to SL's task, which runs the real policy (sl_coexist.c) and the real runtime
 * (sl_runtime.c) over the SIMULATED platform (sl_simpf.c). MPU key interrupts post to MainCtrl's
 * queue, MainCtrl asks the policy before Canon handles a key, and Canon's capture task starts
 * the capture -> develop -> record chain when it consumes the capture event flag.
 *
 * The model encodes three facts the earlier version did not:
 *   - SL's task does not exist before Canon's start-up finishes (K1, R1.2).
 *   - Capture starts in Canon's SCap task, not in a key (K10); a shutter key only passes.
 *   - Power-off is a synchronous MainCtrl handler at priority 21 (K8/K9); the policy's cleanup
 *     must run inside it, because a deferred SL task cannot run before the power cut.
 * The same scenario runs as baseline, guest, priority-20 control, and a deferred-power control
 * that must fail. Checks:
 *   V1  SL calls no platform service before its task exists / Canon's start-up finished
 *   V2  no SL display, file access or runtime step while Canon shoots
 *   V3  Canon never draws while SL owns the LCD; SL never draws after Canon took it back
 *   V4  every shutter press reaches Canon; MainCtrl's queue never overflows
 *   V5  shot completion times equal the baseline (photography is not delayed)
 *   V6  the watchdog kick and PowerMgr are not delayed beyond the baseline (+ one SL step)
 *   V7  power-off: SL is stopped inside Canon's handler, before the cut; no open file or arena
 *   V8  the lifecycle visits the expected states in order
 *   V9  concurrent storage is withheld: no config or job file is created
 *   V10 every file entry point refuses and never reaches the base platform
 * Task CPU costs are placeholders (unmeasured on the camera); priorities and depths are [RE].
 * Status [HOST], and [EMU] for the ARM build under qemu-arm. Not camera evidence. GPLv2.
 */
#include <stdio.h>
#include <string.h>
#include "sl_coexist.h"
#include "sl_simpf.h"

static int fails;
#define CHECK(c) do { if (c) printf("ok   %s\n", #c); else { printf("FAIL %s  (line %d)\n", #c, __LINE__); fails++; } } while (0)

/* Model CPU costs in ms: placeholders, not measurements. COST_POWER_HANDLER is the time
 * Canon's 0x5C handler holds MainCtrl (21) before the power cut; SL (30) cannot run in it. */
enum { COST_MSG = 1, COST_GUI = 5, COST_SCAP = 40, COST_SDEV = 150, COST_SREC = 80,
       COST_WDT = 1, COST_PWR = 1, PWR_PERIOD = 100, COST_SL_FG = 4, COST_SL_IDLE = 1,
       COST_POWER_HANDLER = 250 };
#define END_MS 7000
#define MAX_SHOTS 8

enum { T_SCAP, T_MAIN, T_SDEV, T_GUI, T_SREC, T_WDT, T_SL, T_PWR, NT };
enum { M_KEY, M_TOGGLE, M_POWER, M_READY, M_JOB };
typedef struct { int t, kind; SlInputEvent ev; } step_t;

#define K(t, e) { t, M_KEY, SL_INPUT_##e }
static const step_t scenario[] = {
    K(300, DOWN),                            /* before Canon is up: Canon's key */
    { 500, M_TOGGLE, 0 },                    /* SL gesture before start-up: ignored */
    { 800, M_READY, 0 },                     /* Canon's Startup finished: SL task created */
    { 1500, M_TOGGLE, 0 },                   /* SL on screen */
    K(1550, SET), K(1600, SET), K(1650, DOWN), K(1700, MENU), K(1750, MENU),   /* profile 1 */
    K(2200, INFO),                           /* Canon's key: Canon's screen, SL closes */
    { 2600, M_TOGGLE, 0 }, K(2700, DOWN),
    K(3000, SHUTTER_FULL), K(3150, DOWN), K(3200, SHUTTER_FULL), K(3300, SHUTTER_FULL),
    { 4500, M_TOGGLE, 0 },
    K(4550, SET), K(4600, SET), K(4650, DOWN), K(4700, MENU), K(4750, MENU),   /* unsaved change */
    { 4800, M_JOB, 0 },                      /* a develop job: storage is withheld (V9) */
    K(5000, SHUTTER_FULL),                   /* shoot straight from SL's screen */
    { 5050, M_POWER, 0 },                    /* power switch while Canon records */
};
#define NSTEPS ((int)(sizeof(scenario) / sizeof(scenario[0])))

typedef struct { int prio, busy, wake, since; } task_t;

typedef struct {
    int with_sl, sl_prio, power_mode;      /* power_mode 0 = sync cleanup, 1 = deferred */
    task_t t[NT];
    int now, mainq[SL_CX_30D_MAINCTRL_QUEUE], mq_head, mq_len, asserts;
    int gui_pending, scap_q, sdev_q, srec_q, shots_req, shots_done, shot_done_at[MAX_SHOTS];
    int canon_shooting, ready_at, power_at, power_cut_at, power_block, cut;
    int sl_task_created, sl_exited, sl_sleep, sl_cost, stopped_at;
    int wdt_last, wdt_max_gap, pwr_last, pwr_max_gap;
    int sl_may_draw, early_calls, shoot_io, shoot_steps, bad_draws, canon_drew_over_sl;
    int job_result;
    sl_cx_state_t trace[16];
    int trace_at[16];
    int ntrace;
} world_t;

static world_t W;
static sl_simpf_t sim;
static sl_platform_t simpf, watched;
static sl_cx_t cx;
static const char *g_dir;

/* ---- the adapter's platform, watched: every SL call is checked against Canon's state ---- */
static void watch(int is_io) {
    if (W.ready_at < 0 || W.now < W.ready_at) W.early_calls++;
    if (is_io && W.canon_shooting) W.shoot_io++;
}
static sl_status_t w_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) { watch(0); return simpf.arena_init(c, a, n, k); }
static sl_file_t w_open(void *c, const char *p, SlFileMode m) { watch(1); return simpf.file_open(c, p, m); }
static sl_status_t w_remove(void *c, const char *p) { watch(1); return simpf.file_remove(c, p); }
static sl_status_t w_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    watch(1);
    if (!W.sl_may_draw) W.bad_draws++;
    return simpf.display_present_rect(c, f, x, y, w, h);
}

/* ---- scheduler ---- */
static void ready(int i, int cost) {
    if (W.t[i].busy == 0) W.t[i].since = W.now;
    W.t[i].busy += cost;
}

static void shooting_ended(void) {
    W.canon_shooting = 0;
    if (W.with_sl) sl_cx_notify(&cx, SL_CX_EV_SHOOT_END);
}

/* Canon's SCap task starts a shot: this is the capture-begin notification (K10). */
static void capture_begin(void) {
    if (W.canon_shooting) return;
    W.canon_shooting = 1;
    W.sl_may_draw = 0;
    if (W.with_sl) sl_cx_notify(&cx, SL_CX_EV_SHOOT_BEGIN);
}

/* MainCtrl handles one message (Canon task context). */
static void mainctrl(int m) {
    int kind = m >> 8;
    SlInputEvent ev = (SlInputEvent)(m & 0xFF);
    if (kind == M_TOGGLE) {
        if (W.with_sl) {
            sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
            if (sl_cx_state(&cx) == SL_CX_FOREGROUND) W.sl_may_draw = 1;
        }
        return;
    }
    if (kind == M_POWER) {
        int t0 = W.now;
        W.power_at = t0;
        W.power_cut_at = t0 + COST_POWER_HANDLER;
        W.power_block = 1;
        if (W.with_sl) {
            sl_cx_notify(&cx, SL_CX_EV_POWER_OFF);       /* O(1), informational */
            if (W.power_mode == 0 && sl_cx_power_off(&cx) == 0) W.stopped_at = t0;
        }
        /* The 0x5C handler keeps MainCtrl (21) busy; SL (30) cannot run until it returns. */
        W.t[T_MAIN].busy = COST_POWER_HANDLER;
        W.t[T_MAIN].since = t0;
        return;
    }
    if (kind == M_JOB) {
        if (W.with_sl && cx.rt.running)
            W.job_result = sl_rt_submit_develop(&cx.rt, "A.PPM", "A.JPG");
        return;
    }
    if (W.with_sl && sl_cx_filter_key(&cx, ev)) return;          /* SL took it */
    if (ev == SL_INPUT_SHUTTER_HALF) return;                     /* Canon meters; no shot */
    if (ev == SL_INPUT_SHUTTER_FULL) {
        if (W.shots_req < MAX_SHOTS) { W.shots_req++; W.scap_q++; ready(T_SCAP, COST_SCAP); }
        return;
    }
    W.sl_may_draw = 0;                                             /* Canon redraws its screen */
    W.gui_pending++;
    ready(T_GUI, COST_GUI);
}

static void done(int i) {
    switch (i) {
    case T_MAIN:
        mainctrl(W.mainq[W.mq_head]);
        W.mq_head = (W.mq_head + 1) % SL_CX_30D_MAINCTRL_QUEUE;
        if (--W.mq_len > 0 && W.t[T_MAIN].busy == 0) ready(T_MAIN, COST_MSG);
        break;
    case T_GUI:
        if (W.with_sl && sl_cx_state(&cx) == SL_CX_FOREGROUND) W.canon_drew_over_sl++;
        if (--W.gui_pending > 0) ready(T_GUI, COST_GUI);
        break;
    case T_SCAP:
        capture_begin();
        W.sdev_q++; ready(T_SDEV, COST_SDEV);
        if (--W.scap_q > 0) ready(T_SCAP, COST_SCAP);
        break;
    case T_SDEV:
        W.srec_q++; ready(T_SREC, COST_SREC);
        if (--W.sdev_q > 0) ready(T_SDEV, COST_SDEV);
        break;
    case T_SREC:
        W.shot_done_at[W.shots_done++] = W.now;
        if (--W.srec_q > 0) ready(T_SREC, COST_SREC);
        if (W.shots_done == W.shots_req && W.scap_q + W.sdev_q + W.srec_q == 0) shooting_ended();
        break;
    case T_WDT:                                                    /* 0xAA55, then SleepTask(1000) */
        if (W.now - W.wdt_last > W.wdt_max_gap) W.wdt_max_gap = W.now - W.wdt_last;
        W.wdt_last = W.now;
        W.t[T_WDT].wake = W.now + SL_CX_30D_WDT_PERIOD_MS;
        break;
    case T_PWR:
        if (W.now - W.pwr_last > W.pwr_max_gap) W.pwr_max_gap = W.now - W.pwr_last;
        W.pwr_last = W.now;
        W.t[T_PWR].wake = W.now + PWR_PERIOD;
        break;
    case T_SL:
        if (W.sl_sleep < 0) W.sl_exited = W.now;
        else W.t[T_SL].wake = W.now + W.sl_sleep;
        break;
    }
}

static void record_state(void) {
    if (W.ntrace == 0 || W.trace[W.ntrace - 1] != sl_cx_state(&cx))
        if (W.ntrace < 16) { W.trace_at[W.ntrace] = W.now; W.trace[W.ntrace++] = sl_cx_state(&cx); }
}

static void run(int with_sl, int sl_prio, int power_mode) {
    static const int prio[NT] = { SL_CX_30D_PRIO_SCAP, SL_CX_30D_PRIO_MAINCTRL, SL_CX_30D_PRIO_SDEV,
                                  SL_CX_30D_PRIO_GUI, SL_CX_30D_PRIO_SREC, SL_CX_30D_PRIO_WDT, 0,
                                  SL_CX_30D_PRIO_POWERMGR };
    char path[600];
    int s = 0;
    memset(&W, 0, sizeof(W));
    W.with_sl = with_sl;
    W.power_mode = power_mode;
    W.ready_at = W.power_at = W.power_cut_at = W.stopped_at = W.sl_exited = -1;
    W.job_result = 0;
    for (int i = 0; i < NT; i++) { W.t[i].prio = prio[i]; W.t[i].wake = -1; }
    W.t[T_SL].prio = sl_prio;
    W.t[T_WDT].wake = W.t[T_PWR].wake = 0;
    W.t[T_SL].wake = -1;                                           /* created after CANON_READY */

    sl_simpf_init(&sim);
    sim.storage_dir = g_dir;
    simpf = sl_simpf_platform(&sim);
    watched = simpf;
    watched.arena_init = w_arena_init;
    watched.file_open = w_open;
    watched.file_remove = w_remove;
    watched.display_present_rect = w_present;
    for (const char *n = "SLCFG.A"; n; n = n[6] == 'A' ? "SLCFG.B" : NULL) {
        snprintf(path, sizeof(path), "%s/%s", g_dir, n);
        remove(path);
    }
    sl_cx_init(&cx, &watched);
    if (with_sl) record_state();

    for (W.now = 0; W.now < END_MS; W.now++) {
        if (W.power_block && W.now >= W.power_cut_at) { W.cut = 1; break; }
        for (; s < NSTEPS && scenario[s].t == W.now; s++) {        /* interrupts and Startup */
            const step_t *e = &scenario[s];
            if (e->kind == M_READY) {
                W.ready_at = W.now;
                if (with_sl) {
                    W.sl_task_created = 1;
                    W.t[T_SL].wake = W.now;                        /* loader, after Startup */
                    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);
                }
                continue;
            }
            if (W.mq_len == SL_CX_30D_MAINCTRL_QUEUE) { W.asserts++; continue; }   /* K5 assert */
            W.mainq[(W.mq_head + W.mq_len++) % SL_CX_30D_MAINCTRL_QUEUE] = e->kind << 8 | e->ev;
            if (W.mq_len == 1) ready(T_MAIN, COST_MSG);
        }
        for (int i = T_WDT; i < NT; i++)
            if (W.t[i].wake == W.now) {
                W.t[i].wake = -1;
                ready(i, i == T_WDT ? COST_WDT : i == T_PWR ? COST_PWR : -1);   /* SL: cost below */
            }
        int pick = -1;
        for (int i = 0; i < NT; i++) {
            if (i == T_SL && W.power_block) continue;               /* MainCtrl owns the CPU */
            if (W.t[i].busy && (pick < 0 || W.t[i].prio < W.t[pick].prio ||
                                (W.t[i].prio == W.t[pick].prio && W.t[i].since < W.t[pick].since)))
                pick = i;
        }
        if (pick == T_SL && W.t[T_SL].busy < 0) {                  /* SL's task wakes: one iteration */
            int fg = sl_cx_state(&cx) == SL_CX_FOREGROUND && !cx.shooting;
            unsigned long st0 = cx.rt.steps;
            W.sl_sleep = sl_cx_iterate(&cx);
            if (W.canon_shooting && cx.rt.steps != st0) W.shoot_steps++;
            W.t[T_SL].busy = fg ? COST_SL_FG : COST_SL_IDLE;
        }
        if (pick >= 0 && --W.t[pick].busy == 0) { W.now++; done(pick); W.now--; }
        if (with_sl) record_state();
    }
    if (!W.cut) W.power_cut_at = -1;
}

static int same_shots(const world_t *a, const world_t *b) {
    return a->shots_done == b->shots_done && !memcmp(a->shot_done_at, b->shot_done_at, sizeof(a->shot_done_at));
}

static const char *sname(sl_cx_state_t s) {
    switch (s) {
    case SL_CX_WAIT_CANON: return "WAIT_CANON";
    case SL_CX_BACKGROUND: return "BACKGROUND";
    case SL_CX_FOREGROUND: return "FOREGROUND";
    case SL_CX_YIELD:      return "YIELD";
    case SL_CX_STOPPED:    return "STOPPED";
    }
    return "?";
}

static int exists(const char *name) {
    char p[600];
    FILE *f;
    snprintf(p, sizeof(p), "%s/%s", g_dir, name);
    if (!(f = fopen(p, "rb"))) return 0;
    fclose(f);
    return 1;
}

/* ---- display revocation inside one multi-row present ---- */
static int revoke_calls, revoke_after;
static sl_platform_t revoke_pf;
static sl_simpf_t revoke_sim;

static sl_status_t r_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    sl_status_t st = sl_simpf_platform(&revoke_sim).display_present_rect(c, f, x, y, w, h);
    if (++revoke_calls == revoke_after) sl_cx_notify(&cx, SL_CX_EV_CANON_GUI);
    return st;
}

static void test_display_revocation(void) {
    SlFrame f = { revoke_sim.fb, 1, 3, 3, SL_PIXEL_FMT_RGB888 };
    sl_simpf_init(&revoke_sim);
    revoke_pf = sl_simpf_platform(&revoke_sim);
    revoke_pf.display_present_rect = r_present;
    sl_cx_init(&cx, &revoke_pf);
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    revoke_calls = 0; revoke_after = 2;
    CHECK(cx.pf.display_present_rect(cx.pf.ctx, &f, 0, 0, 1, 3) == SL_ERR_BUSY);
    CHECK(revoke_calls == 2 && sl_cx_state(&cx) == SL_CX_BACKGROUND);   /* row 2 refused, row 3 never sent */
    CHECK(cx.refused_presents == 1);
}

/* Policy checks outside the timeline. */
static void test_policy_units(void) {
    SlFrame f;
    sl_simpf_init(&sim);
    simpf = sl_simpf_platform(&sim);
    sl_cx_init(&cx, &simpf);
    f = (SlFrame){ sim.fb, 1, 1, 3, SL_PIXEL_FMT_RGB888 };
    CHECK(sl_cx_state(&cx) == SL_CX_WAIT_CANON && sl_cx_filter_key(&cx, SL_INPUT_SET) == 0);
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_WAIT_CANON);                         /* no SL before Canon is up */
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND);
    CHECK(cx.pf.display_present_rect(cx.pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_BUSY && sim.present_calls == 0);
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND);
    for (int i = 0; i < SL_CX_KEYQ + 4; i++) sl_cx_filter_key(&cx, SL_INPUT_DOWN);
    CHECK(cx.consumed == SL_CX_KEYQ + 4 && cx.dropped == 4);     /* full ring: SL's loss, not Canon's */
    /* A half press alone returns the screen and never invents a capture. */
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_SHUTTER_HALF) == 0 &&
          sl_cx_state(&cx) == SL_CX_BACKGROUND && !cx.shooting);
    /* Capture priority is a notification from Canon's capture task, not a key (K10). */
    sl_cx_notify(&cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(sl_cx_state(&cx) == SL_CX_YIELD && cx.shooting);
    CHECK(cx.pf.display_present_rect(cx.pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_BUSY);
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_YIELD);                              /* no SL screen while shooting */
    sl_cx_notify(&cx, SL_CX_EV_SHOOT_END);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !cx.shooting);
    /* Storage is withheld: the gate refuses without touching the base platform. */
    {
        unsigned long before = sim.file_calls;
        CHECK(cx.pf.file_open(cx.pf.ctx, "X.JPG", SL_FILE_WRITE) == SL_ERR_UNSUPPORTED);
        CHECK(cx.storage_refused == 1 && sim.file_calls == before);
    }
    /* Power-off is synchronous; a second call is a no-op. */
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND);
    sl_cx_notify(&cx, SL_CX_EV_POWER_OFF);
    CHECK(sl_cx_state(&cx) != SL_CX_STOPPED);                            /* the notification alone is not enough */
    CHECK(sl_cx_power_off(&cx) == 0 && sl_cx_state(&cx) == SL_CX_STOPPED);
    CHECK(sl_cx_power_off(&cx) == -1 && sl_cx_iterate(&cx) == -1);
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_STOPPED && sl_cx_iterate(&cx) == -1);
}

int main(int argc, char **argv) {
    static world_t base, guest, deferred;
    static const sl_cx_state_t expect[] = {
        SL_CX_WAIT_CANON, SL_CX_BACKGROUND, SL_CX_FOREGROUND, SL_CX_BACKGROUND, SL_CX_FOREGROUND,
        SL_CX_BACKGROUND, SL_CX_YIELD, SL_CX_BACKGROUND, SL_CX_FOREGROUND, SL_CX_BACKGROUND,
        SL_CX_YIELD, SL_CX_STOPPED };
    if (argc < 2) { printf("usage: %s <existing storage dir>\n", argv[0]); return 2; }
    g_dir = argv[1];
    printf("SIMULATED platform and modelled Canon tasks; priorities/queue depth [RE]; not camera evidence\n");

    test_policy_units();
    test_display_revocation();

    run(0, 0, 0);
    base = W;
    /* Three shots finish; the fourth is in Canon's chain when the power switch is handled. */
    CHECK(base.shots_done == 3 && base.shots_req == 4 && base.asserts == 0 && base.canon_shooting);

    run(1, SL_CX_TASK_PRIO, 0);
    guest = W;
    printf("     SL at priority %d: %d sessions, %lu keys to SL, %lu to Canon, %lu refused rows, "
           "%lu storage refusals\n", SL_CX_TASK_PRIO, (int)cx.sessions, cx.consumed,
           cx.passed, cx.refused_presents, cx.storage_refused);
    printf("     power-off: stopped synchronously at +%d ms, cut at +%d ms\n",
           guest.stopped_at - guest.power_at, guest.power_cut_at - guest.power_at);
    printf("     watchdog max gap %d ms (baseline %d), PowerMgr max gap %d ms (baseline %d)\n",
           guest.wdt_max_gap, base.wdt_max_gap, guest.pwr_max_gap, base.pwr_max_gap);
    printf("     lifecycle:");
    for (int i = 0; i < guest.ntrace; i++) printf(" %s@%d", sname(guest.trace[i]), guest.trace_at[i]);
    printf("\n");
    /* V1 */ CHECK(guest.early_calls == 0 && guest.sl_task_created);
    /* V2 */ CHECK(guest.shoot_io == 0 && guest.shoot_steps == 0);
    /* V3 */ CHECK(guest.bad_draws == 0 && guest.canon_drew_over_sl == 0 && sim.present_calls > 0);
    /* V4 */ CHECK(guest.shots_done == 3 && guest.shots_req == 4 && guest.asserts == 0);
    /* V5 */ CHECK(same_shots(&guest, &base));
    /* V6 */ CHECK(guest.wdt_max_gap <= base.wdt_max_gap && guest.pwr_max_gap <= base.pwr_max_gap + COST_SL_FG);
    /* V7 */ CHECK(guest.stopped_at >= 0 && guest.cut && guest.stopped_at <= guest.power_cut_at);
    /* V7 */ CHECK(sim.arenas_live == 0 && sl_simpf_open_files(&sim) == 0);
    /* V8 */ CHECK(guest.ntrace == (int)(sizeof(expect) / sizeof(expect[0])) && !memcmp(guest.trace, expect, sizeof(expect)));
    /* V8 */ CHECK(cx.consumed == 11);
    /* V9 */ CHECK(!exists("SLCFG.A") && !exists("SLCFG.B") && guest.job_result == SL_ERR_UNSUPPORTED);
    /* V10 */ CHECK(cx.storage_refused == 0 && sim.file_calls == 0);   /* capabilities respected */

    /* Control: the same SL above Canon's develop/record tasks must change Canon's timing. */
    run(1, 20, 0);
    CHECK(!same_shots(&W, &base) || W.wdt_max_gap > base.wdt_max_gap);

    /* Control: a deferred power cleanup cannot run inside MainCtrl's handler, so the test
     * must reject it. This is the assumption the previous model made. */
    run(1, SL_CX_TASK_PRIO, 1);
    deferred = W;
    CHECK(deferred.cut && (deferred.stopped_at < 0 || deferred.stopped_at > deferred.power_cut_at));

    printf("%s: %d failing checks\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
