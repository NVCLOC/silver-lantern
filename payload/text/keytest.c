/* keytest.c -- Silver Lantern key log: shows what sl_input decodes, for the hardware test. GPLv2.
 *
 *   line 0  KEYS M03 RAW A9FF         MPU key messages seen, last raw message (code, param)
 *   line 1  U01 D00 S00 B00           decoded UP / DOWN / SET / BACK events, counted
 *   line 2  LAST UP N05 F0B40         last decoded event, draw count (shows the redraw ran),
 *                                     message task stack never used since creation (hex bytes,
 *                                     at most 0FF4: the name takes the bottom 12 of 0x1000)
 */
#include "sl_text.h"
#include "sl_menu.h"
#include "sl_input.h"

static const char *const names[] = { "UP", "DOWN", "SET", "BACK" };
static unsigned counts[4], draws;
static int last = -1;

/* The message task 0x806210 has a 0x1000-byte stack that taskInit fills with 0xEE (0x8E0220).
 * Its Canon task object is *0x1BE0, the VxWorks TCB is *(obj + 0x5C), and the TCB holds
 * pStackBase (= the TCB) at +0x78 and pStackLimit at +0x7C [RE: docs/SL_INPUT.md section 9].
 * taskInit then copies the task name to the bottom of the stack (taskStackAllot, 0x8E0498):
 * pName at TCB+0x34 = base - 0x1000, and the limit rises by strlen + 1 rounded to 4 (12 B for
 * Canon's "tNONAME_TA"; Canon names are at most 10 chars) [EMU: Canon's CreateTask].
 * Returns the bytes above the limit still holding 0xEE (the high-water mark, read-only scan),
 * or -1 if any pointer fails validation (flasher RAM is below 0x200000). */
#define RAM_OK(a) ((a) % 4 == 0 && (a) >= 0x1000 && (a) < 0x200000)
#define RD(a)     (*(volatile unsigned *)(a))

static int msg_stack_free(void)
{
    unsigned obj = RD(0x1BE0), tcb, lim, name;
    const volatile unsigned char *p;

    if (!RAM_OK(obj))
        return -1;
    tcb = RD(obj + 0x5C);
    if (!RAM_OK(tcb) || RD(tcb + 0x78) != tcb)
        return -1;
    lim = RD(tcb + 0x7C);
    name = RD(tcb + 0x34);
    if (name != tcb - 0x1000 || lim <= name || lim > name + 12 || !RAM_OK(lim))
        return -1;
    for (p = (const volatile unsigned char *)lim; p < (const volatile unsigned char *)tcb && *p == 0xEE; p++)
        ;
    return p - (const volatile unsigned char *)lim;
}

void sl_input_event(int btn)
{
    if (btn >= 0 && btn < 4) {
        counts[btn]++;
        last = btn;
    }
}

void sl_text_render(int x, int y, int w, int h)
{
    char s[SL_TEXT_COLS + 1], *p;
    int i;

    (void)x; (void)y; (void)w; (void)h;
    p = sl_str(s, "KEYS M");
    p = sl_hex(p, sl_input_msgs, 2);
    p = sl_str(p, " RAW ");
    sl_hex(p, sl_input_raw, 4);
    sl_text_line(0, s);

    p = s;
    for (i = 0; i < 4; i++) {
        p = sl_str(p, i ? " " : "");
        *p++ = "UDSB"[i];
        p = sl_hex(p, counts[i], 2);
    }
    sl_text_line(1, s);

    p = sl_str(s, "LAST ");
    p = sl_str(p, last < 0 ? "-" : names[last]);
    p = sl_str(p, " N");
    p = sl_hex(p, ++draws, 2);
    i = msg_stack_free();
    p = sl_str(p, " F");
    if (i < 0)
        sl_str(p, "----");
    else
        sl_hex(p, i, 4);
    sl_text_line(2, s);
}
