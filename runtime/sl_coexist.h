/* sl_coexist.h -- Silver Lantern as a guest of Canon's shooting application.
 *
 * The policy of docs/COEXISTENCE_ARCHITECTURE.md as portable code over the runtime
 * (sl_runtime.h). Canon keeps the camera; SL borrows the LCD and the rear controls only while
 * the user is in SL's menu, and gives both back the moment Canon needs them.
 *
 *   WAIT_CANON --CANON_READY--> BACKGROUND --JUMP--> FOREGROUND (SL session open, SL draws)
 *        FOREGROUND --JUMP / Canon key / CANON_GUI--> BACKGROUND (session closed when idle)
 *        JUMP during Canon's playback stays Canon's (its image jump); see sl_cx_jump.
 *        any --SHOOT_BEGIN (from Canon's capture task)--> YIELD --SHOOT_END--> BACKGROUND
 *        any --POWER_OFF--> STOPPED, synchronously: sl_cx_power_off is called from Canon's
 *                         0x5C handler, which runs to completion before power is cut (K8).
 *
 * Readiness is latched: a shoot that starts and ends before CANON_READY leaves the policy in
 * WAIT_CANON, because "Canon is up" has not been observed. A later READY is still honoured.
 * A Canon event that arrives while sl_rt_init is running (arena grant, config read) can yield
 * the screen, start a capture or cut the power; the pass that resumes does not step the
 * runtime, and releases the session on its next pass (SL-015).
 *
 * Display ownership is the single sl_gui_display_t (gui/sl_gui_display.h), not a second
 * copy of state. sl_cx_init gives the policy its own authority; sl_cx_init_with_display
 * binds the GUI coexistence model's authority instead. FOREGROUND only counts while that
 * authority names SL (sl_cx_state): a Canon-side revocation (dialog, shutter, stock menu)
 * stops SL within one row even when it arrives while sl_rt_step is drawing, and the session
 * closes on SL's next iteration. The layer that writes the pixels re-checks the same
 * authority under its own draw lock (sl_30d_bind_display), so a revocation that lands
 * between the policy's row check and the base call is refused there (SL-017).
 *
 * Entry points, each for one Canon context:
 *   sl_cx_notify / sl_cx_filter_key / sl_cx_jump
 *                                     Canon task context (MainCtrl's key dispatch, or the
 *                                     adapter's notification hook). O(1): no platform call, no
 *                                     lock, no wait. Never from an interrupt (R-16).
 *   sl_cx_power_off                   Canon task context, from the MPU 0x5C handler (MainCtrl,
 *                                     priority 21). Bounded platform calls; no wait. This is
 *                                     the only path that can clean up before power is cut, so
 *                                     it must run before the handler returns (K8/K9).
 *   sl_cx_iterate                     SL's own task, at SL_CX_TASK_PRIO. One bounded step, then
 *                                     the caller sleeps for the returned time.
 *
 * Cross-task ownership (SL-015, SL-018). Single-core preemptive scheduling is assumed
 * (DIGIC II) and Canon's tasks outrank SL, so a Canon entry point runs to completion
 * relative to SL, while SL can be suspended at any instruction. That alone does not make a
 * read-decide-write by SL safe, so every field has one writer:
 *   Canon context  state (SL may only store STOPPED, after power_off), shooting, power_off,
 *                  revoke_epoch, keyq_head, keyq[], consumed, passed, dropped,
 *                  deferred_releases; the authority, to SL or STOCK.
 *   SL task        rt_busy, keyq_tail, last, faults, sessions, refused_presents,
 *                  storage_refused; the authority, to STOCK only, after its own fault.
 *   rt (runtime)   SL while rt_busy is set. sl_cx_power_off releases it only when rt_busy is
 *                  clear (SL is outside the runtime); otherwise the release is SL's, on its
 *                  way out of sl_cx_iterate. Exactly one side ever releases a session.
 * Cross-task fields are volatile, so their accesses keep program order; compiler barriers
 * order the plain runtime fields around the rt_busy hand-over.
 *
 * After power-off the gated platform refuses every service except arena_release: a runtime
 * that was suspended mid-step unwinds on refusals and never reaches Canon's display, input,
 * memory or log again.
 *
 * Shutter keys are not MPU key classes and do not reach MainCtrl's key dispatch (K10): capture
 * begins when Canon's SCap task consumes the capture event flag, and the integration must call
 * sl_cx_notify(SL_CX_EV_SHOOT_BEGIN/END) from that path. A shutter key, if a context ever
 * delivers one, only returns the screen to Canon; it never fabricates a capture.
 *
 * The 30D constants below are [RE] facts from 1.0.6 that tools/coexist_check.py re-derives
 * from Canon's image and compares with this file. Status: [SRC][HOST][EMU]; there is no camera
 * adapter and no loader for this context (route B is behind M4). GPLv2. Part of Silver Lantern.
 */
