/* test_gui_d30.c -- offline tests for the normal-operation GUI display adapter.
 *
 * Everything runs on the host against the SIMULATED 30D services (sl_30d_emu.h) and the
 * real portable GUI model, renderer and display authority.  The adapter is the same code a
 * camera context would call from Canon's window draw callback; passing these tests is
 * [HOST] evidence and says nothing about the camera (AGENTS.md verification tags, R-26).
 *
 * Covered: fail-closed init (missing display triple, missing capture signal, uninitialized
 * authority), the stock-owner gate, the capture gate before and during a frame, a complete
 * frame compared byte-for-byte with an independently mapped golden, clipping to the
 * callback's window (including odd x and the right/bottom edge), ownership loss and
 * capture onset mid-frame (stop, release, return the display), unverified view geometry,
 * close/restore semantics (the adapter never restores Canon's pixels itself; Canon's own
 * redraw does), idempotent close, repeated sessions, and the real coexistence model
 * opening and closing Silver Lantern over the same authority.
 *
 * usage: test_gui_d30     (no files, no arguments; GPLv2, part of Silver Lantern)
 */
#include "sl_gui_d30.h"
#include "sl_30d_emu.h"
#include "sl_gui_coexist.h"

#include <stdio.h>
#include <string.h>

static int g_pass, g_fail;

#define CHECK(c) do { if (c) g_pass++; else { g_fail++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static sl_30d_emu_t emu;
static sl_gui_display_t auth;
static sl_gui_d30_t d30;
static sl_gui_app_t app;
static uint8_t rgb_gold[SL_GUI_FB_SIZE];
static uint8_t pack_gold[SL_30D_LCD_FB_BYTES];
static uint8_t pal_before[SL_30D_PALETTE_ENTRIES * 3];

/* ---- capture signal (the policy's integration point; SIMULATED here) ---- */

static int g_capture;        /* 1 = Canon's capture path is active now */
static int g_capture_after;  /* -1 = never flip; else active after this many calls */
static int g_capture_calls;

static int capture_active(void *ctx) {
    (void)ctx;
    g_capture_calls++;
    if (g_capture_after >= 0 && g_capture_calls > g_capture_after) return 1;
    return g_capture;
}

static void capture_reset(void) {
    g_capture = 0;
    g_capture_after = -1;
    g_capture_calls = 0;
}

/* ---- setup and goldens ---- */

static sl_30d_services_t emu_services(void) {
    return sl_30d_emu_services(&emu);
}

static void setup(void) {
    sl_30d_services_t svc;
    sl_30d_emu_init(&emu);
    sl_30d_emu_stock_pattern(&emu);
    capture_reset();
    memset(&app, 0, sizeof(app));
    sl_gui_init(&app);
    memset(&auth, 0, sizeof(auth));
    sl_gui_display_init(&auth);              /* Canon owns the display */
    memset(&d30, 0, sizeof(d30));
    svc = emu_services();
    CHECK(sl_gui_d30_init(&d30, &svc, capture_active, &auth) == SL_OK);
    memcpy(pal_before, emu.palette, sizeof(pal_before));
}

/* Independent half of the pixel golden: nearest live-palette entry by 2R + 5G + 1B. */
static unsigned index_of(const uint8_t *p) {
    unsigned best = 0, bestd = 0xFFFFFFFFu;
    for (unsigned i = 0; i < SL_30D_PALETTE_ENTRIES; i++) {
        int dr = (int)p[0] - emu.palette[i * 3 + 0];
        int dg = (int)p[1] - emu.palette[i * 3 + 1];
        int db = (int)p[2] - emu.palette[i * 3 + 2];
        unsigned d = 2u * (unsigned)(dr * dr) + 5u * (unsigned)(dg * dg) +
                     (unsigned)(db * db);
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}

/* The canonical frame rendered through the window: stock outside, GUI through the live
 * palette inside.  Starts from Canon's pristine screen, so the comparison also proves the
 * adapter wrote nothing outside the window. */
static void build_gold(int wx, int wy, int ww, int wh) {
    sl_gui_render_rgb(&app, rgb_gold);
    memcpy(pack_gold, emu.stock, sizeof(pack_gold));
    for (int y = wy; y < wy + wh; y++) {
        uint8_t *row = pack_gold + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = wx; x < wx + ww; x++) {
            unsigned v = index_of(rgb_gold + ((size_t)y * SL_GUI_WIDTH + (size_t)x) * 3u);
            uint8_t *b = row + (x >> 1);
            /* Replace the target nibble and keep the other one (RMW at both edges). */
            if (x & 1) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(v << 4));
            else       *b = (uint8_t)((*b & 0xF0u) | (uint8_t)v);
        }
    }
}

