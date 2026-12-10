/* sl_menu.h -- minimal Silver Lantern menu: three entries, button-driven, drawn with sl_text.
 *
 * Portable C with no Canon calls of its own: it needs only sl_text_line() and sl_str()
 * (sl_text.h). Button events come from the caller: simulated in tests, key events later.
 * Not linked into the hardware-verified text blob (build.sh). GPLv2. Part of Silver Lantern.
 */
#ifndef SL_MENU_H
#define SL_MENU_H

#define SL_MENU_ENTRIES 3   /* one entry per text line slot (SL_TEXT_LINES) */

enum { SL_BTN_UP, SL_BTN_DOWN, SL_BTN_SET, SL_BTN_BACK };

/* UP/DOWN move the cursor and wrap around; SET selects the entry under the cursor; BACK
 * clears the selection. Any other value is ignored. On the 30D, UP/DOWN come from the Quick
 * Control Dial and SET from SET; BACK is only available when a client maps a key to it
 * (sl_input.h leaves it unmapped by default). */
void sl_menu_button(int btn);

/* The entry last selected with SET, or -1 before the first SET. */
int sl_menu_selected(void);

/* Draw the entries on lines 0..2 with sl_text_line(); call it from sl_text_render().
 * Each line is "<c><s> NAME": c is '>' under the cursor, s is '*' on the selected entry. */
void sl_menu_draw(void);

#endif
