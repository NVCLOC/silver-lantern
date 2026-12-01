/* test_cx_interleave.c -- deterministic preemption tests for the coexistence policy
 * (SL-015 lifetime, SL-016 direct power-off, SL-017 display revocation, SL-018 cross-task
 * state; ISSUES.md).
 *
 * The scheduler model in test_coexist.c runs sl_cx_iterate atomically, so it cannot see a
 * Canon task preempting SL inside a step. This test does not use it. It stacks the real
 * policy (sl_coexist.c), the real 30D adapter (sl_30d.c) and the emulated 30D services
 * (sl_30d_emu.c), counts every preemption point SL passes -- each call SL makes into the
 * platform or the display service, plus the policy's own seams (-DSL_CX_TEST_SEAMS) -- and
 * then replays one scripted session once per (point, Canon event): the event runs at that
 * point, in Canon's context, to completion, exactly as a higher-priority task would. Every
 * replay runs in a forked child built with AddressSanitizer, and released arenas are
 * poisoned, so a crash or an access to released memory is a reported failure, not a hang.
 *
 * Canon's GUI redraw needs the GUI lock (sl_30d.h): if the event lands while SL holds it,
 * the redraw runs right after SL's display_end, as GuiMainTask would.
 *
 * Invariants, checked at quiescent points and at the end of every replay:
 *   CLEAN     all arenas released exactly once; no lock or begin/end imbalance; SL's task
 *             ends in the first iterate after power-off
 *   FENCE     after power-off returned, SL starts no platform call except arena_release
 *   OWNER     after power-off returned, the authority names STOCK
 *   STALE     after Canon redrew for a revocation, its screen stays intact
 *   FROZEN    the authority names SL only while SL is foreground and may draw
 *   DECISION  the authority is what Canon last decided (SL never overrides a Canon event)
 *   crash / ASan  no fault and no use of released memory
 * Plus directed checks: direct power-off (SL-016); SL's fault give-back racing a Canon
 * re-grant, the key ring across wrap, overflow and a preempted consumer, and the volatile
 * qualification of every cross-task field (SL-018).
 *
 * Host only (fork, AddressSanitizer). Not camera evidence. GPLv2. Part of Silver Lantern.
 */
#define _POSIX_C_SOURCE 200809L    /* fork, waitpid */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>
#include <sys/wait.h>
#include "sl_coexist.h"
#include "sl_30d.h"
#include "sl_30d_emu.h"
#ifdef SL_CX_REPRO_SHIM          /* tools to rebuild this test against 4b97028 (repro script) */
#include SL_CX_REPRO_SHIM
#endif

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
const char *__asan_default_options(void) { return "exitcode=97:detect_leaks=0"; }
#define POISON(p, n)   ASAN_POISON_MEMORY_REGION((p), (n))
#define UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION((p), (n))
#else
#define POISON(p, n)   memset((p), 0xDB, (n))
#define UNPOISON(p, n) ((void)0)
#endif

static int fails;
#define CHECK(c) do { if (c) printf("ok   %s\n", #c); else { printf("FAIL %s  (line %d)\n", #c, __LINE__); fails++; } } while (0)

enum { A_POWER, A_POWER_DIRECT, A_CANON_GUI, A_SHOOT, A_SHUTTER, A_CANON_KEY, A_TOGGLE,
       A_TOGGLE2, A_GUI_REVOKE, A_KEYS, NA };
static const char *const aname[NA] = {
    "power-off (notify+sync)", "power-off (direct)", "Canon GUI", "shoot begin", "shutter key",
    "Canon key", "toggle", "toggle twice", "GUI-model revoke", "key burst" };
enum { V_CLEAN = 1, V_FENCE = 2, V_OWNER = 4, V_STALE = 8, V_FROZEN = 16, V_DECISION = 32, NV = 6 };
static const char *const vname[NV] = { "CLEAN", "FENCE", "OWNER", "STALE", "FROZEN", "DECISION" };
#define EXIT_ASAN 97

