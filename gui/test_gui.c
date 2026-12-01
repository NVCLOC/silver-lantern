/* test_gui.c - Deterministic tests for portable C Silver Lantern GUI.
 *
 * Mirrors key cases from simulator/tests/test_gui.py for navigation parity.
 * Host-only [SRC][HOST] verification.
 */
#include "sl_gui.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while(0)
#define CHECK_STREQ(a,b,msg) do { \
    const char *_a=(a), *_b=(b); \
    if (_a && _b && strcmp(_a,_b)==0) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s got='%s' want='%s' (%s:%d)\n", msg, _a?_a:"(null)", _b?_b:"(null)", __FILE__, __LINE__); } \
} while(0)

static void open_tile(sl_gui_app_t *app, int index) {
    sl_gui_init(app);
    app->home_focus = index;
    app->home_index = index;
    sl_gui_handle_event(app, SL_GUI_SET);
}
static void open_detail(sl_gui_app_t *app, int tile_index, int item_index) {
    sl_gui_tile_screen_t *sc;
    int i;
    open_tile(app, tile_index);
    sc = sl_gui_get_active_screen_mut(app);
    sc->selected = 0; sc->scroll = 0;
    for (i = 0; i < item_index; i++) sl_gui_handle_event(app, SL_GUI_DOWN);
    sl_gui_handle_event(app, SL_GUI_SET);
}

static void test_home_nav(void) {
    sl_gui_app_t app;
    printf("home nav\n");
    sl_gui_init(&app);
    CHECK(app.screen == SL_GUI_SCREEN_HOME, "home start");
    CHECK(app.home_index == 0, "home index 0");
    CHECK(app.home_focus == 0, "home focus 0");
    CHECK(!sl_gui_is_live_view_focused(&app), "lv not focused");

    {
        char labels[7][64];
        int i;
        for (i = 0; i < 7; i++) { sl_gui_handle_event(&app, SL_GUI_DOWN); snprintf(labels[i], sizeof(labels[i]), "%s", app.status); }
        CHECK_STREQ(labels[0], "Fusion", "down 1");
        CHECK_STREQ(labels[1], "Exposure", "down 2");
        CHECK_STREQ(labels[2], "Low Light", "down 3");
        CHECK_STREQ(labels[3], "Develop", "down 4");
        CHECK_STREQ(labels[4], "System", "down 5");
        CHECK_STREQ(labels[5], "Live View unavailable", "down 6 lv");
        CHECK_STREQ(labels[6], "Emulsion", "down 7 wrap");
    }

    sl_gui_init(&app);
    sl_gui_handle_event(&app, SL_GUI_UP);
    CHECK(sl_gui_is_live_view_focused(&app), "up wraps to lv");
    CHECK_STREQ(app.status, "Live View unavailable", "up wraps lv status");
}

static void test_tile_nav(void) {
    sl_gui_app_t app;
    sl_gui_tile_screen_t *sc;
    printf("tile nav\n");
    sl_gui_init(&app);
    sl_gui_handle_event(&app, SL_GUI_SET);
    CHECK(app.screen == SL_GUI_SCREEN_TILE, "set opens tile");
    CHECK(app.active_tile == 0, "emulsion active");
    sl_gui_handle_event(&app, SL_GUI_BACK);
    CHECK(app.screen == SL_GUI_SCREEN_HOME, "back to home");
    CHECK(app.active_tile == -1, "no active tile");

    sl_gui_init(&app);
    CHECK_STREQ(sl_gui_handle_event(&app, SL_GUI_BACK), "Home", "back on home");

    open_tile(&app, 0);
    sc = sl_gui_get_active_screen_mut(&app);
    CHECK(sc->selected == 0, "selected 0");
    sl_gui_handle_event(&app, SL_GUI_UP);
    CHECK(sc->selected == sc->item_count - 1, "wrap up");
    sl_gui_handle_event(&app, SL_GUI_DOWN);
    CHECK(sc->selected == 0, "wrap down");
}

