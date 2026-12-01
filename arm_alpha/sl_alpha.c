/* sl_alpha.c -- Silver Lantern alpha executable, built to run under an ARM emulator.
 *
 * This is the whole product as it stands, as one offline executable: the portable
 * runtime (runtime/sl_runtime.c) driving the portable GUI (gui/), once over the EOS 30D
 * platform adapter (runtime/sl_30d.c) and once over the simulated platform
 * (runtime/sl_simpf.c) so the photography path can produce a file.  Nothing here runs on a
 * camera and nothing here is a firmware image; see docs/ARM_ALPHA.md.
 *
 * Station 1 -- 30D adapter over emulated services (runtime/sl_30d_emu.c):
 *   The adapter is the Platform Contract v0.2 table a camera build would link.  It reports
 *   the services the verified updater context has and disables the rest.  The MPU key
 *   messages the hardware sends (0xA6 SET, 0xAA Quick Control Dial) are decoded by
 *   payload/text/sl_input.c, move the GUI, and the GUI's per-row present calls are packed
 *   into the emulated 4bpp LCD.  Storage is disabled by design, so a develop job must be
 *   refused and no file call may reach the services.  The packed LCD is written out as a
 *   PPM by this harness (stdio, not through the contract) for a human-checkable artifact.
 *
 * Station 2 -- simulated platform with a storage directory:
 *   A P6 chart is developed to JPEG through the contract, proving the same binary carries
 *   the photography path.  Given a CR2 on the next argument it also runs a RAW job.  The
 *   simulated platform is labelled SIMULATED in its own log lines.
 *
 * Startup self-check -- init and relocation:
 *   The image is a static, non-PIE ARM ELF executed at its link address: .data must be
 *   copied, .bss zeroed, .rodata readable, and an indirect call through a const function
 *   table must work.  The first three checks are sentinels in those sections; the fourth
 *   calls the table.  No dynamic relocations exist (gated at build time).
 *
 * Acceptance gates -- contract, input, fail-closed, lifecycle:
 *   The contract table is complete and reports exactly the capabilities the adapter claims;
 *   one dial detent and one SET are followed from the key decoder to the presented frame;
 *   an incomplete service table, a short or absent reserve and a missing draw context are
 *   each refused with nothing leaked; and eight session cycles do not accumulate memory or
 *   locks.  These are the acceptance gates the embedded alpha carried, run here as one
 *   executable with station 1 instead of a second build.
 *
 * usage: sl_alpha <storage-dir> [cr2-name]
 *   <storage-dir> must exist and hold the engine/profiles .film files (station 2).
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_input.h"
#include "sl_runtime.h"
#include "sl_simpf.h"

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

#define ALPHA_STEP_MAX  256
#define ALPHA_CHART     "SIMULATED_CHART.PPM"
#define ALPHA_CHART_JPG "ALPHA_CHART.JPG"
#define ALPHA_RAW_JPG   "ALPHA_RAW.JPG"
#define ALPHA_LCD_PPM   "ALPHA_30D_LCD.PPM"
#define ALPHA_SIM_PPM   "ALPHA_SIMULATED_LCD.PPM"

static const char *g_dir;
static unsigned char g_check_count;
static int g_fail;
static size_t g_session_bytes;

/* The emulated devices are large (4bpp LCD + 64 KB reserve); keep them out of the stack. */
static sl_30d_emu_t g_emu;
static sl_30d_t g_ad;

static void check(int ok, const char *what) {
    g_check_count++;
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_fail = 1;
}

/* A fresh emulated device and adapter for the gates that re-enter the lifecycle. */
static int start_adapter(void) {
    sl_30d_services_t svc;
    sl_30d_emu_init(&g_emu);
    g_emu.verbose = 0;
    svc = sl_30d_emu_services(&g_emu);
    memset(&g_ad, 0, sizeof(g_ad));
    return sl_30d_init(&g_ad, &svc) == SL_OK;
}

