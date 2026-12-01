/* test_input_30d.c -- host regression for the normal-operation 30D key map.
 *
 * Drives the real coexist policy (sl_coexist.c) and the real portable GUI model
 * (gui/sl_gui_model.c) from MPU key classes recorded in docs/NORMAL_INPUT_30D.md, and
 * separates what Silver Lantern may consume from what stays Canon's:
 *
 *   1. the class -> {kind, event, count} map for every class 0xA0..0xBF;
 *   2. QCD/SET/MENU navigation reaches the GUI in the right order;
 *   3. MENU, INFO, PLAY, the Main Dial, hardware/status classes and unknown classes are
 *      left to Canon when Canon owns the screen, and the shutter always yields;
 *   4. the custom menu opens, moves, enters a detail page and backs out on those events.
 *
 * Host only: the "Canon side" here is the policy model, not a camera.  GPLv2.
 */
#include <stdio.h>
#include <string.h>

#include "sl_coexist.h"
#include "sl_gui.h"
#include "sl_input_30d.h"

static int fails;
#define CHECK(c) do { if (c) printf("ok   %s\n", #c); \
                      else { printf("FAIL %s  (line %d)\n", #c, __LINE__); fails++; } } while (0)

/* ---- 1. class map ---- */

static void expect(int code, int param, sl_30d_key_kind_t kind, SlInputEvent ev, int count) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    char buf[96];
    snprintf(buf, sizeof(buf), "0x%02X/%02X -> kind %d event %d count %d",
             code, param, (int)kind, (int)ev, count);
    if (k.kind == kind && k.event == ev && k.count == count) {
        printf("ok   %s\n", buf);
    } else {
        printf("FAIL %s (got kind %d event %d count %d, line %d)\n",
               buf, (int)k.kind, (int)k.event, k.count, __LINE__);
        fails++;
    }
}

static void test_map(void) {
    /* Canon names MENU, INFO, PLAY and SET; QCD is hardware-observed; the second dial is
     * the other rotary class.  Press/release labels for 0xA7/0xA8 are not established. */
    expect(0xA0, 1, SL_30D_KEY_NAV, SL_INPUT_MENU, 1);
    expect(0xA1, 1, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xA4, 1, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xA6, 0, SL_30D_KEY_NAV, SL_INPUT_SET, 1);
    expect(0xA6, 1, SL_30D_KEY_NAV, SL_INPUT_SET, 1);

    /* Both dials: CW (01..7F) is DOWN, CCW (80..FF) is UP, count = detents. */
    expect(0xAA, 1, SL_30D_KEY_NAV, SL_INPUT_DOWN, 1);
    expect(0xAA, 3, SL_30D_KEY_NAV, SL_INPUT_DOWN, 3);
    expect(0xAA, 0x7F, SL_30D_KEY_NAV, SL_INPUT_DOWN, 127);
    expect(0xAA, 0x80, SL_30D_KEY_NAV, SL_INPUT_UP, 128);
    expect(0xAA, 0xFF, SL_30D_KEY_NAV, SL_INPUT_UP, 1);
    expect(0xAA, 0x00, SL_30D_KEY_NAV, SL_INPUT_NONE, 0);
    expect(0xA9, 2, SL_30D_KEY_NAV, SL_INPUT_DOWN, 2);
    expect(0xA9, 0xFD, SL_30D_KEY_NAV, SL_INPUT_UP, 3);

    /* Canon UI keys with no SL action. */
    expect(0xA3, 5, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xA7, 1, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xA8, 0, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xB0, 1, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xB5, 1, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);
    expect(0xB8, 1, SL_30D_KEY_CANON, SL_INPUT_NONE, 0);

    /* Hardware/status classes never reach the GUI key map on this path. */
    for (int c = 0xA2; c <= 0xAF; c++) {
        if (c == 0xA3 || c == 0xA4 || c == 0xA6 || c == 0xA7 || c == 0xA8 ||
            c == 0xA9 || c == 0xAA || c == 0xAD) continue;
        expect(c, 1, SL_30D_KEY_HARDWARE, SL_INPUT_NONE, 0);
    }
    expect(0xB6, 1, SL_30D_KEY_HARDWARE, SL_INPUT_NONE, 0);
    expect(0xB7, 1, SL_30D_KEY_HARDWARE, SL_INPUT_NONE, 0);

    /* Unmapped classes pass through and are not claimed. */
    expect(0xAD, 1, SL_30D_KEY_UNKNOWN, SL_INPUT_NONE, 0);
    for (int c = 0xB1; c <= 0xB4; c++) expect(c, 1, SL_30D_KEY_UNKNOWN, SL_INPUT_NONE, 0);
    for (int c = 0xB9; c <= 0xBF; c++) expect(c, 1, SL_30D_KEY_UNKNOWN, SL_INPUT_NONE, 0);
    expect(0x9F, 1, SL_30D_KEY_UNKNOWN, SL_INPUT_NONE, 0);
    expect(0xC0, 1, SL_30D_KEY_UNKNOWN, SL_INPUT_NONE, 0);

    /* Only the four navigation classes may ever be taken from Canon. */
    for (int c = 0xA0; c <= 0xBF; c++) {
        sl_30d_key_t k = sl_30d_classify_key(c, 1);
        int nav = (c == 0xA0 || c == 0xA6 || c == 0xA9 || c == 0xAA);
        CHECK((k.kind == SL_30D_KEY_NAV) == nav);
        CHECK(k.count >= 0 && k.count <= 255);
    }
}

/* ---- 2. coexist routing ---- */

static int feed(sl_cx_t *cx, int code, int param) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    int taken = 0;
    for (int i = 0; i < k.count; i++) taken += sl_cx_filter_key(cx, k.event);
    return taken;
}

