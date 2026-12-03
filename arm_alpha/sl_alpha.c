/* sl_alpha.c -- Silver Lantern integrated alpha executable, built to run under an ARM
 * emulator (qemu-arm user mode) and, from the same sources, on the build host.
 *
 * This is the one offline executable of the embedded application. It links the product
 * exactly as a camera build would (docs/EMBEDDED_ARCHITECTURE.md):
 *
 *   product   runtime/sl_coexist.c   lifecycle, display authority, key filter, shutdown
 *             runtime/sl_runtime.c   SL session: GUI menus, configuration, develop jobs
 *             runtime/sl_30d.c       EOS 30D Platform Contract v0.2 adapter (+ sl_fio.c,
 *                                    sl_store.c when the context has a filesystem)
 *             runtime/sl_input_30d.c normal-operation MPU key classification
 *             gui/, engine/          menus and the frozen photography pipeline
 *   emulator  runtime/sl_30d_emu.c   SIMULATED 30D services (LCD, keys, reserve, card slot)
 *             runtime/sl_cf_emu.c    SIMULATED CF volume behind the FIO service table
 *             gui/sl_gui_coexist.c   SIMULATED Canon side: stock menu, playback, shutter
 *   harness   this file              plays Canon's tasks (MainCtrl key dispatch, SCap capture
 *                                    notifications, the 0x5C power handler) through the
 *                                    product's own entry points, and checks each gate
 *
 * The harness calls only the entry points a loader and Canon's hooks would call:
 * sl_cx_init_with_display, sl_cx_notify, sl_cx_filter_key, sl_cx_jump, sl_cx_power_off
 * and sl_cx_iterate. Canon-side preemption is modelled by firing a Canon event from the
 * emulated display service between two presented rows. Nothing here runs on a camera and
 * nothing here is a firmware image; there is no camera service body (docs/ARM_ALPHA.md).
 *
 * Acceptance gates (one [ok]/[FAIL] line each; the run fails on any [FAIL]):
 *   A0 image       .data/.bss/.rodata set up, indirect calls, 32-bit contract ABI
 *   A1 init        adapter over the services, contract table, WAIT_CANON touches nothing
 *   A2 menus       Canon's stock menu keeps its keys and state; playback keeps JUMP
 *   A3 SL menu     SL's own menu draws, navigates and matches the GUI frame on the LCD
 *   A4 photography Canon's capture always wins: mid-frame revocation, YIELD, no card call
 *   A5 resources   arenas, handles, locks and the display return to zero; fail-closed
 *   A6 shutdown    synchronous power-off returns the display; one session-lifetime owner
 *   A7 develop     the frozen photography path, sequential context over the emulated card
 *
 * usage: sl_alpha <dir> [cr2-path]
 *   <dir> must exist and hold the engine/profiles .film files; artifacts are written there.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_cf_emu.h"
#include "sl_coexist.h"
#include "sl_gui_coexist.h"
#include "sl_input_30d.h"
#include "sl_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__arm__) && !defined(__SOFTFP__)
#error "Silver Lantern ARM alpha must be built -mfloat-abi=soft (no VFP assumption)"
#endif
#if defined(__arm__)
/* ARM EABI: the contract's int32_t/size_t layout assumes 32-bit pointers. */
typedef char sl_alpha_ptr_is_32_bit[sizeof(void *) == 4 ? 1 : -1];
#endif
typedef char sl_alpha_gui_is_lcd[
    (SL_GUI_WIDTH == SL_30D_LCD_W && SL_GUI_HEIGHT == SL_30D_LCD_H) ? 1 : -1];

#define ALPHA_CARD_BLOCKS 8192u          /* 4 MB emulated volume */
#define ALPHA_RAW_RESERVE (512u * 1024u) /* SIMULATED reserve for the optional CR2 job */
#define ALPHA_CYCLES      64
#define ALPHA_CHART       "CHART.PPM"
#define ALPHA_CHART_JPG   "ALPHA_CHART.JPG"
#define ALPHA_RAW_JPG     "ALPHA_RAW.JPG"
#define ALPHA_LCD_PPM     "ALPHA_30D_LCD.PPM"

static const char *g_dir;
static unsigned g_checks;
static int g_fail;

static void check(int ok, const char *what) {
    g_checks++;
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_fail = 1;
}

static void path_of(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", g_dir, name);
}

/* ---- A0: image initialisation and relocation ----------------------------------------- */

/* One value in each loadable section the C runtime must set up. volatile keeps the compiler
 * from folding each probe to its known constant, so the checks read the section itself. */
static volatile uint32_t g_data_sentinel = 0x5A5AA5A5u;     /* .data   */
static volatile uint32_t g_bss_sentinel;                    /* .bss    */
static const volatile uint32_t g_ro_sentinel = 0xC3C33C3Cu; /* .rodata */

