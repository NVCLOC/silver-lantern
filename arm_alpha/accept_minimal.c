/* accept_minimal.c -- independent offline acceptance suite for the minimal alpha.
 *
 * This is a second offline executable, built from the same integrated application as
 * sl_alpha.elf: the product (coexistence policy, runtime, 30D adapter with the file adapter
 * and storage arbiter, normal-operation key map, GUI and frozen engine) over the emulated
 * platform (30D services, CF volume, Canon stock menu and playback). It adds no runtime and no platform
 * behaviour; it only plays Canon's tasks and judges what the product does.
 *
 * It is deliberately independent of arm_alpha/sl_alpha.c. It shares no helper, counter or
 * expected value with that harness: it has its own MainCtrl driver, its own stock-event
 * accounting, its own LCD oracle and its own acceptance criteria. Running it is a check on
 * the alpha, not a restatement of it.
 *
 * Scope (the minimal alpha, SL-024/SL-025):
 *   INIT      initialisation: adapter over the services, one card probe, contract table,
 *             WAIT_CANON touching nothing, Canon keeping the display after CANON_READY
 *   MENU      normal-context entry and exit with one JUMP press (0xA2) each, Canon's
 *             playback keeping JUMP, LCD equals the GUI frame under the live palette
 *             (per-pixel nearest-entry property, not a copied byte comparison), navigation,
 *             MENU as BACK, and exit with the display and the arena returned. The normal map
 *             is distinguished from the updater map.
 *   STOCK     stock control events are preserved: every class Canon owns reaches Canon
 *             exactly once, SL takes only navigation while it owns the screen, and a Canon
 *             key or a shutter press returns the screen without inventing a capture.
 *   CAPS      capability-gated features: one capability view per layer, every file entry
 *             refused without a card call, Live View/Fusion disabled with a clear reason and
 *             no platform operation, and no invented physical control (no LEFT/RIGHT, no
 *             physical UP/DOWN button).
 *   MEMORY    insufficient memory: a session one byte short and no reserve at all are refused
 *             as faults that return the display, leave nothing allocated, and leave Canon
 *             usable; the exact session size is accepted.
 *   SHUTDOWN  orderly shutdown: synchronous power-off returns the display and releases the
 *             session, deferred release when the handler preempts a step, no draw or key
 *             after STOPPED, no card write, and an adapter that refuses to close while it
 *             still owns a grant.
 *
 * Every check is offline. Nothing is written to a card, camera or filesystem; the emulated
 * CF volume exists only so the layer below the policy can offer storage. Status: [SRC]
 * [HOST] [EMU]; no camera behaviour is claimed. GPLv2. Part of Silver Lantern.
 *
 * usage: accept_minimal
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_cf_emu.h"
#include "sl_coexist.h"
#include "sl_gui_coexist.h"
#include "sl_input_30d.h"
#include "sl_runtime.h"

#include <stdio.h>
#include <string.h>

#define ACCEPT_CARD_BLOCKS 8192u /* 4 MB SIMULATED volume, enough to be mounted */

/* The suite compares the GUI frame with the packed LCD; both are 320x240. */
typedef char accept_gui_is_lcd[
    (SL_GUI_WIDTH == SL_30D_LCD_W && SL_GUI_HEIGHT == SL_30D_LCD_H) ? 1 : -1];

/* ---- the emulated world and Canon's side --------------------------------------------- */

static sl_30d_emu_t g_emu;
static sl_cf_emu_t g_cf;
static sl_gui_platform_t g_stock;
static sl_gui_coexist_t g_co;
static sl_30d_t g_ad;
static sl_platform_t g_pf;
static sl_cx_t g_cx;
static sl_30d_services_t g_base; /* the emulator's table, before the test wraps display_end */

/* ---- test reporting ------------------------------------------------------------------ */

static const char *g_area = "?";
static unsigned g_checks, g_fail;
static char g_why[192];

/* The updater-context decoder (payload/text/sl_input.c) is reached through the adapter's own
 * input service, which is its only client; the suite uses it below to show that the updater
 * map and the normal-operation map differ on MENU. */

static void area(const char *name) { g_area = name; }

static void expect(int ok, const char *what) {
    g_checks++;
    printf("  [%s] %-8s %s\n", ok ? "ok" : "FAIL", g_area, what);
    if (!ok) g_fail++;
}

/* ---- Canon-side preemption between two presented rows -------------------------------- */

typedef enum { INJ_NONE = 0, INJ_CANON_GUI, INJ_POWER } inj_kind_t;

static struct {
    inj_kind_t kind;
    unsigned long row, rows;
    int fired, rc;
    unsigned long presents_at_fire;
    int owner_at_fire, grants_at_fire;
} g_inj;

static void inject(void) {
    g_inj.fired = 1;
    g_inj.presents_at_fire = g_ad.present_calls;
    switch (g_inj.kind) {
    case INJ_CANON_GUI: /* Canon's GUI task shows a dialog */
        (void)sl_gui_coexist_revoke(&g_co, &g_stock, "Canon dialog");
        sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);
        break;
    case INJ_POWER: /* the 0x5C handler preempts SL inside its step */
        g_inj.rc = sl_cx_power_off(&g_cx);
        break;
    default:
        break;
    }
    g_inj.owner_at_fire = (int)sl_gui_display_owner(sl_cx_display(&g_cx));
    g_inj.grants_at_fire = g_ad.grants_live;
}

static void wrapped_display_end(void *ctx, uint32_t generation) {
    g_base.display_end(ctx, generation);
    g_inj.rows++;
    if (g_inj.kind != INJ_NONE && !g_inj.fired && g_inj.rows == g_inj.row) inject();
}

/* ---- world lifecycle ----------------------------------------------------------------- */

static void world_teardown(void) {
    if (g_cx.rt.running) (void)sl_rt_shutdown(&g_cx.rt);
    if (g_ad.running) (void)sl_30d_shutdown(&g_ad);
    if (g_cf.data) sl_cf_emu_free(&g_cf);
}

