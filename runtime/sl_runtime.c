/* sl_runtime.c -- see sl_runtime.h. GPLv2. Part of Silver Lantern.
 *
 * No C library I/O or allocation here (test.sh checks the object's undefined symbols):
 * memory, display, input and storage paths all come from the platform adapter.
 */
#include "sl_runtime.h"

#include <string.h>

#include "color.h"
#include "film_jpeg.h"
#include "profile_io.h"

enum { HELD_GUI = 1u, HELD_DISPLAY = 2u, HELD_INPUT = 4u };

/* Profile files, in the order of the GUI's Emulsion > Profile options (gui/sl_gui_model.c).
 * test_runtime.c checks each file's name against its option label. */
static const char *const profile_files[] = {
    "provia100f.film", "velvia50.film", "portra160.film", "portra400.film", "ektar100.film",
    "gold200.film", "superia400.film", "ultramax400.film", "cinestill800t.film",
    "hp5plus.film", "trix400.film", "delta3200.film", "tmax3200.film",
};
#define PROFILE_COUNT ((int)(sizeof profile_files / sizeof profile_files[0]))

const char *sl_rt_profile_file(int index)
{
    return index >= 0 && index < PROFILE_COUNT ? profile_files[index] : NULL;
}

static char *put(char *p, char *end, const char *s)
{
    while (s && *s && p < end)
        *p++ = *s++;
    *p = 0;
    return p;
}

static void say(sl_runtime_t *rt, const char *a, const char *b)
{
    char msg[SL_GUI_STATUS_LEN];

    put(put(msg, msg + sizeof msg - 1, a), msg + sizeof msg - 1, b);
    rt->pf->log(rt->pf->ctx, msg);
    if (rt->gui) {
        memcpy(rt->gui->status, msg, sizeof msg);
        rt->redraw = 1;
    }
}

static int path_for(const sl_runtime_t *rt, uint32_t need, const char *name, char *out)
{
    if ((rt->pf->caps & need) != need)
        return SL_ERR_UNSUPPORTED;
    return rt->pf->storage_path(rt->pf->ctx, name, out, SL_RT_PATH_MAX);
}

/* ---- configuration <-> GUI ---- */

static int nr_index(fx_t nr, int count)
{
    return (int)(((int64_t)nr * (count - 1) + FX_HALF) >> FX_SHIFT);
}

static void config_to_gui(sl_runtime_t *rt)
{
    sl_gui_item_t *p = sl_gui_find_item_mut(rt->gui, "emulsion", "profile");
    sl_gui_item_t *nr = sl_gui_find_item_mut(rt->gui, "low_light", "nr_strength");
    int i = (int)rt->config.profile_index;

    if (p && p->option_count > 0)
        p->value_index = i < 0 ? 0 : i >= p->option_count ? p->option_count - 1 : i;
    if (nr && nr->option_count > 1)
        nr->value_index = nr_index(rt->config.nr_strength, nr->option_count);
}

static void gui_to_config(sl_runtime_t *rt)
{
    const sl_gui_item_t *p = sl_gui_find_item(rt->gui, "emulsion", "profile");
    const sl_gui_item_t *nr = sl_gui_find_item(rt->gui, "low_light", "nr_strength");

    if (p && p->value_index != rt->config.profile_index) {
        sl_config_select_profile(&rt->config, p->value_index, NULL, p->option_count);
        rt->config_dirty = 1;
    }
    /* Compared as option indices: NR is stored in Q16 and the GUI has 4 steps. */
    if (nr && nr->option_count > 1 &&
        nr->value_index != nr_index(rt->config.nr_strength, nr->option_count)) {
        rt->config.nr_strength = (fx_t)(((int64_t)nr->value_index << FX_SHIFT) / (nr->option_count - 1));
        rt->config_dirty = 1;
    }
}

static void load_config(sl_runtime_t *rt)
{
    char path[SL_RT_PATH_MAX];
    int rc = path_for(rt, SL_CAP_FILE_READ, SL_RT_CONFIG_NAME, path);

    sl_config_defaults(&rt->config);
    if (rc != SL_OK) {
        say(rt, "Storage unavailable: defaults", "");
        return;
    }
    rc = sl_config_load_file(&rt->config, path, NULL, NULL);   /* defaults on any failure */
    say(rt, rc == SL_CFG_OK ? "Settings loaded" :
            rc == SL_CFG_ERR_NOT_FOUND ? "No saved settings: defaults" :
            "Settings unreadable: defaults", "");
}