/* Preemption sites: each boundary kind, and each policy seam. */
enum { S_VERSION, S_CAPS, S_ARENA_INIT, S_ARENA_RELEASE, S_LOG, S_PRESENT, S_POLL, S_FILE,
       S_BEGIN, S_OWNED, S_END, S_SEAM0, NS = S_SEAM0 + SL_CX_SEAM_COUNT };
#define MAX_TICKS 200000
static unsigned char tick_site[MAX_TICKS], tick_phase[MAX_TICKS];
static int g_record;                 /* explore(): record the uninjected run's points */

#define MAX_AR 8
static struct {
    sl_30d_emu_t emu;
    sl_30d_services_t svc, wrapped;
    sl_30d_t ad;
    sl_platform_t adpf, ip;
    sl_cx_t cx;
    int armed, fired, action, phase;
    long ticks, inject_at;
    int fenced, redraw_pending, canon_screen, want_sl;
    int row_gate, row_gate_fenced;          /* the policy's row check ran; fence state then */
    unsigned violations;
    struct { void *base; size_t size; int live; } ar[MAX_AR];
    unsigned long inits, releases, bad_releases;
    void (*seam_hook)(int point);           /* directed tests */
} W;

static int owner_sl(void) { return sl_gui_display_owner(sl_cx_display(&W.cx)) == SL_GUI_OWNER_SL; }

/* ---- Canon's side: one event, run to completion in Canon's context ---- */
static void redraw(void) {
    if (W.emu.lock_depth) { W.redraw_pending = 1; return; }   /* waits for SL's display_end */
    sl_30d_emu_stock_redraw(&W.emu);
    W.canon_screen = 1;
}

static void fence(void) {
    W.fenced = 1;
    if (owner_sl()) W.violations |= V_OWNER;
}

static void canon_act(int a) {
    switch (a) {
    case A_POWER: sl_cx_notify(&W.cx, SL_CX_EV_POWER_OFF); (void)sl_cx_power_off(&W.cx); fence(); break;
    case A_POWER_DIRECT: (void)sl_cx_power_off(&W.cx); fence(); break;
    case A_CANON_GUI: sl_cx_notify(&W.cx, SL_CX_EV_CANON_GUI); redraw(); break;
    case A_SHOOT: sl_cx_notify(&W.cx, SL_CX_EV_SHOOT_BEGIN); redraw(); break;
    case A_SHUTTER: (void)sl_cx_filter_key(&W.cx, SL_INPUT_SHUTTER_FULL); redraw(); break;
    case A_CANON_KEY: if (!sl_cx_filter_key(&W.cx, SL_INPUT_INFO)) redraw(); break;
    case A_TOGGLE: sl_cx_notify(&W.cx, SL_CX_EV_TOGGLE); break;
    case A_TOGGLE2: sl_cx_notify(&W.cx, SL_CX_EV_TOGGLE); sl_cx_notify(&W.cx, SL_CX_EV_TOGGLE); break;
    case A_GUI_REVOKE: (void)sl_gui_display_grant(sl_cx_display(&W.cx), SL_GUI_OWNER_STOCK); redraw(); break;
    case A_KEYS: for (int i = 0; i < SL_CX_KEYQ + 4; i++) (void)sl_cx_filter_key(&W.cx, SL_INPUT_DOWN); break;
    }
    if (a == A_TOGGLE || a == A_TOGGLE2) { if (owner_sl()) W.canon_screen = 0; else redraw(); }
    W.want_sl = owner_sl();
}

/* A preemption point: SL is about to cross a boundary. */
static void tick(int site) {
    if (!W.armed) return;
    W.ticks++;
    if (g_record && W.ticks < MAX_TICKS) {
        tick_site[W.ticks] = (unsigned char)site;
        tick_phase[W.ticks] = (unsigned char)W.phase;
    }
    if (!W.fired && W.ticks == W.inject_at) { W.fired = 1; canon_act(W.action); }
}

