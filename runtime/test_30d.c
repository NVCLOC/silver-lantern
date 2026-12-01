/* test_30d.c -- offline tests for the EOS 30D Platform Contract v0.2 adapter.
 *
 * Everything here runs on the host against the emulated 30D services (sl_30d_emu.h):
 * packed 4bpp LCD, MPU key queue, static RAM reserve, CF presence.  The adapter is the same
 * table a camera implementation would provide; passing these tests is [HOST] evidence and
 * says nothing about the camera (AGENTS.md verification tags).
 *
 * Covered: strict initialisation validation, capability-reporting exactness (every
 * unsupported capability off), display bounds/format/stride/context handling and the
 * RGB888 -> packed 4bpp blit, logical input mapping and queue bounds, arena grants and
 * release (leak and double-release behaviour), the storage-disabled path making zero file
 * calls, the unified runtime running over the adapter, and repeated init/shutdown cycles.
 *
 * usage: test_30d     (no files, no arguments; GPLv2, part of Silver Lantern)
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_runtime.h"

#include <stdio.h>
#include <string.h>

static int g_pass, g_fail;
static sl_30d_emu_t emu;
static sl_30d_t ad;
static sl_platform_t pf;
static sl_runtime_t rt;
static uint8_t fb_before[SL_30D_LCD_FB_BYTES];
static uint8_t rgb_expected[SL_GUI_FB_SIZE];
static uint8_t packed_expected[SL_30D_LCD_FB_BYTES];

#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static sl_30d_services_t services(void) { return sl_30d_emu_services(&emu); }

static void setup(void) {
    sl_30d_services_t svc;
    sl_30d_emu_init(&emu);
    svc = services();
    memset(&ad, 0, sizeof(ad));
    if (sl_30d_init(&ad, &svc) != SL_OK) { printf("setup: adapter init failed\n"); return; }
    pf = sl_30d_platform(&ad);
}

static void teardown_all(void) {
    sl_rt_shutdown(&rt);
    sl_30d_shutdown(&ad);
}

static SlCapabilitySet caps(void) {
    SlCapabilitySet c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c);
    pf.get_capabilities(pf.ctx, &c);
    return c;
}

/* The independent half of the display golden: nearest entry in the emulator's live palette,
 * using the adapter's documented 2R+5G+1B metric.  The nibble is an index, not a luma. */
static unsigned test_index(const uint8_t *p) {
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

static void expect_pack(const uint8_t *rgb) {
    memset(packed_expected, 0, sizeof(packed_expected));
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        const uint8_t *src = rgb + (size_t)y * SL_30D_LCD_W * 3;
        uint8_t *row = packed_expected + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = test_index(src + (size_t)x * 3);
            if (x & 1) row[x >> 1] |= (uint8_t)(v << 4);
            else       row[x >> 1] |= (uint8_t)v;
        }
    }
}

static int platform_complete(const sl_platform_t *p) {
    return p->contract_version && p->get_capabilities && p->arena_init && p->arena_release &&
           p->display_present_rect && p->poll_input_event && p->file_open && p->file_close &&
           p->file_read && p->file_write && p->file_read_at && p->file_sync &&
           p->file_exists && p->file_remove && p->log;
}

/* ---- initialisation and shutdown ---- */

static void test_init_failures(void) {
    sl_30d_services_t svc;
    sl_30d_t a;
    memset(&a, 0, sizeof(a));
    sl_30d_emu_init(&emu);
    svc = services();

    CHECK(sl_30d_init(NULL, &svc) == SL_ERR_INVALID_ARG);
    CHECK(sl_30d_init(&a, NULL) == SL_ERR_INVALID_ARG);
    CHECK(!a.running);

    {   /* every required service pointer is really required */
        sl_30d_services_t bad;
        bad = svc; bad.display_begin = NULL; CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.display_end = NULL;   CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.display_owned = NULL; CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.input_pop = NULL;     CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.card_present = NULL;  CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.log = NULL;           CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.reserve_base = NULL;  CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
        bad = svc; bad.reserve_size = NULL;  CHECK(sl_30d_init(&a, &bad) == SL_ERR_INVALID_ARG && !a.running);
    }

    CHECK(sl_30d_init(&a, &svc) == SL_OK && a.running);
    CHECK(a.grants_live == 0 && a.used == 0 && a.high_water == 0);
    CHECK(a.has_cf == 1 && emu.cf_calls == 1);          /* one storage probe, at init */
    CHECK(a.log_lines == 1 && emu.log_lines == 1);
    pf = sl_30d_platform(&a);
    CHECK(platform_complete(&pf));

    CHECK(sl_30d_init(&a, &svc) == SL_ERR_BUSY && a.running);   /* no silent re-init */

    CHECK(sl_30d_shutdown(&a) == SL_OK && !a.running);
    CHECK(sl_30d_shutdown(&a) == SL_OK);                /* idempotent */
    CHECK(sl_30d_shutdown(NULL) == SL_ERR_INVALID_ARG);

    {   /* a stopped adapter withdraws every capability and refuses service */
        SlCapabilitySet c = caps();
        SlArena ar;
        SlFrame f;
        SlInputEvent ev = SL_INPUT_UP;
        uint8_t px[3] = {0, 0, 0};
        CHECK(c.flags == 0 && c.ram_budget_bytes == 0 && c.allocator_mode == SL_ALLOC_NONE);
        CHECK(pf.arena_init(pf.ctx, &ar, 64, SL_ALLOC_CLASS_ARENA) == SL_ERR_UNSUPPORTED);
        f.pixels = px; f.width = 1; f.height = 1; f.stride_bytes = 3; f.format = SL_PIXEL_FMT_RGB888;
        CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_UNSUPPORTED);
        CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_ERR_UNSUPPORTED && ev == SL_INPUT_NONE);
    }

    /* reinit after shutdown starts clean */
    CHECK(sl_30d_init(&a, &svc) == SL_OK && a.used == 0 && a.high_water == 0 && a.grants_live == 0);
    CHECK(sl_30d_shutdown(&a) == SL_OK);

    /* no card: reported, still no filesystem */
    emu.card = 0;
    CHECK(sl_30d_init(&a, &svc) == SL_OK && a.has_cf == 0);
    pf = sl_30d_platform(&a);
    CHECK((caps().storage_flags & (SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE)) == 0);
    CHECK(sl_30d_shutdown(&a) == SL_OK);

    /* a service with an empty reserve is not memory, and is not an error */
    emu.card = 1;
    emu.reserve_size = 0;
    CHECK(sl_30d_init(&a, &svc) == SL_OK && a.reserve == NULL && a.reserve_size == 0);
    pf = sl_30d_platform(&a);
    CHECK(caps().allocator_mode == SL_ALLOC_NONE);
    CHECK(sl_30d_shutdown(&a) == SL_OK);
}

