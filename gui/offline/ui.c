#include "page.h"
#include "../sl_gui_catalog.h"
#include <string.h>

enum { FUSION = 1, DEVELOP = 4 };
static void damage(Ui *ui, unsigned first, unsigned end)
{
    if (ui->dirty_first > first) ui->dirty_first = (uint8_t)first;
    if (ui->dirty_end < end) ui->dirty_end = (uint8_t)end;
}

static void screen(Ui *ui, UiScreen next)
{
    ui->screen = next;
    damage(ui, 0, UI_HEIGHT);
}

void ui_init(Ui *ui)
{
    memset(ui, 0, sizeof(*ui));
    ui->dirty_first = UI_HEIGHT;
    for (unsigned tile = 0; tile < SL_GUI_MAX_TILES; ++tile)
        for (int i = 0; i < SCREEN_DEFS[tile].count; ++i)
            ui->values[tile][i] = SCREEN_DEFS[tile].defs[i].default_value;
}

void ui_window(Ui *ui, uint32_t ticket)
{
    if (ui->ticket == ticket) return;
    ui->ticket = ticket;
    ui->tile = ui->row = ui->draft = ui->completed = 0;
    ui->job = UI_IDLE;
    screen(ui, UI_HOME);
}

const char *ui_title(unsigned tile) { return SCREEN_DEFS[tile].title; }

unsigned ui_entries(unsigned tile)
{
    return SCREEN_DEFS[tile].count + (tile == DEVELOP ? 2u : 1u);
}

unsigned ui_first_visible(const Ui *ui)
{
    return ui->row < 5 ? 0 : ui->row - 4;
}

UiEntry ui_entry(const Ui *ui, unsigned row)
{
    UiEntry e = {0};
    unsigned tile = ui->tile;
    if (row == ui_entries(tile) - 1) {
        e.label = "Back to tiles";
        e.back = true;
        return e;
    }
    if (tile == DEVELOP && row == (unsigned)SCREEN_DEFS[tile].count) {
        e.label = ui->develops_files ? "Develop selected RAW" : "Test tone strip";
        e.value = "Run";
        e.preview = true;
        return e;
    }

    const sl_gui_item_def_t *d = &SCREEN_DEFS[tile].defs[row];
    e.label = d->label;
    e.what = d->help.what;
    e.when = d->help.when;
    unsigned index = ui->screen == UI_DETAIL && ui->row == row
                   ? ui->draft : ui->values[tile][row];
    if (d->kind == SL_GUI_ITEM_TOGGLE) {
        e.choices = 2;
        e.value = index ? "On" : "Off";
    } else if (d->kind == SL_GUI_ITEM_CHOICE) {
        while (d->options[e.choices]) ++e.choices;
        e.value = d->options[index];
    } else {
        e.value = d->options[0];
    }

    if (d->capability == SL_GUI_CAP_FUSION || !strcmp(d->key, "multi_frame"))
        e.reason = "No multi-frame capture source is connected.";
    else if (!strcmp(d->key, "metering") || !strcmp(d->key, "ev_comp"))
        e.reason = "Canon controls exposure and metering.";
    else if (!strcmp(d->key, "zebra"))
        e.reason = "Zebras require a live image source.";
    else if (!strcmp(d->key, "live_view_cap")) {
        e.reason = "The EOS 30D has no sensor Live View.";
        e.when = "Use the optical viewfinder to compose.";
    }
    if (e.reason) {
        e.value = "Unavailable";
        e.choices = 0;
    }
    if ((tile == FUSION && !strcmp(d->key, "status")) || !strcmp(d->key, "fusion_cap")) {
        e.value = "Unavailable";
        e.what = "Camera capture and frame merging are unavailable in this interface.";
    }
    if (!strcmp(d->key, "about")) e.value = "Silver Lantern";
    if (!strcmp(d->key, "version")) e.value = "R-78 offline UI";
    return e;
}

