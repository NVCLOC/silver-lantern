/* sl_gui_model.c - Deterministic GUI state model for Silver Lantern.
 *
 * Portable C port of simulator/model.py. No heap allocation.
 * Logical input events follow AGENTS.md hardware model.
 */
#include "sl_gui.h"

#include <stdio.h>
#include <string.h>

static void set_status(sl_gui_app_t *app, const char *msg) {
    if (!msg) msg = "";
    snprintf(app->status, sizeof(app->status), "%s", msg);
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

#include "sl_gui_catalog.h"

static int opt_count(const char *const *opts) {
    int n = 0;
    if (!opts) return 0;
    while (opts[n]) n++;
    return n;
}

static int opt_index(const char *const *opts, int count, int value_index) {
    (void)opts;
    if (count <= 0) return 0;
    if (value_index < 0) return 0;
    if (value_index >= count) return count - 1;
    return value_index;
}

/* ---- item helpers ---- */
int sl_gui_item_is_available(const sl_gui_app_t *app, const sl_gui_item_t *item) {
    if (!item) return 0;
    if (item->capability < 0) return 1;
    if (item->capability >= SL_GUI_CAP_COUNT) return 0;
    return app->capabilities[item->capability] ? 1 : 0;
}

const char *sl_gui_item_unavailable_reason(const sl_gui_app_t *app, const sl_gui_item_t *item) {
    if (!item) return "Unavailable";
    if (sl_gui_item_is_available(app, item)) return "";
    if (item->capability_note && item->capability_note[0]) return item->capability_note;
    if (item->help.unavailable && item->help.unavailable[0]) return item->help.unavailable;
    return "Capability unavailable";
}

char *sl_gui_item_display_value(const sl_gui_app_t *app, const sl_gui_item_t *item,
                                char *buf, size_t buf_size) {
    if (!buf || buf_size == 0) return buf;
    buf[0] = '\0';
    if (!item) return buf;
    if (!sl_gui_item_is_available(app, item)) {
        snprintf(buf, buf_size, "%s", "Unavailable");
        return buf;
    }
    switch (item->kind) {
    case SL_GUI_ITEM_TOGGLE:
        snprintf(buf, buf_size, "%s", item->value_index ? "On" : "Off");
        break;
    case SL_GUI_ITEM_ACTION:
        snprintf(buf, buf_size, "%s", "Run");
        break;
    case SL_GUI_ITEM_INFO:
        if (item->options && item->option_count > 0 && item->options[0])
            snprintf(buf, buf_size, "%s", item->options[0]);
        else
            snprintf(buf, buf_size, "%s", "");
        break;
    case SL_GUI_ITEM_CHOICE:
    default:
        if (item->options && item->option_count > 0) {
            int idx = opt_index(item->options, item->option_count, item->value_index);
            snprintf(buf, buf_size, "%s", item->options[idx] ? item->options[idx] : "");
        } else {
            snprintf(buf, buf_size, "%s", "");
        }
        break;
    }
    return buf;
}

/* ---- screen helpers ---- */
static void screen_clamp(sl_gui_tile_screen_t *sc) {
    int max_visible = SL_GUI_VISIBLE_SETTINGS;
    int max_scroll;
    if (!sc || sc->item_count <= 0) {
        if (sc) { sc->selected = 0; sc->scroll = 0; }
        return;
    }
    sc->selected = clamp_int(sc->selected, 0, sc->item_count - 1);
    if (sc->selected < sc->scroll) sc->scroll = sc->selected;
    if (sc->selected >= sc->scroll + max_visible) sc->scroll = sc->selected - max_visible + 1;
    max_scroll = sc->item_count - max_visible;
    if (max_scroll < 0) max_scroll = 0;
    sc->scroll = clamp_int(sc->scroll, 0, max_scroll);
}

static void init_item(sl_gui_item_t *it, const sl_gui_item_def_t *d) {
    memset(it, 0, sizeof(*it));
    it->key = d->key;
    it->label = d->label;
    it->kind = d->kind;
    it->value_index = d->default_value;
    it->options = d->options;
    it->option_count = opt_count(d->options);
    it->capability = d->capability;
    it->capability_note = d->capability_note ? d->capability_note : "";
    it->description = d->description;
    it->help = d->help;
    it->host_only = d->host_only;
}

/* ---- init ---- */
void sl_gui_init(sl_gui_app_t *app) {
    int s, i;
    memset(app, 0, sizeof(*app));
    app->tile_count = 6;
    app->tiles[0] = (sl_gui_tile_t){"emulsion", "Emulsion", "Film looks & grain"};
    app->tiles[1] = (sl_gui_tile_t){"fusion",   "Fusion",   "Multi-frame merge"};
    app->tiles[2] = (sl_gui_tile_t){"exposure", "Exposure", "Tone and metering"};
    app->tiles[3] = (sl_gui_tile_t){"low_light","Low Light","Noise and merge"};
    app->tiles[4] = (sl_gui_tile_t){"develop",  "Develop",  "Color and tone"};
    app->tiles[5] = (sl_gui_tile_t){"system",   "System",   "Status and info"};

    app->screen = SL_GUI_SCREEN_HOME;
    app->home_index = 0;
    app->home_focus = 0;
    app->active_tile = -1;
    app->detail_key = -1;
    app->live_view.supported = 0;
    app->live_view.reason = "Unavailable until genuine sensor Live View is supported";
    app->capabilities[SL_GUI_CAP_LIVE_VIEW] = 0;
    app->capabilities[SL_GUI_CAP_FUSION] = 0;
    set_status(app, "Ready");

    for (s = 0; s < 6; s++) {
        sl_gui_tile_screen_t *sc = &app->screens[s];
        memset(sc, 0, sizeof(*sc));
        sc->tile_id = SCREEN_DEFS[s].id;
        sc->title = SCREEN_DEFS[s].title;
        sc->item_count = SCREEN_DEFS[s].count;
        for (i = 0; i < sc->item_count; i++) init_item(&sc->items[i], &SCREEN_DEFS[s].defs[i]);
    }
}

void sl_gui_reset_navigation(sl_gui_app_t *app) {
    int s;
    if (!app) return;
    app->screen = SL_GUI_SCREEN_HOME;
    app->home_index = 0;
    app->home_focus = 0;
    app->active_tile = -1;
    app->detail_key = -1;
    for (s = 0; s < app->tile_count && s < SL_GUI_MAX_TILES; s++) {
        app->screens[s].selected = 0;
        app->screens[s].scroll = 0;
    }
    set_status(app, "Home");
}

/* ---- queries ---- */
sl_gui_screen_t sl_gui_get_screen(const sl_gui_app_t *app) { return app ? app->screen : SL_GUI_SCREEN_HOME; }

int sl_gui_is_live_view_focused(const sl_gui_app_t *app) {
    return app && app->screen == SL_GUI_SCREEN_HOME && app->home_focus == app->tile_count;
}

const sl_gui_tile_screen_t *sl_gui_get_active_screen(const sl_gui_app_t *app) {
    if (!app || app->active_tile < 0 || app->active_tile >= app->tile_count) return NULL;
    return &app->screens[app->active_tile];
}
sl_gui_tile_screen_t *sl_gui_get_active_screen_mut(sl_gui_app_t *app) {
    if (!app || app->active_tile < 0 || app->active_tile >= app->tile_count) return NULL;
    return &app->screens[app->active_tile];
}

const sl_gui_item_t *sl_gui_get_detail_item(const sl_gui_app_t *app) {
    const sl_gui_tile_screen_t *sc;
    if (!app || app->screen != SL_GUI_SCREEN_DETAIL || app->detail_key < 0) return NULL;
    sc = sl_gui_get_active_screen(app);
    if (!sc || app->detail_key >= sc->item_count) return NULL;
    return &sc->items[app->detail_key];
}
sl_gui_item_t *sl_gui_get_detail_item_mut(sl_gui_app_t *app) {
    sl_gui_tile_screen_t *sc;
    if (!app || app->screen != SL_GUI_SCREEN_DETAIL || app->detail_key < 0) return NULL;
    sc = sl_gui_get_active_screen_mut(app);
    if (!sc || app->detail_key >= sc->item_count) return NULL;
    return &sc->items[app->detail_key];
}

const sl_gui_item_t *sl_gui_find_item(const sl_gui_app_t *app, const char *tile_id, const char *key) {
    int i, j;
    if (!app || !tile_id || !key) return NULL;
    for (i = 0; i < app->tile_count; i++) {
        const sl_gui_tile_screen_t *sc = &app->screens[i];
        if (!sc->tile_id || strcmp(sc->tile_id, tile_id) != 0) continue;
        for (j = 0; j < sc->item_count; j++) {
            if (sc->items[j].key && strcmp(sc->items[j].key, key) == 0) return &sc->items[j];
        }
    }
    return NULL;
}
sl_gui_item_t *sl_gui_find_item_mut(sl_gui_app_t *app, const char *tile_id, const char *key) {
    return (sl_gui_item_t *)sl_gui_find_item(app, tile_id, key);
}

static const char *item_activate(sl_gui_app_t *app, sl_gui_item_t *item) {
    char vbuf[64];
    if (!sl_gui_item_is_available(app, item)) {
        set_status(app, sl_gui_item_unavailable_reason(app, item));
        return app->status;
    }
    switch (item->kind) {
    case SL_GUI_ITEM_CHOICE:
        if (item->option_count > 0) {
            int idx = opt_index(item->options, item->option_count, item->value_index);
            item->value_index = (idx + 1) % item->option_count;
        }
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    case SL_GUI_ITEM_TOGGLE:
        item->value_index = item->value_index ? 0 : 1;
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    case SL_GUI_ITEM_ACTION:
        if (item->key && strcmp(item->key, "about") == 0)
            set_status(app, "Silver Lantern host simulator");
        else
            set_status(app, item->label);
        return app->status;
    case SL_GUI_ITEM_INFO:
    default:
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    }
}

static const char *item_adjust(sl_gui_app_t *app, sl_gui_item_t *item, int direction) {
    char vbuf[64];
    if (!sl_gui_item_is_available(app, item)) {
        set_status(app, sl_gui_item_unavailable_reason(app, item));
        return app->status;
    }
    if (item->kind == SL_GUI_ITEM_CHOICE && item->option_count > 0) {
        int idx = opt_index(item->options, item->option_count, item->value_index);
        idx = idx + direction;
        while (idx < 0) idx += item->option_count;
        idx = idx % item->option_count;
        item->value_index = idx;
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    }
    if (item->kind == SL_GUI_ITEM_TOGGLE) {
        item->value_index = item->value_index ? 0 : 1;
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    }
    sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
    snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
    return app->status;
}

const char *sl_gui_activate_live_view(sl_gui_app_t *app) {
    if (!app) return "";
    if (!app->live_view.supported) {
        set_status(app, app->live_view.reason);
        return app->status;
    }
    set_status(app, "Live View");
    return app->status;
}

static const char *handle_home(sl_gui_app_t *app, sl_gui_event_t ev) {
    int count = app->tile_count + 1;
    if (ev == SL_GUI_UP) {
        app->home_focus = (app->home_focus - 1 + count) % count;
        if (app->home_focus < app->tile_count) app->home_index = app->home_focus;
        set_status(app, sl_gui_is_live_view_focused(app) ? "Live View unavailable" : app->tiles[app->home_index].label);
    } else if (ev == SL_GUI_DOWN) {
        app->home_focus = (app->home_focus + 1) % count;
        if (app->home_focus < app->tile_count) app->home_index = app->home_focus;
        set_status(app, sl_gui_is_live_view_focused(app) ? "Live View unavailable" : app->tiles[app->home_index].label);
    } else if (ev == SL_GUI_SET) {
        if (sl_gui_is_live_view_focused(app)) return sl_gui_activate_live_view(app);
        app->screen = SL_GUI_SCREEN_TILE;
        app->active_tile = app->home_index;
        screen_clamp(&app->screens[app->active_tile]);
        snprintf(app->status, sizeof(app->status), "%s settings", app->tiles[app->home_index].label);
    } else if (ev == SL_GUI_BACK) {
        set_status(app, "Home");
    }
    return app->status;
}

static const char *handle_tile(sl_gui_app_t *app, sl_gui_event_t ev) {
    sl_gui_tile_screen_t *sc = sl_gui_get_active_screen_mut(app);
    if (!sc) {
        app->screen = SL_GUI_SCREEN_HOME; app->active_tile = -1;
        set_status(app, "Home"); return app->status;
    }
    if (ev == SL_GUI_BACK) {
        app->screen = SL_GUI_SCREEN_HOME; app->active_tile = -1;
        set_status(app, "Home"); return app->status;
    }
    if (sc->item_count <= 0) { set_status(app, "No settings"); return app->status; }
    if (ev == SL_GUI_UP) {
        sc->selected = (sc->selected - 1 + sc->item_count) % sc->item_count;
        screen_clamp(sc);
        set_status(app, sc->items[sc->selected].label);
    } else if (ev == SL_GUI_DOWN) {
        sc->selected = (sc->selected + 1) % sc->item_count;
        screen_clamp(sc);
        set_status(app, sc->items[sc->selected].label);
    } else if (ev == SL_GUI_SET) {
        sl_gui_item_t *item = &sc->items[sc->selected];
        char vbuf[64];
        app->screen = SL_GUI_SCREEN_DETAIL;
        app->detail_key = sc->selected;
        if (sl_gui_item_is_available(app, item)) {
            sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
            snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        } else {
            set_status(app, sl_gui_item_unavailable_reason(app, item));
        }
        screen_clamp(sc);
    }
    return app->status;
}

static const char *handle_detail(sl_gui_app_t *app, sl_gui_event_t ev) {
    sl_gui_tile_screen_t *sc = sl_gui_get_active_screen_mut(app);
    sl_gui_item_t *item = sl_gui_get_detail_item_mut(app);
    if (!sc || !item) {
        app->screen = sc ? SL_GUI_SCREEN_TILE : SL_GUI_SCREEN_HOME;
        app->detail_key = -1;
        set_status(app, "Back");
        return app->status;
    }
    if (ev == SL_GUI_BACK) {
        app->screen = SL_GUI_SCREEN_TILE;
        app->detail_key = -1;
        set_status(app, item->label);
        return app->status;
    }
    if (!sl_gui_item_is_available(app, item)) {
        set_status(app, sl_gui_item_unavailable_reason(app, item));
        return app->status;
    }
    if (ev == SL_GUI_UP) return item_adjust(app, item, -1);
    if (ev == SL_GUI_DOWN) return item_adjust(app, item, 1);
    if (ev == SL_GUI_SET) return item_activate(app, item);
    return app->status;
}

const char *sl_gui_handle_event(sl_gui_app_t *app, sl_gui_event_t ev) {
    if (!app) return "";
    if (ev != SL_GUI_UP && ev != SL_GUI_DOWN && ev != SL_GUI_SET && ev != SL_GUI_BACK) {
        snprintf(app->status, sizeof(app->status), "Ignored: %d", (int)ev);
        return app->status;
    }
    switch (app->screen) {
    case SL_GUI_SCREEN_HOME: return handle_home(app, ev);
    case SL_GUI_SCREEN_TILE: return handle_tile(app, ev);
    case SL_GUI_SCREEN_DETAIL: return handle_detail(app, ev);
    default: return app->status;
    }
}