static int world_up(size_t reserve) {
    sl_30d_services_t svc;
    world_teardown();
    memset(&g_emu, 0, sizeof(g_emu));
    memset(&g_cf, 0, sizeof(g_cf));
    memset(&g_stock, 0, sizeof(g_stock));
    memset(&g_co, 0, sizeof(g_co));
    memset(&g_ad, 0, sizeof(g_ad));
    memset(&g_pf, 0, sizeof(g_pf));
    memset(&g_cx, 0, sizeof(g_cx));
    memset(&g_base, 0, sizeof(g_base));
    memset(&g_inj, 0, sizeof(g_inj));

    sl_30d_emu_init(&g_emu);
    if (reserve != SL_30D_EMU_RESERVE_MAX) {
        g_emu.ram_budget = reserve;
        g_emu.reserve_size = reserve < sizeof(g_emu.reserve.bytes)
                                 ? reserve
                                 : sizeof(g_emu.reserve.bytes);
    }
    sl_30d_emu_stock_pattern(&g_emu); /* Canon's pristine screen */
    if (sl_cf_emu_init(&g_cf, ACCEPT_CARD_BLOCKS) != SL_OK) return 0;

    g_base = sl_30d_emu_services(&g_emu);
    svc = g_base;
    svc.display_end = wrapped_display_end;
    svc.fio = sl_cf_emu_services(&g_cf); /* a mounted card below the policy */
    if (sl_30d_init(&g_ad, &svc) != SL_OK) return 0;
    g_pf = sl_30d_platform(&g_ad);

    sl_gui_platform_init(&g_stock);
    (void)sl_gui_coexist_init(&g_co, &g_stock); /* shares the one display authority */
    sl_cx_init_with_display(&g_cx, &g_pf, sl_gui_coexist_display(&g_co));
    return 1;
}

static sl_gui_owner_t owner(void) { return sl_gui_display_owner(sl_cx_display(&g_cx)); }
static int sl_owns(void) { return owner() == SL_GUI_OWNER_SL; }

static unsigned long card_calls(void) {
    return g_cf.opens + g_cf.creates + g_cf.reads + g_cf.writes + g_cf.seeks +
           g_cf.closes + g_cf.sizes + g_cf.removes + g_cf.rejects + g_cf.blocked;
}

/* Everything SL can hold is back at zero, and every display begin has its end. */
static int nothing_held(void) {
    return !g_cx.rt.running && g_ad.grants_live == 0 && g_ad.used == 0 &&
           sl_cf_emu_open_handles(&g_cf) == 0 && g_emu.lock_depth == 0 &&
           g_emu.lock_errors == 0 && g_emu.display_begin_calls == g_emu.display_end_calls;
}

static int canon_ready(void) {
    sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
    return g_cx.state == SL_CX_BACKGROUND && owner() == SL_GUI_OWNER_STOCK;
}

/* ---- Canon's MainCtrl key dispatch ---------------------------------------------------- */

static unsigned long g_canon_events; /* raw MPU messages Canon consumed */
static unsigned long g_canon_nav;    /* logical events delivered to the stock handler */

static sl_gui_coex_event_t stock_event_of(SlInputEvent ev) {
    switch (ev) {
    case SL_INPUT_UP:   return SL_GUI_COEX_UP;
    case SL_INPUT_DOWN: return SL_GUI_COEX_DOWN;
    case SL_INPUT_SET:  return SL_GUI_COEX_SET;
    case SL_INPUT_MENU: return SL_GUI_COEX_MENU;
    default:            return SL_GUI_COEX_BACK;
    }
}

/* One raw MPU key message. SL is asked first through the product's own entry points
 * (sl_cx_jump for JUMP, sl_cx_filter_key for navigation); whatever it passes goes to Canon's
 * stock handler. */
static int press(int code, int param) {
    sl_30d_key_t k = sl_30d_classify_key(code, param);
    int taken = 0;
    if (k.kind == SL_30D_KEY_JUMP) {
        if (sl_cx_jump(&g_cx, g_stock.playback)) return 1;
        g_canon_events++;
        (void)sl_gui_coexist_event(&g_co, &g_stock, SL_GUI_COEX_JUMP);
        return 0;
    }
    if (k.kind != SL_30D_KEY_NAV) {
        /* No logical SL event exists for this class: Canon handles the message itself. If SL
         * owns the screen, Canon's GUI task is about to draw, so the model revokes and the
         * integration notifies the policy before Canon redraws. */
        if (sl_owns()) {
            (void)sl_gui_coexist_revoke(&g_co, &g_stock, "Canon key");
            sl_cx_notify(&g_cx, SL_CX_EV_CANON_GUI);
        }
        g_canon_events++;
        return 0;
    }
    for (int i = 0; i < k.count; i++) {
        if (sl_cx_filter_key(&g_cx, k.event)) {
            taken++;
            continue;
        }
        g_canon_nav++;
        (void)sl_gui_coexist_event(&g_co, &g_stock, stock_event_of(k.event));
    }
    return taken;
}

static void open_stock_menu(void) {
    if (!g_stock.menu.open) (void)press(0xA0, 1); /* MENU */
}

/* One JUMP press opens SL; the next one closes it. No stock item, no MENU+SET. */
static void enter_sl(void) {
    (void)press(SL_30D_KEY_CLASS_JUMP, 1);
}

static void exit_sl_gesture(void) {
    (void)press(SL_30D_KEY_CLASS_JUMP, 1);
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

/* ---- independent LCD oracle ----------------------------------------------------------- */

static uint8_t g_rgb[SL_GUI_FB_SIZE]; /* harness memory, never part of the product */

/* The documented mapping: the nibble indexes Canon's live 16-entry palette, nearest entry in
 * the weighted metric 2R+5G+1B, ties to the lower index. This is the acceptance test's own
 * statement of the rule; it does not call the adapter's code. */
static unsigned nearest_entry(const uint8_t *pal, const uint8_t *px) {
    unsigned best = 0, bestd = 0xFFFFFFFFu;
    for (unsigned i = 0; i < SL_30D_PALETTE_ENTRIES; i++) {
        int dr = (int)px[0] - (int)pal[i * 3 + 0];
        int dg = (int)px[1] - (int)pal[i * 3 + 1];
        int db = (int)px[2] - (int)pal[i * 3 + 2];
        unsigned d = 2u * (unsigned)(dr * dr) + 5u * (unsigned)(dg * dg) +
                     (unsigned)(db * db);
        if (d < bestd) {
            bestd = d;
            best = i;
        }
    }
    return best;
}

/* Per pixel: the packed nibble must be the nearest live palette entry for the GUI frame the
 * runtime says it is showing. Returns the number of disagreeing pixels. */
static unsigned long lcd_disagreements(const char *tag) {
    unsigned long bad = 0;
    int fx = -1, fy = -1;
    unsigned want = 0, got = 0;
    if (!g_cx.rt.running || !g_cx.rt.gui) {
        snprintf(g_why, sizeof(g_why), "%s: no running session", tag);
        return (unsigned long)-1;
    }
    sl_gui_render_rgb(g_cx.rt.gui, g_rgb);
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        const uint8_t *row = g_emu.fb + (size_t)y * SL_30D_LCD_ROW_BYTES;
        const uint8_t *pix = g_rgb + (size_t)y * SL_GUI_WIDTH * 3;
        for (int x = 0; x < SL_30D_LCD_W; x++, pix += 3) {
            unsigned nib = (x & 1) ? (unsigned)(row[x >> 1] >> 4)
                                   : (unsigned)(row[x >> 1] & 0x0Fu);
            unsigned near = nearest_entry(g_emu.palette, pix);
            if (nib != near) {
                if (!bad) {
                    fx = x;
                    fy = y;
                    got = nib;
                    want = near;
                }
                bad++;
            }
        }
    }
    if (bad)
        snprintf(g_why, sizeof(g_why), "%s: %lu pixels differ, first (%d,%d) got %u want %u",
                 tag, bad, fx, fy, got, want);
    return bad;
}