static SlCapabilitySet caps_of(sl_platform_t pf) {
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

static void path_of(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", g_dir, name);
}

/* ---- the one global input client, routed per platform -------------------------------- */

/* payload/text/sl_input.c decodes MPU messages and reports each button through the single
 * global sl_input_event().  Both platform bodies are clients of it (runtime/sl_30d.c and
 * runtime/sl_simpf.c each implement it), which is a genuine linkage constraint: the two are
 * normally never linked together.  The alpha links both, so the build gives each body its own
 * symbol name (-Dsl_input_event=sl_30d_input_event / sl_simpf_input_event, see the Makefile)
 * and this definition forwards to whichever platform is active.  No runtime source changes. */
extern void sl_30d_input_event(int btn);
extern void sl_simpf_input_event(int btn);

static void (*g_input_sink)(int btn);

void sl_input_event(int btn) { if (g_input_sink) g_input_sink(btn); }

/* ---- startup self-check: initialisation and relocation ------------------------------- */

/* One value in each loadable section the C runtime must set up.  volatile keeps the compiler
 * from folding each probe to its known constant, so the checks read the section itself. */
static volatile uint32_t g_data_sentinel = 0x5A5AA5A5u;   /* .data   */
static volatile uint32_t g_bss_sentinel;                  /* .bss    */
static const volatile uint32_t g_ro_sentinel = 0xC3C33C3Cu; /* .rodata */

static int probe_data(void) { return g_data_sentinel == 0x5A5AA5A5u; }
static int probe_bss(void)  { return g_bss_sentinel == 0u; }
static int probe_ro(void)   { return g_ro_sentinel == 0xC3C33C3Cu; }

/* An indirect call through a const table: the linker must have fixed up the entries. */
static int (*const g_probe_table[])(void) = { probe_data, probe_bss, probe_ro };

static void startup_selfcheck(void) {
    int all = 1;
    for (size_t i = 0; i < sizeof(g_probe_table) / sizeof(g_probe_table[0]); i++)
        if (g_probe_table[i]() != 1) all = 0;
    printf("startup self-check (%s)\n",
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

/* ---- station 1: EOS 30D adapter over emulated services -------------------------------- */

static int write_lcd_ppm(const char *path) {
    static uint8_t row[SL_30D_LCD_W * 3];   /* one decoded row, 960 B */
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SL_30D_LCD_W, SL_30D_LCD_H);
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        const uint8_t *src = g_emu.fb + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = (x & 1) ? (src[x >> 1] >> 4) : (src[x >> 1] & 0x0Fu);
            row[x * 3 + 0] = row[x * 3 + 1] = row[x * 3 + 2] = (uint8_t)(v * 17u);
        }
        if (fwrite(row, 1, sizeof(row), f) != sizeof(row)) { fclose(f); return -1; }
    }
    return fclose(f) == 0 ? 0 : -1;
}

static int lcd_levels(void) {
    unsigned seen = 0;
    for (int i = 0; i < SL_30D_LCD_FB_BYTES; i++)
        seen |= 1u << (g_emu.fb[i] & 0x0F), seen |= 1u << (g_emu.fb[i] >> 4);
    /* count distinct nibble values; a blank LCD would have one */
    int n = 0;
    for (int i = 0; i < 16; i++) n += (seen >> i) & 1u;
    return n;
}

/* The adapter's documented blit convention (sl_30d.c luma4).  Re-implemented here so the
 * emulated LCD is compared with the GUI's RGB frame instead of only counted. */
static int lcd_matches_gui(const sl_runtime_t *rt) {
    uint8_t *rgb;
    int ok = 1;

    if (!rt || !rt->gui) return 0;
    rgb = (uint8_t *)malloc(SL_GUI_FB_SIZE);
    if (!rgb) return 0;
    sl_gui_render_rgb(rt->gui, rgb);
    for (int y = 0; y < SL_30D_LCD_H && ok; y++) {
        const uint8_t *src = rgb + (size_t)y * SL_GUI_WIDTH * 3;
        const uint8_t *dst = g_emu.fb + (size_t)y * SL_30D_LCD_ROW_BYTES;
        for (int x = 0; x < SL_30D_LCD_W; x++) {
            unsigned v = (77u * src[x * 3] + 150u * src[x * 3 + 1] +
                          29u * src[x * 3 + 2] + 128u) >> 8;
            unsigned got = (x & 1) ? (dst[x >> 1] >> 4) : (dst[x >> 1] & 0x0Fu);
            if ((v >> 4) != got) { ok = 0; break; }
        }
    }
    free(rgb);
    return ok;
}

