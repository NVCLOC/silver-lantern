/* ft_entry.c - the freestanding Silver Lantern runtime's entry and verification scenario.
 *
 * This is the ONE freestanding ARM runtime image: the portable product (coexistence policy,
 * runtime, 30D adapter, file adapter, arbiter, key decoders, the canonical GUI, the frozen
 * engine) over the emulated 30D service body.  It links -nostdlib with the target support in
 * this directory: no newlib, no crt0, no libc, no libm, no semihosting.
 *
 * The entry is a harness, not the product and not a second GUI: it plays Canon's tasks
 * (MainCtrl key dispatch including JUMP, CANON_READY, the 0x5C power handler) through the
 * product's own entry points and checks the runtime.  Unsupported
 * features are disabled by construction: there is no card and no file service in this image,
 * so the concurrent policy withholds every file capability and the canonical GUI reports
 * Live View and Fusion unavailable.  No updater-context GUI and no photography feature is
 * added.
 *
 * The transcript and one canonical LCD frame (P6 after ---FRAME---) are written to the
 * verification console.  docs/FREESTANDING_RUNTIME.md, tools/freestanding_check.py.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "color.h"
#include "film.h"
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_coexist.h"
#include "sl_gui.h"
#include "sl_gui_coexist.h"
#include "sl_gui_display.h"
#include "sl_input.h"
#include "sl_input_30d.h"
#include "sl_runtime.h"
#include "ft_support.h"

#if defined(__arm__) && !defined(__SOFTFP__)
#error "the freestanding runtime must be built -mfloat-abi=soft (no VFP assumption)"
#endif

#define FT_PPM_HEADER "---FRAME---\n"

static sl_30d_emu_t g_emu;          /* SIMULATED 30D services (device state, never ships) */
static sl_gui_platform_t g_stock;   /* SIMULATED Canon stock menu and shutter */
static sl_gui_coexist_t g_co;       /* SIMULATED Canon side sharing the display authority */
static sl_30d_t g_ad;               /* the 30D adapter */
static sl_platform_t g_pf;          /* the adapter's contract table */
static sl_cx_t g_cx;                /* the coexistence policy and its runtime session */

static unsigned g_checks;
static int g_fail;

#if !defined(__arm__) || defined(SL_FT_HOST)
/* The host reference has no linker-script stack; its guard models the image's guard. */
static uint32_t g_host_guard[16];
#endif

static void check(int ok, const char *what) {
    g_checks++;
    g_fail |= !ok;
    sl_ft_printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
}

static int sl_owns(void) {
    return sl_gui_display_owner(sl_cx_display(&g_cx)) == SL_GUI_OWNER_SL;
}

static unsigned long card_calls(void) { return g_emu.cf_calls; }

/* ---- A0: the freestanding image set itself up ---------------------------------------- */

static volatile uint32_t g_data_sentinel = 0x5A5AA5A5u;
static volatile uint32_t g_bss_sentinel;
static const volatile uint32_t g_ro_sentinel = 0xC3C33C3Cu;

static int probe_data(void) { return g_data_sentinel == 0x5A5AA5A5u; }
static int probe_bss(void) { return g_bss_sentinel == 0u; }
static int probe_ro(void) { return g_ro_sentinel == 0xC3C33C3Cu; }
static int (*const g_probe_table[])(void) = { probe_data, probe_bss, probe_ro };

static int stack_guard_intact(void) {
#if defined(__arm__) && !defined(SL_FT_HOST)
    const uint32_t *p = (const uint32_t *)__stack_guard_start;
    const uint32_t *end = (const uint32_t *)__stack_guard_end;
#else
    const uint32_t *p = g_host_guard;
    const uint32_t *end = g_host_guard + 16;
#endif
    for (; p < end; p++)
        if (*p != 0xA5A5A5A5u) return 0;
    return 1;
}

static void stack_guard_arm(void) {
#if defined(__arm__) && !defined(SL_FT_HOST)
    uint32_t *p = (uint32_t *)__stack_guard_start;
    uint32_t *end = (uint32_t *)__stack_guard_end;
#else
    uint32_t *p = g_host_guard;
    uint32_t *end = g_host_guard + 16;
#endif
    for (; p < end; p++) *p = 0xA5A5A5A5u;
}

