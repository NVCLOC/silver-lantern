/* sl_input.c -- MPU key messages -> SL button events (see sl_input.h). GPLv2.
 * Addresses are flasher RAM addresses, fw 1.0.6 [RE: docs/SL_INPUT.md]. */
#include "sl_input.h"
#include "sl_menu.h"

typedef int  (*win_fn)(int win);
typedef int  (*void_fn)(void);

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

void sl_msg(const int *msg)
{
    sl_input_raw = (msg[1] & 0xFF) << 8 | (msg[2] & 0xFF);
    sl_input_msgs++;
    sl_input_key(msg[1], msg[2]);
    canon_show(DLG_WIN);   /* task context: the GUI semaphores may be taken here, not in the ISR */
    canon_flush();
}

/* Message-task case 7 entry. fp is the frame of 0x806210, whose message pointer is at fp-0x10.
 * sl_msg preserves fp/sp (AAPCS); Canon's case 7 reloads everything it uses from the frame.
 * ARM-only glue: the host test (test_menu.sh) builds this file for x86 without it. */
#ifdef __arm__
__asm__(
    "  .text\n  .align 2\n  .global sl_msg7\n  .type sl_msg7, %function\n"
    "sl_msg7:\n"
    "  ldr r0, [fp, #-0x10]\n"
    "  bl  sl_msg\n"
    "  ldr pc, 1f\n"
    "1: .word 0x00806420\n"   /* Canon's case 7: relay to CtrlSrv, then the loop at 0x806544 */
    "  .size sl_msg7, . - sl_msg7\n");
#endif
