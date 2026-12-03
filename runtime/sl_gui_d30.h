/* sl_gui_d30.h -- normal-operation display adapter for the canonical Silver Lantern GUI.
 *
 * The portable GUI renders through sl_gui_backend_t callbacks (gui/sl_gui.h), so it needs no
 * framebuffer.  In normal operation the only valid draw context is Canon's `gui_redraw`
 * window callback (docs/handover/NATIVE_GUI_NORMAL.md S3): the context exists only inside
 * the callback, the guest owns a *window*, and GuiMainTask (priority 24) can take that window
 * back between two rows.
 *
 * This adapter is the callback side of that contract.  The camera-side integration calls
 * sl_gui_d30_present() from the window's draw callback while Silver Lantern owns the
 * display.  The adapter then:
 *
 *   O1  draws nothing unless the single display authority (gui/sl_gui_display.h) says SL
 *       owns the display; a stock owner means zero service calls and zero pixel writes.
 *   O2  draws nothing while Canon's capture path is active, and re-checks capture before
 *       every row: SCap (priority 19) outranks the GUI task once a shot starts.
 *   O3  enters the context through the service, validates the evidenced 320x240,
 *       stride-320, packed-4bpp geometry, and clips every rectangle to the callback's
 *       window -- every pixel outside it stays Canon's.
 *   O4  re-checks display_owned before each row and stops on loss; the partial frame is
 *       left to Canon's own redraw, as the stock callback repaints its window (O6 below).
 *   O5  always pairs display_end, on refusal, on a bad view and on loss, so the GUI lock is
 *       never left held.
 *   O6  writes no Canon global, window record or palette entry, and keeps no pointer or
 *       pixel after display_end.  It never restores Canon's pixels itself: close() returns
 *       the display and disables all further drawing, and Canon's next gui_redraw repaints
 *       its stock window from its own callback.
 *
 * Capture or ownership loss mid-frame returns the display to Canon through the same
 * authority before returning (photography first).  This is a defensive path for a delayed
 * policy notification, not a replacement for the coexistence policy's own transitions.
 *
 * What is deliberately NOT implemented, because the physical interface is not verified:
 *   - installing or replacing a Canon window callback, and creating or destroying a window;
 *   - calling Canon's draw primitives (box_fill/low_box_fill) from SL, or programming the
 *     palette (the 16 values are Canon runtime data, not firmware constants);
 *   - drawing outside the context the service hands over, or scaling the GUI into a window
 *     smaller than its 320x240 logical area (the overlap is drawn, nothing is invented);
 *   - any dependence on the updater/flasher dialog or payload/text path.  This is the
 *     normal-operation application context only.
 * A service table without the display triple, or an integration without a capture signal,
 * makes sl_gui_d30_init fail closed: without those the O1/O2 guarantees cannot be kept.
 *
 * Status: [SRC][HOST] only.  Tests run the real adapter, renderer, model and authority over
 * the SIMULATED 30D services (sl_30d_emu.c).  There is no camera execution claim (R-26).
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_GUI_D30_H
#define SL_GUI_D30_H

#include <stdint.h>

#include "sl_30d.h"          /* sl_30d_services_t, sl_30d_view_t, SL_30D_LCD_* */
#include "sl_gui.h"          /* sl_gui_app_t */
#include "sl_gui_display.h"  /* the single display-ownership authority */

#ifdef __cplusplus
extern "C" {
#endif

/* Result of one callback-side present.  All non-negative values are ordinary outcomes; no
 * path writes pixels unless the result is PRESENTED or LOST (a partial frame). */
typedef enum {
    SL_GUI_D30_PRESENTED = 0,   /* the canonical GUI frame was drawn inside the window */
    SL_GUI_D30_NOT_OWNER = 1,   /* stock owns the display, or this adapter is closed */
    SL_GUI_D30_CAPTURING = 2,   /* Canon is shooting: nothing was touched */
    SL_GUI_D30_LOST      = 3,   /* ownership or capture changed mid-frame: stopped */
    SL_GUI_D30_INVALID   = 4    /* bad arguments, no draw context, or an unverified view */
} sl_gui_d30_result_t;

/* Public so tests can read counters.  Fields are owned by sl_gui_d30.c. */
typedef struct {
    sl_30d_services_t svc;       /* copied at init; the display triple and log are used */
    int (*capture_active)(void *ctx);  /* required; ctx is svc.ctx */
    sl_gui_display_t *authority; /* the one owner; never re-initialized here */
    volatile int closed;         /* written by close(); read per row */

    /* counters */
    unsigned long frames;        /* presents that completed */
    unsigned long rows;          /* rows actually written or re-checked-and-written */
    unsigned long clipped_rects; /* rectangles limited to the window (or fully outside) */
    unsigned long refused_stock; /* presents refused because Canon owns the display */
    unsigned long refused_capture; /* presents refused before entering the context */
    unsigned long refused_closed;  /* presents refused after close() */
    unsigned long context_errors;  /* the service refused a draw context */
    unsigned long bad_views;       /* the service handed an unverified geometry */
    unsigned long lost_frames;     /* ownership or capture ended a frame */
    unsigned long closes;
} sl_gui_d30_t;

/* Prepare the adapter over the 30D service table, the capture signal and the display
 * authority.  `d` may be uninitialized.  Returns SL_ERR_INVALID_ARG for NULL arguments, a
 * missing display_begin/display_end/display_owned, a missing capture signal, or an authority
 * whose owner is NONE (uninitialized) -- every one of those is a fail-closed case.
 * Init makes no service call and does not touch the framebuffer or the owner. */
sl_status_t sl_gui_d30_init(sl_gui_d30_t *d, const sl_30d_services_t *svc,
                            int (*capture_active)(void *ctx),
                            sl_gui_display_t *authority);

/* Present the canonical GUI from inside Canon's window draw callback.
 * Returns SL_GUI_D30_PRESENTED on a complete frame.  Never draws when the result is
 * NOT_OWNER, CAPTURING or INVALID, and makes no service call for NOT_OWNER/CAPTURING.
 * A mid-frame stop returns LOST after releasing the context and returning the display to
 * Canon; the pixels drawn before the stop are the partial frame Canon will repaint. */
int sl_gui_d30_present(sl_gui_d30_t *d, const sl_gui_app_t *app);

/* Silver Lantern is closing.  Returns the display to stock through the authority, disables
 * every later present, and writes no pixel: Canon's next redraw of its stock window is the
 * evidenced restoration path.  `reason` is passed to the service log and may be NULL.
 * Idempotent; a later session needs a fresh sl_gui_d30_init. */
void sl_gui_d30_close(sl_gui_d30_t *d, const char *reason);

#ifdef __cplusplus
}
#endif

#endif /* SL_GUI_D30_H */