static int probe_data(void) { return g_data_sentinel == 0x5A5AA5A5u; }
static int probe_bss(void)  { return g_bss_sentinel == 0u; }
static int probe_ro(void)   { return g_ro_sentinel == 0xC3C33C3Cu; }

/* An indirect call through a const table: the linker must have fixed up the entries. */
static int (*const g_probe_table[])(void) = { probe_data, probe_bss, probe_ro };

static void gate_image(void) {
    int all = 1;
    for (size_t i = 0; i < sizeof(g_probe_table) / sizeof(g_probe_table[0]); i++)
        if (g_probe_table[i]() != 1) all = 0;
    printf("A0 image (%s)\n",
#if defined(__arm__)
           "armv5te, soft-float"
#else
           "host build, same sources"
#endif
    );
    check(probe_data(), ".data copied by the C runtime");
    check(probe_bss(), ".bss zeroed by the C runtime");
    check(probe_ro(), ".rodata readable");
    check(all, "indirect calls through a const function table");
    check(sizeof(sl_status_t) == 4 && sizeof(sl_contract_version_t) == 4,
          "contract types keep their 32-bit ABI");
}

/* ---- the emulated world: Canon's side, the services, and the product ------------------- */

typedef enum { FIRE_NONE, FIRE_CANON_GUI, FIRE_SHOOT, FIRE_POWER } fire_t;

/* Emulated devices and Canon's side (charged to the emulated platform by the memory report:
 * tools/arm_alpha_build.py DEVICE_SYMBOLS) ... */
static sl_30d_emu_t g_emu;          /* SIMULATED display/input/reserve/card slot */
static sl_cf_emu_t g_cf;            /* SIMULATED CF volume (Canon FIO service) */
static sl_gui_platform_t g_stock;   /* SIMULATED Canon stock menu and shutter */
static sl_gui_coexist_t g_co;       /* stock/SL model sharing the display authority */
/* ... and the product's own instance state (charged to the product: PRODUCT_STATE_SYMBOLS). */
static sl_30d_t g_ad;               /* the 30D adapter */
static sl_platform_t g_pf;          /* the adapter's contract table */
static sl_cx_t g_cx;                /* the coexistence policy and its runtime session */
static sl_runtime_t g_rt;           /* A7: a runtime session without the policy */

typedef struct {
    sl_30d_services_t emu_svc;      /* the emulator's own table, wrapped below */
    /* Canon-side preemption between rows: fire one Canon event after `fire_at` rows. */
    unsigned long rows, fire_at;
    fire_t fire;
    int fired, power_rc, grants_at_fire, owner_at_fire;
    unsigned long presents_at_fire;
    unsigned long canon_keys;
} world_t;

static world_t W;
static uint8_t *g_rgb;              /* GUI frame for comparison, heap (harness only) */
static uint8_t g_packed[SL_30D_LCD_FB_BYTES];

static unsigned long card_calls(void) {
    return g_cf.opens + g_cf.creates + g_cf.reads + g_cf.writes + g_cf.seeks +
           g_cf.closes + g_cf.sizes + g_cf.removes + g_cf.rejects + g_cf.blocked;
}

static void fire_canon_event(void) {
    W.fired = 1;
    W.presents_at_fire = g_ad.present_calls;
    switch (W.fire) {
    case FIRE_CANON_GUI:      /* Canon's GUI task preempts SL to show a dialog */
        sl_gui_coexist_revoke(&g_co, &g_stock, "Canon dialog");
        sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);
        break;
    case FIRE_SHOOT:          /* SCap starts a capture (K10): photography first */
        g_stock.shutter = SL_GUI_SHUTTER_EXPOSING;
        g_cf.capture = 1;     /* SRec_Cf owns the card while it records */
        sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
        break;
    case FIRE_POWER:          /* the 0x5C handler (MainCtrl) preempts SL's step */
        W.power_rc = sl_cx_power_off(&g_cx);
        break;
    default:
        break;
    }
    W.grants_at_fire = g_ad.grants_live;
    W.owner_at_fire = sl_gui_display_owner(sl_cx_display(&g_cx));
}

/* The emulated display service, wrapped: display_end closes one presented row (the policy
 * presents row by row), so a Canon event fired here lands between two rows of one frame. */
static void hook_display_end(void *ctx, uint32_t generation) {
    W.emu_svc.display_end(ctx, generation);
    W.rows++;
    if (W.fire != FIRE_NONE && !W.fired && W.rows == W.fire_at) fire_canon_event();
}

static sl_30d_services_t services(void) {
    sl_30d_services_t svc;
    W.emu_svc = sl_30d_emu_services(&g_emu);
    svc = W.emu_svc;
    svc.display_end = hook_display_end;
    svc.fio = sl_cf_emu_services(&g_cf);   /* normal operation: a mounted card */
    return svc;
}