static int lcd_is_stock(void) { return memcmp(g_emu.fb, g_emu.stock, sizeof(g_emu.fb)) == 0; }

static unsigned long lcd_bytes_away_from_stock(void) {
    unsigned long n = 0;
    for (size_t i = 0; i < sizeof(g_emu.fb); i++)
        if (g_emu.fb[i] != g_emu.stock[i]) n++;
    return n;
}

/* ---- INIT: initialisation ------------------------------------------------------------- */

static void accept_init(void) {
    SlCapabilitySet base, seen;
    unsigned long begins, calls;

    area("INIT");
    expect(world_up(SL_30D_EMU_RESERVE_MAX), "adapter up over SIMULATED services and a mounted card");
    expect(g_ad.has_cf && g_ad.has_fs && g_emu.cf_calls == 1,
           "card probed exactly once; filesystem mounted below the policy");

    memset(&base, 0, sizeof(base));
    base.struct_size = sizeof(base);
    g_pf.get_capabilities(g_pf.ctx, &base);
    expect(g_pf.contract_version(g_pf.ctx).major == SL_CONTRACT_MAJOR &&
               g_pf.contract_version(g_pf.ctx).minor == SL_CONTRACT_MINOR,
           "adapter reports contract 0.2");
    expect(g_pf.contract_version != NULL && g_pf.get_capabilities != NULL &&
               g_pf.arena_init != NULL && g_pf.arena_release != NULL &&
               g_pf.display_present_rect != NULL && g_pf.poll_input_event != NULL &&
               g_pf.file_open != NULL && g_pf.file_close != NULL && g_pf.file_read != NULL &&
               g_pf.file_write != NULL && g_pf.file_read_at != NULL && g_pf.file_sync != NULL &&
               g_pf.file_exists != NULL && g_pf.file_remove != NULL && g_pf.log != NULL,
           "all 15 contract entries are present");
    expect((base.flags & (SL_CAP_DISPLAY | SL_CAP_INPUT)) ==
               (SL_CAP_DISPLAY | SL_CAP_INPUT) && base.display_width == SL_30D_LCD_W &&
               base.display_height == SL_30D_LCD_H &&
               (base.display_formats & SL_FMT_RGB888) && base.display_can_present_partial,
           "display and logical input reported in the 320x240 partial-row form");
    expect(!base.has_live_view && !base.has_full_field_preview && base.max_preview_fps == 0 &&
               !(base.flags & SL_CAP_TIMING),
           "no Live View, preview, frame rate or timing service is claimed");
    expect(base.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX &&
               base.allocator_mode == SL_ALLOC_STATIC_ARENA,
           "RAM budget is exactly the SIMULATED reserve, not padded");
    expect((base.input_flags & ((1u << SL_INPUT_LEFT) | (1u << SL_INPUT_RIGHT) |
                                (1u << SL_INPUT_MENU) | (1u << SL_INPUT_INFO) |
                                (1u << SL_INPUT_PLAY) | (1u << SL_INPUT_SHUTTER_HALF) |
                                (1u << SL_INPUT_SHUTTER_FULL))) == 0,
           "adapter advertises no control this context cannot emit");

    memset(&seen, 0, sizeof(seen));
    seen.struct_size = sizeof(seen);
    g_cx.pf.get_capabilities(g_cx.pf.ctx, &seen);
    expect((seen.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |
                          SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC)) == 0 &&
               seen.max_path_bytes == 0 && !(seen.storage_flags & SL_STORAGE_FS_MOUNTED),
           "the policy view withholds every file capability in concurrent mode");

    expect(g_cx.state == SL_CX_WAIT_CANON, "policy starts in WAIT_CANON");
    {
        unsigned long raw = g_canon_events;
        begins = g_emu.display_begin_calls;
        calls = card_calls();
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS, "WAIT_CANON step returns the idle period");
        expect(g_ad.grants_live == 0 && g_emu.display_begin_calls == begins && card_calls() == calls,
               "WAIT_CANON step touches no memory, display or card");
        expect(g_cx.state == SL_CX_WAIT_CANON && g_canon_events == raw,
               "WAIT_CANON step consumes no Canon event");
    }
    {
        unsigned long consumed = g_cx.consumed;
        expect(press(0xA0, 1) == 0 && press(0xA6, 0) == 0 && g_cx.consumed == consumed,
               "keys before Canon is up are not SL's");
        expect(press(SL_30D_KEY_CLASS_JUMP, 1) == 0 && g_cx.state == SL_CX_WAIT_CANON &&
                   !sl_owns(),
               "JUMP before Canon is up is Canon's");
    }
    {
        unsigned changes = sl_gui_display_changes(sl_cx_display(&g_cx));
        expect(canon_ready() && sl_gui_display_changes(sl_cx_display(&g_cx)) == changes,
               "CANON_READY: background, Canon owns the display");
        expect(g_cx.sessions == 0 && !g_cx.rt.running && g_ad.grants_live == 0,
               "no session and no arena before the user opens SL");
        begins = g_emu.display_begin_calls;
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS &&
                   g_emu.display_begin_calls == begins,
               "a background step draws nothing");
    }
    world_teardown();
}

/* ---- MENU: entry, navigation, exit ----------------------------------------------------- */

