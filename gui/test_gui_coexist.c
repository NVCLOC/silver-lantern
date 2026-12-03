/* test_gui_coexist.c - Deterministic tests for the emulated GUI coexistence layer.
 *
 * Host-only [SRC][HOST] verification. The stock side is a stand-in for Canon
 * firmware state, so nothing here is camera evidence.
 */
#include "sl_gui_coexist.h"

#include <stdio.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)
#define CHECK_STREQ(a,b,msg) do { \
    const char *_a=(a), *_b=(b); \
    if (_a && _b && strcmp(_a,_b)==0) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s got='%s' want='%s' (%s:%d)\n", msg, _a?_a:"(null)", _b?_b:"(null)", __FILE__, __LINE__); } \
} while (0)

typedef struct {
    sl_gui_stock_menu_t menu;
    sl_gui_shutter_phase_t shutter;
    int half_pressed;
    int mode;
    int shots;
    int playback;
    int jumps;
} platform_snapshot_t;

static platform_snapshot_t snapshot(const sl_gui_platform_t *p) {
    platform_snapshot_t s;
    s.menu = p->menu;
    s.shutter = p->shutter;
    s.half_pressed = p->half_pressed;
    s.mode = p->mode;
    s.shots = p->shots;
    s.playback = p->playback;
    s.jumps = p->jumps;
    return s;
}
static int same_platform(const platform_snapshot_t *a, const sl_gui_platform_t *b) {
    platform_snapshot_t s = snapshot(b);
    return memcmp(a, &s, sizeof(s)) == 0;
}

static void open_stock_menu(sl_gui_coexist_t *co, sl_gui_platform_t *p) {
    if (!p->menu.open) sl_gui_coexist_event(co, p, SL_GUI_COEX_MENU);
}

/* Enter as the runtime policy does when it takes a JUMP (sl_cx_jump): no stock item,
 * no stock key; the stock menu, if open, is only covered. */
static int enter_via_jump(sl_gui_coexist_t *co, sl_gui_platform_t *p) {
    (void)sl_gui_coexist_enter(co, p);
    return (int)sl_gui_coexist_owner(co);
}

static void ev(sl_gui_coexist_t *co, sl_gui_platform_t *p, sl_gui_coex_event_t e) {
    sl_gui_coexist_event(co, p, e);
}

/* ---- shared display authority ---- */
static void test_display_authority(void) {
    sl_gui_display_t d;
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    printf("display authority\n");
    sl_gui_display_init(&d);
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_STOCK, "authority starts stock");
    CHECK(sl_gui_display_changes(&d) == 0, "no transitions yet");
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_STOCK) == 0, "repeat is a no-op");
    CHECK(sl_gui_display_changes(&d) == 0, "repeat not counted");
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_SL) == 1, "grant SL");
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_SL) == 0, "duplicate grant is a no-op");
    CHECK(sl_gui_display_changes(&d) == 1, "one transition");
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_NONE) == 0, "NONE refused");
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_SL, "NONE did not change owner");
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_STOCK) == 1, "grant stock");
    CHECK(sl_gui_display_changes(&d) == 2, "two transitions");

    /* A model bound to an external authority reads and writes that one object. */
    sl_gui_display_init(&d);
    sl_gui_platform_init(&p);
    sl_gui_coexist_init_with_display(&co, &p, &d);
    CHECK(sl_gui_coexist_display(&co) == &d, "model uses the external authority");
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_SL, "authority says SL");
    CHECK(sl_gui_display_changes(&d) == 1, "one transition for entry");
    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_OK, "exit");
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_STOCK, "authority says stock");
    CHECK(sl_gui_display_changes(&d) == 2, "one transition for exit");

    /* Canon-side revocation, not a stock control: returns the display once. */
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "re-entered");
    CHECK(sl_gui_coexist_revoke(&co, &p, "Canon dialog") == SL_GUI_COEX_OK, "revoked");
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_STOCK, "revocation released");
    CHECK(co.forced_exits == 1, "revocation counted once");
    CHECK(sl_gui_coexist_revoke(&co, &p, "again") == SL_GUI_COEX_NOT_ACTIVE,
          "second revocation refused");
    CHECK(co.forced_exits == 1, "not double counted");
    CHECK(sl_gui_display_changes(&d) == 4, "revocation was one transition");
}