static void world_reset(void) {
    memset(&W, 0, sizeof(W));
    memset(&g_emu, 0, sizeof(g_emu));
    memset(&g_cf, 0, sizeof(g_cf));
    memset(&g_stock, 0, sizeof(g_stock));
    memset(&g_co, 0, sizeof(g_co));
    memset(&g_ad, 0, sizeof(g_ad));
    memset(&g_pf, 0, sizeof(g_pf));
    memset(&g_cx, 0, sizeof(g_cx));
}

/* Bring the world up: emulated services, a mounted emulated card, the adapter, Canon's stock
 * side and the policy sharing one display authority. Canon is still starting. */
static int world_up(void) {
    sl_30d_services_t svc;
    if (g_cf.data) sl_cf_emu_free(&g_cf);
    world_reset();
    sl_30d_emu_init(&g_emu);
    sl_30d_emu_stock_pattern(&g_emu);
    if (sl_cf_emu_init(&g_cf, ALPHA_CARD_BLOCKS) != SL_OK) return 0;
    svc = services();
    if (sl_30d_init(&g_ad, &svc) != SL_OK) return 0;
    g_pf = sl_30d_platform(&g_ad);
    sl_gui_platform_init(&g_stock);
    sl_gui_coexist_init(&g_co, &g_stock);
    sl_cx_init_with_display(&g_cx, &g_pf, sl_gui_coexist_display(&g_co));
    return 1;
}

static void world_down(void) {
    if (g_cx.rt.running) sl_rt_shutdown(&g_cx.rt);
    if (g_ad.running) sl_30d_shutdown(&g_ad);
    if (g_cf.data) sl_cf_emu_free(&g_cf);
}

/* Everything SL can own is back at zero. */
static int clean(void) {
    return !g_cx.rt.running && g_ad.grants_live == 0 && g_ad.used == 0 &&
           sl_cf_emu_open_handles(&g_cf) == 0 && g_emu.lock_depth == 0 &&
           g_emu.lock_errors == 0 && g_emu.display_begin_calls == g_emu.display_end_calls;
}

static int sl_owns(void) {
    return sl_gui_display_owner(sl_cx_display(&g_cx)) == SL_GUI_OWNER_SL;
}

static sl_gui_coex_event_t coex_of(SlInputEvent ev) {
    switch (ev) {
    case SL_INPUT_UP:   return SL_GUI_COEX_UP;
    case SL_INPUT_DOWN: return SL_GUI_COEX_DOWN;
    case SL_INPUT_SET:  return SL_GUI_COEX_SET;
    default:            return SL_GUI_COEX_MENU;
    }
}

/* MainCtrl's key dispatch for one raw MPU message (docs/NORMAL_INPUT_30D.md): SL is asked
 * first through the product's own filter; whatever it passes goes to Canon's stock handler.
 * JUMP goes to sl_cx_jump, which opens and closes SL; a JUMP it passes (Canon's playback)
 * is Canon's. Returns the number of logical events SL took. */
static int mainctrl_key(int code, int param) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    int taken = 0;
    if (k.kind == SL_30D_KEY_JUMP) {
        if (sl_cx_jump(&g_cx, g_stock.playback)) return 1;
        W.canon_keys++;
        (void)sl_gui_coexist_event(&g_co, &g_stock, SL_GUI_COEX_JUMP);
        return 0;
    }
    if (k.kind != SL_30D_KEY_NAV) {
        /* INFO/PLAY/selector/status classes: Canon handles them and redraws its own screen. */
        W.canon_keys++;
        if (sl_owns()) {
            sl_gui_coexist_revoke(&g_co, &g_stock, "Canon key");
            sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);
        }
        return 0;
    }
    for (int i = 0; i < k.count; i++) {
        if (sl_cx_filter_key(&g_cx, k.event)) { taken++; continue; }
        W.canon_keys++;
        (void)sl_gui_coexist_event(&g_co, &g_stock, coex_of(k.event));
    }
    return taken;
}

/* Canon's shutter path: the key only returns the screen; capture is a SCap notification. */
static void shutter_half(void) {
    (void)sl_cx_filter_key(&g_cx, SL_INPUT_SHUTTER_HALF);
    (void)sl_gui_coexist_event(&g_co, &g_stock, SL_GUI_COEX_SHUTTER_HALF);
}

static void shoot_begin(void) {
    g_stock.shutter = SL_GUI_SHUTTER_EXPOSING;
    g_cf.capture = 1;
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
}

static void shoot_end(void) {
    g_stock.shutter = SL_GUI_SHUTTER_IDLE;
    g_stock.shots++;
    g_cf.capture = 0;
    sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_END);
}