/* ---- capabilities: enabled exactly, disabled explicitly ---- */

static void test_capabilities(void) {
    SlCapabilitySet c;
    setup();
    c = caps();

    CHECK(c.struct_size == sizeof(c));
    CHECK(c.flags == (SL_CAP_DISPLAY | SL_CAP_INPUT | SL_CAP_LOGGING));
    CHECK((c.flags & (SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO)) == 0);
    CHECK((c.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |
                      SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC)) == 0);
    CHECK((c.flags & SL_CAP_TIMING) == 0);

    CHECK(c.display_width == 320 && c.display_height == 240);
    CHECK(c.display_formats == SL_FMT_RGB888);          /* no YUV422, no native LCD guess */
    CHECK(c.display_can_present_partial == 1);

    CHECK(c.has_live_view == 0);                        /* unproven on the 30D */
    CHECK(c.has_full_field_preview == 0);
    CHECK(c.max_preview_fps == 0);

    CHECK(c.raw_width == 3504 && c.raw_height == 2336); /* sensor nominal [DOC], not readout */

    CHECK(c.has_cf == 1);                               /* physical slot only */
    CHECK(c.storage_flags == SL_STORAGE_UPDATER_CONTEXT);
    CHECK((c.storage_flags & (SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                              SL_STORAGE_WRITE_SAFE | SL_STORAGE_ATOMIC_RENAME)) == 0);
    CHECK(c.max_path_bytes == 0);

    CHECK(c.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX);  /* exactly the grant */
    CHECK(c.ram_budget_largest_block == SL_30D_EMU_RESERVE_MAX);
    CHECK(c.allocator_mode == SL_ALLOC_STATIC_ARENA);

    CHECK(c.input_flags == ((1u << SL_INPUT_UP) | (1u << SL_INPUT_DOWN) | (1u << SL_INPUT_SET)));
    CHECK((c.input_flags & (1u << SL_INPUT_MENU)) == 0);   /* R-17 */
    CHECK((c.input_flags & ((1u << SL_INPUT_LEFT) | (1u << SL_INPUT_RIGHT))) == 0);
    CHECK((c.input_flags & ((1u << SL_INPUT_PLAY) | (1u << SL_INPUT_DELETE))) == 0);
    CHECK((c.input_flags & ((1u << SL_INPUT_SHUTTER_HALF) | (1u << SL_INPUT_SHUTTER_FULL))) == 0);
    CHECK(c.tick_ms_resolution == 0);

    teardown_all();

    {   /* a caller with an older struct layout is not written past its size */
        SlCapabilitySet small;
        memset(&small, 0xAA, sizeof(small));
        small.struct_size = 4;
        pf.get_capabilities(pf.ctx, &small);
        CHECK(small.struct_size == 4 && small.flags == 0xAAAAAAAAu);
    }
}

/* ---- display ---- */

static int fb_is(const uint8_t *want) { return memcmp(emu.fb, want, sizeof(emu.fb)) == 0; }