/* ---- tests ---- */
static void test_init(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    printf("init\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);

    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "stock owns display");
    CHECK(!p.menu.open, "stock menu closed");
    CHECK(p.menu.cursor == 0, "stock cursor 0");
    CHECK(p.menu.item_count == SL_GUI_STOCK_ITEMS, "stock item count");
    CHECK(!p.playback && p.jumps == 0, "not in playback, no jump yet");
    CHECK(p.menu.input_count == 0, "no stock input yet");
    CHECK(p.shutter == SL_GUI_SHUTTER_IDLE, "shutter idle");
    CHECK(p.shots == 0 && p.mode == 0, "shooting state clear");
    CHECK(co.app.screen == SL_GUI_SCREEN_HOME, "guest at home");
    CHECK(co.entries == 0 && co.forced_exits == 0, "counters clear");
    CHECK_STREQ(co.status, "Shooting", "status shooting");
}

static void test_display_ownership(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    uint8_t fb[SL_GUI_FB_SIZE];
    int i, changed = 0;
    printf("display ownership\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);

    memset(fb, 0xA5, sizeof(fb));
    CHECK(sl_gui_coexist_render_rgb(&co, fb) == 0, "stock render refused");
    for (i = 0; i < (int)sizeof(fb); i++)
        if (fb[i] != 0xA5) { changed = 1; break; }
    CHECK(!changed, "stock display untouched");

    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    memset(fb, 0x00, sizeof(fb));
    CHECK(sl_gui_coexist_render_rgb(&co, fb) == 1, "guest render accepted");
    changed = 0;
    for (i = 0; i < (int)sizeof(fb); i++)
        if (fb[i] != 0x00) { changed = 1; break; }
    CHECK(changed, "guest display drawn");

    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_OK, "exit");
    memset(fb, 0x3C, sizeof(fb));
    CHECK(sl_gui_coexist_render_rgb(&co, fb) == 0, "stock render refused again");
    changed = 0;
    for (i = 0; i < (int)sizeof(fb); i++)
        if (fb[i] != 0x3C) { changed = 1; break; }
    CHECK(!changed, "display released untouched");
}

static void test_stock_input_preserved(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    platform_snapshot_t before;
    printf("stock input preserved\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    ev(&co, &p, SL_GUI_COEX_DOWN);
    ev(&co, &p, SL_GUI_COEX_DOWN);
    ev(&co, &p, SL_GUI_COEX_DOWN);
    CHECK(p.menu.cursor == 3, "stock cursor moved");

    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    before = snapshot(&p);

    /* Guest navigation must not reach the stock handler. */
    ev(&co, &p, SL_GUI_COEX_DOWN);
    ev(&co, &p, SL_GUI_COEX_SET);
    ev(&co, &p, SL_GUI_COEX_DOWN);
    ev(&co, &p, SL_GUI_COEX_BACK);
    CHECK(same_platform(&before, &p), "stock state untouched by guest input");
    CHECK(p.menu.input_count == before.menu.input_count,
          "stock input count unchanged by guest input");

    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_OK, "exit");
    CHECK(same_platform(&before, &p), "stock state untouched by exit");
    CHECK_STREQ(co.status, "Stock menu", "back at stock menu");

    /* Stock handler still works after the session. */
    ev(&co, &p, SL_GUI_COEX_DOWN);
    CHECK(p.menu.cursor == before.menu.cursor + 1, "stock input resumes");
    CHECK(p.menu.input_count == before.menu.input_count + 1,
          "stock consumed resumed input");
}

static void test_entry_and_exit(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    printf("entry/exit\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    /* From the shooting screen: no stock menu, no stock key. */
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entry from the shooting screen");
    CHECK(p.menu.input_count == 0 && !p.menu.open, "entry used no stock input");
    ev(&co, &p, SL_GUI_COEX_JUMP);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "JUMP closes the guest");
    CHECK(p.menu.input_count == 0, "the closing JUMP is not a stock key");
    CHECK(co.forced_exits == 0, "a JUMP close is not a forced exit");
    CHECK_STREQ(co.status, "Shooting", "back at the shooting screen");

    /* Canon's playback keeps JUMP. */
    p.playback = 1;
    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_PLAYBACK, "no entry in playback");
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "refused stays stock");
    ev(&co, &p, SL_GUI_COEX_JUMP);
    CHECK(p.jumps == 1 && p.menu.last_input == SL_GUI_COEX_JUMP, "playback JUMP is Canon's");
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK && co.entries == 1,
          "playback JUMP opens nothing");
    CHECK_STREQ(co.status, "Playback", "playback status");
    p.playback = 0;

    /* Over Canon's open menu: covered, not changed. */
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entry over the stock menu");
    CHECK(co.entries == 2, "entry counted");
    CHECK(co.app.screen == SL_GUI_SCREEN_HOME, "starts at home");
    CHECK(co.app.home_focus == 0, "home focus reset");
    CHECK_STREQ(co.status, "Silver Lantern menu", "guest status");

    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_OK, "exit");
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "stock owns again");
    CHECK(p.menu.open, "stock menu still open");
    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_NOT_ACTIVE,
          "second exit refused");
}