static int drain(sl_cx_t *cx, SlInputEvent *out, int max) {
    int n = 0;
    SlInputEvent e = SL_INPUT_NONE;
    while (n < max && cx->pf.poll_input_event(cx->pf.ctx, &e, NULL) == SL_OK &&
           e != SL_INPUT_NONE)
        out[n++] = e;
    return n;
}

static void test_routing(void) {
    sl_cx_t cx;
    sl_platform_t pf;
    SlInputEvent got[16];
    int n;

    memset(&pf, 0, sizeof(pf));
    sl_cx_init(&cx, &pf);
    CHECK(sl_cx_state(&cx) == SL_CX_WAIT_CANON);
    CHECK(feed(&cx, 0xA0, 1) == 0);                  /* no SL before Canon is up */
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND);

    /* Canon owns the screen: MENU, dials and INFO/PLAY stay Canon's. */
    CHECK(feed(&cx, 0xA0, 1) == 0);
    CHECK(feed(&cx, 0xAA, 2) == 0);
    CHECK(feed(&cx, 0xA9, 2) == 0);
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_INFO) == 0);
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_PLAY) == 0);
    CHECK(feed(&cx, 0xB1, 1) == 0);                  /* unknown class passes */
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND);

    /* SL owns the screen: QCD, SET and MENU are consumed. */
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND);
    CHECK(feed(&cx, 0xAA, 3) == 3);
    CHECK(feed(&cx, 0xAA, 0xFE) == 2);               /* 256-0xFE = 2 CCW detents */
    CHECK(feed(&cx, 0xA6, 0) == 1);
    CHECK(feed(&cx, 0xA0, 1) == 1);
    n = drain(&cx, got, 16);
    CHECK(n == 7);
    CHECK(n == 7 && got[0] == SL_INPUT_DOWN && got[1] == SL_INPUT_DOWN &&
          got[2] == SL_INPUT_DOWN);
    CHECK(n == 7 && got[3] == SL_INPUT_UP && got[4] == SL_INPUT_UP);
    CHECK(n == 7 && got[5] == SL_INPUT_SET && got[6] == SL_INPUT_MENU);

    /* A Canon key takes the screen back; the key itself must pass. */
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_INFO) == 0);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND);
    CHECK(feed(&cx, 0xA0, 1) == 0);

    /* A shutter key always passes and returns the screen, but never fabricates a capture:
     * capture is a SHOOT_BEGIN notification from Canon's SCap path (K10). */
    sl_cx_notify(&cx, SL_CX_EV_TOGGLE);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND);
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_SHUTTER_HALF) == 0);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !cx.shooting);
    sl_cx_notify(&cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(sl_cx_state(&cx) == SL_CX_YIELD && cx.shooting);
    sl_cx_notify(&cx, SL_CX_EV_SHOOT_END);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !cx.shooting);

    /* Hardware/status classes are never offered as navigation. */
    CHECK(sl_30d_classify_key(0xAE, 0).kind == SL_30D_KEY_HARDWARE);
    CHECK(sl_30d_classify_key(0xAF, 0).kind == SL_30D_KEY_HARDWARE);
    CHECK(sl_30d_classify_key(0xAB, 0).kind == SL_30D_KEY_HARDWARE);
}

