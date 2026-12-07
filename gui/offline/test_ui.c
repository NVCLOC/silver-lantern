#include "page.h"
#include "../sl_gui_catalog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t before[8], fb[UI_HEIGHT][UI_ROW_BYTES], after[8];
    unsigned rows, reject_at, attempts;
    uint32_t ticket;
    Ui *revoke;
} Surface;
static Ui ui;
static uint8_t scratch[UI_ROW_BYTES];
static Surface lcd, fresh;
static unsigned comparisons;

static bool write_row(void *ctx, uint32_t ticket, unsigned y, const uint8_t *row)
{
    Surface *s = ctx;
    assert(y < UI_HEIGHT && ticket == s->ticket && ticket == ui.ticket);
    ++s->attempts;
    if (s->rows == s->reject_at) {
        if (s->revoke) ui_window(s->revoke, 0);
        return false;
    }
    memcpy(s->fb[y], row, UI_ROW_BYTES);
    ++s->rows;
    return true;
}

static unsigned check_frame(void)
{
    lcd.rows = fresh.rows = 0;
    unsigned n = ui_draw(&ui, lcd.ticket, false, scratch, write_row, &lcd);
    assert(n == lcd.rows && n <= UI_HEIGHT);
    memset(fresh.fb, 0xfe, sizeof(fresh.fb));
    assert(ui_draw(&ui, lcd.ticket, true, scratch, write_row, &fresh) == UI_HEIGHT);
    assert(memcmp(lcd.fb, fresh.fb, sizeof(lcd.fb)) == 0);
    assert(ui_draw(&ui, lcd.ticket, false, scratch, write_row, &lcd) == 0);
    ++comparisons;
    return n;
}

static unsigned key(UiKey k)
{
    ui_key(&ui, lcd.ticket, k);
    return check_frame();
}

static void navigation(void)
{
    const unsigned counts[] = {6, 6, 5, 5, 6, 7};
    unsigned editable = 0, locked = 0;
    for (unsigned t = 0; t < 6; ++t) {
        assert(ui.screen == UI_HOME && ui.tile == t);
        key(UI_SET);
        assert(ui.screen == UI_PAGE && ui_entries(t) == counts[t]);
        key(UI_REAR_CCW);
        assert(ui.row == counts[t] - 1);
        key(UI_REAR_CW);
        for (unsigned row = 0; row + 1 < counts[t]; ++row) {
            assert(ui.row == row);
            UiEntry e = ui_entry(&ui, row);
            if (e.reason) assert(e.choices == 0);
            key(UI_SET);
            if (e.preview) {
                assert(ui.job == UI_WORKING);
                key(UI_SET);
                assert(ui.job == UI_IDLE);
            } else {
                assert(ui.screen == UI_DETAIL && e.what[0] && e.when[0]);
                uint8_t original = ui.values[t][row];
                unsigned rows = key(UI_REAR_CCW);
                if (e.choices) {
                    assert(rows > 0 && rows < UI_HEIGHT);
                    assert(ui.draft == (original + e.choices - 1) % e.choices);
                    assert(ui.values[t][row] == original);
                    key(UI_REAR_CW);
                    assert(ui.draft == original);
                    key(UI_REAR_CW);
                    ++editable;
                } else {
                    assert(!rows && ui.draft == original);
                    if (e.reason) {
                        assert(!strcmp(e.value, "Unavailable"));
                        ++locked;
                    }
                }
                key(UI_SET);
                assert(ui.values[t][row] == (e.choices ? (original + 1) % e.choices : original));
            }
            assert(ui.screen == UI_PAGE && ui.row == row);
            key(UI_REAR_CW);
        }
        assert(ui_entry(&ui, ui.row).back);
        key(UI_SET);
        key(UI_REAR_CW);
    }
    assert(editable == 13 && locked == 9);
    assert(ui.tile == 6);
    key(UI_SET);
    assert(ui.screen == UI_LIVE_VIEW && !key(UI_REAR_CW));
    key(UI_SET);
    key(UI_REAR_CW);
    assert(ui.tile == 0 && ui.screen == UI_HOME);
}

