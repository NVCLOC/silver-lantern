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

static void check(int ok, const char *what) {
    g_check_count++;
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_fail = 1;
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

/* The emulated devices are large (4bpp LCD + 64 KB reserve); keep them out of the stack. */
static sl_30d_emu_t g_emu;
static sl_30d_t g_ad;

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
    check(sl_rt_init(&rt, &pf) == SL_OK, "runtime started on the 30D adapter");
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
    develop_station(argc > 2 ? argv[2] : NULL);
    printf("results\n");
    printf("  checks: %u, failures: %d\n", (unsigned)g_check_count, g_fail);
    printf(g_fail ? "ALPHA FAILED\n" : "ALPHA OK\n");
    return g_fail ? 1 : 0;
}
