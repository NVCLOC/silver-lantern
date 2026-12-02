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
 *   4. the custom menu opens, moves, enters a detail page and backs out on those events;
 *   5. JUMP (0xA2) alone opens and closes SL, one toggle per message; Canon keeps it in
 *      playback, before start-up and during a shot; the shutter always wins; the first
 *      JUMP after a silent revocation opens SL (R-58); MENU+SET opens nothing.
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

    /* JUMP: one SL toggle per message whatever the parameter, as Canon counts it. */
    expect(0xA2, 1, SL_30D_KEY_JUMP, SL_INPUT_NONE, 1);
    expect(0xA2, 0, SL_30D_KEY_JUMP, SL_INPUT_NONE, 1);
    expect(0xA2, 0xFF, SL_30D_KEY_JUMP, SL_INPUT_NONE, 1);

    /* Hardware/status classes never reach the GUI key map on this path. */
    for (int c = 0xA5; c <= 0xAF; c++) {
        if (c == 0xA6 || c == 0xA7 || c == 0xA8 ||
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

    /* Only the four navigation classes and JUMP may ever be taken from Canon. */
    for (int c = 0xA0; c <= 0xBF; c++) {
        sl_30d_key_t k = sl_30d_classify_key(c, 1);
        int nav = (c == 0xA0 || c == 0xA6 || c == 0xA9 || c == 0xAA);
        CHECK((k.kind == SL_30D_KEY_NAV) == nav);
        CHECK((k.kind == SL_30D_KEY_JUMP) == (c == SL_30D_KEY_CLASS_JUMP));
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
    CHECK(sl_cx_jump(&cx, 0) == 1);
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
    CHECK(sl_cx_jump(&cx, 0) == 1);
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

    /* Canon-only keys and JUMP (not navigation) must not move the menu. */
    CHECK(feed_gui(&app, 0xA2, 1) == 0);
    CHECK(feed_gui(&app, 0xA1, 1) == 0);
    CHECK(feed_gui(&app, 0xA4, 1) == 0);
    CHECK(feed_gui(&app, 0xA3, 5) == 0);
    CHECK(app.screen == SL_GUI_SCREEN_HOME && app.home_focus == 2);
}

/* ---- 4. JUMP: SL's open/close key ---- */

/* MainCtrl's dispatch for one raw message, as the integration does it: JUMP goes to
 * sl_cx_jump, navigation to sl_cx_filter_key; returns the presses SL took. */
static int press(sl_cx_t *cx, int code, int param, int playback) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    int taken = 0;
    if (k.kind == SL_30D_KEY_JUMP) {
        for (int i = 0; i < k.count; i++) taken += sl_cx_jump(cx, playback);
        return taken;
    }
    return feed(cx, code, param);
}

static int owner_sl(sl_cx_t *cx) {
    return sl_gui_display_owner(sl_cx_display(cx)) == SL_GUI_OWNER_SL;
}

/* Activation, navigation and exit with JUMP alone; MENU+SET no longer opens anything. */
static void test_jump_toggle(void) {
    sl_cx_t cx;
    sl_platform_t pf;
    SlInputEvent got[16];
    unsigned long consumed, passed;
    int n;

    memset(&pf, 0, sizeof(pf));
    sl_cx_init(&cx, &pf);
    CHECK(press(&cx, 0xA2, 1, 0) == 0);               /* before Canon is up: Canon's */
    CHECK(sl_cx_state(&cx) == SL_CX_WAIT_CANON && !owner_sl(&cx));
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);

    /* The old chord is gone: MENU then SET (either order) stays Canon's. */
    CHECK(press(&cx, 0xA0, 1, 0) == 0 && press(&cx, 0xA6, 0, 0) == 0);
    CHECK(press(&cx, 0xA6, 0, 0) == 0 && press(&cx, 0xA0, 1, 0) == 0);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));

    /* One JUMP opens SL and is not passed to Canon; navigation counters are untouched. */
    consumed = cx.consumed;
    passed = cx.passed;
    CHECK(press(&cx, 0xA2, 1, 0) == 1);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND && owner_sl(&cx));
    CHECK(cx.consumed == consumed && cx.passed == passed);

    /* Navigation is unchanged: QCD, SET and MENU are SL's, in order; JUMP is not one. */
    CHECK(press(&cx, 0xAA, 2, 0) == 2);
    CHECK(press(&cx, 0xA6, 0, 0) == 1);
    CHECK(press(&cx, 0xA0, 1, 0) == 1);
    n = drain(&cx, got, 16);
    CHECK(n == 4 && got[0] == SL_INPUT_DOWN && got[1] == SL_INPUT_DOWN &&
          got[2] == SL_INPUT_SET && got[3] == SL_INPUT_MENU);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND);

    /* The next JUMP closes SL; nothing is queued for SL, nothing reaches Canon. */
    CHECK(press(&cx, 0xA2, 0, 0) == 1);               /* parameter ignored, as Canon does */
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));
    CHECK(drain(&cx, got, 16) == 0);

    /* After the close every control is Canon's again. */
    CHECK(press(&cx, 0xA0, 1, 0) == 0 && press(&cx, 0xA6, 0, 0) == 0);
    CHECK(press(&cx, 0xAA, 1, 0) == 0 && press(&cx, 0xA9, 0xFF, 0) == 0);

    /* Repeated toggles alternate exactly, one per message. */
    for (int i = 0; i < 64; i++) {
        CHECK(press(&cx, 0xA2, 1, 0) == 1);
        CHECK((sl_cx_state(&cx) == SL_CX_FOREGROUND) == (i % 2 == 0));
    }
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));
    CHECK(sl_cx_jump(NULL, 0) == 0);
}

