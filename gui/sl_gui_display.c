/* sl_gui_display.c - the single display-ownership authority. See sl_gui_display.h.
 * Portable C: no allocation, no I/O. GPLv2. Part of Silver Lantern.
 */
#include "sl_gui_display.h"

void sl_gui_display_init(sl_gui_display_t *d) {
    if (!d) return;
    d->owner = SL_GUI_OWNER_STOCK;
    d->changes = 0;
}

sl_gui_owner_t sl_gui_display_owner(const sl_gui_display_t *d) {
    if (!d) return SL_GUI_OWNER_NONE;
    return (sl_gui_owner_t)d->owner;
}

unsigned sl_gui_display_changes(const sl_gui_display_t *d) {
    return d ? d->changes : 0;
}

int sl_gui_display_grant(sl_gui_display_t *d, sl_gui_owner_t owner) {
    if (!d || (owner != SL_GUI_OWNER_STOCK && owner != SL_GUI_OWNER_SL)) return 0;
    if (d->owner == (int)owner) return 0;
    d->owner = (int)owner;
    d->changes++;
    return 1;
}