static void test_repeated_transitions(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    int i, base, cursor;
    printf("repeated transitions\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    cursor = p.menu.cursor;
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "first entry");
    base = co.entries;

    for (i = 0; i < 64; i++) {
        CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_SL, "in guest");
        CHECK(co.app.screen == SL_GUI_SCREEN_HOME, "home each entry");
        CHECK(co.app.home_focus == 0, "focus reset each entry");

        ev(&co, &p, SL_GUI_COEX_DOWN);
        ev(&co, &p, SL_GUI_COEX_DOWN);
        ev(&co, &p, SL_GUI_COEX_SET);   /* open tile 2 */
        ev(&co, &p, SL_GUI_COEX_SET);   /* open detail */
        ev(&co, &p, SL_GUI_COEX_BACK);  /* detail -> tile */
        ev(&co, &p, SL_GUI_COEX_BACK);  /* tile -> home */
        CHECK(co.app.screen == SL_GUI_SCREEN_HOME, "back at home");

        ev(&co, &p, SL_GUI_COEX_BACK);  /* home -> stock */
        CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "exit each loop");
        CHECK(p.menu.open, "stock menu stays open");
        CHECK(co.status[0] != '\0', "status after exit");
        CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "re-entry each loop");
    }
    CHECK(co.entries == base + 64, "64 more entries");
    CHECK(co.forced_exits == 0, "no forced exits");
    CHECK(p.menu.cursor == cursor, "stock cursor stable");
    CHECK(p.shots == 0 && p.mode == 0, "shooting state stable");
    CHECK(p.shutter == SL_GUI_SHUTTER_IDLE, "shutter stable");
}

static void test_settings_persist_across_sessions(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    sl_gui_item_t *item;
    char vbuf[64];
    printf("settings persist\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");

    ev(&co, &p, SL_GUI_COEX_SET);   /* Emulsion */
    ev(&co, &p, SL_GUI_COEX_SET);   /* Profile detail */
    ev(&co, &p, SL_GUI_COEX_DOWN);  /* next profile */
    item = sl_gui_find_item_mut(&co.app, "emulsion", "profile");
    CHECK(item != NULL, "found profile");
    sl_gui_item_display_value(&co.app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "Velvia 50", "profile changed");

    ev(&co, &p, SL_GUI_COEX_BACK);  /* detail -> tile */
    ev(&co, &p, SL_GUI_COEX_BACK);  /* tile -> home */
    ev(&co, &p, SL_GUI_COEX_BACK);  /* exit */
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "exited");

    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "re-entered");
    CHECK(co.app.screen == SL_GUI_SCREEN_HOME, "fresh home");
    item = sl_gui_find_item_mut(&co.app, "emulsion", "profile");
    sl_gui_item_display_value(&co.app, item, vbuf, sizeof(vbuf));
    CHECK_STREQ(vbuf, "Velvia 50", "setting survived session");
}

static void test_busy_entry_refused(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    platform_snapshot_t before;
    int i;
    printf("busy entry refused\n");
    for (i = 0; i < 2; i++) {
        sl_gui_platform_init(&p);
        sl_gui_coexist_init(&co, &p);
        open_stock_menu(&co, &p);
        p.shutter = i ? SL_GUI_SHUTTER_WRITING : SL_GUI_SHUTTER_EXPOSING;
        before = snapshot(&p);

        CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_BUSY, "busy refused");
        CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "owner unchanged");
        CHECK(co.entries == 0, "no entry counted");
        CHECK(same_platform(&before, &p), "platform unchanged on refusal");
        CHECK_STREQ(co.status, "Busy: shooting in progress", "busy status");

        /* A JUMP the policy passes during the write is Canon's, not an entry. */
        ev(&co, &p, SL_GUI_COEX_JUMP);
        CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK,
              "JUMP while busy stays stock");
        CHECK(co.entries == 0, "still no entry");

        p.shutter = SL_GUI_SHUTTER_IDLE;
        CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_OK, "idle entry works");
    }
}