/* Canon's playback keeps JUMP; Canon's keys still take the screen back. */
static void test_jump_playback(void) {
    sl_cx_t cx;
    sl_platform_t pf;
    unsigned long consumed, passed;

    memset(&pf, 0, sizeof(pf));
    sl_cx_init(&cx, &pf);
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);

    consumed = cx.consumed;
    passed = cx.passed;
    for (int i = 0; i < 8; i++) CHECK(press(&cx, 0xA2, 1, 1) == 0);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));
    CHECK(cx.consumed == consumed && cx.passed == passed);
    /* Playback's other controls stay Canon's too. */
    CHECK(press(&cx, 0xAA, 1, 1) == 0 && press(&cx, 0xA6, 0, 1) == 0);
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_PLAY) == 0);

    /* Leaving playback, JUMP opens again; INFO (a Canon key) closes SL and passes. */
    CHECK(press(&cx, 0xA2, 1, 0) == 1 && owner_sl(&cx));
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_INFO) == 0);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));
}

/* Photography first: the shutter always wins, and JUMP never opens during a shot. */
static void test_jump_shutter(void) {
    sl_cx_t cx;
    sl_platform_t pf;

    memset(&pf, 0, sizeof(pf));
    sl_cx_init(&cx, &pf);
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);

    CHECK(press(&cx, 0xA2, 1, 0) == 1 && owner_sl(&cx));
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_SHUTTER_HALF) == 0);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx) && !cx.shooting);
    CHECK(press(&cx, 0xA2, 1, 0) == 1 && owner_sl(&cx));     /* reopens after a half press */

    sl_cx_notify(&cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(sl_cx_state(&cx) == SL_CX_YIELD && !owner_sl(&cx));
    CHECK(press(&cx, 0xA2, 1, 0) == 0);                       /* Canon keeps JUMP mid-shot */
    CHECK(sl_cx_state(&cx) == SL_CX_YIELD && !owner_sl(&cx));
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_SHUTTER_FULL) == 0);
    sl_cx_notify(&cx, SL_CX_EV_SHOOT_END);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));
    CHECK(press(&cx, 0xA2, 1, 0) == 1 && owner_sl(&cx));
    CHECK(sl_cx_filter_key(&cx, SL_INPUT_SHUTTER_FULL) == 0 && !owner_sl(&cx));

    CHECK(sl_cx_power_off(&cx) == 0);
    CHECK(press(&cx, 0xA2, 1, 0) == 0 && sl_cx_state(&cx) == SL_CX_STOPPED && !owner_sl(&cx));
}

/* R-58: after a silent revocation the first JUMP opens SL; it is not swallowed. */
static void test_jump_after_revocation(void) {
    sl_cx_t cx;
    sl_platform_t pf;

    memset(&pf, 0, sizeof(pf));
    sl_cx_init(&cx, &pf);
    sl_cx_notify(&cx, SL_CX_EV_CANON_READY);
    CHECK(press(&cx, 0xA2, 1, 0) == 1 && owner_sl(&cx));

    /* A bare grant to Canon (SL's own fault yields this way): the raw state stays
     * FOREGROUND, the effective state is BACKGROUND. */
    CHECK(sl_gui_display_grant(sl_cx_display(&cx), SL_GUI_OWNER_STOCK) == 1);
    CHECK(cx.state == SL_CX_FOREGROUND && sl_cx_state(&cx) == SL_CX_BACKGROUND);
    CHECK(press(&cx, 0xA2, 1, 0) == 1);
    CHECK(sl_cx_state(&cx) == SL_CX_FOREGROUND && owner_sl(&cx));
    CHECK(press(&cx, 0xA2, 1, 0) == 1);
    CHECK(sl_cx_state(&cx) == SL_CX_BACKGROUND && !owner_sl(&cx));

    /* In playback the revoked SL is not reopened: playback keeps JUMP. */
    CHECK(press(&cx, 0xA2, 1, 0) == 1);
    CHECK(sl_gui_display_grant(sl_cx_display(&cx), SL_GUI_OWNER_STOCK) == 1);
    CHECK(press(&cx, 0xA2, 1, 1) == 0 && !owner_sl(&cx));
}

int main(void) {
    test_map();
    test_routing();
    test_menu();
    test_jump_toggle();
    test_jump_playback();
    test_jump_shutter();
    test_jump_after_revocation();
    printf("%s: %d failing checks\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