#ifndef SL_COEXIST_H
#define SL_COEXIST_H

#include "sl_runtime.h"
#include "sl_gui_display.h"

/* EOS 30D 1.0.6 task priorities (CreateTask, 1..32, lower runs first) [RE] K2. */
#define SL_CX_30D_PRIO_SCAP      19   /* SCap_Power / 1stCapture / 2ndCapture */
#define SL_CX_30D_PRIO_MAINCTRL  21   /* MainCtrl: every MPU key goes through it (K5, K6) */
#define SL_CX_30D_PRIO_SDEV      23   /* SDev_Develop */
#define SL_CX_30D_PRIO_GUI       24   /* GuiMainTask, tGraphics */
#define SL_CX_30D_PRIO_SREC      25   /* SRec_Cf: writes images to the card */
#define SL_CX_30D_PRIO_WDT       25   /* WDTResetCounterTask: kicks the watchdog (K4) */
#define SL_CX_30D_PRIO_POWERMGR  32
#define SL_CX_30D_MAINCTRL_QUEUE 100  /* MainMessQueue depth; a failed key post asserts (K5) */
#define SL_CX_30D_WDT_PERIOD_MS  1000 /* SleepTask(1000) between kicks (K4) */

/* SL's task: below every shooting, GUI and watchdog task, inside CreateTask's range (K3). */
#define SL_CX_TASK_PRIO          30
#define SL_CX_FG_PERIOD_MS       20   /* sleep between foreground steps */
#define SL_CX_IDLE_PERIOD_MS     100  /* sleep while SL is not on screen */
#define SL_CX_KEYQ               16   /* keys handed from MainCtrl to SL (power of two) */

typedef enum {
    SL_CX_WAIT_CANON = 0,   /* Canon still starting: SL touches nothing */
    SL_CX_BACKGROUND,       /* Canon owns LCD and keys; SL session closed or closing */
    SL_CX_FOREGROUND,       /* SL owns the LCD and the navigation keys */
    SL_CX_YIELD,            /* Canon is shooting: SL does nothing at all */
    SL_CX_STOPPED           /* power-off handled; the task exits */
} sl_cx_state_t;

typedef enum {
    SL_CX_EV_CANON_READY,   /* Canon's start-up finished (GUI and MainCtrl queues exist).
                             * Latched; the only event that can leave WAIT_CANON. */
    SL_CX_EV_CANON_GUI,     /* Canon is about to draw (dialog, playback, card door, ...) */
    SL_CX_EV_SHOOT_BEGIN,   /* Canon's capture task started a shot (K10; not a key event) */
    SL_CX_EV_SHOOT_END,     /* last image recorded; Canon idle (WAIT_CANON if not yet ready) */
    SL_CX_EV_POWER_OFF      /* Canon is powering off (informational; use sl_cx_power_off) */
} sl_cx_event_t;

typedef struct {
    sl_platform_t pf;                /* the adapter's platform with input/display/storage gated */
    const sl_platform_t *base;
    sl_runtime_t rt;                 /* SL's while rt_busy; see the ownership notes above */
    sl_gui_display_t own_display;    /* used when no external authority is bound */
    sl_gui_display_t *display;       /* own_display, or the GUI model's authority */
    volatile sl_cx_state_t state;    /* Canon's; read it through sl_cx_state */
    volatile int shooting, power_off;
    volatile int rt_busy;            /* SL is inside the runtime: Canon must not touch rt */
    volatile int canon_ready;        /* latched CANON_READY: start-up observed complete */
    volatile unsigned revoke_epoch;  /* bumped by every Canon-side event (K8/K10 ordering) */
    volatile unsigned keyq_head;     /* written by filter_key only */
    volatile unsigned keyq_tail;     /* written by iterate only */
    volatile SlInputEvent keyq[SL_CX_KEYQ];
    sl_status_t last;                /* last runtime error, SL_OK if none */
    unsigned long refused_presents, storage_refused, sessions, faults;     /* SL task */
    volatile unsigned long consumed, passed, dropped, deferred_releases;  /* Canon context */
} sl_cx_t;