static void test_display(void) {
    static const uint8_t white[3] = {255, 255, 255};
    static const uint8_t black[3] = {0, 0, 0};
    static const uint8_t red[3] = {255, 0, 0};
    static const uint8_t green[3] = {0, 255, 0};
    static const uint8_t blue[3] = {0, 0, 255};
    static const uint8_t grey[3] = {128, 128, 128};
    SlFrame f;
    struct { const uint8_t *px; uint8_t nibble; } colours[] = {
        {white, 0x0F}, {black, 0x00}, {red, 0x04}, {green, 0x09}, {blue, 0x02}, {grey, 0x08}
    };
    unsigned long begins;

    setup();
    CHECK(caps().flags & SL_CAP_DISPLAY);

    /* one pixel at a time, alternating nibbles, on a canary background */
    memset(emu.fb, 0x5A, sizeof(emu.fb));
    for (size_t i = 0; i < sizeof(colours) / sizeof(colours[0]); i++) {
        f.pixels = (void *)colours[i].px; f.width = 1; f.height = 1;
        f.stride_bytes = 3; f.format = SL_PIXEL_FMT_RGB888;
        CHECK(pf.display_present_rect(pf.ctx, &f, (int)i, 0, 1, 1) == SL_OK);
    }
    /* x0 white (low) and x1 black (high) share byte0; x2 red/x3 green byte1; x4 blue/x5 grey byte2 */
    CHECK(emu.fb[0] == 0x0F);
    CHECK(emu.fb[1] == 0x94);
    CHECK(emu.fb[2] == 0x82);
    CHECK(emu.fb[3] == 0x5A && emu.fb[SL_30D_LCD_ROW_BYTES] == 0x5A);   /* untouched */

    /* negative cases: rejected before the display context is taken, framebuffer untouched */
    memcpy(fb_before, emu.fb, sizeof(fb_before));
    begins = emu.display_begin_calls;
    memset(rgb_expected, 0, 20 * 3);                      /* reused as a 20x1 black row */
    f.pixels = rgb_expected; f.width = 20; f.height = 1; f.stride_bytes = 60;
    f.format = SL_PIXEL_FMT_RGB888;
    CHECK(pf.display_present_rect(pf.ctx, &f, 301, 0, 20, 1) == SL_ERR_INVALID_ARG);  /* right edge */
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 240, 20, 1) == SL_ERR_INVALID_ARG);  /* bottom */
    CHECK(pf.display_present_rect(pf.ctx, &f, -1, 0, 20, 1) == SL_ERR_INVALID_ARG);
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, -1, 20, 1) == SL_ERR_INVALID_ARG);
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 21, 1) == SL_ERR_INVALID_ARG);    /* wider than frame */
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 2) == SL_ERR_INVALID_ARG);    /* taller than frame */
    f.stride_bytes = 59;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_INVALID_ARG);    /* stride underflow */
    f.stride_bytes = 60; f.format = SL_PIXEL_FMT_YUV422;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_UNSUPPORTED);    /* not advertised */
    f.format = SL_PIXEL_FMT_RGB888; f.pixels = NULL;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_INVALID_ARG);
    CHECK(pf.display_present_rect(pf.ctx, NULL, 0, 0, 1, 1) == SL_ERR_INVALID_ARG);
    f.pixels = rgb_expected;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 0, 1) == SL_ERR_INVALID_ARG);
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 0) == SL_ERR_INVALID_ARG);
    CHECK(emu.display_begin_calls == begins);             /* no lock taken for a rejected call */
    CHECK(fb_is(fb_before));
    CHECK(ad.present_rejects == 12);

    /* outside a draw context the adapter reports busy, never writes */
    emu.draw_context = 0;
    f.pixels = rgb_expected; f.width = 20; f.height = 1; f.stride_bytes = 60;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_BUSY);
    CHECK(ad.present_busy == 1 && emu.lock_depth == 0 && fb_is(fb_before));
    emu.draw_context = 1;

    /* a display context with the wrong geometry is refused, and the lock is still released */
    emu.stride = 336;
    {
        unsigned long ends = emu.display_end_calls;
        CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_INVALID_ARG);
        CHECK(emu.lock_depth == 0 && emu.display_end_calls == ends + 1);
    }
    CHECK(fb_is(fb_before));
    emu.stride = SL_30D_LCD_STRIDE;

    /* a full frame is accepted, and lands exactly on the packed golden */
    {
        static uint8_t full[SL_GUI_FB_SIZE];
        for (int y = 0; y < SL_30D_LCD_H; y++)
            for (int x = 0; x < SL_30D_LCD_W * 3; x++)
                full[y * SL_30D_LCD_W * 3 + x] = (uint8_t)(x * 3 + y);
        f.pixels = full; f.width = SL_30D_LCD_W; f.height = SL_30D_LCD_H;
        f.stride_bytes = SL_30D_LCD_W * 3;
        CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, SL_30D_LCD_W, SL_30D_LCD_H) == SL_OK);
        expect_pack(full);
        CHECK(fb_is(packed_expected));
    }

    teardown_all();
}

/* ---- normal-operation ownership: window clipping, context loss, stock restore ---- */

static unsigned nibble_at(int x, int y) {
    uint8_t b = emu.fb[(size_t)y * SL_30D_LCD_ROW_BYTES + (size_t)(x >> 1)];
    return (x & 1) ? (b >> 4) : (b & 0x0F);
}