static int fb_is(const uint8_t *want) {
    return memcmp(emu.fb, want, sizeof(emu.fb)) == 0;
}

static int fb_is_stock(void) { return fb_is(emu.stock); }

/* ---- tests ---- */

static void test_init_fail_closed(void) {
    sl_30d_services_t svc, bad;
    sl_gui_display_t a, none;
    sl_gui_d30_t t;
    printf("init fail-closed\n");
    sl_30d_emu_init(&emu);
    svc = emu_services();
    sl_gui_display_init(&a);
    memset(&none, 0, sizeof(none));
    capture_reset();

    CHECK(sl_gui_d30_init(NULL, &svc, capture_active, &a) == SL_ERR_INVALID_ARG);
    CHECK(sl_gui_d30_init(&t, NULL, capture_active, &a) == SL_ERR_INVALID_ARG);
    CHECK(sl_gui_d30_init(&t, &svc, NULL, &a) == SL_ERR_INVALID_ARG);
    CHECK(sl_gui_d30_init(&t, &svc, capture_active, NULL) == SL_ERR_INVALID_ARG);
    CHECK(sl_gui_d30_init(&t, &svc, capture_active, &none) == SL_ERR_INVALID_ARG);

    bad = svc; bad.display_begin = NULL;
    CHECK(sl_gui_d30_init(&t, &bad, capture_active, &a) == SL_ERR_INVALID_ARG);
    bad = svc; bad.display_end = NULL;
    CHECK(sl_gui_d30_init(&t, &bad, capture_active, &a) == SL_ERR_INVALID_ARG);
    bad = svc; bad.display_owned = NULL;
    CHECK(sl_gui_d30_init(&t, &bad, capture_active, &a) == SL_ERR_INVALID_ARG);

    /* Init makes no service call and leaves the owner where it was. */
    CHECK(emu.display_begin_calls == 0 && g_capture_calls == 0);
    CHECK(sl_gui_display_owner(&a) == SL_GUI_OWNER_STOCK);
}

static void test_stock_gate(void) {
    uint8_t before[SL_30D_LCD_FB_BYTES];
    printf("stock-owner gate\n");
    setup();
    memcpy(before, emu.fb, sizeof(before));
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_NOT_OWNER);
    CHECK(fb_is(before));
    CHECK(emu.display_begin_calls == 0);
    CHECK(d30.refused_stock == 1 && d30.frames == 0);
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
}

static void test_capture_gate(void) {
    uint8_t before[SL_30D_LCD_FB_BYTES];
    printf("capture gate before the frame\n");
    setup();
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    memcpy(before, emu.fb, sizeof(before));
    g_capture = 1;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_CAPTURING);
    CHECK(fb_is(before));
    CHECK(emu.display_begin_calls == 0);          /* no context was entered */
    CHECK(d30.refused_capture == 1);
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);  /* photography first */

    g_capture = 0;
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_PRESENTED);
}

static void test_full_frame(void) {
    printf("complete frame\n");
    setup();
    build_gold(0, 0, SL_30D_LCD_W, SL_30D_LCD_H);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_NOT_OWNER);  /* still Canon's */
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_PRESENTED);
    CHECK(fb_is(pack_gold));
    CHECK(d30.frames == 1 && d30.lost_frames == 0);
    CHECK(emu.lock_depth == 0 && emu.lock_errors == 0);
    CHECK(emu.display_begin_calls == 1 && emu.display_end_calls == 1);
    CHECK(memcmp(emu.palette, pal_before, sizeof(pal_before)) == 0);  /* never written */
}

