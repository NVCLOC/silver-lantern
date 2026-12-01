/* sl_input.c -- MPU key messages -> SL button events (see sl_input.h). GPLv2.
 * Addresses are flasher RAM addresses, fw 1.0.6 [RE: docs/SL_INPUT.md]. */
#include "sl_input.h"
#include "sl_menu.h"

typedef void (*key_fn)(int code, int param, int zero);
typedef int  (*win_fn)(int win);
typedef int  (*void_fn)(void);

#define canon_key   ((key_fn)0x00805D7C)  /* Canon's key callback: posts message 7          */
#define canon_show  ((win_fn)0x0088BAB0)  /* mark the window visible and invalidate its rect */
#define canon_flush ((void_fn)0x0088F6D0) /* GUI update: redraws invalid windows            */
#define DLG_WIN     (*(volatile int *)0x1C20)

unsigned sl_input_raw, sl_input_msgs;     /* last message (code << 8 | param), message count */

void sl_input_key(int code, int param)
{
    int n;

    param &= 0xFF;   /* the dispatcher passes one byte */
    if (code == SL_KEY_DIAL1 || code == SL_KEY_DIAL2) {
        /* Canon's loop: param > 0x7F counts up to 0 (0x80B each), else down to 0 (0x80D each). */
        for (n = param > 0x7F ? 0x100 - param : param; n > 0; n--)
            sl_input_event(param > 0x7F ? SL_BTN_UP : SL_BTN_DOWN);
    } else if (code == SL_KEY_SET) {
        sl_input_event(SL_BTN_SET);   /* Canon posts 0x812 for every 0xA6 message, any param */
    } else if (code == SL_KEY_MENU) {
        sl_input_event(SL_BTN_BACK);
    }
}

void sl_key(int code, int param, int zero)
{
    canon_key(code, param, zero);   /* keep Canon's own message flow unchanged */
    sl_input_raw = (code & 0xFF) << 8 | (param & 0xFF);
    sl_input_msgs++;
    sl_input_key(code, param);
    canon_show(DLG_WIN);
    canon_flush();
}