#ifdef SL_CX_TEST_SEAMS
void sl_cx_test_seam(sl_cx_t *cx, int point) {
    (void)cx;
    if (W.seam_hook) W.seam_hook(point);
    if (point == SL_CX_SEAM_ROW) { W.row_gate = 1; W.row_gate_fenced = W.fenced; }
    tick(S_SEAM0 + point);
}
#endif

/* ---- the display service, wrapped: each call is a preemption point ---- */
static sl_status_t s_begin(void *c, sl_30d_view_t *v) { (void)c; tick(S_BEGIN); return W.svc.display_begin(W.svc.ctx, v); }
static int s_owned(void *c, uint32_t g) { (void)c; tick(S_OWNED); return W.svc.display_owned(W.svc.ctx, g); }
static void s_end(void *c, uint32_t g) {
    (void)c;
    tick(S_END);
    W.svc.display_end(W.svc.ctx, g);
    if (W.redraw_pending && !W.emu.lock_depth) { W.redraw_pending = 0; redraw(); }
}

/* ---- the platform between the policy and the adapter: preemption points + witnesses ---- */
static void entry(int site, int allowed_after_fence) {
    /* A call whose gate SL passed before Canon ran is in flight, not a new decision: for a
     * present that gate is the policy's row check (SEAM_ROW), otherwise this entry. */
    int fenced = site == S_PRESENT && W.row_gate ? W.row_gate_fenced : W.fenced;
    W.row_gate = 0;
    tick(site);
    if (fenced && !allowed_after_fence) {
        W.violations |= V_FENCE;
        if (getenv("SL_CX_VERBOSE")) fprintf(stderr, "FENCE: site %d after power-off\n", site);
    }
}
static sl_contract_version_t ip_version(void *c) { (void)c; entry(S_VERSION, 0); return W.adpf.contract_version(W.adpf.ctx); }
static void ip_caps(void *c, SlCapabilitySet *o) { (void)c; entry(S_CAPS, 0); W.adpf.get_capabilities(W.adpf.ctx, o); }
static void ip_log(void *c, const char *m) { (void)c; entry(S_LOG, 0); W.adpf.log(W.adpf.ctx, m); }
static sl_status_t ip_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    (void)c; entry(S_PRESENT, 0); return W.adpf.display_present_rect(W.adpf.ctx, f, x, y, w, h);
}
static sl_status_t ip_poll(void *c, SlInputEvent *o, uint32_t *t) { (void)c; entry(S_POLL, 0); return W.adpf.poll_input_event(W.adpf.ctx, o, t); }
static sl_status_t ip_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) {
    sl_status_t st;
    (void)c;
    entry(S_ARENA_INIT, 0);
    st = W.adpf.arena_init(W.adpf.ctx, a, n, k);
    if (st == SL_OK) {
        for (int i = 0; i < MAX_AR; i++)
            if (!W.ar[i].live) { W.ar[i].base = a->base; W.ar[i].size = a->size; W.ar[i].live = 1; break; }
        UNPOISON(a->base, a->size);
        W.inits++;
    }
    return st;
}
static void ip_arena_release(void *c, SlArena *a) {
    void *base;
    (void)c;
    entry(S_ARENA_RELEASE, 1);
    base = a ? a->base : NULL;
    for (int i = 0; i < MAX_AR; i++)
        if (base && W.ar[i].live && W.ar[i].base == base) {
            W.adpf.arena_release(W.adpf.ctx, a);
            POISON(W.ar[i].base, W.ar[i].size);  /* any later access is a reported error */
            W.ar[i].live = 0;
            W.releases++;
            return;
        }
    W.bad_releases++;                            /* released twice, or never granted */
}
static sl_file_t ip_open(void *c, const char *p, SlFileMode m) { (void)c; entry(S_FILE, 0); return W.adpf.file_open(W.adpf.ctx, p, m); }
static sl_status_t ip_close(void *c, sl_file_t f) { (void)c; entry(S_FILE, 0); return W.adpf.file_close(W.adpf.ctx, f); }
static sl_status_t ip_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) { (void)c; entry(S_FILE, 0); return W.adpf.file_read(W.adpf.ctx, f, b, n, r); }
static sl_status_t ip_write(void *c, sl_file_t f, const void *b, size_t n, size_t *w) { (void)c; entry(S_FILE, 0); return W.adpf.file_write(W.adpf.ctx, f, b, n, w); }
static sl_status_t ip_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) { (void)c; entry(S_FILE, 0); return W.adpf.file_read_at(W.adpf.ctx, f, o, b, n, r); }
static sl_status_t ip_sync(void *c, sl_file_t f) { (void)c; entry(S_FILE, 0); return W.adpf.file_sync(W.adpf.ctx, f); }
static sl_status_t ip_exists(void *c, const char *p) { (void)c; entry(S_FILE, 0); return W.adpf.file_exists(W.adpf.ctx, p); }
static sl_status_t ip_remove(void *c, const char *p) { (void)c; entry(S_FILE, 0); return W.adpf.file_remove(W.adpf.ctx, p); }

