/* Connect confirmed recipes and selected originals to the headless runtime. GPLv2. */
#include "develop.h"
#include "page.h"
#include "../sl_gui_catalog.h"

#include <string.h>

static const sl_rt_setting_t *setting(unsigned tile, unsigned row)
{
    for (int i = 0; i < sl_rt_setting_count; ++i) {
        const sl_rt_setting_t *s = &sl_rt_settings[i];
        if (!strcmp(s->tile, SCREEN_DEFS[tile].id) &&
            !strcmp(s->key, SCREEN_DEFS[tile].defs[row].key)) return s;
    }
    return NULL;
}

static int32_t *field(sl_config_t *cfg, const sl_rt_setting_t *s)
{
    return (int32_t *)((char *)cfg + s->offset);
}

static int32_t value(const sl_rt_setting_t *s, int index)
{
    return s->lut ? s->lut[index] : index + s->bias;
}

static void load_recipe(Ui *ui, sl_config_t cfg)
{
    ui->values[0][0] = sl_rt_profile_file(cfg.profile_index) ? (uint8_t)cfg.profile_index : 0;
    for (unsigned tile = 0; tile < SL_GUI_MAX_TILES; ++tile) {
        for (int row = 0; row < SCREEN_DEFS[tile].count; ++row) {
            const sl_rt_setting_t *s = setting(tile, (unsigned)row);
            if (!s) continue;
            const sl_gui_item_def_t *item = &SCREEN_DEFS[tile].defs[row];
            int n = 2;  /* toggles */
            if (item->kind == SL_GUI_ITEM_CHOICE) {
                n = 0;
                while (item->options[n]) ++n;
            }
            if (s->lut && s->lut_n < n) n = s->lut_n;
            int32_t v = *field(&cfg, s);
            int best = 0;
            for (int i = 1; i < n; ++i) {
                int64_t d = (int64_t)v - value(s, i);
                int64_t b = (int64_t)v - value(s, best);
                if ((d < 0 ? -d : d) < (b < 0 ? -b : b)) best = i;
            }
            ui->values[tile][row] = (uint8_t)best;
        }
    }
}

sl_status_t ui_develop_bind(UiDevelop *d, Ui *ui, sl_runtime_t *rt,
                            const char *original, const char *output)
{
    if (!d || !ui || !rt || !rt->running || rt->gui || !original || !output ||
        !*original || !*output || !strcmp(original, output) ||
        strlen(original) >= sizeof(d->original) || strlen(output) >= sizeof(d->output))
        return SL_ERR_INVALID_ARG;
    memset(d, 0, sizeof(*d));
    d->ui = ui;
    d->runtime = rt;
    strcpy(d->original, original);
    strcpy(d->output, output);
    load_recipe(ui, rt->cfg);
    ui->develops_files = true;
    return SL_OK;
}

void ui_develop_key(UiDevelop *d, uint32_t ticket, UiKey key)
{
    Ui *ui = d->ui;
    if (!ticket || ticket != ui->ticket) return;
    bool confirm = key == UI_SET && ui->screen == UI_DETAIL && ui_entry(ui, ui->row).choices;
    unsigned t = ui->tile, r = ui->row;
    int prior = confirm ? ui->values[t][r] : 0;
    if (key == UI_SET && ui->screen == UI_JOB && d->job_id) d->cancel = true;
    ui_key(ui, ticket, key);
    if (!confirm || ui->values[t][r] == prior) return;

    sl_config_t recipe = d->runtime->cfg;
    int next = ui->values[t][r];
    const sl_rt_setting_t *s = setting(t, r);
    if (t == 0 && r == 0) {
        const char *name = SCREEN_DEFS[t].defs[r].options[next];
        size_t n = strlen(name);
        if (n >= sizeof(recipe.profile_name)) n = sizeof(recipe.profile_name) - 1;
        memcpy(recipe.profile_name, name, n);
        recipe.profile_name[n] = '\0';
        recipe.profile_index = next;
        recipe.use_custom_recipe = 0;
    } else if (s) {
        *field(&recipe, s) = value(s, next);
    } else {
        return;
    }
    if (sl_rt_set_headless_recipe(d->runtime, &recipe) != SL_OK)
        ui->values[t][r] = (uint8_t)prior;
}

void ui_develop_step(UiDevelop *d, uint32_t ticket)
{
    sl_runtime_t *rt = d->runtime;
    Ui *ui = d->ui;
    if (d->job_id && (d->cancel || d->ticket != ticket || ticket != ui->ticket)) {
        d->cancel = true;
        d->status = sl_rt_cancel_headless(rt);
        if (sl_rt_idle(rt)) {
            d->cancel = false;
            d->job_id = 0;
        }
        return;
    }
    if (!ticket || ticket != ui->ticket || ui->job != UI_WORKING) return;
    if (!d->job_id) {
        int id = sl_rt_submit_develop(rt, d->original, d->output);
        if (id < 0) {
            d->status = id;
            ui_develop_status(ui, ticket, UI_ERROR, 0);
            return;
        }
        d->ticket = ticket;
        d->job_id = id;
        d->status = SL_ERR_BUSY;
    }
    sl_rt_step(rt);
    if (sl_rt_idle(rt) && rt->last_job_id == d->job_id) {
        d->status = rt->last_job_status;
        d->job_id = 0;
        ui_develop_status(ui, ticket, d->status == SL_OK ? UI_DONE : UI_ERROR,
                          d->status == SL_OK ? UI_STEPS : 0);
    } else if (rt->job.h > 0) {
        unsigned done = (unsigned)rt->job.y * (UI_STEPS - 1) / (unsigned)rt->job.h;
        ui_develop_status(ui, ticket, UI_WORKING, done);
    }
}