static void test_display_clipping(void) {
    static uint8_t rgb[80 * 80 * 3];
    SlFrame f;
    unsigned long begins;
    int x, y, outside_ok;

    setup();
    sl_30d_emu_stock_pattern(&emu);
    emu.win_x = 40; emu.win_y = 30; emu.win_w = 200; emu.win_h = 120;
    memset(rgb, 255, sizeof(rgb));                     /* white -> the top palette entry */
    f.pixels = rgb; f.width = 80; f.height = 80; f.stride_bytes = 80 * 3;
    f.format = SL_PIXEL_FMT_RGB888;

    begins = emu.display_begin_calls;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 80, 80) == SL_OK);
    CHECK(emu.display_begin_calls == begins + 1);
    CHECK(emu.display_begin_calls == emu.display_end_calls);
    CHECK(ad.present_clipped == 1);

    outside_ok = 1;
    for (y = 0; y < SL_30D_LCD_H; y++)
        for (x = 0; x < SL_30D_LCD_W; x++) {
            int inside = (x >= 40 && x < 80 && y >= 30 && y < 80);
            unsigned stock = emu.stock[(size_t)y * SL_30D_LCD_ROW_BYTES + (size_t)(x >> 1)];
            stock = (x & 1) ? (stock >> 4) : (stock & 0x0F);
            if (inside ? (nibble_at(x, y) != 0x0F) : (nibble_at(x, y) != stock))
                outside_ok = 0;
        }
    CHECK(outside_ok);                                 /* window local, no bleed outside */

    /* fully outside the window: accepted as a no-op, no pixels touched */
    memcpy(fb_before, emu.fb, sizeof(fb_before));
    emu.win_x = 200; emu.win_y = 150; emu.win_w = 100; emu.win_h = 80;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 80, 80) == SL_OK);
    CHECK(fb_is(fb_before));
    CHECK(ad.present_clipped == 2);

    /* partially outside the window on the right/bottom: clipped, never wrapped */
    memset(emu.fb, 0, sizeof(emu.fb));
    emu.win_x = 10; emu.win_y = 10; emu.win_w = 40; emu.win_h = 40;
    CHECK(pf.display_present_rect(pf.ctx, &f, 30, 30, 80, 80) == SL_OK);
    CHECK(nibble_at(10, 10) == 0x00);                  /* left of the window, untouched */
    CHECK(nibble_at(30, 30) == 0x0F);                  /* first clipped pixel */
    CHECK(nibble_at(49, 49) == 0x0F);                  /* last window pixel */
    CHECK(nibble_at(50, 50) == 0x00);                  /* past the window */
    CHECK(ad.present_clipped >= 3);

    /* screen bounds are still rejected before the context is taken */
    begins = emu.display_begin_calls;
    emu.win_x = 0; emu.win_y = 0; emu.win_w = SL_30D_LCD_W; emu.win_h = SL_30D_LCD_H;
    CHECK(pf.display_present_rect(pf.ctx, &f, SL_30D_LCD_W - 10, 0, 80, 80) == SL_ERR_INVALID_ARG);
    CHECK(emu.display_begin_calls == begins);
    teardown_all();
}

static void test_display_palette(void) {
    static const uint8_t colours[5][3] = {
        {0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}
    };
    SlFrame f;
    memset(&f, 0, sizeof(f));
    setup();
    memset(emu.palette, 0, sizeof(emu.palette));
    for (int i = 0; i < 5; i++)
        memcpy(emu.palette + i * 3, colours[i], 3);
    memset(emu.fb, 0, sizeof(emu.fb));
    for (int i = 0; i < 5; i++) {
        f.pixels = (void *)colours[i]; f.width = 1; f.height = 1;
        f.stride_bytes = 3; f.format = SL_PIXEL_FMT_RGB888;
        CHECK(pf.display_present_rect(pf.ctx, &f, i, 0, 1, 1) == SL_OK);
    }
    /* red/green/blue/white pick their exact entries; black stays 0 */
    CHECK(nibble_at(0, 0) == 0);
    CHECK(nibble_at(1, 0) == 1);
    CHECK(nibble_at(2, 0) == 2);
    CHECK(nibble_at(3, 0) == 3);
    CHECK(nibble_at(4, 0) == 4);

    /* control: with the grey ramp the same red is no longer index 1 */
    sl_30d_emu_init(&emu);
    pf = sl_30d_platform(&ad);
    memset(emu.fb, 0, sizeof(emu.fb));
    f.pixels = (void *)colours[1];
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 1, 1) == SL_OK);
    CHECK(nibble_at(0, 0) == 4);
    teardown_all();
}