static void test_all_tiles_open(void) {
    static const char *names[] = {"Emulsion","Fusion","Exposure","Low Light","Develop","System"};
    int i;
    printf("all tiles\n");
    for (i = 0; i < 6; i++) {
        sl_gui_app_t app;
        open_tile(&app, i);
        CHECK(app.screen == SL_GUI_SCREEN_TILE, "tile screen");
        CHECK(app.active_tile == i, "active tile idx");
        CHECK_STREQ(sl_gui_get_active_screen(&app)->title, names[i], "tile title");
    }
}

static void test_unknown_event(void) {
    sl_gui_app_t app;
    sl_gui_init(&app);
    CHECK_STREQ(sl_gui_handle_event(&app, (sl_gui_event_t)99), "Ignored: 99", "unknown ignored");
    CHECK(app.screen == SL_GUI_SCREEN_HOME, "state unchanged");
}

static void test_detail_nav_and_adjust(void) {
    sl_gui_app_t app;
    sl_gui_item_t *item;
    char vbuf[64];
    printf("detail nav\n");
    open_tile(&app, 0);
    sl_gui_handle_event(&app, SL_GUI_SET);
    CHECK(app.screen == SL_GUI_SCREEN_DETAIL, "detail opened");
    CHECK(sl_gui_get_detail_item(&app) != NULL, "detail item");
    sl_gui_handle_event(&app, SL_GUI_BACK);
    CHECK(app.screen == SL_GUI_SCREEN_TILE, "back to tile");

    open_detail(&app, 0, 0);
    item = sl_gui_find_item_mut(&app, "emulsion", "profile");
    sl_gui_item_display_value(&app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "Provia 100F", "profile default");
    sl_gui_handle_event(&app, SL_GUI_DOWN);
    sl_gui_item_display_value(&app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "Velvia 50", "profile down");
    sl_gui_handle_event(&app, SL_GUI_UP);
    sl_gui_item_display_value(&app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "Provia 100F", "profile up");
    sl_gui_handle_event(&app, SL_GUI_UP);
    sl_gui_item_display_value(&app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "T-Max 3200", "profile wrap up");

    open_detail(&app, 0, 2);
    item = sl_gui_find_item_mut(&app, "emulsion", "halation");
    CHECK(item->value_index == 0, "halation off");
    sl_gui_handle_event(&app, SL_GUI_DOWN);
    CHECK(item->value_index == 1, "halation on");
    sl_gui_handle_event(&app, SL_GUI_UP);
    CHECK(item->value_index == 0, "halation off again");
    sl_gui_handle_event(&app, SL_GUI_SET);
    CHECK(item->value_index == 1, "halation set toggle");
}

static void test_settings_persist(void) {
    sl_gui_app_t app;
    sl_gui_item_t *item;
    char vbuf[64];
    printf("persist\n");
    open_detail(&app, 0, 0);
    sl_gui_handle_event(&app, SL_GUI_DOWN);
    sl_gui_handle_event(&app, SL_GUI_BACK);
    sl_gui_handle_event(&app, SL_GUI_BACK);
    item = sl_gui_find_item_mut(&app, "emulsion", "profile");
    sl_gui_item_display_value(&app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "Velvia 50", "profile persisted");
}