static void test_window_clip(void) {
    printf("clip to the callback window\n");
    /* A window wholly inside the context, at an odd x so both nibbles are in play. */
    setup();
    emu.win_x = 21; emu.win_y = 13; emu.win_w = 121; emu.win_h = 79;
    build_gold(21, 13, 121, 79);
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_PRESENTED);
    CHECK(fb_is(pack_gold));
    CHECK(d30.clipped_rects > 0);
    CHECK(emu.lock_depth == 0);

    /* The right/bottom edge is inside the context, so it is accepted and clipped. */
    setup();
    emu.win_x = SL_30D_LCD_W - 120; emu.win_y = SL_30D_LCD_H - 80;
    emu.win_w = 120; emu.win_h = 80;
    build_gold(emu.win_x, emu.win_y, 120, 80);
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_PRESENTED);
    CHECK(fb_is(pack_gold));
}

static void test_row_loss(void) {
    uint8_t before[SL_30D_LCD_FB_BYTES];
    unsigned long begins;
    printf("ownership lost mid-frame\n");
    setup();
    emu.lose_after_rows = 3;               /* rows 1..3 are granted, row 4 is not */
    memcpy(before, emu.fb, sizeof(before));
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_LOST);
    CHECK(emu.rows_drawn == 3);            /* exactly the rows the gate granted */
    CHECK(!fb_is(before));                 /* it drew the rows it was allowed */
    CHECK(emu.lock_depth == 0 && emu.lock_errors == 0);
    CHECK(emu.display_begin_calls == emu.display_end_calls);
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
    CHECK(d30.lost_frames == 1 && d30.frames == 0);

    begins = emu.display_begin_calls;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_NOT_OWNER);
    CHECK(emu.display_begin_calls == begins);              /* no further context */
}

static void test_capture_midframe(void) {
    printf("capture onset mid-frame\n");
    setup();
    g_capture_after = 5;      /* call 1 is the pre-check; rows pass on calls 2..5 */
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_LOST);
    CHECK(emu.rows_drawn == 4);                            /* row 5 was never written */
    CHECK(emu.lock_depth == 0 && emu.lock_errors == 0);
    CHECK(emu.display_begin_calls == emu.display_end_calls);
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
    CHECK(d30.lost_frames == 1);
}

static void test_bad_views(void) {
    uint8_t before[SL_30D_LCD_FB_BYTES];
    printf("unverified view geometry\n");
    setup();
    memcpy(before, emu.fb, sizeof(before));
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);

    emu.stride = SL_30D_LCD_W / 2;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_INVALID);
    emu.stride = SL_30D_LCD_STRIDE;

    emu.ctx_w = 160;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_INVALID);
    emu.ctx_w = SL_30D_LCD_W;

    emu.win_w = 0;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_INVALID);
    emu.win_w = SL_30D_LCD_W;

    emu.win_x = SL_30D_LCD_W - 10; emu.win_w = 40;         /* overhangs the context */
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_INVALID);
    emu.win_x = 0; emu.win_w = SL_30D_LCD_W;

    CHECK(fb_is(before));
    CHECK(d30.bad_views == 4);
    CHECK(emu.lock_depth == 0 && emu.display_begin_calls == emu.display_end_calls);

    /* Outside a Canon draw callback the service refuses, and the adapter touches nothing. */
    emu.draw_context = 0;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_INVALID);
    CHECK(d30.context_errors == 1);
    CHECK(fb_is(before));
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_SL);  /* no loss was claimed */
    emu.draw_context = 1;
}