/* One JUMP press opens SL; the next one closes it. */
static void enter_sl(void) { (void)mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1); }
static void exit_sl(void) { (void)mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1); }

/* The adapter's documented blit: each RGB pixel to the nearest live palette entry
 * (sl_30d_pixel.c), packed 2 pixels per byte, even x in the low nibble. Re-derived
 * here so the LCD is compared with the GUI frame, not only counted. */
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

static int lcd_matches_gui(void) {
    if (!g_cx.rt.running || !g_cx.rt.gui) return 0;
    if (!g_rgb && !(g_rgb = (uint8_t *)malloc(SL_GUI_FB_SIZE))) return 0;
    sl_gui_render_rgb(g_cx.rt.gui, g_rgb);
    memset(g_packed, 0, sizeof(g_packed));
    for (int y = 0; y < SL_30D_LCD_H; y++)
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = palette_index(g_rgb + ((size_t)y * SL_30D_LCD_W + (size_t)x) * 3);
            g_packed[(size_t)y * SL_30D_LCD_ROW_BYTES + (size_t)(x >> 1)] |=
                (uint8_t)((x & 1) ? v << 4 : v);
        }
    return memcmp(g_packed, g_emu.fb, sizeof(g_packed)) == 0;
}

static int lcd_is_stock(void) { return memcmp(g_emu.fb, g_emu.stock, sizeof(g_emu.fb)) == 0; }

/* The LCD as the panel would show it: each nibble through the live palette. */
static int write_lcd_ppm(const char *name) {
    static uint8_t row[SL_30D_LCD_W * 3];
    char path[512];
    FILE *f;
    path_of(path, sizeof(path), name);
    if (!(f = fopen(path, "wb"))) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SL_30D_LCD_W, SL_30D_LCD_H);
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        const uint8_t *src = g_emu.fb + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = (x & 1) ? (src[x >> 1] >> 4) : (src[x >> 1] & 0x0Fu);
            memcpy(row + x * 3, g_emu.palette + v * 3, 3);
        }
        if (fwrite(row, 1, sizeof(row), f) != sizeof(row)) { fclose(f); return -1; }
    }
    return fclose(f) == 0 ? 0 : -1;
}

/* ---- A1: initialisation ---------------------------------------------------------------- */

static void gate_init(void) {
    SlCapabilitySet base, seen;
    printf("A1 initialisation\n");
    check(world_up(), "adapter initialised over SIMULATED 30D services and a mounted card");
    check(g_ad.has_cf && g_ad.has_fs && g_emu.cf_calls == 1,
          "card probed once; normal-operation filesystem served by sl_fio + sl_store");
    {
        const sl_platform_t *p = &g_pf;
        check(p->contract_version && p->get_capabilities && p->arena_init &&
                  p->arena_release && p->display_present_rect && p->poll_input_event &&
                  p->file_open && p->file_close && p->file_read && p->file_write &&
                  p->file_read_at && p->file_sync && p->file_exists && p->file_remove && p->log,
              "all 15 contract table entries are non-NULL");
    }
    memset(&base, 0, sizeof(base));
    base.struct_size = sizeof(base);
    g_pf.get_capabilities(g_pf.ctx, &base);
    memset(&seen, 0, sizeof(seen));
    seen.struct_size = sizeof(seen);
    g_cx.pf.get_capabilities(g_cx.pf.ctx, &seen);
    check(g_pf.contract_version(g_pf.ctx).major == 0 &&
              g_pf.contract_version(g_pf.ctx).minor == 2, "contract version is 0.2");
    check(!base.has_live_view && !base.has_full_field_preview && base.max_preview_fps == 0 &&
              !(base.flags & SL_CAP_TIMING),
          "no Live View, preview, fps or timing service is claimed");
    check(base.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX &&
              base.allocator_mode == SL_ALLOC_STATIC_ARENA,
          "RAM budget is exactly the SIMULATED reserve, nothing more");
    check((base.flags & SL_CAP_FILE_WRITE) && (base.storage_flags & SL_STORAGE_FS_MOUNTED),
          "the adapter below the policy could serve the card");
    check((seen.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_READ_AT |
                         SL_CAP_FILE_SEEK | SL_CAP_FILE_SYNC)) == 0 &&
              seen.max_path_bytes == 0 && !(seen.storage_flags & SL_STORAGE_FS_MOUNTED),
          "the policy withholds every file capability in concurrent mode (R-29)");

    check(g_cx.state == SL_CX_WAIT_CANON, "policy starts in WAIT_CANON");
    {
        unsigned long begins = g_emu.display_begin_calls, calls = card_calls();
        check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_ad.grants_live == 0 &&
                  g_emu.display_begin_calls == begins && card_calls() == calls,
              "WAIT_CANON step touches no display, memory or card");
        check(mainctrl_key(0xA0, 1) == 0 && mainctrl_key(0xA6, 0) == 0,
              "keys before Canon is up stay Canon's");
        check(mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1) == 0 && g_cx.state == SL_CX_WAIT_CANON,
              "no SL entry before Canon is up");
    }
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    check(g_cx.state == SL_CX_BACKGROUND && !sl_owns(),
          "CANON_READY: background, Canon owns the display");
    world_down();
}

