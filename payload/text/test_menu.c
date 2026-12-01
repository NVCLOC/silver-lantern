/* test_menu.c -- host test of sl_menu.c, and of sl_input.c's mapping of 30D key messages onto
 * it. Run through test_menu.sh, which also runs the negative controls. GPLv2. Part of Silver Lantern.
 *
 * sl_text_line() is replaced by a recorder (on the camera it calls Canon's GUI); sl_str() is a
 * copy of sl_text.c's. sl_menu.c and sl_input_key() are the real code; sl_msg() and sl_msg7
 * (Canon glue) are not called. test_menu.sh builds with -DSL_KEY_MENU=0xA0, a stand-in: the 30D's MENU code is
 * not known yet (docs/SL_INPUT.md). This is [HOST] evidence only.
 */
#include <stdio.h>
#include <string.h>
#include "sl_text.h"
#include "sl_menu.h"
#include "sl_input.h"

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

void sl_input_event(int btn)   /* the wiring a menu client uses */
{
    sl_menu_button(btn);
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

    sl_menu_button(SL_BTN_BACK);
    expect("BACK clears selection", ">  FILM SIMULATION", "   MULTI EXPOSURE", "   ABOUT", -1);
    sl_menu_button(SL_BTN_BACK);
    expect("BACK with no selection", ">  FILM SIMULATION", "   MULTI EXPOSURE", "   ABOUT", -1);

    /* 30D key messages (code, param) through sl_input_key, as the MPU dispatcher delivers them. */
    sl_input_key(SL_KEY_DIAL1, 0x01);
    expect("dial +1 -> DOWN",    "   FILM SIMULATION", ">  MULTI EXPOSURE", "   ABOUT", -1);
    sl_input_key(SL_KEY_DIAL2, 0x02);
    expect("dial +2 -> DOWN x2", ">  FILM SIMULATION", "   MULTI EXPOSURE", "   ABOUT", -1);
    sl_input_key(SL_KEY_DIAL1, 0xFF);
    expect("dial -1 -> UP",      "   FILM SIMULATION", "   MULTI EXPOSURE", ">  ABOUT", -1);
    sl_input_key(SL_KEY_DIAL2, 0xFE);
    expect("dial -2 -> UP x2",   ">  FILM SIMULATION", "   MULTI EXPOSURE", "   ABOUT", -1);
    sl_input_key(SL_KEY_DIAL1, 0x00);
    sl_input_key(SL_KEY_DIAL1, 0x180);   /* only the low byte counts: 0x80 = -128 */
    expect("dial 0, -128 (wraps)", "   FILM SIMULATION", ">  MULTI EXPOSURE", "   ABOUT", -1);
    sl_input_key(SL_KEY_SET, 0x00);
    expect("SET key -> SET",     "   FILM SIMULATION", ">* MULTI EXPOSURE", "   ABOUT", 1);
    sl_input_key(0xA5, 0x01);
    sl_input_key(0xB0, 0xFF);
    expect("other codes ignored", "   FILM SIMULATION", ">* MULTI EXPOSURE", "   ABOUT", 1);
    sl_input_key(SL_KEY_MENU, 0x01);
    expect("MENU key -> BACK",   "   FILM SIMULATION", ">  MULTI EXPOSURE", "   ABOUT", -1);

    printf(fails ? "%d step(s) FAILED\n" : "all menu steps passed\n", fails);
    return fails != 0;
}
