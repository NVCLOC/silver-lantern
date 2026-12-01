/* keytest.c -- Silver Lantern key log: shows what sl_input decodes, for the hardware test. GPLv2.
 *
 *   line 0  KEYS M03 RAW A9FF         MPU key messages seen, last raw message (code, param)
 *   line 1  U01 D00 S00 B00           decoded UP / DOWN / SET / BACK events, counted
 *   line 2  LAST UP N05               last decoded event, draw count (shows the redraw ran)
 */
#include "sl_text.h"
#include "sl_menu.h"
#include "sl_input.h"

static const char *const names[] = { "UP", "DOWN", "SET", "BACK" };
static unsigned counts[4], draws;
static int last = -1;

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
    sl_hex(p, ++draws, 2);
    sl_text_line(2, s);
}