/* ---- A2 + A3: Canon's menus and SL's menu -------------------------------------------- */

static void gate_menus(void) {
    sl_gui_stock_menu_t before;
    printf("A2 stock menus\n");
    world_up();
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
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
    check(g_ad.present_calls == 0 && g_emu.display_begin_calls == 0 && lcd_is_stock(),
          "SL draws nothing while Canon owns the screen");

    printf("A3 Silver Lantern menu\n");
    before = g_stock.menu;
    enter_sl();
    check(sl_owns() && g_cx.state == SL_CX_FOREGROUND && g_stock.menu.input_count ==
              before.input_count,
          "one JUMP (0xA2) hands SL the display; Canon sees no key");
    check(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS && g_cx.rt.running &&
              g_cx.sessions == 1 && g_ad.grants_live == 1,
          "session opened with one arena inside the reserve");
    check(g_ad.present_calls > 0 && g_ad.present_rejects == 0 && lcd_matches_gui(),
          "SL menu presented; the LCD equals the GUI frame through the live palette");
    {
        int focus = g_cx.rt.gui->home_focus;
        unsigned long frames = g_cx.rt.frames;
        check(mainctrl_key(0xAA, 1) == 1, "Quick Control Dial is SL's while SL owns the screen");
        (void)sl_cx_iterate(&g_cx);
        check(g_cx.rt.gui->home_focus == focus + 1 && g_cx.rt.frames == frames + 1 &&
                  lcd_matches_gui(),
              "one detent moves focus once and redraws once");
        check(mainctrl_key(0xA6, 0) == 1, "SET is SL's while SL owns the screen");
        (void)sl_cx_iterate(&g_cx);
        check(g_cx.rt.gui->screen == SL_GUI_SCREEN_TILE && lcd_matches_gui(),
              "SET opens the focused tile screen");
        check(mainctrl_key(0xA0, 1) == 1, "MENU is SL's BACK inside SL's menu");
        (void)sl_cx_iterate(&g_cx);
        check(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME && lcd_matches_gui(),
              "MENU returns to SL's home screen");
    }
    check(write_lcd_ppm(ALPHA_LCD_PPM) == 0, "emulated LCD exported as " ALPHA_LCD_PPM);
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
    check(sl_30d_emu_stock_redraw(&g_emu) > 0 && lcd_is_stock(),
          "Canon's next redraw leaves no SL pixel on its screen");
    {
        unsigned long keys = W.canon_keys;
        check(mainctrl_key(0xA0, 1) == 0 && W.canon_keys == keys + 1,
              "after exit MENU is Canon's again");
    }
    world_down();
}

/* ---- A4: stock photography first ------------------------------------------------------ */

static void gate_photography(void) {
    unsigned long calls, presents;
    int grants;
    printf("A4 stock photography coexistence\n");
    world_up();
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    enter_sl();
    W.fire = FIRE_SHOOT;
    W.fire_at = 12;                                   /* capture starts inside a frame */
    calls = card_calls();
    check(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS && W.fired,
          "capture begins between two rows of an SL frame");
    check(g_ad.present_calls == W.presents_at_fire && W.rows == 12,
          "no SL row is presented after the capture notification");
    check(g_cx.state == SL_CX_YIELD && W.owner_at_fire == SL_GUI_OWNER_STOCK,
          "SL yields and Canon owns the display at once");
    presents = g_ad.present_calls;
    grants = g_ad.grants_live;
    for (int i = 0; i < 8; i++) (void)sl_cx_iterate(&g_cx);
    check(g_ad.present_calls == presents && g_ad.grants_live == grants &&
              g_emu.lock_depth == 0,
          "while Canon shoots SL's task makes no platform call");
    check(mainctrl_key(SL_30D_KEY_CLASS_JUMP, 1) == 0 && g_cx.state == SL_CX_YIELD,
          "SL cannot be opened while Canon shoots");
    check(sl_rt_submit_develop(&g_cx.rt, ALPHA_CHART, "X.JPG") == SL_ERR_UNSUPPORTED &&
              card_calls() == calls,
          "develop refused; no SL call reached the card (storage withheld)");
    shoot_end();
    check(g_cx.state == SL_CX_BACKGROUND && !sl_owns(), "SHOOT_END: Canon keeps the screen");
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean(),
          "the interrupted session is released on SL's next step");

    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    shutter_half();
    check(!sl_owns() && g_cx.state == SL_CX_BACKGROUND && !g_cx.shooting,
          "a half press returns the screen and invents no capture");
    (void)sl_cx_iterate(&g_cx);
    shoot_begin();
    shoot_end();
    check(g_stock.shots == 2 && g_cx.state == SL_CX_BACKGROUND && clean(),
          "Canon's shots complete; SL holds nothing");

    enter_sl();
    W.fire = FIRE_CANON_GUI;
    W.fire_at = W.rows + 7;
    W.fired = 0;
    check(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS && W.fired &&
              g_ad.present_calls == W.presents_at_fire,
          "a Canon dialog revokes SL between two rows; no later row is drawn");
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && clean() && !sl_owns(),
          "the revoked session is released");
    check(card_calls() == calls, "concurrent mode made no card call at all");
    world_down();
}