static void run_steps(sl_runtime_t *rt, int pending_keys) {
    for (int i = 0; i < ALPHA_STEP_MAX; i++) {
        if (!pending_keys && !rt->redraw && sl_rt_idle(rt)) break;
        if (sl_rt_step(rt) != SL_OK) { check(0, "runtime step returned an error"); return; }
        pending_keys = 0;
    }
}

static void adapter_station(void) {
    static sl_runtime_t rt;
    char ppm[512];
    sl_30d_services_t svc;
    sl_platform_t pf;

    printf("station 1: EOS 30D platform adapter over emulated services\n");
    g_input_sink = sl_30d_input_event;
    sl_30d_emu_init(&g_emu);
    g_emu.verbose = 1;   /* label every adapter log line SIMULATED */
    svc = sl_30d_emu_services(&g_emu);
    memset(&g_ad, 0, sizeof(g_ad));
    check(sl_30d_init(&g_ad, &svc) == SL_OK, "adapter initialised over the emulated 30D services");
    check(g_ad.has_cf == 1 && g_emu.cf_calls == 1, "CF presence probed once (no filesystem claimed)");
    pf = sl_30d_platform(&g_ad);
    check(platform_complete(&pf), "all 15 contract table entries are non-NULL");
    {
        sl_contract_version_t v = pf.contract_version(pf.ctx);
        SlCapabilitySet c = caps_of(pf);
        check(v.major == 0 && v.minor == 2, "contract version is 0.2");
        check(c.flags == (SL_CAP_DISPLAY | SL_CAP_INPUT | SL_CAP_LOGGING),
              "capabilities are exactly display + input + logging");
        check(c.display_width == 320 && c.display_height == 240 &&
                  c.display_formats == SL_FMT_RGB888 && c.display_can_present_partial,
              "display is 320x240 RGB888 with partial present");
        check(!c.has_live_view && !c.has_full_field_preview && c.max_preview_fps == 0,
              "no Live View, preview or fps claim");
        check(c.raw_width == 3504 && c.raw_height == 2336 && c.has_cf == 1 &&
                  c.storage_flags == SL_STORAGE_UPDATER_CONTEXT && c.max_path_bytes == 0,
              "nominal sensor geometry; card slot present; updater context only");
        check(c.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX &&
                  c.ram_budget_largest_block == SL_30D_EMU_RESERVE_MAX &&
                  c.allocator_mode == SL_ALLOC_STATIC_ARENA,
              "RAM budget is exactly the SIMULATED reserve, nothing more");
        check(c.input_flags == ((1u << SL_INPUT_UP) | (1u << SL_INPUT_DOWN) |
                                (1u << SL_INPUT_SET)) &&
                  c.tick_ms_resolution == 0 && !(c.flags & SL_CAP_TIMING),
              "logical input is exactly UP/DOWN/SET and no timing service is invented");
    }
    check(sl_rt_init(&rt, &pf) == SL_OK, "runtime started on the 30D adapter");
    g_session_bytes = rt.session_bytes;
    check(rt.running && rt.session_bytes > 0 && g_ad.grants_live == 1,
          "session arena granted inside the adapter reserve");
    check((rt.caps.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_READ_AT |
                            SL_CAP_FILE_SEEK | SL_CAP_FILE_SYNC)) == 0 &&
              rt.caps.max_path_bytes == 0,
          "no storage capability advertised");

    /* The 30D controls the hardware actually relays: SET (0xA6) and Quick Control Dial
     * (0xAA, param 01 = one detent clockwise = logical DOWN).  MENU is not relayed. */
    sl_30d_emu_key(&g_emu, SL_KEY_SET, 0);      /* home -> Emulsion */
    sl_30d_emu_key(&g_emu, SL_KEY_SET, 0);      /* Emulsion -> Profile */
    sl_30d_emu_key(&g_emu, SL_KEY_DIAL2, 1);    /* provia -> velvia */
    sl_30d_emu_key(&g_emu, SL_KEY_DIAL2, 1);    /* velvia -> portra160 */
    sl_30d_emu_key(&g_emu, SL_KEY_DIAL2, 1);    /* portra160 -> portra400 */
    run_steps(&rt, 1);

    check(rt.cfg.profile_index == 3 && rt.cfg_dirty, "dial input selected Portra 400");
    check(rt.frames >= 1 && g_ad.present_calls > 0, "GUI rendered through display_present_rect");
    check(g_ad.present_rejects == 0, "every 30D display rect accepted");
    check(g_emu.lock_depth == 0 && g_emu.lock_errors == 0 &&
              g_emu.display_begin_calls == g_emu.display_end_calls,
          "GUI draw lock taken and released for every frame");
    check(lcd_levels() > 2, "packed 4bpp LCD holds a rendered screen");
    check(lcd_matches_gui(&rt), "packed LCD equals the GUI frame under the documented packing");

    check(sl_rt_submit_develop(&rt, "SAMPLE.PPM", "SAMPLE.JPG") == SL_ERR_UNSUPPORTED,
          "develop refused: the updater context has no storage");
    check(g_ad.file_calls == 0, "refusal made no file call on the adapter");

    path_of(ppm, sizeof(ppm), ALPHA_LCD_PPM);
    check(write_lcd_ppm(ppm) == 0, "emulated 30D LCD exported as " ALPHA_LCD_PPM);

    check(sl_rt_shutdown(&rt) == SL_ERR_UNSUPPORTED && !rt.running && g_ad.grants_live == 0,
          "shutdown released the arena; dirty settings were not saved (no storage)");
    check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter closed with no grant outstanding");
    check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter shutdown is idempotent");
}