static void accept_menu(void) {
    unsigned long bad;
    unsigned count_before_entry;
    sl_gui_stock_menu_t stock_before;

    area("MENU");
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up, Canon ready");
    expect(!g_stock.menu.open, "Canon's stock menu starts closed");
    expect(press(0xA0, 1) == 0 && g_stock.menu.open && g_stock.menu.input_count == 1,
           "MENU opens Canon's own menu and Canon consumes it once");
    {
        int cursor = g_stock.menu.cursor;
        expect(press(0xAA, 1) == 0 && g_stock.menu.cursor == cursor + 1 &&
                   g_stock.menu.input_count == 2,
               "the Quick Control Dial moves Canon's cursor, SL takes nothing");
    }
    /* Canon's playback keeps JUMP: its image jump, never SL. */
    g_stock.playback = 1;
    expect(press(SL_30D_KEY_CLASS_JUMP, 1) == 0 && g_stock.jumps == 1 && !sl_owns() &&
               g_cx.state == SL_CX_BACKGROUND,
           "JUMP in playback is Canon's image jump; SL stays closed");
    g_stock.playback = 0;
    expect(press(0xA0, 1) == 0 && press(0xA6, 0) == 0 && !sl_owns(),
           "MENU then SET is Canon's and opens nothing (no MENU+SET entry)");
    (void)press(0xA0, 1); /* Canon's menu open again for the entry below */

    /* Entry: one JUMP; Canon's handler sees no key and its menu is only covered. */
    count_before_entry = g_stock.menu.input_count;
    expect(press(SL_30D_KEY_CLASS_JUMP, 1) == 1, "JUMP is SL's: it opens SL");
    expect(sl_owns() && g_cx.state == SL_CX_FOREGROUND,
           "one JUMP hands SL the display and the foreground state");
    expect(g_stock.menu.input_count == count_before_entry && g_stock.menu.open,
           "the stock handler saw no key for the entry; its menu is untouched");
    if (!sl_owns() || g_cx.state != SL_CX_FOREGROUND) {
        world_teardown(); /* no session: the section cannot proceed, and says so above */
        return;
    }
    stock_before = g_stock.menu; /* Canon's state as it stands when SL's session starts */
    {
        unsigned changes = sl_gui_display_changes(sl_cx_display(&g_cx));
        expect(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS && g_cx.rt.running &&
                   g_cx.sessions == 1 && g_ad.grants_live == 1,
               "one session opened with one arena inside the reserve");
        expect(g_cx.rt.session_bytes > 0 && g_cx.rt.session_bytes <= SL_30D_EMU_RESERVE_MAX,
               "the session fits the reserve");
        expect(sl_gui_display_changes(sl_cx_display(&g_cx)) == changes,
               "opening the session did not re-write the display authority");
    }
    expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME && g_cx.rt.gui->home_focus == 0,
           "SL opens at its home screen, first tile focused");
    expect(g_ad.present_calls > 0 && g_ad.present_rejects == 0,
           "SL presented its frame with no rejected row");
    bad = lcd_disagreements("entry frame");
    expect(bad == 0, bad ? g_why : "LCD is the GUI frame through the live palette, pixel by pixel");
    expect(lcd_bytes_away_from_stock() > 0, "SL's frame actually replaced Canon's screen");

    /* Navigation and the normal-context MENU-as-BACK control. */
    {
        int focus = g_cx.rt.gui->home_focus;
        unsigned long frames = g_cx.rt.frames;
        expect(press(0xAA, 1) == 1, "the Quick Control Dial is SL's while SL owns the screen");
        expect(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS, "the key is handled in SL's own step");
        expect(g_cx.rt.gui->home_focus == focus + 1 && g_cx.rt.frames == frames + 1,
               "one detent moves focus once and redraws once");
        expect(lcd_disagreements("after dial") == 0 && lcd_bytes_away_from_stock() > 0,
               "the LCD follows the focus change through the palette");
    }
    expect(press(0xA6, 0) == 1, "SET is SL's while SL owns the screen");
    (void)sl_cx_iterate(&g_cx);
    expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_TILE && g_cx.rt.gui->active_tile == 1,
           "SET opens the focused tile");
    expect(lcd_disagreements("tile screen") == 0, "the tile screen also matches the palette");
    expect(press(0xA0, 1) == 1, "MENU is SL's BACK inside SL's menu (normal-operation map)");
    (void)sl_cx_iterate(&g_cx);
    expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME, "MENU returns to SL's home screen");
    expect(lcd_disagreements("after BACK") == 0, "BACK redraws the matching frame");

    /* The updater context is a different map: its adapter never decodes MENU. */
    {
        SlInputEvent e = SL_INPUT_SET;
        uint32_t ts = 1;
        sl_30d_emu_key(&g_emu, 0xA0, 1);
        expect(g_pf.poll_input_event(g_pf.ctx, &e, &ts) == SL_OK && e == SL_INPUT_NONE,
               "updater-context adapter stays silent on MENU (R-17)");
        e = SL_INPUT_NONE;
        sl_30d_emu_key(&g_emu, 0xAA, 1);
        expect(g_pf.poll_input_event(g_pf.ctx, &e, &ts) == SL_OK && e == SL_INPUT_DOWN,
               "updater and normal map agree on the dial's logical step");
        e = SL_INPUT_NONE;
        sl_30d_emu_key(&g_emu, 0xA6, 0);
        expect(g_pf.poll_input_event(g_pf.ctx, &e, &ts) == SL_OK && e == SL_INPUT_SET,
               "updater and normal map agree on SET");
        e = SL_INPUT_NONE;
        sl_30d_emu_key(&g_emu, 0xA1, 0);
        expect(g_pf.poll_input_event(g_pf.ctx, &e, &ts) == SL_OK && e == SL_INPUT_NONE,
               "updater-context adapter emits no INFO event either");
    }

    /* Canon's state is untouched by the visit. */
    expect(memcmp(&stock_before, &g_stock.menu, sizeof(stock_before)) == 0,
           "Canon's menu state is unchanged by SL's session");
    expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME, "session still at home before exit");

    /* Exit: display and arena return, Canon's screen is restored. */
    {
        unsigned changes = sl_gui_display_changes(sl_cx_display(&g_cx));
        exit_sl_gesture();
        expect(!sl_owns() && g_cx.state == SL_CX_BACKGROUND,
               "a second JUMP returns the display");
        expect(sl_gui_display_changes(sl_cx_display(&g_cx)) == changes + 1,
               "the exit is one real ownership transition");
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && nothing_held(),
               "the session closes on SL's next step; nothing is left held");
    }
    expect(sl_30d_emu_stock_redraw(&g_emu) > 0 && lcd_is_stock(),
           "Canon's next redraw leaves no SL pixel");
    {
        unsigned long nav = g_canon_nav;
        int cursor = g_stock.menu.cursor;
        expect(press(0xAA, 1) == 0 && g_canon_nav == nav + 1 && g_stock.menu.cursor == cursor + 1,
               "after exit the dial is Canon's again and is consumed once");
    }
    /* Repeatable: a second visit starts clean and returns clean. */
    enter_sl();
    expect(sl_owns() && g_cx.state == SL_CX_FOREGROUND, "SL can be entered again");
    (void)sl_cx_iterate(&g_cx);
    expect(g_cx.rt.running && lcd_disagreements("second visit") == 0,
           "the second visit draws the matching frame");
    exit_sl_gesture();
    (void)sl_cx_iterate(&g_cx);
    expect(nothing_held() && !sl_owns(), "the second visit also releases everything");
    world_teardown();
}

