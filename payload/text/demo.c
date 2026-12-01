/* demo.c -- Silver Lantern's text client: every line is composed at run time. GPLv2.
 *
 *   line 0  SILVER LANTERN            (our own string, not Canon's dialog text)
 *   line 1  ID 80000234 V 1.0.7       (ModelID and version read from RAM at draw time)
 *   line 2  N01 000,000 230x0C8       (draw count + the redraw area Canon passed us)
 */
#include "sl_text.h"

#define FIR_HDR ((const volatile unsigned char *)0x00800000)  /* FIR loads whole at 0x800000 */

static unsigned draws;

void sl_text_render(int x, int y, int w, int h)
{
    char s[SL_TEXT_COLS + 1], *p;
    int i;

    sl_text_line(0, "SILVER LANTERN");

    p = sl_str(s, "ID ");
    p = sl_hex(p, *(const volatile unsigned *)FIR_HDR, 8);
    p = sl_str(p, " V ");
    for (i = 0; i < 7 && FIR_HDR[0x10 + i]; i++)
        *p++ = FIR_HDR[0x10 + i];
    *p = 0;
    sl_text_line(1, s);

    p = sl_str(s, "N");
    p = sl_hex(p, ++draws, 2);
    p = sl_str(p, " ");
    p = sl_hex(p, x, 3);
    p = sl_str(p, ",");
    p = sl_hex(p, y, 3);
    p = sl_str(p, " ");
    p = sl_hex(p, w, 3);
    p = sl_str(p, "x");
    sl_hex(p, h, 3);
    sl_text_line(2, s);
}