/* ---- acceptance gates that re-enter the lifecycle ------------------------------------ */

/* One dial detent and one SET on a fresh session: the input path, the redraw it forces and
 * the frame it presents, measured against the GUI model. */
static void input_gate(void) {
    static sl_runtime_t rt;
    sl_platform_t pf;
    int focus;
    unsigned long frames, events;

    check(start_adapter(), "adapter restarted for the input gate");
    pf = sl_30d_platform(&g_ad);
    check(sl_rt_init(&rt, &pf) == SL_OK, "input-gate session started");
    focus = rt.gui->home_focus;
    frames = rt.frames;
    events = rt.events;

    sl_30d_emu_key(&g_emu, SL_KEY_DIAL2, 1);    /* Quick Control Dial CW = logical DOWN */
    check(sl_rt_step(&rt) == SL_OK && rt.gui->home_focus == focus + 1 &&
              rt.frames == frames + 1 && rt.events == events + 1,
          "one dial detent moves focus once, emits one event and forces one redraw");
    check(lcd_matches_gui(&rt), "redrawn LCD equals the updated GUI frame");

    sl_30d_emu_key(&g_emu, SL_KEY_SET, 0);      /* SET opens the focused tile */
    check(sl_rt_step(&rt) == SL_OK && rt.gui->screen == SL_GUI_SCREEN_TILE,
          "SET opens the focused tile screen");
    check(lcd_matches_gui(&rt), "tile screen is presented through the adapter");

    check(sl_rt_shutdown(&rt) == SL_OK, "input-gate session closed");
    check(sl_30d_shutdown(&g_ad) == SL_OK, "input-gate adapter closed");
}