/* ---- A5: resource ownership ---------------------------------------------------------- */

static void gate_resources(void) {
    size_t session = 0;
    int ok = 1;
    unsigned changes0;
    printf("A5 resource ownership\n");
    world_up();
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    changes0 = sl_gui_display_changes(sl_cx_display(&g_cx));
    for (int i = 0; i < ALPHA_CYCLES && ok; i++) {
        enter_sl();
        if (sl_cx_iterate(&g_cx) != SL_CX_FG_PERIOD_MS || !g_cx.rt.running) ok = 0;
        if (i == 0) session = g_cx.rt.session_bytes;
        if (g_cx.rt.session_bytes != session || g_ad.grants_live != 1) ok = 0;
        (void)mainctrl_key(0xAA, 1);
        (void)sl_cx_iterate(&g_cx);
        exit_sl();
        if (sl_cx_iterate(&g_cx) != SL_CX_IDLE_PERIOD_MS || !clean()) ok = 0;
    }
    check(ok, "64 enter/navigate/exit sessions complete");
    check(g_ad.high_water == session && session > 0 && session <= SL_30D_EMU_RESERVE_MAX,
          "the reserve high-water mark is one session: nothing accumulates");
    check(sl_gui_display_changes(sl_cx_display(&g_cx)) == changes0 + 2u * ALPHA_CYCLES,
          "exactly two display transitions per session");
    check(g_cx.faults == 0 && g_emu.lock_max == 1 && g_emu.lock_errors == 0,
          "no fault; the GUI lock never nests");
    check(sl_30d_shutdown(&g_ad) == SL_OK && sl_30d_shutdown(&g_ad) == SL_OK,
          "adapter closes with nothing outstanding, idempotently");
    world_down();

    /* Fail-closed: the product refuses what it cannot do and leaves nothing behind. */
    {
        static sl_30d_t ad;           /* the adapter is large; keep it off the stack */
        sl_30d_services_t svc;
        world_up();
        world_down();
        world_reset();
        sl_30d_emu_init(&g_emu);
        svc = sl_30d_emu_services(&g_emu);
        svc.input_pop = NULL;
        memset(&ad, 0, sizeof(ad));
        check(sl_30d_init(&ad, &svc) == SL_ERR_INVALID_ARG,
              "an incomplete service table is refused, never faked");
    }
    world_up();
    sl_30d_shutdown(&g_ad);
    g_emu.ram_budget = g_emu.reserve_size = session - 1;      /* one byte short */
    {
        sl_30d_services_t svc = services();
        memset(&g_ad, 0, sizeof(g_ad));
        check(sl_30d_init(&g_ad, &svc) == SL_OK, "adapter starts with a reserve one byte short");
        g_pf = sl_30d_platform(&g_ad);
        sl_cx_init_with_display(&g_cx, &g_pf, sl_gui_coexist_display(&g_co));
    }
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    enter_sl();
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_cx.last == SL_ERR_NOMEM &&
              g_cx.faults == 1,
          "a session that does not fit is refused as a fault");
    check(!sl_owns() && sl_cx_state(&g_cx) == SL_CX_BACKGROUND && clean(),
          "the refusal returns the display and leaks no grant");
    world_down();

    world_up();
    sl_30d_shutdown(&g_ad);
    g_emu.ram_budget = g_emu.reserve_size = 0;                /* no reserve at all */
    {
        sl_30d_services_t svc = services();
        SlCapabilitySet c;
        memset(&g_ad, 0, sizeof(g_ad));
        check(sl_30d_init(&g_ad, &svc) == SL_OK, "adapter starts without a reserve");
        g_pf = sl_30d_platform(&g_ad);
        memset(&c, 0, sizeof(c));
        c.struct_size = sizeof(c);
        g_pf.get_capabilities(g_pf.ctx, &c);
        check(c.ram_budget_bytes == 0 && c.allocator_mode == SL_ALLOC_NONE,
              "no reserve is reported as zero, not padded");
        sl_cx_init_with_display(&g_cx, &g_pf, sl_gui_coexist_display(&g_co));
    }
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    enter_sl();
    check(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_cx.last == SL_ERR_NOMEM &&
              !sl_owns() && clean(),
          "no memory: SL does not start and Canon keeps the display");
    world_down();
}