static size_t stack_bytes(void) {
#if defined(__arm__) && !defined(SL_FT_HOST)
    return (size_t)(__stack_top - __stack_bottom);
#else
    return (size_t)SL_FT_STACK_BYTES;   /* host reference: the image's declared budget */
#endif
}

static void gate_image(void) {
    int all = 1;
    for (size_t i = 0; i < sizeof(g_probe_table) / sizeof(g_probe_table[0]); i++)
        if (g_probe_table[i]() != 1) all = 0;
    sl_ft_printf("A0 image\n");
    check(probe_data(), ".data readable at its link address");
    check(probe_bss(), ".bss zeroed by _start (no crt0, no libc)");
    check(probe_ro(), ".rodata readable");
    check(all, "indirect calls through a const function table");
    check(stack_guard_intact(), "declared stack did not overflow its guard");
    check(sizeof(sl_status_t) == 4 && sizeof(sl_contract_version_t) == 4,
          "contract types keep their 32-bit ABI");
    check(stack_bytes() == SL_FT_STACK_BYTES, "the runtime stack is the declared 8 KiB region");
}

/* ---- the emulated world -------------------------------------------------------------- */

/* No card and no file service: storage is not simulated in this image.  The adapter reports
 * the context as it is and the concurrent policy withholds every file capability. */
static int world_up(void) {
    sl_30d_services_t svc;
    memset(&g_emu, 0, sizeof(g_emu));
    memset(&g_ad, 0, sizeof(g_ad));
    memset(&g_pf, 0, sizeof(g_pf));
    memset(&g_cx, 0, sizeof(g_cx));
    memset(&g_stock, 0, sizeof(g_stock));
    memset(&g_co, 0, sizeof(g_co));

    sl_30d_emu_init(&g_emu);
    g_emu.card = 0;                  /* unsupported: no storage in the freestanding runtime */
    g_emu.verbose = 0;
    sl_30d_emu_stock_pattern(&g_emu);

    svc = sl_30d_emu_services(&g_emu);   /* fio is zeroed: no filesystem service */
    if (sl_30d_init(&g_ad, &svc) != SL_OK) return 0;
    g_pf = sl_30d_platform(&g_ad);
    sl_gui_platform_init(&g_stock);
    (void)sl_gui_coexist_init(&g_co, &g_stock);
    sl_cx_init_with_display(&g_cx, &g_pf, sl_gui_coexist_display(&g_co));
    sl_30d_bind_display(&g_ad, sl_cx_display(&g_cx));   /* SL-017 wiring */
    return 1;
}

static void world_down(void) {
    if (g_cx.rt.running) sl_rt_shutdown(&g_cx.rt);
    if (g_ad.running) sl_30d_shutdown(&g_ad);
}

static int clean(void) {
    return !g_cx.rt.running && g_ad.grants_live == 0 && g_ad.used == 0 &&
           g_emu.lock_depth == 0 && g_emu.lock_errors == 0 &&
           g_emu.display_begin_calls == g_emu.display_end_calls;
}

static sl_gui_coex_event_t coex_of(SlInputEvent ev) {
    switch (ev) {
    case SL_INPUT_UP:   return SL_GUI_COEX_UP;
    case SL_INPUT_DOWN: return SL_GUI_COEX_DOWN;
    case SL_INPUT_SET:  return SL_GUI_COEX_SET;
    default:            return SL_GUI_COEX_MENU;
    }
}

/* MainCtrl's dispatch (docs/NORMAL_INPUT_30D.md): SL's filter sees navigation first; what it
 * passes goes to Canon's stock handler.  JUMP goes to sl_cx_jump, which opens and closes SL;
 * a JUMP it passes (Canon's playback) is Canon's. */
