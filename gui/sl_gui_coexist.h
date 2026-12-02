/* sl_gui_coexist.h - Emulated coexistence of stock Canon menus and Silver Lantern.
 *
 * Host-only model: the stock menu, shutter and display are stand-ins for Canon
 * firmware state. It demonstrates and tests the arbitration rules that an
 * on-camera adapter would have to obey. It is not camera evidence and does not
 * establish that concurrent coexistence is possible on the EOS 30D.
 *
 * Invariants:
 *   1. Exactly one UI owns the display; the owner is never NONE after init, and it
 *      lives in one sl_gui_display_t (sl_gui_display.h). The runtime policy can bind
 *      the same authority (runtime/sl_coexist.h), so there is no second copy to
 *      disagree with.
 *   2. Stock input, stock state and shooting state change only through stock
 *      handlers. Entering or leaving the Silver Lantern menu never edits them.
 *   3. Silver Lantern renders only while the authority says it owns the display.
 *   4. A refused transition leaves the previous owner and both states intact.
 *   5. Stock controls (MENU, shutter) and Canon-side revocation always win over a
 *      guest UI.
 *   6. Entry is not a stock menu item. The runtime policy decides it from the JUMP key
 *      (runtime/sl_coexist.h, sl_cx_jump); sl_gui_coexist_enter applies that decision to
 *      this model. The stock handler sees only the JUMPs the policy passes, and Canon's
 *      playback keeps JUMP (its image jump).
 *
 * Part of Silver Lantern.
 */
#ifndef SL_GUI_COEXIST_H
#define SL_GUI_COEXIST_H

#include "sl_gui.h"
#include "sl_gui_display.h"

#define SL_GUI_STOCK_ITEMS 8

/* ---- Shutter phase, owned by the stock firmware ---- */
typedef enum {
    SL_GUI_SHUTTER_IDLE = 0,
    SL_GUI_SHUTTER_EXPOSING = 1,
    SL_GUI_SHUTTER_WRITING = 2
} sl_gui_shutter_phase_t;

/* ---- Stock menu state (opaque Canon-side state) ---- */
typedef struct {
    int open;               /* stock menu currently shown */
    int cursor;             /* selected stock item */
    int item_count;
    unsigned input_count;   /* input events consumed by the stock handler */
    int last_input;         /* last event consumed by the stock handler */
} sl_gui_stock_menu_t;

/* ---- Emulated platform (Canon side) ---- */
typedef struct {
    sl_gui_stock_menu_t menu;
    sl_gui_shutter_phase_t shutter;
    int half_pressed;
    int mode;               /* 0 single, 1 continuous */
    int shots;              /* completed captures */
    int playback;           /* Canon's playback screen is up: JUMP is Canon's image jump */
    int jumps;              /* JUMP presses Canon's playback acted on */
} sl_gui_platform_t;

/* ---- Coexistence input events ----
 * The first four match the portable GUI model. MENU and shutter controls are
 * stock-only physical controls, not logical GUI navigation. JUMP is SL's open/close
 * key: it closes the guest; with stock owning the display it is Canon's JUMP. */
typedef enum {
    SL_GUI_COEX_UP = SL_GUI_UP,
    SL_GUI_COEX_DOWN = SL_GUI_DOWN,
    SL_GUI_COEX_SET = SL_GUI_SET,
    SL_GUI_COEX_BACK = SL_GUI_BACK,
    SL_GUI_COEX_MENU = 10,
    SL_GUI_COEX_SHUTTER_HALF = 11,
    SL_GUI_COEX_SHUTTER_FULL = 12,
    SL_GUI_COEX_JUMP = 13
} sl_gui_coex_event_t;