static void test_close_restore(void) {
    unsigned long begins;
    printf("close and stock restore\n");
    setup();
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_PRESENTED);
    CHECK(!fb_is_stock());                       /* Silver Lantern is on the LCD */

    sl_gui_d30_close(&d30, "user");
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
    CHECK(d30.closes == 1);

    begins = emu.display_begin_calls;
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_NOT_OWNER);
    CHECK(emu.display_begin_calls == begins);     /* nothing entered */
    CHECK(d30.refused_closed == 1);

    /* Even if something re-granted the display, a closed adapter never draws again. */
    CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_NOT_OWNER);
    CHECK(emu.display_begin_calls == begins);

    /* The adapter does not restore Canon's pixels itself: its frame is still there. */
    CHECK(!fb_is_stock());
    /* Canon's own redraw of its stock window restores it byte for byte. */
    CHECK(sl_30d_emu_stock_redraw(&emu) == sizeof(emu.fb));
    CHECK(fb_is_stock());

    /* Idempotent. */
    sl_gui_d30_close(&d30, NULL);
    sl_gui_d30_close(&d30, "again");
    CHECK(d30.closes == 3);
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
}

static void test_repeated_sessions(void) {
    printf("repeated sessions\n");
    for (int i = 0; i < 16; i++) {
        setup();
        CHECK(sl_gui_display_grant(&auth, SL_GUI_OWNER_SL) == 1);
        CHECK(sl_gui_d30_present(&d30, &app) == SL_GUI_D30_PRESENTED);
        sl_gui_d30_close(&d30, "cycle");
        CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
        CHECK(sl_30d_emu_stock_redraw(&emu) == sizeof(emu.fb));
        CHECK(emu.lock_depth == 0 && emu.lock_errors == 0);
    }
    CHECK(emu.display_begin_calls == emu.display_end_calls);
}

static void test_coexist_lifecycle(void) {
    sl_gui_platform_t p;
    sl_gui_coexist_t co;
    unsigned long begins;
    printf("coexistence model lifecycle\n");
    setup();
    sl_gui_platform_init(&p);
    sl_gui_coexist_init_with_display(&co, &p, &auth);
    CHECK(sl_gui_display_owner(&auth) == SL_GUI_OWNER_STOCK);
    CHECK(sl_gui_d30_present(&d30, &co.app) == SL_GUI_D30_NOT_OWNER);

    /* Canon's menu: MENU, five detents to the Silver Lantern item, SET. */
    sl_gui_coexist_event(&co, &p, SL_GUI_COEX_MENU);
    for (int i = 0; i < SL_GUI_STOCK_SL_ITEM; i++)
        sl_gui_coexist_event(&co, &p, SL_GUI_COEX_DOWN);
    sl_gui_coexist_event(&co, &p, SL_GUI_COEX_SET);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_SL);

    CHECK(sl_gui_d30_present(&d30, &co.app) == SL_GUI_D30_PRESENTED);
    CHECK(!fb_is_stock());

    /* A capture started while the menu is open stops the frame and returns the screen. */
    g_capture = 1;
    CHECK(sl_gui_d30_present(&d30, &co.app) == SL_GUI_D30_CAPTURING);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK);
    g_capture = 0;

    /* Canon's controls reclaim the display; the adapter follows the one authority. */
    sl_gui_coexist_event(&co, &p, SL_GUI_COEX_MENU);
    CHECK(sl_gui_coexist_owner(&co) == SL_GUI_OWNER_STOCK);
    begins = emu.display_begin_calls;
    CHECK(sl_gui_d30_present(&d30, &co.app) == SL_GUI_D30_NOT_OWNER);
    CHECK(emu.display_begin_calls == begins);

    CHECK(sl_30d_emu_stock_redraw(&emu) == sizeof(emu.fb));
    CHECK(fb_is_stock());
}

int main(void) {
    test_init_fail_closed();
    test_stock_gate();
    test_capture_gate();
    test_full_frame();
    test_window_clip();
    test_row_loss();
    test_capture_midframe();
    test_bad_views();
    test_close_restore();
    test_repeated_sessions();
    test_coexist_lifecycle();

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
