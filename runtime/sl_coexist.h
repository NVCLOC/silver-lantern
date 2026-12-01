/* sl_coexist.h -- Silver Lantern as a guest of Canon's shooting application.
 *
 * The policy of docs/COEXISTENCE_ARCHITECTURE.md as portable code over the runtime
 * (sl_runtime.h). Canon keeps the camera; SL borrows the LCD and the rear controls only while
 * the user is in SL's menu, and gives both back the moment Canon needs them.
 *
 *   WAIT_CANON --CANON_READY--> BACKGROUND --TOGGLE--> FOREGROUND (SL session open, SL draws)
 *        FOREGROUND --TOGGLE / Canon key / CANON_GUI--> BACKGROUND (session closed when idle)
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
 * binds the GUI coexistence model's authority instead. The per-row gate reads that
 * authority, so a Canon-side revocation (dialog, shutter, stock menu) stops SL within one
 * row even when the notification arrives while sl_rt_step is drawing. Before each step,
 * and after a step error, the policy reconciles: FOREGROUND with the display no longer
 * owned by SL becomes BACKGROUND and the session closes.
 *
 * Entry points, each for one Canon context:
 *   sl_cx_notify / sl_cx_filter_key   Canon task context (MainCtrl's key dispatch, or the
 *                                     adapter's notification hook). O(1): no platform call, no
 *                                     lock, no wait. Never from an interrupt (R-16).
 *   sl_cx_power_off                   Canon task context, from the MPU 0x5C handler (MainCtrl,
 *                                     priority 21). Bounded platform calls; no wait. This is
 *                                     the only path that can clean up before power is cut, so
 *                                     it must run before the handler returns (K8/K9).
 *   sl_cx_iterate                     SL's own task, at SL_CX_TASK_PRIO. One bounded step, then
 *                                     the caller sleeps for the returned time.
 * Single-core preemptive scheduling is assumed (DIGIC II): the two sides share only word-sized
 * fields, a single-producer/single-consumer key ring and a revocation epoch that Canon bumps
 * on every event. Canon's tasks always outrank SL, so SL can be preempted between rows but
 * not inside a Canon handler.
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
    SL_CX_EV_TOGGLE,        /* the user's SL gesture: open or close SL's menu */
    SL_CX_EV_CANON_GUI,     /* Canon is about to draw (dialog, playback, card door, ...) */
    SL_CX_EV_SHOOT_BEGIN,   /* Canon's capture task started a shot (K10; not a key event) */
    SL_CX_EV_SHOOT_END,     /* last image recorded; Canon idle (WAIT_CANON if not yet ready) */
    SL_CX_EV_POWER_OFF      /* Canon is powering off (informational; use sl_cx_power_off) */
} sl_cx_event_t;

typedef struct {
    sl_platform_t pf;                /* the adapter's platform with input/display/storage gated */
    const sl_platform_t *base;
    sl_runtime_t rt;
    sl_gui_display_t own_display;    /* used when no external authority is bound */
    sl_gui_display_t *display;       /* own_display, or the GUI model's authority */
    volatile sl_cx_state_t state;
    volatile int shooting, power_off;
    volatile int canon_ready;        /* latched CANON_READY: start-up observed complete */
    volatile int in_step;            /* 1 while SL's task is inside sl_cx_iterate (SL-015) */
    volatile unsigned revoke_epoch;  /* bumped by every Canon-side event (K8/K10 ordering) */
    volatile unsigned keyq_head;     /* written by filter_key only */
    unsigned keyq_tail;              /* written by iterate only */
    SlInputEvent keyq[SL_CX_KEYQ];
    sl_status_t last;                /* last runtime error, SL_OK if none */
    unsigned long consumed, passed, dropped, refused_presents, storage_refused, sessions, faults;
} sl_cx_t;

/* Prepare; touches no platform service (Canon may not be up yet). The policy gets its
 * own display authority, initialized to STOCK. */
void sl_cx_init(sl_cx_t *cx, const sl_platform_t *pf);

/* Prepare and share `display` with the GUI coexistence model (or any single owner).
 * `display` must already be initialized and outlive `cx`; NULL is the same as
 * sl_cx_init. The policy only writes it on Canon-side events and reconciles to it
 * before each step, so it is the one place display ownership is stored. */
void sl_cx_init_with_display(sl_cx_t *cx, const sl_platform_t *pf,
                             sl_gui_display_t *display);

/* The authority this policy reads and writes; NULL before init / for NULL. */
sl_gui_display_t *sl_cx_display(sl_cx_t *cx);

/* Canon-side notification (task context, O(1)). */
void sl_cx_notify(sl_cx_t *cx, sl_cx_event_t ev);

/* Synchronous power-off, called from Canon's MPU 0x5C handler before it saves settings and
 * powers the camera off (MainCtrl, priority 21; K8/K9). Bounded platform calls, no wait:
 * with concurrent storage withheld this closes no file and writes no card. Before it returns
 * the display belongs to Canon and SL is STOPPED, so no gated entry reaches Canon again.
 * The session arena is released here when SL's task is outside a step; when the handler
 * preempted a step (in_step), freeing it would pull memory from under the suspended step, so
 * SL's task releases it on its next sl_cx_iterate, which then returns -1 (SL-015).
 * Returns 0 when it stopped SL, -1 when SL was already stopped. sl_cx_notify(POWER_OFF)
 * alone is not enough: MainCtrl outranks SL, so a deferred cleanup may never run before the
 * power cut. */
int sl_cx_power_off(sl_cx_t *cx);

/* MainCtrl's key dispatch asks before Canon handles a key (task context, O(1)).
 * Returns 1 when SL takes the key (Canon must not see it), 0 to pass it to Canon.
 * Shutter keys always pass and give the screen back; capture itself is a SHOOT_BEGIN
 * notification from Canon's capture path, never inferred from a key. */
int sl_cx_filter_key(sl_cx_t *cx, SlInputEvent ev);

/* One bounded step of SL's task. Returns the milliseconds to sleep before the next call
 * (always >= SL_CX_FG_PERIOD_MS), or -1 once STOPPED. */
int sl_cx_iterate(sl_cx_t *cx);

#endif /* SL_COEXIST_H */