/* ---- A6: shutdown -------------------------------------------------------------------- */

static void gate_shutdown(void) {
    printf("A6 shutdown\n");
    world_up();
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    check(sl_cx_power_off(&g_cx) == 0, "the 0x5C handler's synchronous power-off");
    check(!sl_owns() && g_cx.state == SL_CX_STOPPED && clean(),
          "display returned and session released before the handler returns (SL-016)");
    {
        SlFrame f = { g_emu.fb, 1, 1, 3, SL_PIXEL_FMT_RGB888 };
        unsigned long presents = g_ad.present_calls;
        check(g_cx.pf.display_present_rect(g_cx.pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_BUSY &&
                  g_ad.present_calls == presents && mainctrl_key(0xAA, 1) == 0,
              "after power-off no SL draw reaches the LCD and every key is Canon's");
    }
    check(sl_cx_power_off(&g_cx) == -1 && sl_cx_iterate(&g_cx) == -1,
          "power-off is idempotent and SL's task exits");
    check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter closes after power-off");
    world_down();

    world_up();
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    enter_sl();
    W.fire = FIRE_POWER;
    W.fire_at = 20;
    check(sl_cx_iterate(&g_cx) == -1 && W.fired && W.power_rc == 0,
          "power-off preempts SL inside a step; SL exits on the same pass (SL-015)");
    check(W.owner_at_fire == SL_GUI_OWNER_STOCK && W.grants_at_fire == 1,
          "display returned at once; the session is not freed under the suspended step");
    check(g_ad.present_calls == W.presents_at_fire && g_emu.lock_depth == 0,
          "the resumed step draws no further row");
    check(sl_cx_iterate(&g_cx) == -1 && clean(),
          "SL's task releases the session, then exits (SL-015)");
    world_down();

    world_up();
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    shoot_begin();
    check(sl_cx_power_off(&g_cx) == 0 && !sl_owns() && clean() && g_cf.writes == 0,
          "power-off while Canon records: released, no card write");
    world_down();
}

/* ---- A7: the frozen photography path in a sequential context ------------------------- */

static uint8_t *g_raw_reserve;
static void *raw_reserve_base(void *ctx) { (void)ctx; return g_raw_reserve; }
static size_t raw_reserve_size(void *ctx) { (void)ctx; return ALPHA_RAW_RESERVE; }

static int load_host_file(const char *card_path, const char *host_path) {
    return sl_cf_emu_load(&g_cf, card_path, host_path) == SL_OK;
}

static int write_out(const char *card_name, const char *host_name) {
    char card[SL_CF_PATH_MAX], host[512];
    int64_t n;
    uint8_t *buf;
    size_t got = 0;
    FILE *f;
    snprintf(card, sizeof(card), "A:/SL/%s", card_name);
    n = sl_cf_emu_size(&g_cf, card);
    if (n <= 0 || !(buf = (uint8_t *)malloc((size_t)n))) return -1;
    if (sl_cf_emu_get(&g_cf, card, buf, (size_t)n, &got) != SL_OK || got != (size_t)n ||
        buf[0] != 0xFF || buf[1] != 0xD8) { free(buf); return -1; }
    path_of(host, sizeof(host), host_name);
    f = fopen(host, "wb");
    if (!f || fwrite(buf, 1, got, f) != got) { if (f) fclose(f); free(buf); return -1; }
    free(buf);
    return fclose(f) == 0 ? 0 : -1;
}

static int develop(sl_runtime_t *rt, const char *in, const char *out) {
    int id = sl_rt_submit_develop(rt, in, out);
    if (id <= 0) return id;
    for (long i = 0; i < 1000000 && !sl_rt_idle(rt); i++)
        if (sl_rt_step(rt) != SL_OK) return -100;
    return rt->last_job_id == id ? rt->last_job_status : -101;
}

static void put_chart(void) {
    static const unsigned char bars[8][3] = {
        {235,235,235},{235,235,16},{16,235,235},{16,235,16},
        {235,16,235},{235,16,16},{16,16,235},{16,16,16}};
    uint8_t *ppm = (uint8_t *)malloc(32 + 320 * 240 * 3), *p;   /* harness heap, freed */
    int n;
    if (!ppm) { check(0, "chart buffer allocated"); return; }
    n = snprintf((char *)ppm, 32, "P6\n320 240\n255\n");
    p = ppm + n;
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++, p += 3) {
            if (y < 120) memcpy(p, bars[x / 40], 3);
            else p[0] = p[1] = p[2] = (uint8_t)(x * 255 / 319);
        }
    check(sl_cf_emu_put(&g_cf, "A:/SL/" ALPHA_CHART, ppm, (size_t)(p - ppm)) == SL_OK,
          "chart placed on the emulated card");
    free(ppm);
}