/* shortcut: saved only at shutdown, so a power loss mid-session loses changes; save on
 * leaving a settings screen once camera storage exists (S03/S05). */
static int save_config(sl_runtime_t *rt)
{
    char path[SL_RT_PATH_MAX];
    int rc = path_for(rt, SL_CAP_FILE_WRITE, SL_RT_CONFIG_NAME, path);

    if (rc != SL_OK) {
        say(rt, "Settings not saved: storage unavailable", "");
        return rc;
    }
    if (sl_config_save_file(&rt->config, path, NULL) != SL_CFG_OK) {
        say(rt, "Settings not saved: write failed", "");
        return SL_ERR_IO;
    }
    rt->config_dirty = 0;
    return SL_OK;
}

/* ---- photography jobs ---- */

static int job_profile(const sl_runtime_t *rt, sl_profile_t *p)
{
    char path[SL_RT_PATH_MAX];
    const char *file = sl_rt_profile_file((int)rt->config.profile_index);
    int rc;

    if (rt->config.use_custom_recipe) {
        *p = rt->config.custom_recipe;
        return SL_OK;
    }
    rc = path_for(rt, SL_CAP_FILE_READ, file ? file : profile_files[0], path);
    if (rc != SL_OK)
        return rc;
    return sl_profile_load_file(p, path) == 0 ? SL_OK : SL_ERR_NOT_FOUND;
}

static void run_job(sl_runtime_t *rt)
{
    const sl_rt_job_t *j = &rt->jobs[rt->job_head];
    char raw[SL_RT_PATH_MAX], jpeg[SL_RT_PATH_MAX];
    sl_profile_t profile;
    sl_film_t film;
    int rc;

    rt->job_head = (rt->job_head + 1) % SL_RT_MAX_JOBS;
    rt->job_count--;
    rc = path_for(rt, SL_CAP_FILE_READ, j->raw, raw);
    if (rc == SL_OK)
        rc = path_for(rt, SL_CAP_FILE_WRITE, j->jpeg, jpeg);
    if (rc == SL_OK)
        rc = job_profile(rt, &profile);
    if (rc == SL_OK) {
        /* Streaming develop: row buffers only, never a full RGB frame; temp file + rename. */
        sl_film_compile(&film, &profile);
        rc = sl_raw_develop_film_to_jpeg(raw, jpeg, SL_RT_JPEG_QUALITY, &film) == 0 ? SL_OK : SL_ERR_IO;
    }
    rt->last_job_id = j->id;
    rt->last_job_status = rc;
    say(rt, rc == SL_OK ? "Developed: " : "Develop failed: ", j->jpeg);
}

int sl_rt_submit_develop(sl_runtime_t *rt, const char *raw_name, const char *jpeg_name)
{
    sl_rt_job_t *j;

    if (!rt || rt->state != SL_RT_RUNNING || !raw_name || !jpeg_name || !raw_name[0] ||
        !jpeg_name[0] || strlen(raw_name) >= SL_RT_NAME_MAX || strlen(jpeg_name) >= SL_RT_NAME_MAX)
        return SL_ERR_INVALID_ARG;
    if ((rt->pf->caps & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE)) != (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE)) {
        say(rt, "Develop unavailable: no storage", "");
        return SL_ERR_UNSUPPORTED;
    }
    if (rt->job_count == SL_RT_MAX_JOBS)
        return SL_ERR_BUSY;
    j = &rt->jobs[(rt->job_head + rt->job_count) % SL_RT_MAX_JOBS];
    memcpy(j->raw, raw_name, strlen(raw_name) + 1);
    memcpy(j->jpeg, jpeg_name, strlen(jpeg_name) + 1);
    j->id = ++rt->next_job_id;
    rt->job_count++;
    return j->id;
}

/* ---- lifecycle ---- */

static int render(sl_runtime_t *rt)
{
    rt->redraw = 0;
    sl_gui_render(rt->gui, &rt->display);
    return rt->pf->display_present(rt->pf->ctx);
}