/* ---- STOCK: stock control events preserved ------------------------------------------- */

static void accept_stock(void) {
    /* Every raw class the normal map knows, one representative per kind. */
    static const struct {
        int code, param;
    } k[] = {
        {0xA0, 1}, {0xA1, 0}, {0xA4, 0}, {0xA6, 0},          /* MENU INFO PLAY SET */
        {0xAA, 1}, {0xAA, 0xFF}, {0xA9, 1}, {0xA9, 0xFF},    /* dials, both directions */
        {0xA3, 1}, {0xA7, 1}, {0xA8, 1}, {0xB0, 1}, {0xB5, 1}, {0xB8, 1},
        {0xA5, 1}, {0xAB, 1}, {0xAC, 1},
        {0xAE, 1}, {0xAF, 1}, {0xB6, 1}, {0xB7, 1},
        {0xAD, 1}, {0xB1, 1}, {0xB4, 1}, {0xB9, 1}, {0xBF, 1}, {0x55, 1},
    };
    const int n = (int)(sizeof(k) / sizeof(k[0]));

    area("STOCK");
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up, Canon ready");
    open_stock_menu();
    {
        unsigned long nav0 = g_canon_nav, raw0 = g_canon_events;
        unsigned long consumed0 = g_cx.consumed, passed0 = g_cx.passed;
        unsigned long begins = g_emu.display_begin_calls;
        int taken = 0;
        for (int i = 0; i < n; i++) taken += press(k[i].code, k[i].param);
        expect(taken == 0 && g_cx.consumed == consumed0,
               "while Canon owns the screen SL takes no key at all");
        /* Six table entries are logical navigation (MENU, SET, and four dial detents);
         * every other class has no logical event and goes down Canon's own path. */
        expect(g_cx.passed == passed0 + 6,
               "every logical event was passed through, once per detent");
        expect(g_cx.state == SL_CX_BACKGROUND && !sl_owns() && g_emu.display_begin_calls == begins,
               "the key burst changes neither ownership nor the LCD");
        expect(g_canon_events == raw0 + (unsigned long)(n - 6),
               "Canon's own path saw every non-navigation class, including unknown ones");
        expect(g_canon_nav == nav0 + 6,
               "Canon's handler consumed every passed logical event");
    }

    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    if (!g_cx.rt.running) {
        world_teardown();
        return;
    }
    {
        unsigned long nav0 = g_canon_nav, consumed0 = g_cx.consumed;
        unsigned long passed0 = g_cx.passed;
        unsigned count = g_stock.menu.input_count;
        int focus = g_cx.rt.gui->home_focus;

        expect(press(0xAA, 1) == 1 && g_cx.consumed == consumed0 + 1,
               "the dial is SL's, consumed exactly once");
        (void)sl_cx_iterate(&g_cx);
        expect(g_cx.rt.gui->home_focus == focus + 1, "the detent moved SL's focus once");
        expect(g_stock.menu.input_count == count && g_canon_nav == nav0,
               "Canon's stock handler saw nothing for a consumed key");

        expect(press(0xAA, 0xFF) == 1, "the opposite detent is SL's too");
        (void)sl_cx_iterate(&g_cx);
        expect(g_cx.rt.gui->home_focus == focus, "CCW returns the focus by one");
        expect(press(0xA6, 0) == 1, "SET is SL's");
        (void)sl_cx_iterate(&g_cx);
        expect(press(0xA0, 1) == 1, "MENU is SL's BACK");
        (void)sl_cx_iterate(&g_cx);

        expect(press(0xAA, 0) == 0 && g_cx.consumed == consumed0 + 4,
               "a zero-detent dial message is not an event and is not consumed");
        expect(g_cx.passed == passed0, "the zero-detent message produces no event to pass");

        expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME, "SL is back at home");
    }

    /* A Canon key returns the screen and is consumed exactly once by Canon. */
    {
        unsigned long nav0 = g_canon_nav;
        expect(press(0xA1, 0) == 0 && g_canon_nav == nav0,
               "INFO is not a logical SL event: SL's filter is not asked");
        expect(!sl_owns() && g_cx.state == SL_CX_BACKGROUND,
               "INFO returns the display before Canon draws its screen");
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && nothing_held(),
               "the closed session is released on the next step");
        expect(g_canon_events > 0, "Canon consumed the INFO message itself");
    }
    /* Canon-owned classes all pass while SL owns the screen, and each returns it. */
    {
        static const int canon_classes[] = {0xA5, 0xB1, 0xBF};
        for (unsigned i = 0; i < sizeof(canon_classes) / sizeof(canon_classes[0]); i++) {
            enter_sl();
            (void)sl_cx_iterate(&g_cx);
            expect(press(canon_classes[i], 1) == 0 && !sl_owns(),
                   "a hardware/unknown class passes and Canon gets the screen back");
            (void)sl_cx_iterate(&g_cx);
            expect(nothing_held(), "the session closes after the Canon class");
        }
    }
    /* Shutter keys only return the screen; capture is a notification. */
    {
        int shots = g_stock.shots;
        enter_sl();
        (void)sl_cx_iterate(&g_cx);
        expect(sl_cx_filter_key(&g_cx, SL_INPUT_SHUTTER_HALF) == 0 && !sl_owns() &&
                   !g_cx.shooting && g_stock.shots == shots,
               "a half press returns the screen and invents no capture");
        (void)sl_cx_iterate(&g_cx);
        enter_sl();
        (void)sl_cx_iterate(&g_cx);
        expect(sl_cx_filter_key(&g_cx, SL_INPUT_SHUTTER_FULL) == 0 && !sl_owns() &&
                   g_stock.shots == shots,
               "a full press also invents no capture");
        (void)sl_cx_iterate(&g_cx);
        expect(nothing_held(), "the shutter key left nothing held");
    }
    /* A logical Canon event handed to the filter returns the screen at once. */
    {
        enter_sl();
        (void)sl_cx_iterate(&g_cx);
        expect(sl_cx_filter_key(&g_cx, SL_INPUT_INFO) == 0 && !sl_owns() &&
                   g_cx.state == SL_CX_BACKGROUND,
               "a logical Canon event passed to the filter returns the screen");
        (void)sl_cx_iterate(&g_cx);
        expect(nothing_held(), "the session closes after the logical Canon event");
    }
    /* A Canon dialog preempting SL between rows stops the frame immediately. */
    {
        enter_sl();
        (void)sl_cx_iterate(&g_cx);
        (void)press(0xAA, 1); /* a redraw, so the next step presents rows */
        g_inj.kind = INJ_CANON_GUI;
        g_inj.row = g_inj.rows + 7;
        expect(sl_cx_iterate(&g_cx) == SL_CX_FG_PERIOD_MS && g_inj.fired,
               "a Canon dialog arrives between two rows of an SL frame");
        expect(g_ad.present_calls == g_inj.presents_at_fire && !sl_owns(),
               "no SL row is drawn after the revocation and Canon owns the screen");
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && nothing_held(),
               "the revoked session is released on the next step");
    }
    expect(g_cf.writes == 0, "no card write happened in concurrent mode");
    world_teardown();
}

