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
    SL_30D_KEY_JUMP,      /* JUMP: SL's open/close key; the caller asks sl_cx_jump() */
    SL_30D_KEY_UNKNOWN    /* outside the evidenced map: pass, claim nothing */
} sl_30d_key_kind_t;

typedef struct {
    sl_30d_key_kind_t kind;
    SlInputEvent event;   /* SL_30D_KEY_NAV only */
    int count;            /* NAV only: 1 for a button, 1..255 detents for a dial */
} sl_30d_key_t;

/* JUMP's MPU class.  Canon's chain [RE][EMU]: MainCtrl 0xFF822E84 -> 0xFF822FCC (MPU 0x72
 * notification) -> GUI key map 0xFF81B9C4 -> event 0x08 (one per message, parameter
 * ignored) -> GUI command 0x810 -> playback opens its jump dialog (StartPlJumpNApp,
 * 0xFF854920).  No other class yields event 0x08 and no other event yields 0x810. */
#define SL_30D_KEY_CLASS_JUMP 0xA2

/* Classify one normal-operation MPU key message.  JUMP (0xA2) is SL_30D_KEY_JUMP with
 * count 1 for every message, whatever the parameter, exactly as Canon counts it.  A class
 * whose control Canon handles outside the GUI key map (0xA5, 0xAB, 0xAC, 0xAE, 0xAF, 0xB6,
 * 0xB7) is HARDWARE; a class with no evidenced GUI action (0xAD, 0xB1..0xB4, 0xB9..0xBF)
 * is UNKNOWN.  Both are passed to Canon by the caller. */
sl_30d_key_t sl_30d_classify_key(int code, int param);

#endif /* SL_INPUT_30D_H */