/* Prepare; touches no platform service (Canon may not be up yet). The policy gets its
 * own display authority, initialized to STOCK. */
void sl_cx_init(sl_cx_t *cx, const sl_platform_t *pf);

/* Prepare and share `display` with the GUI coexistence model (or any single owner).
 * `display` must already be initialized and outlive `cx`; NULL is the same as
 * sl_cx_init. The policy only writes it on Canon-side events (and gives it back after its
 * own fault), so it is the one place display ownership is stored. */
void sl_cx_init_with_display(sl_cx_t *cx, const sl_platform_t *pf,
                             sl_gui_display_t *display);

/* The authority this policy reads and writes; NULL before init / for NULL. */
sl_gui_display_t *sl_cx_display(sl_cx_t *cx);

/* The effective state: FOREGROUND only while the authority names SL, else BACKGROUND.
 * STOPPED for NULL. Any context. */
sl_cx_state_t sl_cx_state(const sl_cx_t *cx);

/* Canon-side notification (task context, O(1)). */
void sl_cx_notify(sl_cx_t *cx, sl_cx_event_t ev);

/* Synchronous power-off, called from Canon's MPU 0x5C handler before it saves settings and
 * powers the camera off (MainCtrl, priority 21; K8/K9). Bounded platform calls, no wait:
 * with concurrent storage withheld this closes no file and writes no card. The display goes
 * back to Canon (the authority names STOCK) before it returns, with or without a POWER_OFF
 * notification. If SL is suspended inside the runtime the session is left for SL to release
 * on its way out of sl_cx_iterate (it can no longer reach any other service); otherwise it
 * is released here. Returns 0 when it stopped SL, -1 when SL was already stopped.
 * sl_cx_notify(POWER_OFF) alone is not enough: MainCtrl outranks SL, so a deferred cleanup
 * may never run before the power cut. */
int sl_cx_power_off(sl_cx_t *cx);

/* MainCtrl's key dispatch asks before Canon handles a key (task context, O(1)).
 * Returns 1 when SL takes the key (Canon must not see it), 0 to pass it to Canon.
 * Shutter keys always pass and give the screen back; capture itself is a SHOOT_BEGIN
 * notification from Canon's capture path, never inferred from a key. */
int sl_cx_filter_key(sl_cx_t *cx, SlInputEvent ev);

/* The JUMP key (class 0xA2, sl_input_30d.h), SL's one open/close gesture, from MainCtrl's
 * key dispatch (task context, O(1)). Returns 1 when SL takes the press (Canon must not see
 * it), 0 to pass it to Canon unchanged. SL takes it to close itself when it is on screen
 * (sl_cx_state FOREGROUND), or to open when Canon is up, not shooting, not powering off and
 * `canon_playback` is 0. While Canon is in playback (`canon_playback` nonzero) JUMP is
 * Canon's image jump and SL never takes it; the caller reports playback from Canon's state.
 * The decision reads the effective state, so after a silent revocation the next press opens
 * SL (R-58). No held state is needed: Canon itself acts once per 0xA2 message. */
int sl_cx_jump(sl_cx_t *cx, int canon_playback);

/* One bounded step of SL's task. Returns the milliseconds to sleep before the next call
 * (always >= SL_CX_FG_PERIOD_MS), or -1 once STOPPED (the session is then released). */
int sl_cx_iterate(sl_cx_t *cx);

/* Interleaving seams. Built with -DSL_CX_TEST_SEAMS (host tests only), the policy calls
 * sl_cx_test_seam(cx, point) at each window where a Canon task may preempt SL between a
 * read and the action that depends on it; the test runs a Canon event there. Production
 * builds compile the seams away. */
enum {
    SL_CX_SEAM_ENTERED,     /* rt_busy just set, before the power-off check */
    SL_CX_SEAM_DECIDED,     /* foreground decided, before opening/closing the session */
    SL_CX_SEAM_STEP,        /* session open, before sl_rt_step */
    SL_CX_SEAM_YIELD,       /* after SL's own fault, before it gives the LCD back */
    SL_CX_SEAM_LEFT,        /* rt_busy just cleared, before the deferred-release check */
    SL_CX_SEAM_ROW,         /* row permitted, before the base present call */
    SL_CX_SEAM_POLL,        /* key ring non-empty, before the slot is read */
    SL_CX_SEAM_COUNT
};
#ifdef SL_CX_TEST_SEAMS
void sl_cx_test_seam(sl_cx_t *cx, int point);
#endif

#endif /* SL_COEXIST_H */