static void test_capability_gating(void) {
    sl_gui_app_t app;
    const char *keys[] = {"fusion_mode","super_resolution","alignment","capture_count"};
    int i;
    char vbuf[64];
    printf("cap gating\n");
    sl_gui_init(&app);
    CHECK(app.capabilities[SL_GUI_CAP_LIVE_VIEW] == 0, "lv cap off");
    CHECK(app.capabilities[SL_GUI_CAP_FUSION] == 0, "fusion cap off");
    app.home_focus = 6;
    CHECK_STREQ(sl_gui_handle_event(&app, SL_GUI_SET), "Unavailable until genuine sensor Live View is supported", "lv activate");
    CHECK(app.screen == SL_GUI_SCREEN_HOME, "lv stays home");

    for (i = 0; i < 4; i++) {
        sl_gui_item_t *item = sl_gui_find_item_mut(&app, "fusion", keys[i]);
        const char *r;
        CHECK(!sl_gui_item_is_available(&app, item), "fusion unavailable");
        sl_gui_item_display_value(&app, item, vbuf, sizeof(vbuf));
        CHECK_STREQ(vbuf, "Unavailable", "fusion display unavailable");
        r = sl_gui_item_unavailable_reason(&app, item);
        CHECK(r && r[0], "fusion reason");
    }
    open_detail(&app, 1, 0);
    {
        sl_gui_item_t *item = sl_gui_find_item_mut(&app, "fusion", "fusion_mode");
        int before = item->value_index;
        const char *s = sl_gui_handle_event(&app, SL_GUI_SET);
        CHECK(item->value_index == before, "gated set no change");
        CHECK(strstr(s, "unavailable") != NULL || strstr(s, "Unavailable") != NULL, "gated msg");
        s = sl_gui_handle_event(&app, SL_GUI_DOWN);
        CHECK(item->value_index == before, "gated down no change");
    }
}


static void test_terminology_and_help(void) {
    static const char *required[] = {"Halation","Multi-Frame Merge","Super Resolution","Zebras","Film Grain","Push/Pull","Frame Alignment","Chroma NR","Highlight Bloom",NULL};
    sl_gui_app_t app;
    int i, t, j;
    printf("terminology/help\n");
    sl_gui_init(&app);
    for (i = 0; required[i]; i++) {
        int found = 0;
        for (t = 0; t < app.tile_count && !found; t++) {
            sl_gui_tile_screen_t *sc = &app.screens[t];
            for (j = 0; j < sc->item_count; j++) {
                if (sc->items[j].label && strstr(sc->items[j].label, required[i])) { found = 1; break; }
            }
        }
        CHECK(found, required[i]);
    }
    for (t = 0; t < app.tile_count; t++) {
        sl_gui_tile_screen_t *sc = &app.screens[t];
        for (j = 0; j < sc->item_count; j++) {
            sl_gui_item_t *it = &sc->items[j];
            CHECK(it->help.what && it->help.what[0], "help.what");
            CHECK(it->help.when && it->help.when[0], "help.when");
            CHECK(it->help.affects && it->help.affects[0], "help.affects");
            CHECK(it->help.tradeoffs && it->help.tradeoffs[0], "help.tradeoffs");
            if (!sl_gui_item_is_available(&app, it)) {
                const char *r = sl_gui_item_unavailable_reason(&app, it);
                CHECK(r && r[0], "unavail reason");
            }
        }
    }
}

static void test_render_bounds_and_determinism(void) {
    sl_gui_app_t app;
    uint8_t fb1[SL_GUI_FB_SIZE], fb2[SL_GUI_FB_SIZE];
    int t, j;
    printf("render/determinism\n");
    sl_gui_init(&app);
    sl_gui_render_rgb(&app, fb1);
    sl_gui_render_rgb(&app, fb2);
    CHECK(memcmp(fb1, fb2, SL_GUI_FB_SIZE) == 0, "deterministic home");

    for (t = 0; t < 6; t++) {
        sl_gui_tile_screen_t *sc;
        open_tile(&app, t);
        sl_gui_render_rgb(&app, fb1);
        CHECK(fb1[0] != 0xFF, "rendered tile"); /* sanity */
        sc = sl_gui_get_active_screen_mut(&app);
        for (j = 0; j < sc->item_count; j++) {
            sl_gui_app_t a2;
            open_detail(&a2, t, j);
            sl_gui_render_rgb(&a2, fb1);
            sl_gui_render_rgb(&a2, fb2);
            CHECK(memcmp(fb1, fb2, SL_GUI_FB_SIZE) == 0, "deterministic detail");
        }
    }
}

