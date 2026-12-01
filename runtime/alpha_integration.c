/* alpha_integration.c -- Silver Lantern embedded alpha integration target (offline).
 *
 * This is the executable acceptance target for the embedded alpha: it links the portable
 * runtime (sl_runtime.c), the EOS 30D Platform Contract v0.2 adapter (sl_30d.c), the
 * portable GUI (gui/sl_gui_model.c, gui/sl_gui_render.c), the hardware-tested MPU key
 * decoder (payload/text/sl_input.c), and the emulated 30D service body (sl_30d_emu.c).
 * It runs one session end to end and prints one PASS/FAIL line per integration gate.
 *
 * It is NOT a firmware installer and NOT camera code:
 *   - no FIR, BIN, bootflag or flash write path is present or callable here;
 *   - all camera services are the explicitly labelled SIMULATED body;
 *   - the only outputs are stdout and the process exit code;
 *   - a host build and an armv5te build must produce the same gates.
 *
 * Photography is frozen for this alpha (docs/PHOTOGRAPHY_FREEZE.sha256). The photography
 * modules stay linked but are not exercised: the adapter has no storage, so a develop job
 * is refused. That refusal is itself a gate (PHOTO-FROZEN).
 *
 * usage: alpha_integration
 * Exit code 0 = every gate passed. GPLv2. Part of Silver Lantern.
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_runtime.h"

#include <stdio.h>
#include <string.h>

static sl_30d_emu_t emu;
static sl_30d_t ad;
static sl_platform_t pf;
static sl_runtime_t rt;
static uint8_t rgb[SL_GUI_FB_SIZE];
static uint8_t packed_expected[SL_30D_LCD_FB_BYTES];

static int g_checks, g_fail;
static size_t g_session_bytes;

static void check(const char *gate, int ok, const char *what) {
    printf("GATE %-12s %s  %s\n", gate, ok ? "PASS" : "FAIL", what);
    g_checks++;
    if (!ok) g_fail++;
}

static sl_30d_services_t services(void) { return sl_30d_emu_services(&emu); }

static int setup(void) {
    sl_30d_services_t svc;
    sl_30d_emu_init(&emu);
    emu.verbose = 0;                       /* gates, not a log dump */
    svc = services();
    memset(&ad, 0, sizeof(ad));
    if (sl_30d_init(&ad, &svc) != SL_OK) return 0;
    pf = sl_30d_platform(&ad);
    return 1;
}

static SlCapabilitySet caps(void) {
    SlCapabilitySet c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c);
    pf.get_capabilities(pf.ctx, &c);
    return c;
}

static int platform_complete(const sl_platform_t *p) {
    return p->contract_version && p->get_capabilities && p->arena_init && p->arena_release &&
           p->display_present_rect && p->poll_input_event && p->file_open && p->file_close &&
           p->file_read && p->file_write && p->file_read_at && p->file_sync &&
           p->file_exists && p->file_remove && p->log;
}

/* The adapter's documented blit convention (sl_30d.c luma4): independent re-implementation
 * used only to compare the emulated LCD against the GUI's RGB frame. */
static unsigned luma4(const uint8_t *p) {
    unsigned y = (77u * p[0] + 150u * p[1] + 29u * p[2] + 128u) >> 8;
    return y >> 4;
}

static void pack_golden(const uint8_t *src_rgb) {
    memset(packed_expected, 0, sizeof(packed_expected));
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        const uint8_t *src = src_rgb + (size_t)y * SL_30D_LCD_W * 3;
        uint8_t *row = packed_expected + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = luma4(src + (size_t)x * 3);
            if (x & 1) row[x >> 1] |= (uint8_t)(v << 4);
            else       row[x >> 1] |= (uint8_t)v;
        }
    }
}

static int lcd_matches_gui(void) {
    sl_gui_render_rgb(rt.gui, rgb);
    pack_golden(rgb);
    return memcmp(emu.fb, packed_expected, sizeof(emu.fb)) == 0;
}

static int lcd_has_detail(void) {
    unsigned seen[16];
    int distinct = 0;
    memset(seen, 0, sizeof(seen));
    for (size_t i = 0; i < sizeof(emu.fb); i++) {
        unsigned lo = emu.fb[i] & 0xFu, hi = emu.fb[i] >> 4;
        if (!seen[lo]++) distinct++;
        if (!seen[hi]++) distinct++;
    }
    return distinct >= 4;
}

static void gate_contract(void) {
    sl_contract_version_t v;
    check("CONTRACT", setup(), "adapter starts over the emulated 30D services");
    check("CONTRACT", platform_complete(&pf), "all 15 contract table entries are non-NULL");
    v = pf.contract_version(pf.ctx);
    check("CONTRACT", v.major == 0 && v.minor == 2, "contract version is 0.2");
}