static void setup(void) {
    UNPOISON(&W, sizeof(W));                /* a previous run's released arenas */
    memset(&W, 0, sizeof(W));
    sl_30d_emu_init(&W.emu);
    sl_30d_emu_stock_pattern(&W.emu);
    W.svc = sl_30d_emu_services(&W.emu);
    W.wrapped = W.svc;
    W.wrapped.display_begin = s_begin;
    W.wrapped.display_owned = s_owned;
    W.wrapped.display_end = s_end;
    if (sl_30d_init(&W.ad, &W.wrapped) != SL_OK) { printf("setup: adapter init failed\n"); exit(2); }
    W.adpf = sl_30d_platform(&W.ad);
    W.ip = (sl_platform_t){
        .ctx = &W, .contract_version = ip_version, .get_capabilities = ip_caps,
        .arena_init = ip_arena_init, .arena_release = ip_arena_release,
        .display_present_rect = ip_present, .poll_input_event = ip_poll,
        .file_open = ip_open, .file_close = ip_close, .file_read = ip_read, .file_write = ip_write,
        .file_read_at = ip_read_at, .file_sync = ip_sync, .file_exists = ip_exists,
        .file_remove = ip_remove, .log = ip_log };
    sl_cx_init(&W.cx, &W.ip);
    sl_30d_bind_display(&W.ad, sl_cx_display(&W.cx));   /* the integration's wiring (SL-017) */
    W.canon_screen = 1;                                  /* Canon's stock screen is up */
}

/* A quiescent point: no Canon event and no SL call in progress. */
static void quiet(void) {
    int sl = owner_sl();
    if (W.canon_screen && memcmp(W.emu.fb, W.emu.stock, sizeof(W.emu.fb))) W.violations |= V_STALE;
    if (sl && !(W.cx.state == SL_CX_FOREGROUND && !W.cx.shooting && !W.cx.power_off))
        W.violations |= V_FROZEN;
    if (sl != W.want_sl) W.violations |= V_DECISION;
}

static void sl_task(void) {
    int fenced = W.fenced;
    W.phase++;
    if (sl_cx_iterate(&W.cx) >= 0 && (fenced || W.fenced))
        W.violations |= V_CLEAN;              /* SL's task must end in the iterate power-off reached */
    quiet();
}

/* The scripted session: open, keys, idle step, close, reopen; then power-off. */
static unsigned run_once(int action, long at) {
    setup();
    W.action = action;
    W.inject_at = at;
    W.armed = 1;
    canon_act(A_TOGGLE);                      /* before CANON_READY: ignored */
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    W.want_sl = owner_sl();
    canon_act(A_TOGGLE);                      /* SL opens */
    sl_task();                                /* session + first frame */
    (void)sl_cx_filter_key(&W.cx, SL_INPUT_DOWN);
    (void)sl_cx_filter_key(&W.cx, SL_INPUT_DOWN);
    sl_task();                                /* input, redraw */
    sl_task();                                /* idle step */
    canon_act(A_TOGGLE);                      /* SL closes */
    sl_task();                                /* session released */
    canon_act(A_TOGGLE);                      /* SL reopens */
    sl_task();
    sl_task();
    W.armed = 0;
    quiet();

    if (!W.fenced) { canon_act(A_POWER); }
    if (owner_sl()) W.violations |= V_OWNER;
    if (sl_cx_iterate(&W.cx) != -1 || W.cx.state != SL_CX_STOPPED || W.cx.rt.running || W.ad.grants_live || W.ad.used ||
        W.inits != W.releases || W.bad_releases || W.emu.lock_depth || W.emu.lock_errors ||
        W.emu.display_begin_calls != W.emu.display_end_calls)
        W.violations |= V_CLEAN;
    return W.violations;
}