static void test_display_context_loss(void) {
    static uint8_t rgb[16 * 10 * 3];
    SlFrame f;
    setup();
    memset(rgb, 255, sizeof(rgb));
    f.pixels = rgb; f.width = 16; f.height = 10; f.stride_bytes = 16 * 3;
    f.format = SL_PIXEL_FMT_RGB888;

    memset(emu.fb, 0, sizeof(emu.fb));
    emu.lose_after_rows = 2;                            /* GuiMainTask preempts after 2 rows */
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 16, 10) == SL_ERR_BUSY);
    CHECK(ad.present_busy == 1);
    CHECK(emu.lock_depth == 0 && emu.display_begin_calls == emu.display_end_calls);
    CHECK(nibble_at(0, 0) == 0x0F && nibble_at(0, 1) == 0x0F);
    CHECK(nibble_at(0, 2) == 0x00);                     /* row 2 was never drawn */
    CHECK(emu.rows_drawn == 2);

    /* Canon takes the whole display back: no further draw is accepted */
    sl_30d_emu_take_display(&emu);
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 16, 10) == SL_ERR_BUSY);
    CHECK(ad.present_busy == 2 && emu.lock_depth == 0);

    /* stock redraw restores exactly the pristine screen after a partial SL frame */
    sl_30d_emu_stock_pattern(&emu);
    memcpy(fb_before, emu.stock, sizeof(fb_before));
    memset(rgb, 255, sizeof(rgb));
    emu.lose_after_rows = 3;
    emu.draw_context = 1;
    emu.generation++;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 16, 10) == SL_ERR_BUSY);
    CHECK(memcmp(emu.fb, fb_before, sizeof(fb_before)) != 0);
    CHECK(sl_30d_emu_stock_redraw(&emu) == sizeof(emu.fb));
    CHECK(memcmp(emu.fb, fb_before, sizeof(fb_before)) == 0);
    teardown_all();
}

static void test_display_restore(void) {
    static uint8_t rgb[32 * 16 * 3];
    SlFrame f;
    setup();
    sl_30d_emu_stock_pattern(&emu);
    memcpy(fb_before, emu.stock, sizeof(fb_before));
    memset(rgb, 255, sizeof(rgb));
    f.pixels = rgb; f.width = 32; f.height = 16; f.stride_bytes = 32 * 3;
    f.format = SL_PIXEL_FMT_RGB888;

    CHECK(pf.display_present_rect(pf.ctx, &f, 20, 10, 32, 16) == SL_OK);
    CHECK(memcmp(emu.fb, fb_before, sizeof(fb_before)) != 0);

    /* control: nothing restores the screen unless Canon redraws its own window */
    CHECK(memcmp(emu.fb, fb_before, sizeof(fb_before)) != 0);
    CHECK(sl_30d_emu_stock_redraw(&emu) == sizeof(emu.fb));
    CHECK(memcmp(emu.fb, fb_before, sizeof(fb_before)) == 0);
    teardown_all();
}

/* ---- input ---- */

static void test_input(void) {
    SlInputEvent ev;
    uint32_t ts = 1234;
    setup();

    CHECK(pf.poll_input_event(pf.ctx, NULL, NULL) == SL_ERR_INVALID_ARG);
    CHECK(pf.poll_input_event(pf.ctx, &ev, &ts) == SL_OK && ev == SL_INPUT_NONE && ts == 0);

    sl_30d_emu_key(&emu, 0xAA, 0x02);                     /* Quick Control Dial, 2 detents CW */
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_DOWN);
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_DOWN);
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_NONE);

    sl_30d_emu_key(&emu, 0xAA, 0xFF);                     /* one detent CCW */
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_UP);
    sl_30d_emu_key(&emu, 0xA6, 0x00);                     /* SET */
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_SET);
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_NONE);

    /* unsupported codes decode to nothing; the poll must not stall or invent an event */
    sl_30d_emu_key(&emu, 0xB0, 0x01);
    sl_30d_emu_key(&emu, 0xA0, 0x01);
    sl_30d_emu_key(&emu, 0xBF, 0x01);
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_NONE);
    CHECK(ad.key_messages == 6);

    /* every code in the MPU key class: only dials and SET may produce an event */
    {
        int seen[SL_INPUT_SHUTTER_FULL + 1] = {0}, total = 0;
        for (int code = 0xA0; code <= 0xBF; code++) {
            sl_30d_emu_key(&emu, code, 0x01);
        }
        while (pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev != SL_INPUT_NONE) {
            CHECK(ev > SL_INPUT_NONE && ev <= SL_INPUT_SHUTTER_FULL);
            seen[ev]++;
            total++;
        }
        CHECK(total == 3);                                /* 0xA9, 0xAA (DOWN) and 0xA6 (SET) */
        CHECK(seen[SL_INPUT_DOWN] == 2 && seen[SL_INPUT_SET] == 1);
        CHECK(seen[SL_INPUT_MENU] == 0 && seen[SL_INPUT_LEFT] == 0 && seen[SL_INPUT_RIGHT] == 0);
        CHECK(seen[SL_INPUT_INFO] == 0 && seen[SL_INPUT_PLAY] == 0 && seen[SL_INPUT_DELETE] == 0);
        CHECK(seen[SL_INPUT_SHUTTER_HALF] == 0 && seen[SL_INPUT_SHUTTER_FULL] == 0);
    }

    /* queue bounds: 32 detents fit exactly, a larger spin is deterministically truncated */
    sl_30d_emu_key(&emu, 0xAA, 0x20);
    {
        int n = 0;
        while (pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_DOWN) n++;
        CHECK(n == 32 && ev == SL_INPUT_NONE && ad.events_dropped == 0);
    }
    sl_30d_emu_key(&emu, 0xAA, 0x30);
    {
        int n = 0;
        while (pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_DOWN) n++;
        CHECK(n == SL_30D_EVENT_QUEUE && ev == SL_INPUT_NONE);
        CHECK(ad.events_dropped == 48 - SL_30D_EVENT_QUEUE);
    }

    teardown_all();
    CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_ERR_UNSUPPORTED && ev == SL_INPUT_NONE);
}