/* ---- CAPS: capability-gated features -------------------------------------------------- */

static int gated_items_disabled(void) {
    const sl_gui_app_t *app = g_cx.rt.gui;
    int gated = 0;
    for (int s = 0; s < app->tile_count; s++) {
        const sl_gui_tile_screen_t *sc = &app->screens[s];
        for (int i = 0; i < sc->item_count; i++) {
            const sl_gui_item_t *it = &sc->items[i];
            int expected;
            if (it->capability < 0) continue;
            gated++;
            expected = it->capability < SL_GUI_CAP_COUNT ? app->capabilities[it->capability] : 0;
            if (sl_gui_item_is_available(app, it) != (expected ? 1 : 0)) {
                snprintf(g_why, sizeof(g_why), "item %s/%s availability disagrees with the flag",
                         sc->tile_id, it->key);
                return 0;
            }
            if (!expected) {
                char value[32];
                sl_gui_item_display_value(app, it, value, sizeof(value));
                if (strcmp(value, "Unavailable") != 0 ||
                    sl_gui_item_unavailable_reason(app, it)[0] == '\0') {
                    snprintf(g_why, sizeof(g_why), "item %s/%s is not clearly disabled",
                             sc->tile_id, it->key);
                    return 0;
                }
            }
        }
    }
    if (!gated) {
        snprintf(g_why, sizeof(g_why), "no capability-gated item exists: vacuous check");
        return 0;
    }
    return 1;
}

