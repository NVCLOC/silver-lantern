/* sl_gui_coexist.c - Emulated stock/Silver Lantern display and input arbitration.
 *
 * Host-only model. See sl_gui_coexist.h for the invariants and scope.
 * No heap allocation. No camera or Canon firmware access.
 */
#include "sl_gui_coexist.h"

#include <stdio.h>
#include <string.h>

static void set_status(sl_gui_coexist_t *co, const char *msg) {
    if (!co) return;
    snprintf(co->status, sizeof(co->status), "%s", msg ? msg : "");
}

static const char *stock_status(const sl_gui_platform_t *platform) {
    return (platform && platform->menu.open) ? "Stock menu" : "Shooting";
}

void sl_gui_platform_init(sl_gui_platform_t *platform) {
    if (!platform) return;
    memset(platform, 0, sizeof(*platform));
    platform->menu.item_count = SL_GUI_STOCK_ITEMS;
    platform->menu.sl_entry_item = SL_GUI_STOCK_SL_ITEM;
    platform->menu.last_input = -1;
    platform->shutter = SL_GUI_SHUTTER_IDLE;
}

typedef enum {
    STOCK_ACTION_NONE = 0,
    STOCK_ACTION_OPEN_SL = 1
} stock_action_t;

/* The stock side is the only writer of platform state. Silver Lantern
 * transitions never call this except to hand a stock control back to Canon. */
static stock_action_t stock_apply(sl_gui_platform_t *platform,
                                  sl_gui_coex_event_t ev) {
    if (!platform) return STOCK_ACTION_NONE;
    platform->menu.input_count++;
    platform->menu.last_input = (int)ev;

    switch (ev) {
    case SL_GUI_COEX_MENU:
        /* Canon ignores MENU while an exposure or write is in progress. */
        if (platform->shutter == SL_GUI_SHUTTER_IDLE)
            platform->menu.open = !platform->menu.open;
        break;
    case SL_GUI_COEX_SHUTTER_HALF:
        platform->half_pressed = 1;
        break;
    case SL_GUI_COEX_SHUTTER_FULL:
        platform->half_pressed = 0;
        if (platform->menu.open) platform->menu.open = 0;
        if (platform->shutter == SL_GUI_SHUTTER_IDLE)
            platform->shutter = SL_GUI_SHUTTER_EXPOSING;
        break;
    case SL_GUI_COEX_UP:
        if (platform->menu.open && platform->menu.item_count > 0)
            platform->menu.cursor =
                (platform->menu.cursor + platform->menu.item_count - 1)
                % platform->menu.item_count;
        break;
    case SL_GUI_COEX_DOWN:
        if (platform->menu.open && platform->menu.item_count > 0)
            platform->menu.cursor =
                (platform->menu.cursor + 1) % platform->menu.item_count;
        break;
    case SL_GUI_COEX_SET:
        if (platform->menu.open &&
            platform->menu.sl_entry_item >= 0 &&
            platform->menu.sl_entry_item < platform->menu.item_count &&
            platform->menu.cursor == platform->menu.sl_entry_item &&
            platform->shutter == SL_GUI_SHUTTER_IDLE)
            return STOCK_ACTION_OPEN_SL;
        break;
    case SL_GUI_COEX_BACK:
        if (platform->menu.open) platform->menu.open = 0;
        break;
    default:
        break;
    }
    return STOCK_ACTION_NONE;
}

const char *sl_gui_coexist_init(sl_gui_coexist_t *co,
                                sl_gui_platform_t *platform) {
    if (!co) return "";
    memset(co, 0, sizeof(*co));
    sl_gui_init(&co->app);
    co->owner = SL_GUI_OWNER_STOCK;
    set_status(co, stock_status(platform));
    return co->status;
}

int sl_gui_coexist_enter(sl_gui_coexist_t *co, sl_gui_platform_t *platform) {
    if (!co) return SL_GUI_COEX_NOT_ACTIVE;
    if (co->owner == SL_GUI_OWNER_SL) {
        set_status(co, "Silver Lantern menu already open");
        return SL_GUI_COEX_ALREADY_ACTIVE;
    }
    if (platform && platform->shutter != SL_GUI_SHUTTER_IDLE) {
        set_status(co, "Busy: shooting in progress");
        return SL_GUI_COEX_BUSY;
    }
    if (!platform || !platform->menu.open) {
        set_status(co, "Stock menu is not open");
        return SL_GUI_COEX_NO_STOCK_MENU;
    }

    co->owner = SL_GUI_OWNER_SL;
    co->entries++;
    /* Reopen at Home; saved setting values stay in the model. */
    sl_gui_reset_navigation(&co->app);
    set_status(co, "Silver Lantern menu");
    return SL_GUI_COEX_OK;
}