/* Release in reverse order of acquisition; only what is held, so it is safe after any
 * partial init and idempotent. */
static void release_all(sl_runtime_t *rt)
{
    const sl_platform_adapter_t *pf = rt->pf;

    if (rt->held & HELD_INPUT)
        pf->input_close(pf->ctx);
    if (rt->held & HELD_DISPLAY)
        pf->display_close(pf->ctx);
    if (rt->held & HELD_GUI)
        pf->release(pf->ctx, rt->gui);
    rt->gui = NULL;
    rt->held = 0;
    rt->job_count = 0;
    rt->state = SL_RT_STOPPED;
}

int sl_rt_init(sl_runtime_t *rt, const sl_platform_adapter_t *pf)
{
    int rc;

    if (!rt)
        return SL_ERR_INVALID_ARG;
    memset(rt, 0, sizeof *rt);
    if (!pf || !pf->alloc || !pf->release || !pf->display_open || !pf->display_present ||
        !pf->display_close || !pf->input_open || !pf->input_poll || !pf->input_close ||
        !pf->storage_path || !pf->log)
        return SL_ERR_INVALID_ARG;
    rt->pf = pf;
    if (pf->contract_major != SL_CONTRACT_MAJOR || pf->contract_minor < SL_CONTRACT_MINOR) {
        say(rt, "Init failed: unsupported platform contract", "");
        return SL_ERR_UNSUPPORTED;
    }
    if ((pf->caps & (SL_CAP_DISPLAY | SL_CAP_INPUT)) != (SL_CAP_DISPLAY | SL_CAP_INPUT)) {
        say(rt, "Init failed: display or input unavailable", "");
        return SL_ERR_UNSUPPORTED;
    }

    rt->gui = (sl_gui_app_t *)pf->alloc(pf->ctx, sizeof *rt->gui);
    if (!rt->gui) {
        rc = SL_ERR_NOMEM;
        goto fail;
    }
    rt->held |= HELD_GUI;
    sl_gui_init(rt->gui);

    rc = pf->display_open(pf->ctx, &rt->display);
    if (rc != SL_OK)
        goto fail;
    rt->held |= HELD_DISPLAY;
    if (!rt->display.fill_rect || !rt->display.blit_span) {
        rc = SL_ERR_INVALID_ARG;
        goto fail;
    }

    rc = pf->input_open(pf->ctx);
    if (rc != SL_OK)
        goto fail;
    rt->held |= HELD_INPUT;

    sl_color_init();
    load_config(rt);
    config_to_gui(rt);
    rc = render(rt);
    if (rc != SL_OK)
        goto fail;
    rt->state = SL_RT_RUNNING;
    return SL_OK;

fail:
    release_all(rt);
    say(rt, "Init failed", "");
    return rc;
}

static int gui_event(InputEvent ev)
{
    switch (ev) {
    case INPUT_UP:   return SL_GUI_UP;
    case INPUT_DOWN: return SL_GUI_DOWN;
    case INPUT_SET:  return SL_GUI_SET;
    case INPUT_MENU: return SL_GUI_BACK;
    default:         return -1;   /* unmapped control: no navigation (contract v0.2 §9.4) */
    }
}

int sl_rt_step(sl_runtime_t *rt)
{
    int i, ev;

    if (!rt || rt->state != SL_RT_RUNNING)
        return SL_ERR_INVALID_ARG;
    for (i = 0; i < SL_RT_EVENTS_STEP; i++) {
        InputEvent in = rt->pf->input_poll(rt->pf->ctx);
        if (in == INPUT_NONE)
            break;
        ev = gui_event(in);
        if (ev < 0)
            continue;
        sl_gui_handle_event(rt->gui, (sl_gui_event_t)ev);
        gui_to_config(rt);
        rt->redraw = 1;
    }
    if (rt->job_count)
        run_job(rt);
    return rt->redraw ? render(rt) : SL_OK;
}

int sl_rt_shutdown(sl_runtime_t *rt)
{
    int rc = SL_OK;

    if (!rt || !rt->held)
        return SL_OK;
    if (rt->job_count)
        say(rt, "Shutdown: queued jobs dropped", "");
    rt->job_count = 0;
    if (rt->config_dirty)
        rc = save_config(rt);
    release_all(rt);
    return rc;
}
