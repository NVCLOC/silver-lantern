/* sl_gui_display.h - the single display-ownership authority.
 *
 * Before this module the host GUI coexistence model kept its own owner field and the
 * runtime coexistence policy kept a second, correlated view (state/shooting). Two copies
 * of "who owns the LCD" can disagree, and a per-row display gate that reads the stale copy
 * writes into a Canon screen. This type is the one place the owner lives.
 *
 * Rules:
 *   - Exactly one owner, never NONE after sl_gui_display_init.
 *   - sl_gui_display_grant is the only writer; granting the current owner is a no-op and
 *     is not counted, so a duplicate write cannot masquerade as a transition.
 *   - `owner` is a word-sized volatile int, written and read on one core with priority
 *     preemption (the policy's assumption, docs/COEXISTENCE_ARCHITECTURE.md R2.6).
 *
 * Host and portable target code; no allocation, no I/O. Part of Silver Lantern.
 */
#ifndef SL_GUI_DISPLAY_H
#define SL_GUI_DISPLAY_H

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Display owner ---- */
typedef enum {
    SL_GUI_OWNER_NONE = 0,   /* nothing initialized / invalid */
    SL_GUI_OWNER_STOCK = 1,  /* Canon UI owns the LCD */
    SL_GUI_OWNER_SL = 2      /* Silver Lantern menu owns the LCD */
} sl_gui_owner_t;

typedef struct {
    volatile int owner;      /* sl_gui_owner_t */
    unsigned changes;        /* successful ownership changes since init */
} sl_gui_display_t;

/* Canon owns the display after init; changes = 0. NULL is ignored. */
void sl_gui_display_init(sl_gui_display_t *d);

/* Current owner; NONE for NULL or an uninitialized object. */
sl_gui_owner_t sl_gui_display_owner(const sl_gui_display_t *d);

/* Number of real transitions; a repeated grant does not increment it. */
unsigned sl_gui_display_changes(const sl_gui_display_t *d);

/* Move ownership to STOCK or SL. Returns 1 when the owner changed, 0 when it did not
 * (already the same owner, NONE requested, or NULL/uninitialized). */
int sl_gui_display_grant(sl_gui_display_t *d, sl_gui_owner_t owner);

#ifdef __cplusplus
}
#endif

#endif /* SL_GUI_DISPLAY_H */