int sl_gui_coexist_exit(sl_gui_coexist_t *co, sl_gui_platform_t *platform,
                        const char *reason) {
    if (!co || co->owner != SL_GUI_OWNER_SL) return SL_GUI_COEX_NOT_ACTIVE;
    co->owner = SL_GUI_OWNER_STOCK;
    sl_gui_reset_navigation(&co->app);
    set_status(co, (reason && reason[0]) ? reason : stock_status(platform));
    return SL_GUI_COEX_OK;
}

int sl_gui_coexist_fail(sl_gui_coexist_t *co, sl_gui_platform_t *platform,
                        const char *reason) {
    if (!co || co->owner != SL_GUI_OWNER_SL) return SL_GUI_COEX_NOT_ACTIVE;
    co->owner = SL_GUI_OWNER_STOCK;
    co->forced_exits++;
    sl_gui_reset_navigation(&co->app);
    set_status(co, (reason && reason[0]) ? reason
                                         : "Silver Lantern menu failed");
    return SL_GUI_COEX_OK;
}

/* A stock control surfaced while the guest owned the display: reclaim first,
 * then let the stock handler consume the event exactly once. */
static const char *stock_reclaim(sl_gui_coexist_t *co,
                                 sl_gui_platform_t *platform,
                                 sl_gui_coex_event_t ev) {
    co->owner = SL_GUI_OWNER_STOCK;
    co->forced_exits++;
    sl_gui_reset_navigation(&co->app);
    (void)stock_apply(platform, ev);
    set_status(co, stock_status(platform));
    return co->status;
}

const char *sl_gui_coexist_event(sl_gui_coexist_t *co,
                                 sl_gui_platform_t *platform,
                                 sl_gui_coex_event_t ev) {
    if (!co) return "";

    switch (ev) {
    case SL_GUI_COEX_UP:
    case SL_GUI_COEX_DOWN:
    case SL_GUI_COEX_SET:
    case SL_GUI_COEX_BACK:
    case SL_GUI_COEX_MENU:
    case SL_GUI_COEX_SHUTTER_HALF:
    case SL_GUI_COEX_SHUTTER_FULL:
        break;
    default:
        snprintf(co->status, sizeof(co->status), "Ignored: %d", (int)ev);
        return co->status;
    }

    if (co->owner == SL_GUI_OWNER_SL) {
        if (ev == SL_GUI_COEX_MENU || ev == SL_GUI_COEX_SHUTTER_HALF ||
            ev == SL_GUI_COEX_SHUTTER_FULL)
            return stock_reclaim(co, platform, ev);
        if (ev == SL_GUI_COEX_BACK &&
            co->app.screen == SL_GUI_SCREEN_HOME) {
            (void)sl_gui_coexist_exit(co, platform, NULL);
            return co->status;
        }
        set_status(co, sl_gui_handle_event(&co->app, (sl_gui_event_t)ev));
        return co->status;
    }

    {
        stock_action_t action = stock_apply(platform, ev);
        set_status(co, stock_status(platform));
        if (action == STOCK_ACTION_OPEN_SL) (void)sl_gui_coexist_enter(co, platform);
    }
    return co->status;
}

int sl_gui_coexist_render(const sl_gui_coexist_t *co,
                          const sl_gui_backend_t *backend) {
    if (!co || !backend || co->owner != SL_GUI_OWNER_SL) return 0;
    sl_gui_render(&co->app, backend);
    return 1;
}

int sl_gui_coexist_render_rgb(const sl_gui_coexist_t *co, uint8_t *rgb) {
    if (!co || !rgb || co->owner != SL_GUI_OWNER_SL) return 0;
    sl_gui_render_rgb(&co->app, rgb);
    return 1;
}

sl_gui_owner_t sl_gui_coexist_owner(const sl_gui_coexist_t *co) {
    return co ? co->owner : SL_GUI_OWNER_NONE;
}