static void test_already_active_refused(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    platform_snapshot_t before;
    printf("already active refused\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    ev(&co, &p, SL_GUI_COEX_SET);  /* open Emulsion */
    before = snapshot(&p);

    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_ALREADY_ACTIVE,
          "second entry refused");
    CHECK(co.entries == 1, "entry not double counted");
    CHECK(co.app.screen == SL_GUI_SCREEN_TILE, "guest screen preserved");
    CHECK(same_platform(&before, &p), "platform preserved");
}

static void test_guest_fault_releases_display(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    platform_snapshot_t before;
    uint8_t fb[SL_GUI_FB_SIZE];
    int i, changed = 0;
    printf("guest fault\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    ev(&co, &p, SL_GUI_COEX_SET);
    before = snapshot(&p);

    CHECK(sl_gui_coexist_fail(&co, &p, "guest fault") == SL_GUI_COEX_OK,
          "fault accepted");
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "display released");
    CHECK(co.forced_exits == 1, "forced exit counted");
    CHECK(same_platform(&before, &p), "stock state preserved on fault");
    CHECK_STREQ(co.status, "guest fault", "fault status");
    memset(fb, 0x77, sizeof(fb));
    CHECK(sl_gui_coexist_render_rgb(&co, fb) == 0, "no guest render after fault");
    for (i = 0; i < (int)sizeof(fb); i++)
        if (fb[i] != 0x77) { changed = 1; break; }
    CHECK(!changed, "fault leaves stock display untouched");

    CHECK(sl_gui_coexist_fail(&co, &p, "again") == SL_GUI_COEX_NOT_ACTIVE,
          "second fault refused");
    CHECK(co.forced_exits == 1, "forced exit not double counted");

    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_OK, "recovery entry");
    CHECK(co.app.screen == SL_GUI_SCREEN_HOME, "recovery starts at home");
}

static void test_stock_priority_reclaim(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    printf("stock reclaim\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered for MENU");

    ev(&co, &p, SL_GUI_COEX_MENU);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "MENU reclaims");
    CHECK(!p.menu.open, "MENU closed stock menu");
    CHECK(co.forced_exits == 1, "reclaim counted");
    CHECK(p.menu.last_input == SL_GUI_COEX_MENU, "MENU consumed by stock");
    CHECK_STREQ(co.status, "Shooting", "status shooting");

    open_stock_menu(&co, &p);
    p.menu.cursor = 3;
    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_OK, "entered for half");
    ev(&co, &p, SL_GUI_COEX_SHUTTER_HALF);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "half press reclaims");
    CHECK(p.half_pressed == 1, "half press preserved in stock state");
    CHECK(p.menu.open, "half press leaves stock menu open");
    CHECK(p.menu.cursor == 3, "stock cursor preserved");
    CHECK(p.shutter == SL_GUI_SHUTTER_IDLE, "half press does not expose");

    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_OK, "entered for full");
    ev(&co, &p, SL_GUI_COEX_SHUTTER_FULL);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "full press reclaims");
    CHECK(p.shutter == SL_GUI_SHUTTER_EXPOSING, "stock starts exposure");
    CHECK(!p.menu.open, "full press closes stock menu");
    CHECK(p.shots == 0, "exposure not counted before completion");

    ev(&co, &p, SL_GUI_COEX_MENU);
    CHECK(!p.menu.open, "MENU ignored while exposing");
}

static void test_unknown_event(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    sl_gui_screen_t screen;
    printf("unknown event\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    ev(&co, &p, SL_GUI_COEX_SET);
    screen = co.app.screen;

    sl_gui_coexist_event(&co, &p, (sl_gui_coex_event_t)99);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_SL, "owner unchanged");
    CHECK(co.app.screen == screen, "screen unchanged");
    CHECK_STREQ(co.status, "Ignored: 99", "ignored status");

    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_OK, "exit");
    {
        unsigned inputs = p.menu.input_count;
        sl_gui_coexist_event(&co, &p, (sl_gui_coex_event_t)-5);
        CHECK(p.menu.input_count == inputs, "unknown does not reach stock");
        CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "owner stock");
    }
}