static int mainctrl_key(int code, int param) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    int taken = 0;
    if (k.kind == SL_30D_KEY_JUMP) {
        if (sl_cx_jump(&g_cx, g_stock.playback)) return 1;
        (void)sl_gui_coexist_event(&g_co, &g_stock, SL_GUI_COEX_JUMP);
        return 0;
    }
    if (k.kind != SL_30D_KEY_NAV) {
        if (sl_owns()) {
            sl_gui_coexist_revoke(&g_co, &g_stock, "Canon key");
            sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);
        }
        return 0;
    }
    for (int i = 0; i < k.count; i++) {
        if (sl_cx_filter_key(&g_cx, k.event)) { taken++; continue; }
        (void)sl_gui_coexist_event(&g_co, &g_stock, coex_of(k.event));
    }
    return taken;
}

/* One JUMP press opens SL; the next one closes it. */
static void enter_sl(void) { (void)mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1); }
static void exit_sl(void) { (void)mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1); }

/* ---- the canonical GUI frame on the packed LCD --------------------------------------- */

static unsigned palette_index(const uint8_t *p) {
    unsigned best = 0, bestd = 0xFFFFFFFFu;
    for (unsigned i = 0; i < SL_30D_PALETTE_ENTRIES; i++) {
        int dr = (int)p[0] - g_emu.palette[i * 3 + 0];
        int dg = (int)p[1] - g_emu.palette[i * 3 + 1];
        int db = (int)p[2] - g_emu.palette[i * 3 + 2];
        unsigned d = 2u * (unsigned)(dr * dr) + 5u * (unsigned)(dg * dg) + (unsigned)(db * db);
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}

/* The expected final frame, packed exactly as the 30D adapter packs it: even x in the low
 * nibble, odd x in the high nibble.  The renderer draws in passes (background, panels, text);
 * the LCD holds only the final composite, so the oracle accumulates passes and compares once. */
static uint8_t g_expect[SL_30D_LCD_FB_BYTES];
typedef struct { unsigned pixels; } cmp_t;

static void expect_pixel(cmp_t *c, int x, int y, const uint8_t *rgb) {
    size_t o;
    unsigned idx;
    uint8_t *b;
    if (x < 0 || y < 0 || x >= SL_30D_LCD_W || y >= SL_30D_LCD_H) return;
    o = (size_t)y * SL_30D_LCD_ROW_BYTES + (size_t)(x >> 1);
    b = &g_expect[o];
    idx = palette_index(rgb);
    if (x & 1) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(idx << 4));
    else       *b = (uint8_t)((*b & 0xF0u) | (uint8_t)idx);
    c->pixels++;
}

static void cmp_fill(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t col) {
    uint8_t rgb[3];
    rgb[0] = col.r; rgb[1] = col.g; rgb[2] = col.b;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) expect_pixel(ctx, x, y, rgb);
}

static void cmp_span(void *ctx, int x, int y, const uint8_t *rgb888, int length) {
    for (int i = 0; i < length; i++) expect_pixel(ctx, x + i, y, rgb888 + (size_t)i * 3u);
}

/* Render the canonical GUI through its own backend into the expected packed frame and require
 * the presented LCD to equal it after the whole render.  No RGB framebuffer is allocated. */
static int lcd_matches_gui(char *why, size_t cap) {
    cmp_t c;
    sl_gui_backend_t be;
    unsigned bad = 0, first_x = 0, first_y = 0, want = 0, got = 0;
    if (!g_cx.rt.running || !g_cx.rt.gui) {
        snprintf(why, cap, "no running GUI");
        return 0;
    }
    c.pixels = 0;
    memset(g_expect, 0, sizeof(g_expect));
    be.ctx = &c;
    be.fill_rect = cmp_fill;
    be.blit_span = cmp_span;
    sl_gui_render(g_cx.rt.gui, &be);
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            size_t o = (size_t)y * SL_30D_LCD_ROW_BYTES + (size_t)(x >> 1);
            unsigned wv = (x & 1) ? (unsigned)(g_expect[o] >> 4) : (unsigned)(g_expect[o] & 0x0Fu);
            unsigned gv = (x & 1) ? (unsigned)(g_emu.fb[o] >> 4) : (unsigned)(g_emu.fb[o] & 0x0Fu);
            if (wv != gv) {
                if (!bad) { first_x = (unsigned)x; first_y = (unsigned)y; want = wv; got = gv; }
                bad++;
            }
        }
    }
    snprintf(why, cap, "bad=%u/%u first=(%u,%u) want=%u got=%u drawn=%u",
             bad, (unsigned)(SL_30D_LCD_W * SL_30D_LCD_H), first_x, first_y, want, got,
             c.pixels);
    return bad == 0 && c.pixels >= (unsigned)(SL_30D_LCD_W * SL_30D_LCD_H);
}