/* Run fn in a child so a crash or ASan report is a result. Returns the exit code (0..255),
 * or 256 + signal. */
static int in_child(unsigned (*fn)(int, long), int action, long at) {
    int status;
    pid_t pid;
    fflush(stdout);
    pid = fork();
    if (pid < 0) { perror("fork"); exit(2); }
    if (pid == 0) {
        if (!getenv("SL_CX_VERBOSE")) { (void)!freopen("/dev/null", "w", stderr); (void)!freopen("/dev/null", "w", stdout); }
        _exit((int)fn(action, at));
    }
    if (waitpid(pid, &status, 0) < 0) { perror("waitpid"); exit(2); }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 256 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

/* ---- single-preemption exploration ----
 * Every point is one (phase, site) occurrence; occurrences of one site in one phase run the
 * same code with different coordinates. By default each (phase, site) class is explored at
 * its first three and its last occurrence, plus every 499th point; SL_CX_EXHAUSTIVE=1
 * explores every point. */
static void explore(void) {
    static unsigned char pick[MAX_TICKS];
    static long last[256][NS], seen[256][NS];
    long total, chosen = 0;
    int classes = 0, exhaustive = getenv("SL_CX_EXHAUSTIVE") != NULL;
    unsigned long runs = 0, bad = 0;
    unsigned v0;
    g_record = 1;
    v0 = run_once(A_TOGGLE, -1);              /* uninjected: record every point */
    total = W.ticks;
    CHECK(v0 == 0 && total > 0 && total < MAX_TICKS);
    if (total >= MAX_TICKS) return;
    for (long k = 1; k <= total; k++) {
        if (!last[tick_phase[k]][tick_site[k]]) classes++;
        last[tick_phase[k]][tick_site[k]] = k;
    }
    for (long k = 1; k <= total; k++) {
        int p = tick_phase[k], t = tick_site[k];
        pick[k] = (unsigned char)(exhaustive || k % 499 == 0 || seen[p][t]++ < 3 || last[p][t] == k);
        chosen += pick[k];
    }
    printf("     %ld preemption points per scripted session, %d (phase, site) classes, "
           "%ld explored%s\n", total, classes, chosen, exhaustive ? " (exhaustive)" : "");
    for (int a = 0; a < NA; a++) {
        unsigned long cnt[NV] = { 0 }, crash = 0, asan = 0, first = 0;
        for (long k = 1; k <= total; k++) {
            int r;
            if (!pick[k]) continue;
            r = in_child(run_once, a, k);
            runs++;
            if (r == 0) continue;
            if (!first) first = (unsigned long)k;
            if (r == EXIT_ASAN) asan++;
            else if (r >= 256) crash++;
            else for (int b = 0; b < NV; b++) if (r & (1 << b)) cnt[b]++;
        }
        {
            unsigned long n = crash + asan;
            for (int b = 0; b < NV; b++) n += cnt[b];
            bad += n;
            printf("     %-24s %s", aname[a], n ? "" : "clean");
            if (crash) printf(" crash=%lu", crash);
            if (asan) printf(" use-after-release=%lu", asan);
            for (int b = 0; b < NV; b++) if (cnt[b]) printf(" %s=%lu", vname[b], cnt[b]);
            if (n) printf(" (first at point %lu)", first);
            printf("\n");
        }
    }
    printf("     %lu replays\n", runs);
    CHECK(bad == 0);
}

/* ---- SL-016: direct power-off, no POWER_OFF notification ---- */
static unsigned direct_power_off(int unused, long unused2) {
    static const uint8_t px[3] = { 0, 0, 0 };
    SlFrame f = { (void *)px, 1, 1, 3, SL_PIXEL_FMT_RGB888 };
    unsigned long presents, begins;
    unsigned bad = 0;
    (void)unused; (void)unused2;
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    sl_cx_notify(&W.cx, SL_CX_EV_TOGGLE);
    (void)sl_cx_iterate(&W.cx);
    if (!W.cx.rt.running || !owner_sl()) return 64;          /* setup failed */
    if (sl_cx_power_off(&W.cx) != 0) bad |= 1;
    if (owner_sl()) bad |= 2;                                 /* Canon's screen at once */
    presents = W.ad.present_calls; begins = W.emu.display_begin_calls;
    if (W.cx.pf.display_present_rect(W.cx.pf.ctx, &f, 0, 0, 1, 1) != SL_ERR_BUSY ||
        W.ad.present_calls != presents || W.emu.display_begin_calls != begins) bad |= 4;
    if (sl_cx_power_off(&W.cx) != -1) bad |= 8;               /* re-entry is a no-op */
    sl_cx_notify(&W.cx, SL_CX_EV_TOGGLE);
    if (owner_sl() || sl_cx_filter_key(&W.cx, SL_INPUT_SET) != 0) bad |= 16;
    if (sl_cx_iterate(&W.cx) != -1 || W.ad.grants_live || W.inits != W.releases) bad |= 32;
    return bad;
}

/* ---- SL-018: SL's give-back after its own fault never overrides a newer Canon grant ----
 * Two Canon events, which single-preemption replay cannot combine: Canon closes SL in the
 * middle of a frame (SL's next row is refused, the step fails), then reopens SL just before
 * SL gives the display back for that fault. Canon's reopen must stand. */
static int yield_phase;
static void close_then_reopen(int point) {
    if (yield_phase == 0 && point == SL_CX_SEAM_ROW) { yield_phase = 1; canon_act(A_TOGGLE); }
    else if (yield_phase == 1 && point == SL_CX_SEAM_YIELD) { yield_phase = 2; canon_act(A_TOGGLE); }
}

static unsigned yield_after_regrant(int unused, long unused2) {
    unsigned bad = 0;
    (void)unused; (void)unused2;
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    canon_act(A_TOGGLE);
    (void)sl_cx_iterate(&W.cx);                              /* session and first frame */
    (void)sl_cx_filter_key(&W.cx, SL_INPUT_DOWN);            /* the next step redraws */
    yield_phase = 0;
    W.seam_hook = close_then_reopen;
    (void)sl_cx_iterate(&W.cx);
    W.seam_hook = NULL;
    if (yield_phase != 2 || W.cx.faults != 1) return 64;     /* the scenario did not happen */
    if (!owner_sl() || !W.want_sl) bad |= V_DECISION;        /* Canon's reopen was overwritten */
    (void)sl_cx_iterate(&W.cx);                              /* SL draws again */
    if (!owner_sl() || W.cx.rt.frames < 2) bad |= V_DECISION;
    return bad;
}

/* ---- SL-018: the key ring ---- */
static int ring_ok(const SlInputEvent *want, int n) {
    for (int i = 0; i < n; i++) {
        SlInputEvent e = SL_INPUT_NONE;
        if (W.cx.pf.poll_input_event(W.cx.pf.ctx, &e, NULL) != SL_OK || e != want[i]) return 0;
    }
    { SlInputEvent e = SL_INPUT_UP; (void)W.cx.pf.poll_input_event(W.cx.pf.ctx, &e, NULL); return e == SL_INPUT_NONE; }
}

static void ring_open(unsigned start) {
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    sl_cx_notify(&W.cx, SL_CX_EV_TOGGLE);
    W.cx.keyq_head = W.cx.keyq_tail = start;               /* SL's task has not polled yet */
}

static void push_canon_key(int point) {                     /* Canon preempts the consumer */
    if (point == SL_CX_SEAM_POLL) { W.seam_hook = NULL; (void)sl_cx_filter_key(&W.cx, SL_INPUT_MENU); }
}

static void test_key_ring(void) {
    static const SlInputEvent seq[] = { SL_INPUT_UP, SL_INPUT_DOWN, SL_INPUT_SET, SL_INPUT_MENU,
                                        SL_INPUT_LEFT, SL_INPUT_RIGHT };
    SlInputEvent want[SL_CX_KEYQ + 6];
    int n = 0;

    /* Across the unsigned wrap. */
    ring_open(UINT_MAX - 3u);
    for (int i = 0; i < 10; i++) { (void)sl_cx_filter_key(&W.cx, seq[i % 6]); want[n++] = seq[i % 6]; }
    CHECK(W.cx.keyq_head == 6u && ring_ok(want, n) && W.cx.keyq_tail == 6u && W.cx.dropped == 0);

    /* Overflow: the ring keeps the oldest SL_CX_KEYQ keys; Canon is never blocked. */
    ring_open(UINT_MAX - 7u);
    n = 0;
    for (int i = 0; i < SL_CX_KEYQ + 5; i++) {
        if (sl_cx_filter_key(&W.cx, seq[i % 6]) != 1) fails++;
        if (i < SL_CX_KEYQ) want[n++] = seq[i % 6];
    }
    CHECK(W.cx.consumed == SL_CX_KEYQ + 5 && W.cx.dropped == 5 && ring_ok(want, n));

#ifdef SL_CX_TEST_SEAMS
    /* A full ring, and Canon posts a key while SL is between reading the head and the slot:
     * the slot SL is about to read is still occupied, so the new key is dropped, not written
     * over it. */
    ring_open(UINT_MAX - 1u);
    n = 0;
    for (int i = 0; i < SL_CX_KEYQ; i++) { (void)sl_cx_filter_key(&W.cx, seq[i % 6]); want[n++] = seq[i % 6]; }
    W.seam_hook = push_canon_key;
    CHECK(ring_ok(want, n) && W.cx.dropped == 1 && W.seam_hook == NULL);
#endif
}

/* ---- SL-018: every field shared across tasks is volatile (the inventory, enforced) ---- */
#define VOL(f) __builtin_types_compatible_p(__typeof__(&((sl_cx_t *)0)->f), \
                                            __typeof__((volatile __typeof__(((sl_cx_t *)0)->f) *)0))