static unsigned turn(unsigned current, unsigned count, UiKey key)
{
    if (key == UI_REAR_CW) return current + 1 == count ? 0 : current + 1;
    return current ? current - 1 : count - 1;
}

void ui_key(Ui *ui, uint32_t ticket, UiKey key)
{
    if (!ticket || ticket != ui->ticket || (unsigned)key > UI_SET) return;
    switch (ui->screen) {
    case UI_HOME:
        if (key == UI_SET) {
            ui->row = 0;
            screen(ui, ui->tile == 6 ? UI_LIVE_VIEW : UI_PAGE);
        } else {
            unsigned old = ui->tile;
            ui->tile = (uint8_t)turn(old, 7, key);
            unsigned a = old / 2, b = ui->tile / 2;
            damage(ui, 32 + 58 * (a < b ? a : b),
                   a == 3 || b == 3 ? UI_HEIGHT : 88 + 58 * (a > b ? a : b));
        }
        break;
    case UI_PAGE:
        if (key != UI_SET) {
            unsigned start = ui_first_visible(ui), old = ui->row;
            ui->row = (uint8_t)turn(old, ui_entries(ui->tile), key);
            if (start != ui_first_visible(ui)) damage(ui, 47, 208);
            else {
                unsigned a = old - start, b = ui->row - start;
                damage(ui, 48 + 32 * (a < b ? a : b), 80 + 32 * (a > b ? a : b));
            }
            break;
        }
        {
            UiEntry e = ui_entry(ui, ui->row);
            if (e.back) screen(ui, UI_HOME);
            else if (e.preview) {
                ui->job = UI_WORKING;
                ui->completed = 0;
                screen(ui, UI_JOB);
            } else {
                ui->draft = ui->values[ui->tile][ui->row];
                screen(ui, UI_DETAIL);
            }
        }
        break;
    case UI_DETAIL: {
        UiEntry e = ui_entry(ui, ui->row);
        if (key == UI_SET) {
            if (e.choices) ui->values[ui->tile][ui->row] = ui->draft;
            screen(ui, UI_PAGE);
        } else if (e.choices) {
            ui->draft = (uint8_t)turn(ui->draft, e.choices, key);
            damage(ui, 61, 92);
        }
        break;
    }
    case UI_JOB:
        if (key == UI_SET) {
            ui->job = UI_IDLE;
            screen(ui, UI_PAGE);
        }
        break;
    case UI_LIVE_VIEW:
        if (key == UI_SET) screen(ui, UI_HOME);
        break;
    }
}

void ui_step(Ui *ui, uint32_t ticket, const uint8_t *reference, unsigned size)
{
    if (!ticket || ticket != ui->ticket || ui->job != UI_WORKING || ui->develops_files) return;
    if (!reference || size != UI_STEPS) {
        ui->job = UI_ERROR;
    } else {
        /* Develop / Contrast ranges from -2 to +2. Pivot around mid-gray
         * using integer arithmetic; the neutral index 2 is identity. */
        int gain = 2 + ui->values[DEVELOP][1];
        for (int n = 0; n < 4 && ui->completed < UI_STEPS; ++n) {
            unsigned i = ui->completed++;
            int v = 128 + ((int)reference[i] - 128) * gain / 4;
            ui->strip[i] = v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
        }
        if (ui->completed == UI_STEPS) ui->job = UI_DONE;
    }
    damage(ui, 42, UI_HEIGHT);
}

void ui_develop_status(Ui *ui, uint32_t ticket, UiJob job, unsigned completed)
{
    if (!ticket || ticket != ui->ticket || ui->job != UI_WORKING || !ui->develops_files) return;
    if (completed > UI_STEPS) completed = UI_STEPS;
    if (ui->job != job || ui->completed != completed) {
        ui->job = job;
        ui->completed = (uint8_t)completed;
        damage(ui, 42, UI_HEIGHT);
    }
}