/* Check a condition together with the frame comparison and report the LCD detail. */
static void check_lcd(int cond, const char *what) {
    char why[160], msg[288];
    int m = lcd_matches_gui(why, sizeof(why));
    snprintf(msg, sizeof(msg), "%s [%s]", what, why);
    check(cond && m, msg);
}

/* The LCD as the panel shows it, through the live palette.  Harness observation only. */
static void emit_frame(void) {
    static uint8_t row[SL_30D_LCD_W * 3u];
    char hdr[32];
    int n = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", SL_30D_LCD_W, SL_30D_LCD_H);
    sl_ft_console_str(FT_PPM_HEADER);
    sl_ft_console_write(hdr, (size_t)n);
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        const uint8_t *src = g_emu.fb + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = (x & 1) ? (unsigned)(src[x >> 1] >> 4) : (unsigned)(src[x >> 1] & 0x0Fu);
            memcpy(row + (size_t)x * 3u, g_emu.palette + v * 3u, 3);
        }
        sl_ft_console_write((const char *)row, sizeof(row));
    }
}

/* ---- one-time table digests: pow accuracy is measured, not asserted ------------------ */

static uint32_t fnv1a(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint32_t h = 2166136261u;
    while (n--) { h ^= *b++; h *= 16777619u; }
    return h;
}

static void gate_tables(void) {
    sl_profile_t p;
    sl_film_t f;
    static fx_t lut[256];   /* 1 KiB, harness only: keep the verification stack shallow */

    sl_ft_printf("TABLES (pow exercised only at compile time)\n");
    sl_color_init();
    for (int i = 0; i < 256; i++) lut[i] = sl_srgb8_to_linear((uint8_t)i);
    sl_ft_printf("  digest srgb_to_linear=%08X\n", (unsigned)fnv1a(lut, sizeof(lut)));
    for (int i = 0; i < 4096; i++) lut[i & 255] = sl_linear_to_srgb8((fx_t)(i * (FX_ONE / 4095)));
    sl_ft_printf("  digest linear_to_srgb=%08X\n", (unsigned)fnv1a(lut, sizeof(lut)));

    sl_profile_defaults(&p);
    sl_film_compile(&f, &p);
    sl_ft_printf("  digest film_neutral=%08X\n",
           (unsigned)(fnv1a(f.tone, sizeof(f.tone)) ^ fnv1a(&f.push_gain, sizeof(f.push_gain))));
    p.contrast = (fx_t)(1.2 * FX_ONE);
    p.shadow_lift = (fx_t)(0.3 * FX_ONE);
    p.highlight_soft = (fx_t)(0.6 * FX_ONE);
    p.push_pull = FX_ONE / 2;
    sl_film_compile(&f, &p);
    sl_ft_printf("  digest film_toned=%08X\n",
           (unsigned)(fnv1a(f.tone, sizeof(f.tone)) ^ fnv1a(&f.push_gain, sizeof(f.push_gain))));
    check(1, "table digests recorded (compared with the host reference run)");
}

/* ---- A1: initialisation -------------------------------------------------------------- */