/* The adapter and runtime must refuse what they cannot do, and leave nothing behind. */
static void fail_closed_gates(void) {
    static sl_runtime_t rt;
    sl_30d_services_t svc;
    sl_platform_t pf;

    check(start_adapter(), "adapter restarted for the fail-closed gates");

    {   /* a missing service implementation is refused, never faked */
        svc = sl_30d_emu_services(&g_emu);
        svc.input_pop = NULL;
        memset(&g_ad, 0, sizeof(g_ad));
        check(sl_30d_init(&g_ad, &svc) == SL_ERR_INVALID_ARG,
              "incomplete service table is rejected at init");
    }

    {   /* reserve one byte short of the measured session */
        size_t short_by = g_session_bytes ? g_session_bytes - 1 : 1024;
        check(start_adapter(), "adapter restarted with a reserve one byte short");
        g_emu.ram_budget = g_emu.reserve_size = short_by;
        svc = sl_30d_emu_services(&g_emu);
        memset(&g_ad, 0, sizeof(g_ad));
        check(sl_30d_init(&g_ad, &svc) == SL_OK,
              "adapter starts with a reserve one byte short of the session");
        pf = sl_30d_platform(&g_ad);
        check(sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && !rt.running,
              "runtime refuses a reserve one byte short of its session");
        check(g_ad.grants_live == 0 && g_ad.used == 0,
              "refused session leaves no grant behind");
        check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter shuts down after the refusal");
    }

    {   /* no reserve at all */
        SlCapabilitySet c;
        check(start_adapter(), "adapter restarted without a reserve");
        g_emu.ram_budget = g_emu.reserve_size = 0;
        svc = sl_30d_emu_services(&g_emu);
        memset(&g_ad, 0, sizeof(g_ad));
        check(sl_30d_init(&g_ad, &svc) == SL_OK, "adapter starts without a reserve");
        pf = sl_30d_platform(&g_ad);
        c = caps_of(pf);
        check(c.ram_budget_bytes == 0 && c.allocator_mode == SL_ALLOC_NONE,
              "no reserve is reported as zero, not padded");
        check(sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && !rt.running,
              "runtime refuses to start without memory");
        check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter shuts down after the zero-reserve case");
    }

    {   /* no Canon draw context: busy, but the grant is still owned and released */
        check(start_adapter(), "adapter restarted without a draw context");
        g_emu.draw_context = 0;
        pf = sl_30d_platform(&g_ad);
        check(sl_rt_init(&rt, &pf) == SL_OK, "runtime starts without a draw context");
        check(sl_rt_step(&rt) == SL_ERR_BUSY, "present outside a draw context is busy");
        check(g_ad.grants_live == 1 && g_emu.lock_depth == 0,
              "busy present holds no lock and leaks no grant");
        check(sl_rt_shutdown(&rt) == SL_OK, "runtime shuts down after a busy present");
        check(sl_30d_shutdown(&g_ad) == SL_OK, "adapter closes after a busy present");
    }
}

/* Repeated sessions must not accumulate grants, memory or locks. */
static void cycle_gate(void) {
    static sl_runtime_t rt;
    size_t session = 0;
    int ok = 1;

    for (int i = 0; i < 8 && ok; i++) {
        sl_platform_t pf;
        if (!start_adapter()) { ok = 0; break; }
        pf = sl_30d_platform(&g_ad);
        if (sl_rt_init(&rt, &pf) != SL_OK) { ok = 0; break; }
        session = rt.session_bytes;
        if (sl_rt_step(&rt) != SL_OK) ok = 0;
        if (sl_rt_shutdown(&rt) != SL_OK) ok = 0;
        if (g_ad.grants_live != 0 || g_ad.used != 0 || !sl_rt_idle(&rt) ||
            g_emu.lock_depth != 0) ok = 0;
        if (sl_30d_shutdown(&g_ad) != SL_OK) ok = 0;
    }
    check(ok, "eight init/step/shutdown cycles complete");
    check(g_ad.grants_live == 0 && g_ad.used == 0 && g_ad.high_water == session,
          "repeated sessions do not accumulate grants or memory");
    check(g_emu.lock_depth == 0 && g_emu.lock_errors == 0 && g_emu.lock_max == 1,
          "repeated sessions do not accumulate locks");
    check(session > 0 && session <= SL_30D_EMU_RESERVE_MAX,
          "session size is bounded by the reported reserve");
}

/* ---- station 2: simulated platform with storage (photography path) -------------------- */

static sl_simpf_t g_sim;