static void accept_caps(void) {
    SlCapabilitySet base, seen;
    static sl_gui_app_t copy;

    area("CAPS");
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up, Canon ready");
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    expect(g_cx.rt.running, "a session is open for the capability checks");
    if (!g_cx.rt.running) {
        world_teardown();
        return;
    }

    memset(&base, 0, sizeof(base));
    base.struct_size = sizeof(base);
    g_pf.get_capabilities(g_pf.ctx, &base);
    memset(&seen, 0, sizeof(seen));
    seen.struct_size = sizeof(seen);
    g_cx.pf.get_capabilities(g_cx.pf.ctx, &seen);
    expect((base.flags & SL_CAP_FILE_WRITE) && (base.storage_flags & SL_STORAGE_FS_MOUNTED),
           "the adapter below can write to the mounted card");
    expect((seen.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |
                          SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC)) == 0 &&
               seen.max_path_bytes == 0,
           "the policy's one capability view grants no file access");

    /* Every file entry refuses without reaching the card, and each refusal is counted. */
    {
        unsigned long before = card_calls();
        unsigned long refused = g_cx.storage_refused;
        size_t got = 1;
        char name[] = "NOPE.JPG";
        expect(g_cx.pf.file_open(g_cx.pf.ctx, name, SL_FILE_WRITE) < 0, "gated file_open refuses");
        expect(g_cx.pf.file_close(g_cx.pf.ctx, -1) == SL_ERR_UNSUPPORTED, "gated file_close refuses");
        expect(g_cx.pf.file_read(g_cx.pf.ctx, -1, g_rgb, 1, &got) == SL_ERR_UNSUPPORTED &&
                   got == 0,
               "gated file_read refuses");
        expect(g_cx.pf.file_write(g_cx.pf.ctx, -1, g_rgb, 1, &got) == SL_ERR_UNSUPPORTED &&
                   got == 0,
               "gated file_write refuses");
        expect(g_cx.pf.file_read_at(g_cx.pf.ctx, -1, 0, g_rgb, 1, &got) == SL_ERR_UNSUPPORTED,
               "gated file_read_at refuses");
        expect(g_cx.pf.file_sync(g_cx.pf.ctx, -1) == SL_ERR_UNSUPPORTED, "gated file_sync refuses");
        expect(g_cx.pf.file_exists(g_cx.pf.ctx, name) == SL_ERR_UNSUPPORTED,
               "gated file_exists refuses");
        expect(g_cx.pf.file_remove(g_cx.pf.ctx, name) == SL_ERR_UNSUPPORTED,
               "gated file_remove refuses");
        expect(card_calls() == before, "no gated entry point reached the emulated card");
        expect(g_cx.storage_refused == refused + 8, "every refusal is counted, one per call");
        expect(sl_rt_submit_develop(&g_cx.rt, "IN.PPM", "OUT.JPG") == SL_ERR_UNSUPPORTED &&
                   card_calls() == before,
               "the runtime's develop job is refused before the card is touched");
    }

    /* One capability view: the GUI's flags must not offer what the platform lacks. */
    expect(g_cx.rt.caps.has_live_view == 0 && !g_cx.rt.gui->live_view.supported &&
               g_cx.rt.gui->capabilities[SL_GUI_CAP_LIVE_VIEW] == 0,
           "Live View is unavailable in the platform, the runtime and the GUI");
    expect(!g_cx.rt.gui->capabilities[SL_GUI_CAP_LIVE_VIEW] || g_cx.rt.caps.has_live_view,
           "no GUI capability exceeds the platform's capability set");
    expect(gated_items_disabled(), g_why);
    expect(g_cx.rt.gui->capabilities[SL_GUI_CAP_FUSION] == 0,
           "Fusion is not offered: no product implementation exists");

    /* A gated item cannot be changed, and says so. */
    {
        sl_gui_item_t *item;
        sl_gui_tile_screen_t *sc;
        int value;
        expect(press(0xAA, 1) == 1, "navigate to the Fusion tile");
        (void)sl_cx_iterate(&g_cx);
        expect(press(0xA6, 0) == 1, "open the Fusion tile");
        (void)sl_cx_iterate(&g_cx);
        expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_TILE && g_cx.rt.gui->active_tile == 1,
               "the Fusion tile is open");
        sc = sl_gui_get_active_screen_mut(g_cx.rt.gui);
        item = sl_gui_find_item_mut(g_cx.rt.gui, "fusion", "fusion_mode");
        expect(sc && item && item == &sc->items[sc->selected] &&
                   !sl_gui_item_is_available(g_cx.rt.gui, item),
               "its first item is the gated Fusion mode");
        if (!item) return;   /* catalog lost the item: the failure is recorded */
        value = item->value_index;
        expect(press(0xA6, 0) == 1, "SET on the gated item is delivered to SL");
        (void)sl_cx_iterate(&g_cx);
        expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_DETAIL &&
                   strncmp(g_cx.rt.gui->status, "Fusion unavailable", 18) == 0,
               "the detail screen states the capability is unavailable");
        expect(press(0xAA, 1) == 1, "a dial step on the disabled item is consumed");
        (void)sl_cx_iterate(&g_cx);
        expect(item->value_index == value &&
                   strncmp(g_cx.rt.gui->status, "Fusion unavailable", 18) == 0,
               "the disabled item's value cannot be changed");
        expect(lcd_disagreements("disabled item") == 0,
               "the disabled state is what the LCD shows");
        (void)press(0xA0, 1);
        (void)sl_cx_iterate(&g_cx);
        (void)press(0xA0, 1);
        (void)sl_cx_iterate(&g_cx);
        expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME, "back at home after the gated item");
    }

    /* The Live View pseudo-tile is a disabled status, never an operation. */
    {
        int focus;
        int steps = 0;
        unsigned long card = card_calls();
        while ((focus = g_cx.rt.gui->home_focus) != g_cx.rt.gui->tile_count && steps++ < 8) {
            (void)press(0xAA, 1);
            (void)sl_cx_iterate(&g_cx);
        }
        expect(focus == g_cx.rt.gui->tile_count, "the Live View entry is reachable");
        expect(press(0xA6, 0) == 1, "SET is delivered on the Live View entry");
        (void)sl_cx_iterate(&g_cx);
        expect(g_cx.rt.gui->screen == SL_GUI_SCREEN_HOME &&
                   strncmp(g_cx.rt.gui->status, "Unavailable until genuine sensor Live View", 42) == 0,
               "activating it reports unavailability and opens nothing");
        expect(card_calls() == card && !g_cx.rt.gui->live_view.supported,
               "no platform operation or capability is invented");
        expect(lcd_disagreements("live view status") == 0, "the status text is on the LCD");
    }

    /* The GUI model accepts only the four documented logical controls. */
    copy = *g_cx.rt.gui;
    (void)sl_gui_handle_event(&copy, (sl_gui_event_t)9);
    expect(strcmp(copy.status, "Ignored: 9") == 0,
           "an event with no physical source is ignored, not mapped");
    expect(copy.screen == g_cx.rt.gui->screen && copy.home_focus == g_cx.rt.gui->home_focus,
           "the ignored event changes no screen state");

    /* No invented physical controls in the normal-operation map. */
    {
        int bad = 0, live = 0;
        for (int code = 0xA0; code <= 0xBF && !bad; code++) {
            static const int params[] = {0, 1, 0x7F, 0x80, 0xFF};
            for (unsigned p = 0; p < sizeof(params) / sizeof(params[0]); p++) {
                sl_30d_key_t k = sl_30d_classify_key(code, params[p]);
                if (k.kind != SL_30D_KEY_NAV) continue;
                if (k.count <= 0) {
                    if (k.event != SL_INPUT_NONE) bad = 1;
                    continue;
                }
                if (k.event != SL_INPUT_UP && k.event != SL_INPUT_DOWN &&
                    k.event != SL_INPUT_SET && k.event != SL_INPUT_MENU)
                    bad = 1;
                if (k.event == SL_INPUT_UP || k.event == SL_INPUT_DOWN) {
                    if (code != 0xA9 && code != 0xAA) bad = 1;
                    live++;
                }
            }
        }
        expect(!bad && live > 0,
               "only the dials yield UP/DOWN and no absent physical control is mapped");
        expect(sl_30d_classify_key(0xA0, 1).event == SL_INPUT_MENU &&
                   sl_30d_classify_key(0xA6, 0).event == SL_INPUT_SET,
               "MENU and SET are the only named buttons SL navigates with");
    }
    exit_sl_gesture();
    (void)sl_cx_iterate(&g_cx);
    expect(nothing_held(), "the capability session closes cleanly");
    world_teardown();
}

/* ---- MEMORY: insufficient memory ------------------------------------------------------ */

static int start_session(size_t reserve, size_t *session) {
    if (!world_up(reserve) || !canon_ready()) return 0;
    enter_sl();
    if (sl_cx_iterate(&g_cx) != SL_CX_FG_PERIOD_MS || !g_cx.rt.running) return 0;
    if (session) *session = g_cx.rt.session_bytes;
    return 1;
}

