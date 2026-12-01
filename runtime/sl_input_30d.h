/* sl_input_30d.h -- EOS 30D normal-operation MPU key classification.
 *
 * Canon's normal firmware receives every MPU key as {class, param} (classes 0xA0..0xBF)
 * through the callback 0xFF81DA68, MainCtrl (0xFF823010 -> 0xFF822E84) and the GUI key
 * map 0xFF81B8A4.  This module encodes that map for the context a resident Silver Lantern
 * would run in: which classes SL may take as logical navigation, which belong to Canon,
 * and which are hardware/status classes that never reach the GUI map.
 *
 * Evidence and the class-by-class trace: docs/NORMAL_INPUT_30D.md.  The flasher/updater
 * decode stays in payload/text/sl_input.c; this module is the normal-operation map and is
 * NOT advertised by the updater adapter (MENU is silent there; R-17).
 *
 * Nothing here claims a camera run: the map is [RE] and [EMU], and its tests are [HOST].
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_INPUT_30D_H
#define SL_INPUT_30D_H

#include "sl_contract.h"

typedef enum {
    SL_30D_KEY_NAV = 0,   /* SL navigation: hand to the coexist filter */
    SL_30D_KEY_CANON,     /* recognised Canon UI key: pass, never consume */
    SL_30D_KEY_HARDWARE,  /* hardware/status class, not a GUI key: pass */
    SL_30D_KEY_UNKNOWN    /* outside the evidenced map: pass, claim nothing */
} sl_30d_key_kind_t;

typedef struct {
    sl_30d_key_kind_t kind;
    SlInputEvent event;   /* SL_30D_KEY_NAV only */
    int count;            /* NAV only: 1 for a button, 1..255 detents for a dial */
} sl_30d_key_t;

/* Classify one normal-operation MPU key message.  A class whose control Canon handles
 * outside the GUI key map (0xA2, 0xA5, 0xAB, 0xAC, 0xAE, 0xAF, 0xB6, 0xB7) is HARDWARE;
 * a class with no evidenced GUI action (0xAD, 0xB1..0xB4, 0xB9..0xBF) is UNKNOWN.  Both
 * are passed to Canon by the caller. */
sl_30d_key_t sl_30d_classify_key(int code, int param);

/* ---- MENU+SET visibility chord ---- */

#define SL_30D_CHORD_MENU 0xA0   /* MENU in normal operation: Canon's own map [RE]      */
#define SL_30D_CHORD_SET  0xA6   /* SET: Canon's map [RE], hardware-tested in updater   */

/* What the layer knows about a chord key being physically held.  The normal-operation key
 * path delivers a class per press and no distinct release class for MENU (0xA0) or SET
 * (0xA6): Canon's map gives each a single event, only 0xA7/0xA8 are evidenced press/release
 * pairs, and the updater key log did not record whether SET sends one or two messages per
 * press (docs/SL_INPUT.md H5).  A chord needs the held state, so the source is an explicit
 * capability rather than an assumption:
 *
 *   UNAVAILABLE  the evidenced default.  Chord recognition is off and reports nothing.
 *   AVAILABLE    the caller has a proven press/release source and reports transitions.
 *
 * Closing the gate changes no ordinary MENU, SET, dial or shutter behaviour. */
typedef enum {
    SL_30D_KEY_STATE_UNAVAILABLE = 0,
    SL_30D_KEY_STATE_AVAILABLE = 1
} sl_30d_key_state_t;

typedef enum {
    SL_30D_CHORD_NONE = 0,   /* no visibility change                                  */
    SL_30D_CHORD_TOGGLE = 1  /* one MENU+SET overlap: toggle SL visibility exactly once */
} sl_30d_chord_event_t;

typedef struct {
    sl_30d_key_state_t key_state;   /* gate, fixed by sl_30d_chord_init             */
    unsigned held;                  /* chord bits currently down                    */
    int fired;                      /* toggle already reported for this overlap     */
} sl_30d_chord_t;

/* Prepare a detector.  Pass UNAVAILABLE unless a press/release source for MENU and SET has
 * been established in this context; UNAVAILABLE is the evidenced 30D default.  An unknown
 * value also fails closed to UNAVAILABLE. */
void sl_30d_chord_init(sl_30d_chord_t *c, sl_30d_key_state_t key_state);

/* 1 when the detector may recognise the gesture, 0 when it is gated off (or NULL). */
int sl_30d_chord_enabled(const sl_30d_chord_t *c);

/* Report one MENU (SL_30D_CHORD_MENU) or SET (SL_30D_CHORD_SET) transition from the state
 * source: `pressed` nonzero = now down, 0 = now up.  Returns SL_30D_CHORD_TOGGLE exactly
 * once per overlap of the two keys, whichever went down first; auto-repeat presses while
 * both stay down do not repeat, and only a release that ends the overlap arms the next
 * toggle.  Any other class is ignored without touching state.  Gated off or NULL returns
 * SL_30D_CHORD_NONE.  Ordinary key events are not consumed or altered here: the caller
 * still routes the classified MENU/SET event as before. */
sl_30d_chord_event_t sl_30d_chord_update(sl_30d_chord_t *c, int code, int pressed);

#endif /* SL_INPUT_30D_H */