static int write_chart(void) {
    char p[512];
    FILE *f;
    path_of(p, sizeof(p), ALPHA_CHART);
    if (!(f = fopen(p, "wb"))) return -1;
    fprintf(f, "P6\n320 240\n255\n");
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++) {
            static const unsigned char bars[8][3] = {
                {235,235,235},{235,235,16},{16,235,235},{16,235,16},
                {235,16,235},{235,16,16},{16,16,235},{16,16,16}};
            unsigned char px[3];
            if (y < 120) memcpy(px, bars[x / 40], 3);
            else px[0] = px[1] = px[2] = (unsigned char)(x * 255 / 319);
            fwrite(px, 1, 3, f);
        }
    return fclose(f) == 0 ? 0 : -1;
}

static int is_jpeg(const char *name) {
    char p[512];
    unsigned char h[2] = {0, 0};
    FILE *f;
    path_of(p, sizeof(p), name);
    if (!(f = fopen(p, "rb"))) return 0;
    if (fread(h, 1, 2, f) != 2) h[0] = h[1] = 0;
    fclose(f);
    return h[0] == 0xFF && h[1] == 0xD8;
}

static void develop_station(const char *cr2) {
    static sl_runtime_t rt;
    char ppm[512];
    sl_platform_t pf;
    int id;

    printf("station 2: simulated platform with storage (photography)\n");
    g_input_sink = sl_simpf_input_event;
    if (write_chart() != 0) { check(0, "cannot write the chart into the storage directory"); return; }
    sl_simpf_init(&g_sim);
    g_sim.storage_dir = g_dir;
    g_sim.verbose = 1;
    if (cr2) g_sim.ram_budget = 512u * 1024u;   /* a RAW job does not fit the 64 KB target (R-24) */
    pf = sl_simpf_platform(&g_sim);
    check(sl_rt_init(&rt, &pf) == SL_OK, "runtime started on the simulated platform");
    check(rt.cfg.profile_index == 0, "fresh card: default configuration");
    id = sl_rt_submit_develop(&rt, ALPHA_CHART, ALPHA_CHART_JPG);
    run_steps(&rt, 0);
    check(id > 0 && rt.last_job_id == id && rt.last_job_status == SL_OK,
          "chart developed through the contract");
    check(is_jpeg(ALPHA_CHART_JPG), ALPHA_CHART_JPG " is a JPEG");
    path_of(ppm, sizeof(ppm), ALPHA_SIM_PPM);
    check(sl_simpf_write_ppm(&g_sim, ppm) == 0, "simulated LCD exported as " ALPHA_SIM_PPM);
    check(sl_rt_shutdown(&rt) == SL_OK && g_sim.arenas_live == 0 &&
              sl_simpf_open_files(&g_sim) == 0,
          "shutdown released every arena and file");
    if (cr2) {
        sl_simpf_init(&g_sim);
        g_sim.storage_dir = g_dir;
        g_sim.verbose = 1;
        g_sim.ram_budget = 512u * 1024u;
        pf = sl_simpf_platform(&g_sim);
        check(sl_rt_init(&rt, &pf) == SL_OK, "RAW session started");
        id = sl_rt_submit_develop(&rt, cr2, ALPHA_RAW_JPG);
        run_steps(&rt, 0);
        check(id > 0 && rt.last_job_id == id && rt.last_job_status == SL_OK,
              "CR2 developed through the contract");
        check(is_jpeg(ALPHA_RAW_JPG), ALPHA_RAW_JPG " is a JPEG");
        check(sl_rt_shutdown(&rt) == SL_OK && g_sim.arenas_live == 0 &&
                  sl_simpf_open_files(&g_sim) == 0,
              "RAW session released every arena and file");
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <storage-dir> [cr2-name]\n", argv[0]);
        return 2;
    }
    g_dir = argv[1];
    printf("Silver Lantern alpha -- offline emulation executable\n");
    printf("contract v%d.%d\n", SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);
    startup_selfcheck();
    adapter_station();
    input_gate();
    fail_closed_gates();
    cycle_gate();
    develop_station(argc > 2 ? argv[2] : NULL);
    printf("results\n");
    printf("  checks: %u, failures: %d\n", (unsigned)g_check_count, g_fail);
    printf(g_fail ? "ALPHA FAILED\n" : "ALPHA OK\n");
    return g_fail ? 1 : 0;
}