static void gate_init(void) {
    SlCapabilitySet base, seen;
    unsigned long begins, calls;

    sl_ft_printf("A1 initialisation\n");
    check(world_up(), "adapter initialised over SIMULATED 30D services");
    check(!g_ad.has_cf && !g_ad.has_fs && card_calls() == 1,
          "no card: one presence probe, no filesystem mounted (storage disabled)");

    memset(&base, 0, sizeof(base));
    base.struct_size = sizeof(base);
    g_pf.get_capabilities(g_pf.ctx, &base);
    check(g_pf.contract_version(g_pf.ctx).major == 0 &&
              g_pf.contract_version(g_pf.ctx).minor == 2, "contract version is 0.2");
    check(!base.has_live_view && !base.has_full_field_preview && base.max_preview_fps == 0 &&
              !(base.flags & SL_CAP_TIMING),
          "no Live View, preview, fps or timing service is claimed");
    check(base.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX &&
              base.allocator_mode == SL_ALLOC_STATIC_ARENA,
          "RAM budget is exactly the SIMULATED 64 KiB reserve, nothing more");

    memset(&seen, 0, sizeof(seen));
    seen.struct_size = sizeof(seen);
    g_cx.pf.get_capabilities(g_cx.pf.ctx, &seen);
    check((seen.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_READ_AT |
                         SL_CAP_FILE_SEEK | SL_CAP_FILE_SYNC | SL_CAP_FILE_CREATE_EXCL)) == 0 &&
              seen.max_path_bytes == 0 && !(seen.storage_flags & SL_STORAGE_FS_MOUNTED),
          "the policy withholds every file capability and the storage namespace (R-29)");

    check(g_cx.state == SL_CX_WAIT_CANON, "policy starts in WAIT_CANON");
    begins = g_emu.display_begin_calls;
    calls = card_calls();
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_ad.grants_live == 0 &&
              g_emu.display_begin_calls == begins && card_calls() == calls,
          "WAIT_CANON step touches no display, memory or card");
    check(mainctrl_key(0xA0, 1) == 0 && mainctrl_key(0xA6, 0) == 0,
          "keys before Canon is up stay Canon's");
    check(mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1) == 0 && g_cx.state == SL_CX_WAIT_CANON,
          "no SL entry before Canon is up");
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    check(g_cx.state == SL_CX_BACKGROUND && !sl_owns(),
          "CANON_READY: background, Canon owns the display");
}

/* ---- A2/A3: Canon's menus and the canonical Silver Lantern GUI ----------------------- */

static void gate_menu(void) {
    sl_gui_stock_menu_t before;
    const sl_gui_item_t *fusion, *lv;
    int focus;
    unsigned long frames;

    sl_ft_printf("A2 stock menus\n");
    g_stock.menu.open = 0;
    check(mainctrl_key(0xA0, 1) == 0 && g_stock.menu.open,
          "MENU (0xA0) opens Canon's menu; SL takes nothing");
    {
        int cursor = g_stock.menu.cursor;
        check(mainctrl_key(0xAA, 1) == 0 && g_stock.menu.cursor == cursor + 1,
              "Quick Control Dial (0xAA) moves Canon's cursor");
        check(mainctrl_key(0xA1, 0) == 0 && mainctrl_key(0xA4, 0) == 0 &&
                  mainctrl_key(0xA9, 1) == 0,
              "INFO, PLAY and the Main Dial stay Canon's");
    }
    g_stock.playback = 1;
    check(mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1) == 0 && g_stock.jumps == 1 && !sl_owns() &&
              g_cx.state == SL_CX_BACKGROUND,
          "JUMP (0xA2) in playback is Canon's image jump; SL stays closed");
    g_stock.playback = 0;
    check(g_ad.present_calls == 0 && g_emu.display_begin_calls == 0,
          "SL draws nothing while Canon owns the screen");

    sl_ft_printf("A3 canonical Silver Lantern menu\n");
    before = g_stock.menu;
    enter_sl();
    check(sl_owns() && g_cx.state == SL_CX_FOREGROUND && g_stock.menu.input_count ==
              before.input_count,
          "one JUMP (0xA2) hands SL the display; Canon sees no key");
    check(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS && g_cx.rt.running &&
              g_cx.sessions == 1 && g_ad.grants_live == 1,
          "session opened with one arena inside the reserve");
    check(g_ad.present_calls > 0 && g_ad.present_rejects == 0,
          "SL menu presented row by row with no rejected row");
    check_lcd(1, "the LCD equals the canonical GUI frame through the live palette");

    focus = g_cx.rt.gui->home_focus;
    frames = g_cx.rt.frames;
    check(mainctrl_key(0xAA, 1) == 1, "Quick Control Dial is SL's while SL owns the screen");
    (void)sl_cx_iterate(&g_cx);
    check_lcd(g_cx.rt.gui->home_focus == focus + 1 && g_cx.rt.frames == frames + 1,
              "one detent moves focus once and redraws once");
    check(mainctrl_key(0xA6, 0) == 1, "SET is SL's while SL owns the screen");
    (void)sl_cx_iterate(&g_cx);
    check_lcd(g_cx.rt.gui->screen == SL_GUI_SCREEN_TILE, "SET opens the focused tile screen");
    check(mainctrl_key(0xA0, 1) == 1, "MENU is SL's BACK inside SL's menu");
    (void)sl_cx_iterate(&g_cx);
    check_lcd(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME, "MENU returns to SL's home screen");

    fusion = sl_gui_find_item(g_cx.rt.gui, "fusion", "fusion_mode");
    lv = sl_gui_find_item(g_cx.rt.gui, "system", "live_view_cap");
    check(!g_cx.rt.gui->live_view.supported && g_cx.rt.gui->live_view.reason != NULL &&
              g_cx.rt.gui->capabilities[SL_GUI_CAP_LIVE_VIEW] == 0 && lv != NULL,
          "Live View is disabled with a reason");
    check(fusion && g_cx.rt.gui->capabilities[SL_GUI_CAP_FUSION] == 0 &&
              !sl_gui_item_is_available(g_cx.rt.gui, fusion) &&
              sl_gui_item_unavailable_reason(g_cx.rt.gui, fusion)[0],
          "Fusion is disabled with a reason");

    emit_frame();
    check(memcmp(&before, &g_stock.menu, sizeof(before)) == 0,
          "Canon's menu state is unchanged by SL's session");
    check(mainctrl_key(0xA1, 0) == 0 && !sl_owns() && g_cx.state == SL_CX_BACKGROUND,
          "INFO is Canon's even inside SL's menu: it returns the display");
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean(),
          "session closed: no arena, handle or lock left");
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    exit_sl();
    check(!sl_owns() && g_cx.state == SL_CX_BACKGROUND, "a second JUMP returns the display");
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean(),
          "the JUMP close ends the session too");
    check(sl_30d_emu_stock_redraw(&g_emu) > 0,
          "Canon's next redraw leaves no SL pixel on its screen");
}