/* ---- memory: grants, release, ownership ---- */

/* Every live grant lies inside the reserve, is 8-byte aligned, never overlaps another
 * grant, and `used` is exactly their sum. This is the adapter's ownership invariant: it
 * hands out memory only inside the range the service granted it. */
static int grants_sane(void) {
    size_t sum = 0;
    for (int i = 0; i < SL_30D_MAX_GRANTS; i++) {
        const sl_30d_grant_t *g = &ad.grants[i];
        if (!g->live) continue;
        if (g->size == 0 || g->off > ad.reserve_size || g->size > ad.reserve_size - g->off) return 0;
        if (((uintptr_t)(ad.reserve + g->off) & 7u) != 0) return 0;
        for (int j = i + 1; j < SL_30D_MAX_GRANTS; j++) {
            const sl_30d_grant_t *h = &ad.grants[j];
            if (h->live && g->off < h->off + h->size && h->off < g->off + g->size) return 0;
        }
        sum += g->size;
    }
    return sum == ad.used;
}

static void test_memory(void) {
    SlArena a1, a2, a3, a4, unknown;
    setup();

    CHECK(pf.arena_init(pf.ctx, NULL, 1024, SL_ALLOC_CLASS_ARENA) == SL_ERR_INVALID_ARG);
    CHECK(pf.arena_init(pf.ctx, &a1, 0, SL_ALLOC_CLASS_ARENA) == SL_ERR_INVALID_ARG);
    CHECK(ad.grants_live == 0 && ad.used == 0);

    memset(&a1, 0xAA, sizeof(a1));
    CHECK(pf.arena_init(pf.ctx, &a1, 4096, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK(a1.base == emu.reserve.bytes && a1.size == 4096 && a1.cls == SL_ALLOC_CLASS_ARENA);
    CHECK(ad.grants_live == 1 && ad.used == 4096);

    CHECK(pf.arena_init(pf.ctx, &a2, 8192, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK(a2.base == emu.reserve.bytes + 4096);
    CHECK(ad.grants_live == 2 && ad.used == 4096 + 8192 && ad.high_water == ad.used);

    CHECK(pf.arena_init(pf.ctx, &a3, ad.reserve_size - ad.used + 1, SL_ALLOC_CLASS_ARENA) == SL_ERR_NOMEM);
    CHECK(pf.arena_init(pf.ctx, &a3, ad.reserve_size + 1, SL_ALLOC_CLASS_ARENA) == SL_ERR_NOMEM);
    CHECK(ad.grants_live == 2 && ad.used == 12288);

    pf.arena_release(pf.ctx, &a1);
    CHECK(ad.grants_live == 1 && ad.used == 8192 && a1.base == NULL && a1.size == 0);
    CHECK(pf.arena_init(pf.ctx, &a4, 4096, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK(a4.base == emu.reserve.bytes);                        /* the gap is reused */
    pf.arena_release(pf.ctx, &a2);
    pf.arena_release(pf.ctx, &a4);
    CHECK(ad.grants_live == 0 && ad.used == 0 && ad.high_water == 12288);

    pf.arena_release(pf.ctx, &a1);                        /* double release: no double free */
    CHECK(ad.grants_live == 0 && ad.used == 0);
    memset(&unknown, 0, sizeof(unknown));
    unknown.base = emu.reserve.bytes + 16;                      /* not a grant this adapter made */
    unknown.size = 32;
    pf.arena_release(pf.ctx, &unknown);
    CHECK(ad.grants_live == 0 && ad.used == 0 && grants_sane());

    /* Exact fit: the whole reserve in two grants, then 8 bytes more is refused. */
    {
        SlArena x, y, z;
        CHECK(pf.arena_init(pf.ctx, &x, ad.reserve_size - 1024, SL_ALLOC_CLASS_ARENA) == SL_OK);
        CHECK(pf.arena_init(pf.ctx, &y, 1024, SL_ALLOC_CLASS_ARENA) == SL_OK);
        CHECK(ad.used == ad.reserve_size && grants_sane());
        CHECK(pf.arena_init(pf.ctx, &z, 8, SL_ALLOC_CLASS_ARENA) == SL_ERR_NOMEM);
        pf.arena_release(pf.ctx, &x);
        CHECK(pf.arena_init(pf.ctx, &z, ad.reserve_size - 1024, SL_ALLOC_CLASS_ARENA) == SL_OK);
        CHECK(z.base == emu.reserve.bytes && grants_sane());
        pf.arena_release(pf.ctx, &z);
        pf.arena_release(pf.ctx, &y);
        CHECK(ad.grants_live == 0 && ad.used == 0 && grants_sane());
    }

    /* The grant table is bounded: eight live grants, the ninth fails even with room. */
    {
        SlArena e[SL_30D_MAX_GRANTS], ninth;
        int made = 0;
        for (int i = 0; i < SL_30D_MAX_GRANTS; i++)
            if (pf.arena_init(pf.ctx, &e[i], 8, SL_ALLOC_CLASS_ARENA) == SL_OK) made++;
        CHECK(made == SL_30D_MAX_GRANTS && ad.grants_live == SL_30D_MAX_GRANTS && grants_sane());
        CHECK(pf.arena_init(pf.ctx, &ninth, 8, SL_ALLOC_CLASS_ARENA) == SL_ERR_NOMEM);
        CHECK(ad.grants_live == SL_30D_MAX_GRANTS && grants_sane());
        for (int i = SL_30D_MAX_GRANTS - 1; i >= 0; i--) pf.arena_release(pf.ctx, &e[i]);
        CHECK(ad.grants_live == 0 && ad.used == 0 && grants_sane());
    }

    /* Mixed churn: 256 allocate/release decisions leave no leak and no overlap. */
    {
        SlArena ring[4];
        int live = 0;
        unsigned seed = 12345;
        for (int i = 0; i < 256; i++) {
            seed = seed * 1103515245u + 12345u;
            if (live == 0 || (seed >> 16) % 3u != 0) {
                if (live < 4) {
                    size_t want = 64 + ((seed >> 8) % 1024);
                    if (pf.arena_init(pf.ctx, &ring[live], want, SL_ALLOC_CLASS_ARENA) == SL_OK) live++;
                }
            } else {
                int k = (int)((seed >> 4) % (unsigned)live);
                pf.arena_release(pf.ctx, &ring[k]);
                ring[k] = ring[--live];
            }
            CHECK(grants_sane());
        }
        while (live) pf.arena_release(pf.ctx, &ring[--live]);
        CHECK(ad.grants_live == 0 && ad.used == 0 && ad.high_water <= ad.reserve_size && grants_sane());
    }

    /* ownership: shutdown refuses while memory is still held */
    CHECK(pf.arena_init(pf.ctx, &a1, 1024, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_ERR_BUSY && ad.running && ad.grants_live == 1);
    pf.arena_release(pf.ctx, &a1);
    CHECK(sl_30d_shutdown(&ad) == SL_OK && !ad.running);

    /* no reserve: the adapter is usable, memory is simply not available */
    emu.reserve_size = 0;
    memset(&ad, 0, sizeof(ad));
    {
        sl_30d_services_t svc = services();
        CHECK(sl_30d_init(&ad, &svc) == SL_OK);
    }
    pf = sl_30d_platform(&ad);
    CHECK(pf.arena_init(pf.ctx, &a1, 1024, SL_ALLOC_CLASS_ARENA) == SL_ERR_NOMEM);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
}

/* A service may hand over an unaligned reserve: the adapter trims it, never over-reports. */
static void *unaligned_reserve(void *ctx) {
    (void)ctx;
    return emu.reserve.bytes + 4;
}

static void test_reserve_alignment(void) {
    sl_30d_services_t svc;
    sl_30d_t a;
    SlArena ar;
    sl_30d_emu_init(&emu);
    svc = services();
    svc.reserve_base = unaligned_reserve;
    memset(&a, 0, sizeof(a));
    CHECK(sl_30d_init(&a, &svc) == SL_OK);
    CHECK(a.reserve == emu.reserve.bytes + 8);
    CHECK(a.reserve_size == SL_30D_EMU_RESERVE_MAX - 4);
    pf = sl_30d_platform(&a);
    CHECK(caps().ram_budget_bytes == SL_30D_EMU_RESERVE_MAX - 4);
    CHECK(pf.arena_init(pf.ctx, &ar, 1024, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK((uintptr_t)ar.base % 8u == 0);
    pf.arena_release(pf.ctx, &ar);
    CHECK(sl_30d_shutdown(&a) == SL_OK);
}

/* ---- storage: explicitly disabled ---- */

static void test_storage(void) {
    size_t n = 99;
    sl_file_t fd;
    setup();
    CHECK(caps().max_path_bytes == 0);
    CHECK(emu.cf_calls == 1);

    fd = pf.file_open(pf.ctx, "SLCFG.A", SL_FILE_READ);
    CHECK(fd == SL_ERR_UNSUPPORTED);
    CHECK(pf.file_close(pf.ctx, 0) == SL_ERR_UNSUPPORTED);
    CHECK(pf.file_read(pf.ctx, 0, rgb_expected, 16, &n) == SL_ERR_UNSUPPORTED && n == 0);
    n = 99;
    CHECK(pf.file_write(pf.ctx, 0, rgb_expected, 16, &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(pf.file_read_at(pf.ctx, 0, 0, rgb_expected, 16, &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(pf.file_sync(pf.ctx, 0) == SL_ERR_UNSUPPORTED);
    CHECK(pf.file_exists(pf.ctx, "SLCFG.A") == SL_ERR_UNSUPPORTED);
    CHECK(pf.file_remove(pf.ctx, "SLCFG.A") == SL_ERR_UNSUPPORTED);
    CHECK(ad.file_calls == 8 && ad.unsupported_calls == 8);
    CHECK(emu.cf_calls == 1);                             /* no further card access */
    teardown_all();
}

/* ---- the unified runtime over the adapter ---- */

static void test_runtime(void) {
    setup();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.running);
    if (!rt.running) { teardown_all(); return; }   /* a control may stop it before use */
    CHECK(ad.grants_live == 1 && ad.used == rt.session_bytes);
    CHECK(sl_rt_step(&rt) == SL_OK && rt.frames == 1);
    CHECK(emu.lock_depth == 0 && emu.lock_errors == 0 && emu.lock_max == 1);
    CHECK(emu.display_begin_calls > 0 && emu.display_begin_calls == emu.display_end_calls);
    CHECK(ad.present_rejects == 0);

    /* golden: the emulated LCD holds exactly the packed form of the GUI's RGB frame */
    sl_gui_render_rgb(rt.gui, rgb_expected);
    expect_pack((const uint8_t *)rgb_expected);
    CHECK(fb_is(packed_expected));

    /* input reaches the GUI through the adapter's MPU decode and redraws */
    {
        int focus = rt.gui->home_focus;
        sl_30d_emu_key(&emu, 0xAA, 0x01);
        CHECK(sl_rt_step(&rt) == SL_OK && rt.gui->home_focus == focus + 1 && rt.frames == 2);
        sl_gui_render_rgb(rt.gui, rgb_expected);
        expect_pack((const uint8_t *)rgb_expected);
        CHECK(fb_is(packed_expected));
    }

    /* storage is refused, and the runtime never even asks (capability-gated) */
    CHECK(sl_rt_submit_develop(&rt, "IN.CR2", "OUT.JPG") == SL_ERR_UNSUPPORTED);
    CHECK(ad.file_calls == 0 && emu.cf_calls == 1);

    rt.cfg_dirty = 1;                                     /* a setting changed and cannot be saved */
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_UNSUPPORTED);
    CHECK(ad.file_calls == 0 && emu.cf_calls == 1);       /* still no file or card access */
    CHECK(ad.grants_live == 0 && ad.used == 0 && !rt.running);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(emu.lock_depth == 0 && emu.lock_errors == 0);

    /* a reserve too small for the session is reported, not padded */
    sl_30d_emu_init(&emu);
    emu.ram_budget = emu.reserve_size = 8192;
    {
        sl_30d_services_t svc = services();
        memset(&ad, 0, sizeof(ad));
        CHECK(sl_30d_init(&ad, &svc) == SL_OK);
        pf = sl_30d_platform(&ad);
        CHECK(sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && !rt.running);
        CHECK(ad.grants_live == 0 && ad.used == 0);
        CHECK(sl_30d_shutdown(&ad) == SL_OK);
    }

    /* no reserve: explicit NOMEM, no fabricated budget */
    sl_30d_emu_init(&emu);
    emu.ram_budget = emu.reserve_size = 0;
    {
        sl_30d_services_t svc = services();
        memset(&ad, 0, sizeof(ad));
        CHECK(sl_30d_init(&ad, &svc) == SL_OK);
        pf = sl_30d_platform(&ad);
        CHECK(caps().ram_budget_bytes == 0 && caps().allocator_mode == SL_ALLOC_NONE);
        CHECK(sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && !rt.running);
        CHECK(sl_30d_shutdown(&ad) == SL_OK);
    }

    /* outside a draw context the runtime surfaces the display error but stays consistent */
    setup();
    emu.draw_context = 0;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_step(&rt) == SL_ERR_BUSY);
    CHECK(ad.grants_live == 1 && emu.lock_depth == 0);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);                  /* nothing dirty: nothing to save */
    CHECK(ad.grants_live == 0 && ad.used == 0);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
}

/* Repeated sessions must not accumulate anything: grants, locks and counters stay bounded. */
static void test_cycles(void) {
    size_t session = 0;
    for (int i = 0; i < 100; i++) {
        setup();
        if (sl_rt_init(&rt, &pf) != SL_OK) { CHECK(0); return; }
        session = rt.session_bytes;
        if (sl_rt_step(&rt) != SL_OK) CHECK(0);
        sl_rt_shutdown(&rt);
        if (ad.grants_live != 0 || ad.used != 0 || !sl_rt_idle(&rt) || emu.lock_depth != 0) {
            CHECK(0);
            return;
        }
        if (sl_30d_shutdown(&ad) != SL_OK) { CHECK(0); return; }
    }
    CHECK(ad.grants_live == 0 && ad.used == 0 && ad.high_water == session);
    CHECK(emu.lock_depth == 0 && emu.lock_errors == 0 && emu.lock_max == 1);
    CHECK(session > 0 && session <= SL_30D_EMU_RESERVE_MAX);
}

int main(void) {
    test_init_failures();
    test_capabilities();
    test_display();
    test_display_clipping();
    test_display_palette();
    test_display_context_loss();
    test_display_restore();
    test_input();
    test_memory();
    test_reserve_alignment();
    test_storage();
    test_runtime();
    test_cycles();
    printf("test_30d: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