static void test_volatile_inventory(void) {
#ifndef SL_CX_REPRO_LEGACY
    CHECK(VOL(state) && VOL(shooting) && VOL(power_off) && VOL(rt_busy) && VOL(revoke_epoch));
    CHECK(VOL(keyq_head) && VOL(keyq_tail) && VOL(keyq[0]));
    CHECK(VOL(consumed) && VOL(passed) && VOL(dropped) && VOL(deferred_releases));
    CHECK(__builtin_types_compatible_p(__typeof__(&((sl_gui_display_t *)0)->owner), volatile int *));
#else
    printf("     (4b97028 build: inventory not checked)\n");
#endif
}

int main(void) {
    int r;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("real policy + real 30D adapter over emulated services; Canon events injected at every "
           "preemption point; host-only, not camera evidence\n");
#if defined(__SANITIZE_ADDRESS__)
    printf("     AddressSanitizer on: released arenas are poisoned\n");
#endif
#ifdef SL_CX_TEST_SEAMS
    printf("     policy seams on (%d kinds)\n", (int)SL_CX_SEAM_COUNT);
#endif
    test_volatile_inventory();
    test_key_ring();
    r = in_child(direct_power_off, 0, 0);
    printf("     direct power-off: %s (code %d)\n", r ? "violations" : "clean", r);
    CHECK(r == 0);
#ifdef SL_CX_TEST_SEAMS
    r = in_child(yield_after_regrant, 0, 0);
    printf("     fault give-back after a Canon re-grant: %s (code %d)\n", r ? "violations" : "clean", r);
    CHECK(r == 0);
#endif
    explore();
    printf("%s: %d failing checks\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