typedef struct { uint8_t *rgb; int fills; int spans; } be_ctx_t;
static void be_fill(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    be_ctx_t *t = (be_ctx_t *)ctx;
    int x, y;
    t->fills++;
    for (y = y0; y <= y1; y++) {
        uint8_t *row = t->rgb + ((size_t)y * SL_GUI_WIDTH + x0) * 3u;
        for (x = x0; x <= x1; x++) { *row++ = c.r; *row++ = c.g; *row++ = c.b; }
    }
}
static void be_span(void *ctx, int x, int y, const uint8_t *rgb888, int length) {
    be_ctx_t *t = (be_ctx_t *)ctx;
    t->spans++;
    memcpy(t->rgb + ((size_t)y * SL_GUI_WIDTH + x) * 3u, rgb888,
           (size_t)length * 3u);
}
static void test_backend_gate(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    uint8_t fb[SL_GUI_FB_SIZE];
    be_ctx_t ctx;
    sl_gui_backend_t be;
    printf("backend gate\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);
    open_stock_menu(&co, &p);

    ctx.rgb = fb; ctx.fills = 0; ctx.spans = 0;
    be.ctx = &ctx; be.fill_rect = be_fill; be.blit_span = be_span;
    CHECK(sl_gui_coexist_render(&co, &be) == 0, "backend refused for stock");
    CHECK(ctx.fills == 0 && ctx.spans == 0, "backend untouched for stock");

    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "entered");
    ctx.fills = 0; ctx.spans = 0;
    CHECK(sl_gui_coexist_render(&co, &be) == 1, "backend accepted for guest");
    CHECK(ctx.fills > 0, "guest drew through backend");
}

/* Each assertion below is a negative control in the project's sense: removing
 * the corresponding guard makes it fail. gui/controls.sh checks that. */
static void test_negative_controls(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    platform_snapshot_t before;
    uint8_t fb[SL_GUI_FB_SIZE];
    int i, changed = 0;
    printf("negative controls\n");
    sl_gui_platform_init(&p);
    sl_gui_coexist_init(&co, &p);

    /* No display leak while stock owns the LCD. */
    memset(fb, 0xEE, sizeof(fb));
    CHECK(sl_gui_coexist_render_rgb(&co, fb) == 0, "control: stock render gate");
    for (i = 0; i < (int)sizeof(fb); i++)
        if (fb[i] != 0xEE) { changed = 1; break; }
    CHECK(!changed, "control: stock framebuffer untouched");

    /* No entry during Canon's playback; its JUMP stays Canon's. */
    p.playback = 1;
    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_PLAYBACK,
          "control: playback guard");
    ev(&co, &p, SL_GUI_COEX_JUMP);
    CHECK(p.jumps == 1, "control: playback JUMP reaches Canon");
    p.playback = 0;

    open_stock_menu(&co, &p);
    CHECK(enter_via_jump(&co, &p) == SL_GUI_OWNER_SL, "control: entry");
    before = snapshot(&p);

    /* No stock input or state leak while the guest is active. */
    ev(&co, &p, SL_GUI_COEX_DOWN);
    ev(&co, &p, SL_GUI_COEX_SET);
    CHECK(same_platform(&before, &p), "control: no stock input leak");

    /* Busy entry cannot be forced. */
    CHECK(sl_gui_coexist_exit(&co, &p, NULL) == SL_GUI_COEX_OK,
          "control: exit");
    p.shutter = SL_GUI_SHUTTER_EXPOSING;
    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_BUSY,
          "control: busy guard");
    p.shutter = SL_GUI_SHUTTER_IDLE;
    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_OK,
          "control: re-entry");

    /* JUMP closes the guest and is not handed to the stock side. */
    before = snapshot(&p);
    ev(&co, &p, SL_GUI_COEX_JUMP);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK, "control: JUMP closes");
    CHECK(same_platform(&before, &p), "control: closing JUMP not a stock key");
    CHECK(sl_gui_coexist_enter(&co, &p) == SL_GUI_COEX_OK, "control: entry after JUMP");

    /* Stock control reclaims the display. */
    ev(&co, &p, SL_GUI_COEX_MENU);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK,
          "control: stock reclaim");
}

int main(void) {
    test_init();
    test_display_authority();
    test_display_ownership();
    test_stock_input_preserved();
    test_entry_and_exit();
    test_repeated_transitions();
    test_settings_persist_across_sessions();
    test_busy_entry_refused();
    test_already_active_refused();
    test_guest_fault_releases_display();
    test_stock_priority_reclaim();
    test_unknown_event();
    test_backend_gate();
    test_negative_controls();
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
