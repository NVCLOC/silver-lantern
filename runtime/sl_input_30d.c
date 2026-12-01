/* sl_input_30d.c -- EOS 30D normal-operation MPU key map.  See sl_input_30d.h.
 * Class -> physical-control evidence is in docs/NORMAL_INPUT_30D.md.  GPLv2. Part of
 * Silver Lantern.
 */
#include "sl_input_30d.h"

static sl_30d_key_t key(sl_30d_key_kind_t kind, SlInputEvent event, int count) {
    sl_30d_key_t k;
    k.kind = kind;
    k.event = event;
    k.count = count;
    return k;
}

sl_30d_key_t sl_30d_classify_key(int code, int param) {
    switch (code) {
    /* Named by Canon's own mode-request path (event -> command -> mode). */
    case 0xA0: return key(SL_30D_KEY_NAV, SL_INPUT_MENU, 1);   /* MENU  */
    case 0xA1: return key(SL_30D_KEY_CANON, SL_INPUT_NONE, 0); /* INFO  */
    case 0xA4: return key(SL_30D_KEY_CANON, SL_INPUT_NONE, 0); /* PLAY  */

    /* Routed by Canon's GUI key map, physical label not established. */
    case 0xA3:                                                  /* 10-position selector */
    case 0xA7: case 0xA8:                                       /* momentary buttons */
    case 0xB0: case 0xB5: case 0xB8:                            /* conditional buttons */
        return key(SL_30D_KEY_CANON, SL_INPUT_NONE, 0);

    /* Handled by MainCtrl before the GUI key map: status/MPU signals, not UI keys. */
    case 0xA2: case 0xA5: case 0xAB: case 0xAC:
    case 0xAE: case 0xAF: case 0xB6: case 0xB7:
        return key(SL_30D_KEY_HARDWARE, SL_INPUT_NONE, 0);

    /* The two rotary dials.  Canon maps both to previous/next; the rear Quick Control
     * Dial is 0xAA on hardware, the second dial is 0xA9 (the Main Dial by elimination). */
    case 0xA9:
    case 0xAA:
        if (param <= 0 || param > 0xFF) return key(SL_30D_KEY_NAV, SL_INPUT_NONE, 0);
        if (param <= 0x7F) return key(SL_30D_KEY_NAV, SL_INPUT_DOWN, param);
        return key(SL_30D_KEY_NAV, SL_INPUT_UP, 256 - param);

    /* SET, hardware-tested in the updater and mapped to event 2 in normal operation. */
    case 0xA6: return key(SL_30D_KEY_NAV, SL_INPUT_SET, 1);

    default:   /* 0xAD, 0xB1..0xB4, 0xB9..0xBF, and anything outside 0xA0..0xBF */
        return key(SL_30D_KEY_UNKNOWN, SL_INPUT_NONE, 0);
    }
}

/* ---- MENU+SET visibility chord ---- */

#define CHORD_MENU_BIT 0x1u
#define CHORD_SET_BIT  0x2u
#define CHORD_BOTH     (CHORD_MENU_BIT | CHORD_SET_BIT)

void sl_30d_chord_init(sl_30d_chord_t *c, sl_30d_key_state_t key_state) {
    if (!c) return;
    c->key_state = key_state == SL_30D_KEY_STATE_AVAILABLE
                       ? SL_30D_KEY_STATE_AVAILABLE
                       : SL_30D_KEY_STATE_UNAVAILABLE;   /* unknown source fails closed */
    c->held = 0;
    c->fired = 0;
}

int sl_30d_chord_enabled(const sl_30d_chord_t *c) {
    return c && c->key_state == SL_30D_KEY_STATE_AVAILABLE;
}

sl_30d_chord_event_t sl_30d_chord_update(sl_30d_chord_t *c, int code, int pressed) {
    unsigned bit;

    /* No evidenced source for MENU/SET held state: claim nothing. */
    if (!sl_30d_chord_enabled(c)) return SL_30D_CHORD_NONE;

    if (code == SL_30D_CHORD_MENU) bit = CHORD_MENU_BIT;
    else if (code == SL_30D_CHORD_SET) bit = CHORD_SET_BIT;
    else return SL_30D_CHORD_NONE;          /* dials/shutter/other classes are not chord keys */

    if (!pressed) {
        c->held &= ~bit;
        /* Arm the next toggle only when the overlap has actually ended, so a spurious
         * release cannot turn a held repeat into a second toggle. */
        if ((c->held & CHORD_BOTH) != CHORD_BOTH) c->fired = 0;
        return SL_30D_CHORD_NONE;
    }

    c->held |= bit;
    if (c->held == CHORD_BOTH && !c->fired) {
        c->fired = 1;
        return SL_30D_CHORD_TOGGLE;
    }
    return SL_30D_CHORD_NONE;
}