static void gate_develop(const char *cr2) {
    sl_runtime_t *rt = &g_rt;
    char host[512], card[SL_CF_PATH_MAX];
    int profiles = 1;
    printf("A7 photography path (sequential context, SIMULATED card; frozen feature set)\n");
    world_up();
    for (int i = 0; sl_rt_profile_file(i); i++) {
        path_of(host, sizeof(host), sl_rt_profile_file(i));
        snprintf(card, sizeof(card), "A:/SL/%s", sl_rt_profile_file(i));
        if (!load_host_file(card, host)) profiles = 0;
    }
    check(profiles, "the 13 film profiles are on the emulated card");
    put_chart();
    check(sl_rt_init(rt, &g_pf) == SL_OK && (rt->caps.flags & SL_CAP_FILE_WRITE),
          "runtime on the adapter itself: storage served by sl_fio + sl_store");
    check(develop(rt, ALPHA_CHART, ALPHA_CHART_JPG) == SL_OK,
          "chart developed through the contract");
    check(g_cf.max_chunk > 0 && g_cf.max_chunk <= SL_FIO_MAX_IO,
          "every card call stayed within the 4 KB bound");
    check(write_out(ALPHA_CHART_JPG, ALPHA_CHART_JPG) == 0, ALPHA_CHART_JPG " is a JPEG");
    check(sl_rt_shutdown(rt) == SL_OK && g_ad.grants_live == 0 &&
              sl_cf_emu_open_handles(&g_cf) == 0,
          "shutdown released every arena and handle");
    check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter drained and closed");
    world_down();

    if (!cr2) return;
    g_raw_reserve = (uint8_t *)malloc(ALPHA_RAW_RESERVE);
    check(g_raw_reserve != NULL, "SIMULATED 512 KB reserve for the RAW job");
    if (!g_raw_reserve) return;
    world_reset();
    sl_30d_emu_init(&g_emu);
    if (sl_cf_emu_init(&g_cf, 40960u) == SL_OK) {
        sl_30d_services_t svc = services();
        svc.reserve_base = raw_reserve_base;
        svc.reserve_size = raw_reserve_size;
        for (int i = 0; sl_rt_profile_file(i); i++) {
            path_of(host, sizeof(host), sl_rt_profile_file(i));
            snprintf(card, sizeof(card), "A:/SL/%s", sl_rt_profile_file(i));
            (void)load_host_file(card, host);
        }
        check(load_host_file("A:/SL/IN.CR2", cr2), "CR2 placed on the emulated card");
        check(sl_30d_init(&g_ad, &svc) == SL_OK, "adapter over the RAW reserve");
        g_pf = sl_30d_platform(&g_ad);
        check(sl_rt_init(rt, &g_pf) == SL_OK, "RAW session started");
        check(develop(rt, "IN.CR2", ALPHA_RAW_JPG) == SL_OK, "CR2 developed through the contract");
        check(write_out(ALPHA_RAW_JPG, ALPHA_RAW_JPG) == 0, ALPHA_RAW_JPG " is a JPEG");
        printf("  RAW peak: %lu B of the %u B SIMULATED reserve\n",
               (unsigned long)g_ad.high_water, ALPHA_RAW_RESERVE);
        check(sl_rt_shutdown(rt) == SL_OK && g_ad.grants_live == 0 &&
                  sl_cf_emu_open_handles(&g_cf) == 0,
              "RAW session released every arena and handle");
    }
    world_down();
    free(g_raw_reserve);
    g_raw_reserve = NULL;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <dir> [cr2-path]\n", argv[0]);
        return 2;
    }
    g_dir = argv[1];
    printf("Silver Lantern integrated alpha -- offline emulation executable\n");
    printf("contract v%d.%d; SIMULATED services, no camera service body\n",
           SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);
    gate_image();
    gate_init();
    gate_menus();
    gate_photography();
    gate_resources();
    gate_shutdown();
    gate_develop(argc > 2 ? argv[2] : NULL);
    free(g_rgb);
    printf("results\n");
    printf("  checks: %u, failures: %d\n", g_checks, g_fail);
    printf(g_fail ? "ALPHA FAILED\n" : "ALPHA OK\n");
    return g_fail ? 1 : 0;
}
