/* sl_text.c -- glue between Canon's 1.0.6 flasher GUI and Silver Lantern text. GPLv2.
 *
 * sl_draw() replaces the error dialog's draw callback (0x8019F0). It makes exactly the calls
 * Canon's callback makes (box fill, font lookup, text draw x3 at the same positions) but with
 * text supplied by sl_text_render(). Addresses are flasher RAM addresses [RE: docs/SL_TEXT.md].
 */
#include "sl_text.h"

typedef void (*box_fn)(int win, int x, int y, int w, int h, int user);
typedef int  (*font_fn)(int id);
typedef int  (*text_fn)(int win, int ctx, int x, int y, const char *s, int font, int a, int b);

#define canon_box  ((box_fn)0x0088BD24)   /* fill the box background                  */
#define canon_font ((font_fn)0x00874DE0)  /* font handle; Canon passes id 0xC here     */
#define canon_text ((text_fn)0x0088BDB0)  /* returns 0xD unless called while drawing   */
#define DLG_WIN    (*(volatile int *)0x1C20)  /* dialog window, set at 0x801C3C        */
#define DLG_CTX    (*(volatile int *)0x1C24)  /* second text arg, as Canon reads it    */

static int org_x, org_y, font;

void sl_text_line(int line, const char *s)
{
    char buf[SL_TEXT_COLS + 1];
    int n;

    if (line < 0 || line >= SL_TEXT_LINES || !s)
        return;
    for (n = 0; n < SL_TEXT_COLS && s[n]; n++)
        buf[n] = (s[n] >= 0x20 && s[n] <= 0x7E) ? s[n] : '?';
    buf[n] = 0;
    canon_text(DLG_WIN, DLG_CTX, org_x + 0x14, org_y + 0x14 + 0x32 * line, buf, font, 0, 0);
}

char *sl_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = 0;
    return p;
}

char *sl_hex(char *p, unsigned v, int digits)
{
    while (digits-- > 0)
        *p++ = "0123456789ABCDEF"[(v >> (4 * digits)) & 0xF];
    *p = 0;
    return p;
}

/* Entry point: first in the image (link.ld), called by Canon's GUI at 0x88C424 as
 * cb(win, win->user, x, y, w, h). Canon ignores the return value. */
__attribute__((section(".text.sl_entry")))
void sl_draw(int win, int user, int x, int y, int w, int h)
{
    canon_box(win, x, y, w, h, user);
    font = canon_font(0xC);
    org_x = x;
    org_y = y;
    sl_text_render(x, y, w, h);
}