typedef struct { uint8_t *rgb; int fill_calls; int span_calls; } test_be_ctx_t;
static void test_be_fill(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    test_be_ctx_t *tc = (test_be_ctx_t *)ctx;
    int x, y;
    tc->fill_calls++;
    for (y = y0; y <= y1; y++) {
        uint8_t *row = tc->rgb + (y * SL_GUI_WIDTH + x0) * 3;
        for (x = x0; x <= x1; x++) { *row++ = c.r; *row++ = c.g; *row++ = c.b; }
    }
}
static void test_be_span(void *ctx, int x, int y, const uint8_t *rgb888, int length) {
    test_be_ctx_t *tc = (test_be_ctx_t *)ctx;
    tc->span_calls++;
    memcpy(tc->rgb + (y * SL_GUI_WIDTH + x) * 3, rgb888, (size_t)length * 3u);
}
static void test_backend_no_framebuffer(void) {
    sl_gui_app_t app;
    uint8_t fb_ref[SL_GUI_FB_SIZE], fb_be[SL_GUI_FB_SIZE];
    sl_gui_backend_t be;
    test_be_ctx_t ctx;
    int t, j;
    printf("backend/no-fb\n");
    for (t = 0; t < 6; t++) {
        sl_gui_tile_screen_t *sc;
        open_tile(&app, t);
        memset(fb_ref, 0xAA, sizeof(fb_ref));
        memset(fb_be, 0xAA, sizeof(fb_be));
        sl_gui_render_rgb(&app, fb_ref);
        ctx.rgb = fb_be; ctx.fill_calls = 0; ctx.span_calls = 0;
        be.ctx = &ctx; be.fill_rect = test_be_fill; be.blit_span = test_be_span;
        sl_gui_render(&app, &be);
        CHECK(memcmp(fb_ref, fb_be, SL_GUI_FB_SIZE) == 0, "backend matches rgb tile");
        CHECK(ctx.fill_calls > 0, "backend fill calls");
        sc = sl_gui_get_active_screen_mut(&app);
        for (j = 0; j < sc->item_count; j++) {
            sl_gui_app_t a2;
            open_detail(&a2, t, j);
            memset(fb_ref, 0xBB, sizeof(fb_ref));
            memset(fb_be, 0xBB, sizeof(fb_be));
            sl_gui_render_rgb(&a2, fb_ref);
            ctx.rgb = fb_be; ctx.fill_calls = 0; ctx.span_calls = 0;
            be.ctx = &ctx; be.fill_rect = test_be_fill; be.blit_span = test_be_span;
            sl_gui_render(&a2, &be);
            CHECK(memcmp(fb_ref, fb_be, SL_GUI_FB_SIZE) == 0, "backend matches rgb detail");
        }
    }
}

static void test_memory_report(void) {
    sl_gui_memory_report_t r = sl_gui_memory_report();
    printf("memory\n");
    CHECK(r.sizeof_app > 0, "app size");
    CHECK(r.framebuffer_rgb888 == 320u*240u*3u, "fb888");
    CHECK(r.framebuffer_rgb565 == 320u*240u*2u, "fb565");
    CHECK(r.font_bytes == 95u*7u, "font bytes");
    CHECK(r.icon_bytes == 6u*24u*4u, "icon bytes");
    CHECK(r.render_scratch_bytes > 0, "render scratch");
    CHECK(r.render_state_bytes == r.font_bytes + r.icon_bytes, "render state");
    printf("  sizeof(app)=%lu\n", (unsigned long)r.sizeof_app);
    printf("  fb_rgb888=%lu fb_rgb565=%lu\n", (unsigned long)r.framebuffer_rgb888, (unsigned long)r.framebuffer_rgb565);
    printf("  font=%lu icons=%lu\n", (unsigned long)r.font_bytes, (unsigned long)r.icon_bytes);
    printf("  render_scratch=%lu render_state=%lu\n", (unsigned long)r.render_scratch_bytes, (unsigned long)r.render_state_bytes);
}

int main(void) {
    test_home_nav();
    test_tile_nav();
    test_all_tiles_open();
    test_unknown_event();
    test_detail_nav_and_adjust();
    test_settings_persist();
    test_capability_gating();
    test_terminology_and_help();
    test_render_bounds_and_determinism();
    test_backend_no_framebuffer();
    test_memory_report();
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