/* ---- A4: resources and shutdown ------------------------------------------------------ */

static void gate_shutdown(void) {
    unsigned long presents;

    sl_ft_printf("A4 resources and shutdown\n");
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    check(g_cx.rt.running && g_ad.high_water <= SL_30D_EMU_RESERVE_MAX,
          "session and job arenas fit the declared reserve");

    check(sl_cx_power_off(&g_cx) == 0, "power-off handled synchronously (SL-016)");
    check(g_cx.state == SL_CX_STOPPED && !sl_owns() && !g_cx.rt.running,
          "display returned, session released, policy stopped");
    presents = g_ad.present_calls;
    check(sl_cx_iterate(&g_cx) == -1 && g_ad.present_calls == presents,
          "the stopped task draws nothing on its next step");
    check(mainctrl_key(0xA6, 0) == 0 && mainctrl_key(0xAA, 1) == 0,
          "after STOPPED every key is Canon's");
    check(clean(), "no arena, handle or lock retained");
    check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter closes after the policy stopped");
}

/* ---- result -------------------------------------------------------------------------- */

static int finish(void) {
    world_down();
    check(stack_guard_intact(), "declared stack guard intact after the run");
    sl_ft_printf("result\n");
    sl_ft_printf("  checks: %u, failures: %d\n", g_checks, g_fail);
    sl_ft_printf("FT_RESULT checks=%u failures=%d status=%s\n", g_checks, g_fail,
           g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}

int ft_main(void) {
    stack_guard_arm();
    sl_ft_printf("Silver Lantern freestanding ARM runtime (no libc, no libm, no semihosting)\n");
    sl_ft_printf("contract v%d.%d; SIMULATED services, no camera service body\n",
           SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);
    gate_image();
    if (!world_up()) {
        check(0, "adapter initialised over SIMULATED 30D services");
        return finish();
    }
    gate_init();
    gate_menu();
    gate_tables();
    gate_shutdown();
    return finish();
}