static void ownership(void)
{
    key(UI_SET);
    key(UI_SET);
    unsigned original = ui.values[0][0];
    key(UI_REAR_CCW);
    assert(ui.draft != original);
    lcd.rows = 0;
    lcd.reject_at = 12;
    lcd.revoke = &ui;
    assert(ui_draw(&ui, 1, true, scratch, write_row, &lcd) == 12);
    assert(!ui.ticket && ui.screen == UI_HOME && ui.values[0][0] == original);
    ui_window(&ui, 2);
    ui_key(&ui, 1, UI_SET);
    assert(ui.screen == UI_HOME && ui_draw(&ui, 1, true, scratch, write_row, &lcd) == 0);
    lcd.ticket = fresh.ticket = 2;
    lcd.revoke = NULL;
    lcd.rows = lcd.attempts = 0;
    assert(ui_draw(&ui, 2, false, scratch, write_row, &lcd) == 12);
    assert(lcd.attempts == 13);
    lcd.reject_at = UINT32_MAX;
    assert(check_frame() == UI_HEIGHT);
    lcd.reject_at = 12;
    lcd.rows = 0;
    assert(ui_draw(&ui, 2, true, scratch, write_row, &lcd) == 12);
    lcd.reject_at = UINT32_MAX;
    assert(check_frame() == UI_HEIGHT);
}

static void catalog(void)
{
    /* System / Version reports the catalog build string. */
    key(UI_REAR_CCW);
    key(UI_REAR_CCW);
    key(UI_SET);
    assert(ui.screen == UI_PAGE && ui.tile == 5 && ui.row == 0);
    assert(!strcmp(ui_entry(&ui, 0).value, INFO_VERSION[0]));
    key(UI_REAR_CCW);  /* Back to tiles */
    key(UI_SET);
    key(UI_REAR_CW);
    key(UI_REAR_CW);
    assert(ui.tile == 0 && ui.screen == UI_HOME);
}

static void processing(void)
{
    static const uint8_t reference[16] = {0,17,34,51,68,85,102,119,136,153,170,187,204,221,238,255};
    for (int i = 0; i < 4; ++i) key(UI_REAR_CW);
    key(UI_SET);
    for (int i = 0; i < 4; ++i) key(UI_REAR_CW);
    key(UI_SET);
    ui_step(&ui, 1, reference, 16);
    assert(!ui.completed);
    ui_step(&ui, 2, reference, 15);
    assert(ui.job == UI_ERROR && !ui.completed);
    check_frame();
    key(UI_SET);
    key(UI_SET);
    for (int i = 1; i <= 4; ++i) {
        ui_step(&ui, 2, reference, 16);
        assert(ui.completed == 4 * i && ui.job == (i == 4 ? UI_DONE : UI_WORKING));
        check_frame();
    }
    /* Navigation saved contrast +1. Midgray pivot and endpoint clipping. */
    assert(ui.strip[0] == 0 && ui.strip[7] == 117 && ui.strip[8] == 138 && ui.strip[15] == 255);
    key(UI_SET);
    key(UI_SET);
    ui_step(&ui, 2, reference, 16);
    ui_window(&ui, 0);
    ui_step(&ui, 2, reference, 16);
    assert(ui.job == UI_IDLE && !ui.completed);
}

int main(void)
{
    ui_init(&ui);
    assert(sizeof(ui) <= 80 && UI_ROW_BYTES == 160);
    assert(ui_draw(&ui, 0, true, scratch, write_row, &lcd) == 0);
    memset(&lcd, 0xa5, sizeof(lcd));
    lcd.revoke = NULL;
    lcd.reject_at = fresh.reject_at = UINT32_MAX;
    lcd.ticket = fresh.ticket = 1;
    ui_window(&ui, 1);
    assert(check_frame() == UI_HEIGHT);
    navigation();
    catalog();
    ownership();
    processing();
    for (size_t i = 0; i < sizeof(lcd.before); ++i)
        assert(lcd.before[i] == 0xa5 && lcd.after[i] == 0xa5);
    printf("%u incremental frames match independent full redraws; Ui %zu B, row %d B\n",
           comparisons, sizeof(ui), UI_ROW_BYTES);
    return 0;
}