/* ---- Transition results ---- */
typedef enum {
    SL_GUI_COEX_OK = 0,
    SL_GUI_COEX_BUSY = -1,          /* shutter exposing or writing */
    SL_GUI_COEX_PLAYBACK = -2,      /* Canon's playback keeps JUMP */
    SL_GUI_COEX_ALREADY_ACTIVE = -3,
    SL_GUI_COEX_NOT_ACTIVE = -4
} sl_gui_coex_result_t;

/* ---- Coexistence state ---- */
typedef struct {
    sl_gui_display_t own_display;   /* used when no external authority is bound */
    sl_gui_display_t *authority;    /* own_display, or the runtime policy's authority */
    sl_gui_app_t app;
    int entries;        /* successful Silver Lantern entries */
    int forced_exits;   /* stock reclaims, Canon revocation, Silver Lantern faults */
    char status[SL_GUI_STATUS_LEN];
} sl_gui_coexist_t;

/* Initialize the emulated Canon platform. Call once before coexistence init. */
void sl_gui_platform_init(sl_gui_platform_t *platform);

/* Initialize coexistence. The stock side owns the display until Silver Lantern
 * is entered. Does not modify an already initialized platform. */
const char *sl_gui_coexist_init(sl_gui_coexist_t *co, sl_gui_platform_t *platform);

/* Same, but share one display authority with another owner (the runtime policy).
 * `authority` must already be initialized and outlive `co`; the model then neither
 * re-initializes nor replaces it. Pass NULL for the standalone behaviour above. */
const char *sl_gui_coexist_init_with_display(sl_gui_coexist_t *co,
                                             sl_gui_platform_t *platform,
                                             sl_gui_display_t *authority);

/* The authority this model reads and writes. NULL before init / for NULL. */
sl_gui_display_t *sl_gui_coexist_display(sl_gui_coexist_t *co);

/* Explicit transitions. Entry needs an idle shutter and Canon out of playback; the
 * stock menu may be open (it is covered, not changed).
 * Returns SL_GUI_COEX_OK or a negative result; a refused call changes nothing.
 * exit/fail return SL_GUI_COEX_NOT_ACTIVE when Silver Lantern is not active. */
int sl_gui_coexist_enter(sl_gui_coexist_t *co, sl_gui_platform_t *platform);
int sl_gui_coexist_exit(sl_gui_coexist_t *co, sl_gui_platform_t *platform,
                        const char *reason);
/* Platform adapter calls this when Silver Lantern fails while it owns the
 * display. Display ownership returns to stock; the next entry is allowed. */
int sl_gui_coexist_fail(sl_gui_coexist_t *co, sl_gui_platform_t *platform,
                        const char *reason);

/* Canon took the display without a stock control event (dialog, playback, card
 * door, shutter handled elsewhere). Returns the display to stock, counts a forced
 * exit only if the guest held it, resets guest navigation and records `reason`.
 * SL_GUI_COEX_OK when it held the display, SL_GUI_COEX_NOT_ACTIVE otherwise. */
int sl_gui_coexist_revoke(sl_gui_coexist_t *co, sl_gui_platform_t *platform,
                          const char *reason);

/* Route one event. Stock-owned: the stock handler consumes it (JUMP included).
 * Silver-Lantern-owned: navigation goes to the guest, BACK at Home and JUMP exit, and
 * stock controls reclaim the display first.
 * Returns the current status string. Unknown events change nothing. */
const char *sl_gui_coexist_event(sl_gui_coexist_t *co, sl_gui_platform_t *platform,
                                 sl_gui_coex_event_t ev);

/* Render only while Silver Lantern owns the display.
 * Returns 1 when rendered, 0 when the stock UI owns it (nothing is touched). */
int sl_gui_coexist_render(const sl_gui_coexist_t *co, const sl_gui_backend_t *backend);
int sl_gui_coexist_render_rgb(const sl_gui_coexist_t *co, uint8_t *rgb);

sl_gui_owner_t sl_gui_coexist_owner(const sl_gui_coexist_t *co);

#endif /* SL_GUI_COEXIST_H */