static void gate_caps(void) {
    SlCapabilitySet c = caps();
    check("CAPS", c.flags == (SL_CAP_DISPLAY | SL_CAP_INPUT | SL_CAP_LOGGING),
          "enabled flags are exactly display + input + logging");
    check("CAPS", c.display_width == 320 && c.display_height == 240 &&
                  c.display_formats == SL_FMT_RGB888 && c.display_can_present_partial,
          "display is 320x240 RGB888 with partial present");
    check("CAPS", !c.has_live_view && !c.has_full_field_preview && c.max_preview_fps == 0,
          "no Live View / full-field preview / fps claim");
    check("CAPS", c.raw_width == 3504 && c.raw_height == 2336,
          "sensor geometry is the documented nominal, not a readout claim");
    check("CAPS", c.has_cf == 1 && c.storage_flags == SL_STORAGE_UPDATER_CONTEXT &&
                  c.max_path_bytes == 0,
          "card slot present, updater context only, no filesystem path");
    check("CAPS", c.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX &&
                  c.ram_budget_largest_block == SL_30D_EMU_RESERVE_MAX &&
                  c.allocator_mode == SL_ALLOC_STATIC_ARENA,
          "RAM budget equals the SIMULATED reserve, nothing more");
    check("CAPS", c.input_flags == ((1u << SL_INPUT_UP) | (1u << SL_INPUT_DOWN) |
                                    (1u << SL_INPUT_SET)),
          "logical input is exactly UP, DOWN, SET");
    check("CAPS", c.tick_ms_resolution == 0 && !(c.flags & SL_CAP_TIMING),
          "no timing service is invented");
}

static void gate_session(void) {
    check("SESSION", sl_rt_init(&rt, &pf) == SL_OK && rt.running,
          "runtime session starts on the adapter");
    g_session_bytes = rt.session_bytes;
    check("SESSION", ad.grants_live == 1 && ad.used == rt.session_bytes,
          "session arena is exactly one recorded grant");
    check("SESSION", sl_rt_step(&rt) == SL_OK && rt.frames == 1,
          "first cooperative step reaches the display");
    check("SESSION", emu.lock_depth == 0 && emu.lock_errors == 0 && emu.lock_max == 1,
          "display lock is taken once and released");
    check("SESSION", emu.display_begin_calls > 0 &&
                     emu.display_begin_calls == emu.display_end_calls,
          "every display begin is paired with an end");
    check("SESSION", ad.present_rejects == 0, "no display present was rejected");
}

static void gate_display(void) {
    check("DISPLAY", lcd_matches_gui(),
          "emulated LCD equals the GUI frame under the documented packing");
    check("DISPLAY", lcd_has_detail(), "presented frame carries more than a blank screen");
}

static void gate_input(void) {
    int focus = rt.gui->home_focus;
    unsigned long frames = rt.frames;
    unsigned long events = rt.events;

    sl_30d_emu_key(&emu, 0xAA, 0x01);              /* Quick Control Dial CW = DOWN */
    check("INPUT", sl_rt_step(&rt) == SL_OK && rt.gui->home_focus == focus + 1 &&
                   rt.frames == frames + 1 && rt.events == events + 1,
          "dial DOWN reaches the GUI model and forces one redraw");
    check("INPUT", lcd_matches_gui(), "redrawn LCD matches the updated GUI frame");

    sl_30d_emu_key(&emu, 0xA6, 0x00);              /* SET */
    check("INPUT", sl_rt_step(&rt) == SL_OK && rt.gui->screen == SL_GUI_SCREEN_TILE,
          "SET opens the focused tile screen");
    check("INPUT", lcd_matches_gui(), "tile screen is presented through the adapter");
}

static void gate_photo_frozen(void) {
    unsigned long cf_before = emu.cf_calls;
    check("PHOTO-FROZEN", sl_rt_submit_develop(&rt, "IN.CR2", "OUT.JPG") == SL_ERR_UNSUPPORTED,
          "develop job is refused: photography is frozen and the context has no storage");
    check("PHOTO-FROZEN", ad.file_calls == 0 && emu.cf_calls == cf_before,
          "refusal makes no file call and no further card access");
}

static void gate_shutdown(void) {
    rt.cfg_dirty = 1;                              /* pretend a setting changed */
    check("SHUTDOWN", sl_rt_shutdown(&rt) == SL_ERR_UNSUPPORTED,
          "unsaveable settings are reported, not silently dropped");
    check("SHUTDOWN", ad.file_calls == 0 && emu.cf_calls == 1,
          "shutdown still makes no file or card access");
    check("SHUTDOWN", ad.grants_live == 0 && ad.used == 0 && !rt.running,
          "session arena is returned and the runtime stops");
    check("SHUTDOWN", sl_30d_shutdown(&ad) == SL_OK && sl_30d_shutdown(&ad) == SL_OK,
          "adapter shutdown is clean and idempotent");
    check("SHUTDOWN", emu.lock_depth == 0 && emu.lock_errors == 0,
          "no display lock survives shutdown");
}