static void accept_memory(void) {
    size_t session = 0;

    area("MEMORY");
    expect(start_session(SL_30D_EMU_RESERVE_MAX, &session) && session > 0 &&
               session <= SL_30D_EMU_RESERVE_MAX,
           "a full reserve starts one session; its measured size fits");
    expect(g_ad.high_water == session, "the reserve high-water is one session");
    exit_sl_gesture();
    (void)sl_cx_iterate(&g_cx);
    expect(nothing_held(), "the measured session released everything");
    world_teardown();

    /* Exactly the measured size is accepted: the boundary is real, not conservative. */
    {
        size_t again = 0;
        expect(start_session(session, &again) && again == session,
               "a reserve of exactly the session size is accepted");
        exit_sl_gesture();
        (void)sl_cx_iterate(&g_cx);
        expect(nothing_held(), "the exact-size session released everything");
        world_teardown();
    }

    /* One byte short is refused as a fault that returns the display and leaks nothing. */
    expect(world_up(session - 1) && canon_ready(), "world up with a reserve one byte short");
    {
        SlCapabilitySet c;
        unsigned long begins = g_emu.display_begin_calls;
        unsigned long card = card_calls();
        memset(&c, 0, sizeof(c));
        c.struct_size = sizeof(c);
        g_cx.pf.get_capabilities(g_cx.pf.ctx, &c);
        expect(c.ram_budget_bytes == session - 1, "the short reserve is reported exactly");
        enter_sl();
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && !g_cx.rt.running &&
                   g_cx.last == SL_ERR_NOMEM && g_cx.faults == 1,
               "a session that does not fit is refused as a fault (SL_ERR_NOMEM)");
        expect(!sl_owns() && sl_cx_state(&g_cx) == SL_CX_BACKGROUND && nothing_held(),
               "the refusal returns the display and leaves nothing held");
        expect(g_emu.display_begin_calls == begins && card_calls() == card,
               "a refused session draws nothing and touches no card");
        expect(g_ad.present_calls == 0, "no row was presented for the refused session");
        /* Canon is still usable and the refusal is repeatable. */
        expect(sl_30d_emu_stock_redraw(&g_emu) > 0 && lcd_is_stock(),
               "Canon's screen is intact after the refusal");
        enter_sl();
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_cx.faults == 2 &&
                   g_cx.last == SL_ERR_NOMEM && !sl_owns(),
               "the refusal is repeatable and does not poison the policy");
        {
            int open = g_stock.menu.open;
            expect(press(0xA0, 1) == 0 && g_stock.menu.open == !open,
                   "Canon's MENU still works after the refusals");
        }
        expect(nothing_held(), "nothing leaks across repeated refusals");
    }
    world_teardown();

    /* No reserve at all: the adapter reports nothing and SL never starts. */
    expect(world_up(0) && canon_ready(), "world up with no reserve");
    {
        SlCapabilitySet c;
        unsigned long begins = g_emu.display_begin_calls;
        unsigned long card = card_calls();
        memset(&c, 0, sizeof(c));
        c.struct_size = sizeof(c);
        g_cx.pf.get_capabilities(g_cx.pf.ctx, &c);
        expect(c.ram_budget_bytes == 0 && c.allocator_mode == SL_ALLOC_NONE,
               "no reserve is reported as zero bytes and no allocator");
        enter_sl();
        expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && g_cx.last == SL_ERR_NOMEM &&
                   !g_cx.rt.running && !sl_owns() && nothing_held(),
               "without a reserve SL does not start and Canon keeps the display");
        expect(g_emu.display_begin_calls == begins && card_calls() == card,
               "the no-reserve refusal makes no platform call");
    }
    world_teardown();
}

/* ---- SHUTDOWN: orderly shutdown ------------------------------------------------------- */

static void accept_shutdown(void) {
    area("SHUTDOWN");
    /* 1. Synchronous power-off between steps. */
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up, Canon ready");
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    expect(g_cx.rt.running && sl_owns(), "a session is open before power-off");
    expect(sl_30d_shutdown(&g_ad) == SL_ERR_BUSY,
           "the adapter refuses to close while an arena grant is live");
    {
        unsigned long presents = g_ad.present_calls;
        unsigned long passed = g_cx.passed;
        expect(sl_cx_power_off(&g_cx) == 0, "the 0x5C handler's synchronous power-off returns 0");
        expect(!sl_owns() && g_cx.state == SL_CX_STOPPED && !g_cx.rt.running && nothing_held(),
               "display returned and session released before the handler returns");
        expect(g_ad.present_calls == presents &&
                   g_cx.pf.display_present_rect(g_cx.pf.ctx, NULL, 0, 0, 1, 1) == SL_ERR_BUSY,
               "after power-off no SL draw can reach the LCD");
        expect(press(0xAA, 1) == 0 && g_cx.passed > passed,
               "after power-off every key is Canon's");
        expect(sl_cx_power_off(&g_cx) == -1 && sl_cx_iterate(&g_cx) == -1,
               "power-off is idempotent and SL's task exits");
    }
    {
        sl_cx_notify(&g_cx, SL_CX_EV_CANON_READY);
        (void)press(SL_30D_KEY_CLASS_JUMP, 1);
        sl_cx_notify(&g_cx, SL_CX_EV_SHOOT_BEGIN);
        expect(g_cx.state == SL_CX_STOPPED && !sl_owns(),
               "notifications after STOPPED change nothing");
    }
    expect(sl_30d_shutdown(&g_ad) == SL_OK && sl_30d_shutdown(&g_ad) == SL_OK,
           "the adapter closes after power-off, idempotently");
    expect(g_emu.display_begin_calls == g_emu.display_end_calls && g_emu.lock_depth == 0 &&
               g_emu.lock_errors == 0,
           "every display begin has its end and the lock never nested");
    world_teardown();

    /* 2. Power-off preempts SL inside a step: deferred release, no further row. */
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up for an in-step power-off");
    enter_sl();
    g_inj.kind = INJ_POWER;
    g_inj.row = 20;
    expect(sl_cx_iterate(&g_cx) == -1 && g_inj.fired && g_inj.rc == 0,
           "power-off preempts SL inside a step; SL exits on the same pass (SL-015)");
    expect(g_inj.owner_at_fire == SL_GUI_OWNER_STOCK && g_inj.grants_at_fire == 1,
           "display returned at once; the session is not freed under the suspended step");
    expect(g_ad.present_calls == g_inj.presents_at_fire && g_emu.lock_depth == 0,
           "the resumed step draws no further row");
    expect(sl_cx_iterate(&g_cx) == -1 && nothing_held(),
           "SL's own task releases the session, then exits");
    world_teardown();

    /* 3. Power-off while Canon records: released, no card write. */
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up while Canon records");
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    shoot_begin();
    expect(sl_cx_power_off(&g_cx) == 0 && !sl_owns() && nothing_held() && g_cf.writes == 0,
           "power-off during a shot releases everything and writes nothing");
    shoot_end();
    expect(nothing_held() && g_cx.state == SL_CX_STOPPED,
           "Canon can finish the shot with SL stopped and holding nothing");
    world_teardown();

    /* 4. Orderly close of an idle session, without power-off. */
    expect(world_up(SL_30D_EMU_RESERVE_MAX) && canon_ready(), "world up for an orderly close");
    enter_sl();
    (void)sl_cx_iterate(&g_cx);
    exit_sl_gesture();
    expect(sl_cx_iterate(&g_cx) == SL_CX_IDLE_PERIOD_MS && nothing_held(),
           "closing the menu releases the session on the next step");
    expect(sl_30d_shutdown(&g_ad) == SL_OK, "the adapter then closes cleanly");
    world_teardown();
}

/* ---- entry point ---------------------------------------------------------------------- */

int main(void) {
    printf("Silver Lantern minimal-alpha acceptance suite (independent of the alpha harness)\n");
    printf("contract v%d.%d; SIMULATED services; offline only\n", SL_CONTRACT_MAJOR,
           SL_CONTRACT_MINOR);
    accept_init();
    accept_menu();
    accept_stock();
    accept_caps();
    accept_memory();
    accept_shutdown();

    printf("results\n");
    printf("  checks: %u, failures: %d\n", g_checks, g_fail);
    fputs(g_fail ? "ACCEPT FAILED\n" : "ACCEPT OK\n", stdout);
    return g_fail ? 1 : 0;
}
