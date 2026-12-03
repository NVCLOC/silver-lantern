/* Internal read-only presentation of the shared menu catalog. */
#ifndef SL_OFFLINE_PAGE_H
#define SL_OFFLINE_PAGE_H
#include "ui.h"

typedef struct {
    const char *label, *value, *what, *when, *reason;
    unsigned choices;
    bool preview, back;
} UiEntry;

const char *ui_title(unsigned tile);
unsigned ui_entries(unsigned tile);
UiEntry ui_entry(const Ui *ui, unsigned row);
unsigned ui_first_visible(const Ui *ui);
#endif