/* ---- 3. custom-menu navigation ---- */

static int gui_event(SlInputEvent e, sl_gui_event_t *out) {
    switch (e) {
    case SL_INPUT_UP:   *out = SL_GUI_UP;   return 1;
    case SL_INPUT_DOWN: *out = SL_GUI_DOWN; return 1;
    case SL_INPUT_SET:  *out = SL_GUI_SET;  return 1;
    case SL_INPUT_MENU: *out = SL_GUI_BACK; return 1;   /* sl_runtime.c map_input */
    default: return 0;
    }
}

static int feed_gui(sl_gui_app_t *app, int code, int param) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    int used = 0;
    for (int i = 0; i < k.count; i++) {
        sl_gui_event_t g;
        if (k.kind == SL_30D_KEY_NAV && gui_event(k.event, &g)) {
            sl_gui_handle_event(app, g);
            used++;
        }
    }
    return used;
}

static void test_menu(void) {
    sl_gui_app_t app;
    const sl_gui_tile_screen_t *sc;

    sl_gui_init(&app);
    CHECK(app.screen == SL_GUI_SCREEN_HOME && app.home_focus == 0);

    CHECK(feed_gui(&app, 0xAA, 1) == 1);             /* QCD CW: DOWN */
    CHECK(app.home_focus == 1);
    CHECK(feed_gui(&app, 0xAA, 1) == 1);
    CHECK(app.home_focus == 2);
    CHECK(feed_gui(&app, 0xA6, 0) == 1);             /* SET: open tile 2 */
    CHECK(app.screen == SL_GUI_SCREEN_TILE && app.active_tile == 2);

    CHECK(feed_gui(&app, 0xAA, 1) == 1);             /* QCD CW: next item */
    sc = sl_gui_get_active_screen(&app);
    CHECK(sc && sc->selected == 1);
    CHECK(feed_gui(&app, 0xA6, 0) == 1);             /* SET: detail page */
    CHECK(app.screen == SL_GUI_SCREEN_DETAIL && app.detail_key == 1);

    CHECK(feed_gui(&app, 0xA0, 1) == 1);             /* MENU: BACK to tile */
    CHECK(app.screen == SL_GUI_SCREEN_TILE);
    CHECK(feed_gui(&app, 0xA0, 1) == 1);             /* MENU: BACK to home */
    CHECK(app.screen == SL_GUI_SCREEN_HOME);

    /* Canon-only keys must not move the menu. */
    CHECK(feed_gui(&app, 0xA1, 1) == 0);
    CHECK(feed_gui(&app, 0xA4, 1) == 0);
    CHECK(feed_gui(&app, 0xA3, 5) == 0);
    CHECK(app.screen == SL_GUI_SCREEN_HOME && app.home_focus == 2);
}

int main(void) {
    test_map();
    test_routing();
    test_menu();
    printf("%s: %d failing checks\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
