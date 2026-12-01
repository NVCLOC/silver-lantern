/* test_menu.c -- host test of sl_menu.c: navigation and selection with simulated buttons.
 * Run through test_menu.sh, which also runs the negative controls. GPLv2. Part of Silver Lantern.
 *
 * sl_text_line() is replaced by a recorder (on the camera it calls Canon's GUI); sl_str() is a
 * copy of sl_text.c's. Everything else is the real sl_menu.c, so this is [HOST] evidence only.
 */
#include <stdio.h>
#include <string.h>
#include "sl_text.h"
#include "sl_menu.h"

static char lines[SL_TEXT_LINES][64];
static int fails;

void sl_text_line(int line, const char *s)
{
    if (line >= 0 && line < SL_TEXT_LINES)
        snprintf(lines[line], sizeof lines[line], "%s", s);
}

char *sl_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = 0;
    return p;
}

static void expect(const char *step, const char *l0, const char *l1, const char *l2, int sel)
{
    const char *want[SL_TEXT_LINES] = { l0, l1, l2 };
    int i, ok = sl_menu_selected() == sel;
    const char *c;

    memset(lines, 0, sizeof lines);
    sl_menu_draw();
    for (i = 0; i < SL_TEXT_LINES; i++) {
        ok &= strcmp(lines[i], want[i]) == 0 && strlen(lines[i]) <= SL_TEXT_COLS;
        for (c = lines[i]; *c; c++)   /* sl_text_line would show anything else as '?' */
            ok &= *c >= 0x20 && *c <= 0x7E;
    }
    printf("%s %-22s |%s|%s|%s| sel %d\n", ok ? "ok  " : "FAIL", step,
           lines[0], lines[1], lines[2], sl_menu_selected());
    fails += !ok;
}

int main(void)
{
    expect("start",              ">  FILM SIMULATION", "   MULTI EXPOSURE", "   ABOUT", -1);
    sl_menu_button(SL_BTN_DOWN);
    expect("DOWN",               "   FILM SIMULATION", ">  MULTI EXPOSURE", "   ABOUT", -1);
    sl_menu_button(SL_BTN_SET);
    expect("SET on entry 1",     "   FILM SIMULATION", ">* MULTI EXPOSURE", "   ABOUT", 1);
    sl_menu_button(SL_BTN_DOWN);
    expect("DOWN",               "   FILM SIMULATION", " * MULTI EXPOSURE", ">  ABOUT", 1);
    sl_menu_button(SL_BTN_DOWN);
    expect("DOWN wraps to top",  ">  FILM SIMULATION", " * MULTI EXPOSURE", "   ABOUT", 1);
    sl_menu_button(SL_BTN_UP);
    expect("UP wraps to bottom", "   FILM SIMULATION", " * MULTI EXPOSURE", ">  ABOUT", 1);
    sl_menu_button(42);
    sl_menu_button(-1);
    expect("unknown buttons",    "   FILM SIMULATION", " * MULTI EXPOSURE", ">  ABOUT", 1);
    sl_menu_button(SL_BTN_SET);
    expect("SET on entry 2",     "   FILM SIMULATION", "   MULTI EXPOSURE", ">* ABOUT", 2);
    sl_menu_button(SL_BTN_UP);
    sl_menu_button(SL_BTN_UP);
    expect("UP UP keeps selection", ">  FILM SIMULATION", "   MULTI EXPOSURE", " * ABOUT", 2);
    sl_menu_button(SL_BTN_SET);
    sl_menu_button(SL_BTN_SET);
    expect("SET twice on entry 0", ">* FILM SIMULATION", "   MULTI EXPOSURE", "   ABOUT", 0);

    printf(fails ? "%d step(s) FAILED\n" : "all menu steps passed\n", fails);
    return fails != 0;
}
