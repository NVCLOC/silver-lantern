/* sl_menu.c -- minimal Silver Lantern menu (see sl_menu.h). GPLv2. Part of Silver Lantern. */
#include "sl_text.h"
#include "sl_menu.h"

static const char *const entries[SL_MENU_ENTRIES] = {
    "FILM SIMULATION",
    "MULTI EXPOSURE",
    "ABOUT",
};

static int cursor, selected = -1;

void sl_menu_button(int btn)
{
    /* No '%': the blob links without libgcc, so a modulo helper would fail the build. */
    if (btn == SL_BTN_UP)
        cursor = cursor > 0 ? cursor - 1 : SL_MENU_ENTRIES - 1;
    else if (btn == SL_BTN_DOWN)
        cursor = cursor < SL_MENU_ENTRIES - 1 ? cursor + 1 : 0;
    else if (btn == SL_BTN_SET)
        selected = cursor;
    else if (btn == SL_BTN_BACK)
        selected = -1;
}

int sl_menu_selected(void)
{
    return selected;
}

void sl_menu_draw(void)
{
    char s[SL_TEXT_COLS + 1];
    int i;

    for (i = 0; i < SL_MENU_ENTRIES; i++) {
        s[0] = i == cursor ? '>' : ' ';
        s[1] = i == selected ? '*' : ' ';
        s[2] = ' ';
        sl_str(s + 3, entries[i]);
        sl_text_line(i, s);
    }
}