static void gate_fail_closed(void) {
    {   /* a missing service implementation is refused, never faked */
        sl_30d_services_t svc = services();
        svc.input_pop = NULL;
        memset(&ad, 0, sizeof(ad));
        check("FAIL-CLOSED", sl_30d_init(&ad, &svc) == SL_ERR_INVALID_ARG,
              "incomplete service table is rejected at init");
    }
    {   /* reserve one byte short of the measured session (target independent) */
        size_t short_by = g_session_bytes ? g_session_bytes - 1 : 1024;
        setup();
        emu.ram_budget = emu.reserve_size = short_by;
        {
            sl_30d_services_t svc = services();
            memset(&ad, 0, sizeof(ad));
            check("FAIL-CLOSED", sl_30d_init(&ad, &svc) == SL_OK,
                  "adapter starts with a reserve one byte short of the session");
            pf = sl_30d_platform(&ad);
            check("FAIL-CLOSED", sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && !rt.running,
                  "runtime refuses a reserve one byte short of its session");
            check("FAIL-CLOSED", ad.grants_live == 0 && ad.used == 0,
                  "refused session leaves no grant behind");
            check("FAIL-CLOSED", sl_30d_shutdown(&ad) == SL_OK, "adapter shuts down after refusal");
        }
    }
    {   /* no reserve at all */
        setup();
        emu.ram_budget = emu.reserve_size = 0;
        {
            sl_30d_services_t svc = services();
            SlCapabilitySet c;
            memset(&ad, 0, sizeof(ad));
            check("FAIL-CLOSED", sl_30d_init(&ad, &svc) == SL_OK, "adapter starts without a reserve");
            pf = sl_30d_platform(&ad);
            c = caps();
            check("FAIL-CLOSED", c.ram_budget_bytes == 0 && c.allocator_mode == SL_ALLOC_NONE,
                  "no reserve is reported as zero, not padded");
            check("FAIL-CLOSED", sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && !rt.running,
                  "runtime refuses to start without memory");
            check("FAIL-CLOSED", sl_30d_shutdown(&ad) == SL_OK, "adapter shuts down");
        }
    }
    {   /* no Canon draw context: busy, but the grant is still owned and released */
        setup();
        emu.draw_context = 0;
        check("FAIL-CLOSED", sl_rt_init(&rt, &pf) == SL_OK, "runtime starts without a draw context");
        check("FAIL-CLOSED", sl_rt_step(&rt) == SL_ERR_BUSY, "present outside a draw context is busy");
        check("FAIL-CLOSED", ad.grants_live == 1 && emu.lock_depth == 0,
              "busy present holds no lock and leaks no grant");
        check("FAIL-CLOSED", sl_rt_shutdown(&rt) == SL_OK, "runtime shuts down after a busy present");
        check("FAIL-CLOSED", sl_30d_shutdown(&ad) == SL_OK, "adapter shuts down");
    }
}

static void gate_cycles(void) {
    size_t session = 0;
    int ok = 1;
    for (int i = 0; i < 8 && ok; i++) {
        if (!setup()) { ok = 0; break; }
        if (sl_rt_init(&rt, &pf) != SL_OK) { ok = 0; break; }
        session = rt.session_bytes;
        if (sl_rt_step(&rt) != SL_OK) ok = 0;
        if (sl_rt_shutdown(&rt) != SL_OK) ok = 0;
        if (ad.grants_live != 0 || ad.used != 0 || !sl_rt_idle(&rt) || emu.lock_depth != 0) ok = 0;
        if (sl_30d_shutdown(&ad) != SL_OK) ok = 0;
    }
    check("CYCLES", ok, "eight init/step/shutdown cycles complete");
    check("CYCLES", ad.grants_live == 0 && ad.used == 0 && ad.high_water == session,
          "repeated sessions do not accumulate grants or memory");
    check("CYCLES", emu.lock_depth == 0 && emu.lock_errors == 0 && emu.lock_max == 1,
          "repeated sessions do not accumulate locks");
    check("CYCLES", session > 0 && session <= SL_30D_EMU_RESERVE_MAX,
          "session size is bounded by the reported reserve");
}

int main(void) {
    printf("Silver Lantern -- embedded alpha integration target (OFFLINE)\n");
    printf("contract v%d.%d; camera services are the SIMULATED 30D body\n",
           SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);
    printf("no firmware, bootflag, flash or card write path is included\n\n");

    gate_contract();
    gate_caps();
    gate_session();
    gate_display();
    gate_input();
    gate_photo_frozen();
    gate_shutdown();
    gate_fail_closed();
    gate_cycles();

    printf("\nALPHA INTEGRATION: %s (%d checks, %d failed)\n",
           g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
