/* test_runtime.c -- host tests of the Silver Lantern runtime on simulated platform services.
 * Run through test.sh, which also runs the negative controls. [HOST] evidence only.
 *
 *   test_runtime <storage-dir>
 * <storage-dir> must hold the engine's *.film profiles. With SL_TEST_CR2 set to a genuine
 * CR2, the RAW -> film -> JPEG job is also run end to end. GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "sl_runtime.h"
#include "sl_psim.h"
#include "cr2_meta.h"
#include "film_jpeg.h"
#include "profile_io.h"

static int fails, checks;
#define CHECK(c, m) do { checks++; if (!(c)) { fails++; printf("FAIL %s (%s:%d)\n", m, __FILE__, __LINE__); } } while (0)

static sl_psim_t sim;
static sl_platform_adapter_t pf;
static sl_runtime_t rt;
static const char *root;
static uint8_t ref_fb[SL_GUI_FB_SIZE];

static int released(void)
{
    return sim.allocs_live == 0 && !sim.display_opened && !sim.input_opened && sim.misuse == 0;
}

static void fresh(int storage)
{
    sl_psim_init(&sim, &pf);
    if (storage) {
        sim.root = root;
        pf.caps |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE;
    }
}

/* The LCD shows exactly the runtime's current GUI model. */
static int shows_model(void)
{
    sl_gui_render_rgb(rt.gui, ref_fb);
    return memcmp(ref_fb, sim.fb, sizeof ref_fb) == 0;
}

static void send(InputEvent ev)
{
    sl_psim_push(&sim, ev);
    CHECK(sl_rt_step(&rt) == SL_OK, "step");
}

static int item_value(const char *tile, const char *key)
{
    const sl_gui_item_t *it = sl_gui_find_item(rt.gui, tile, key);
    return it ? it->value_index : -1;
}

static const char *path(const char *name)
{
    static char buf[2][SL_RT_PATH_MAX];
    static int k;
    k ^= 1;
    snprintf(buf[k], sizeof buf[k], "%s/%s", root, name);
    return buf[k];
}

static int exists(const char *name)
{
    FILE *f = fopen(path(name), "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

static void remove_config(void)
{
    static const char *const sfx[] = { "", ".s0", ".s1", ".bak", ".tmp" };
    char n[SL_RT_NAME_MAX];
    size_t i;

    for (i = 0; i < sizeof sfx / sizeof sfx[0]; i++) {
        snprintf(n, sizeof n, "%s%s", SL_RT_CONFIG_NAME, sfx[i]);
        remove(path(n));
    }
}

/* Open an Emulsion/Low Light setting from Home: tile index, item index. */
static void open_item(int tile, int item)
{
    int i;
    for (i = 0; i < tile; i++) send(INPUT_DOWN);
    send(INPUT_SET);
    for (i = 0; i < item; i++) send(INPUT_DOWN);
    send(INPUT_SET);
}

static void home(void)
{
    int i;   /* bounded: a broken mutant must fail, not hang */
    for (i = 0; i < 4 && rt.gui->screen != SL_GUI_SCREEN_HOME; i++) send(INPUT_MENU);
    for (i = 0; i < 8 && rt.gui->home_focus != 0; i++) send(INPUT_UP);
    CHECK(rt.gui->screen == SL_GUI_SCREEN_HOME && rt.gui->home_focus == 0, "back home");
}

static void test_bad_adapter(void)
{
    printf("bad adapter\n");
    fresh(0);
    CHECK(sl_rt_init(NULL, &pf) == SL_ERR_INVALID_ARG, "NULL runtime");
    CHECK(sl_rt_init(&rt, NULL) == SL_ERR_INVALID_ARG, "NULL adapter");
    pf.input_poll = NULL;
    CHECK(sl_rt_init(&rt, &pf) == SL_ERR_INVALID_ARG, "missing service");
    CHECK(rt.state == SL_RT_STOPPED && released() && sim.presents == 0, "nothing acquired");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "shutdown after refusal");
}

static void test_refusals(void)
{
    struct { const char *what; uint16_t major, minor; uint32_t caps; } c[] = {
        { "contract 0.1",  0, 1, SL_CAP_DISPLAY | SL_CAP_INPUT },
        { "contract 1.2",  1, 2, SL_CAP_DISPLAY | SL_CAP_INPUT },
        { "no display",    0, 2, SL_CAP_INPUT | SL_CAP_FILE_READ | SL_CAP_FILE_WRITE },
        { "no input",      0, 2, SL_CAP_DISPLAY },
    };
    size_t i;

    printf("refusals\n");
    for (i = 0; i < sizeof c / sizeof c[0]; i++) {
        fresh(0);
        pf.contract_major = c[i].major;
        pf.contract_minor = c[i].minor;
        pf.caps = c[i].caps;
        CHECK(sl_rt_init(&rt, &pf) == SL_ERR_UNSUPPORTED, c[i].what);
        CHECK(rt.state == SL_RT_STOPPED && released() && sim.presents == 0, c[i].what);
        CHECK(strncmp(sim.last_log, "Init failed", 11) == 0, "refusal logged");
        CHECK(sl_rt_step(&rt) == SL_ERR_INVALID_ARG, "step refused when stopped");
    }
}

/* Each acquisition fails in turn; everything acquired before it must be released. */
static void test_unwind(void)
{
    int i, rc;

    printf("init unwind\n");
    for (i = 0; i < 4; i++) {
        fresh(1);
        if (i == 0) sim.fail_alloc = 1;
        if (i == 1) sim.fail_display_open = SL_ERR_IO;
        if (i == 2) sim.fail_input_open = SL_ERR_BUSY;
        if (i == 3) sim.fail_present_at = 1;
        rc = sl_rt_init(&rt, &pf);
        CHECK(rc == (i == 0 ? SL_ERR_NOMEM : i == 2 ? SL_ERR_BUSY : SL_ERR_IO), "init status");
        CHECK(rt.state == SL_RT_STOPPED && rt.gui == NULL, "stopped");
        CHECK(released(), "all resources released");
        CHECK(sl_rt_submit_develop(&rt, "A.CR2", "A.JPG") == SL_ERR_INVALID_ARG, "no jobs when stopped");
        CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "shutdown is a no-op");
    }
    /* A failed init does not poison the next one. */
    fresh(0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init after failures");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "clean shutdown");
}

static void test_session(void)
{
    static const InputEvent nav[] = { INPUT_DOWN, INPUT_DOWN, INPUT_UP, INPUT_UP, INPUT_SET,
                                      INPUT_SET, INPUT_DOWN, INPUT_DOWN, INPUT_MENU, INPUT_MENU };
    static const sl_gui_event_t want[] = { SL_GUI_DOWN, SL_GUI_DOWN, SL_GUI_UP, SL_GUI_UP,
                                           SL_GUI_SET, SL_GUI_SET, SL_GUI_DOWN, SL_GUI_DOWN,
                                           SL_GUI_BACK, SL_GUI_BACK };
    static sl_gui_app_t ref;
    size_t i;
    int presents;

    printf("session without storage\n");
    fresh(0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.state == SL_RT_RUNNING, "init");
    CHECK(sim.allocs_live == 1 && sim.display_opened && sim.input_opened, "resources held");
    CHECK(sim.presents == 1 && shows_model(), "first frame presented");
    CHECK(strcmp(rt.gui->status, "Storage unavailable: defaults") == 0, "storage reported unavailable");
    CHECK(item_value("emulsion", "profile") == 0, "default profile");

    presents = sim.presents;
    sl_psim_push(&sim, INPUT_LEFT);
    sl_psim_push(&sim, INPUT_RIGHT);
    sl_psim_push(&sim, INPUT_INFO);
    CHECK(sl_rt_step(&rt) == SL_OK && sim.q_count == 0, "unmapped events consumed");
    CHECK(sim.presents == presents && rt.gui->home_focus == 0, "unmapped events do nothing");

    /* The runtime's GUI follows a reference model fed the mapped events. */
    sl_gui_init(&ref);
    for (i = 0; i < sizeof nav / sizeof nav[0]; i++) {
        send(nav[i]);
        sl_gui_handle_event(&ref, want[i]);
        CHECK(rt.gui->screen == ref.screen && rt.gui->home_focus == ref.home_focus &&
              rt.gui->active_tile == ref.active_tile && rt.gui->detail_key == ref.detail_key,
              "navigation matches reference");
        CHECK(shows_model(), "display shows current model");
    }
    CHECK(item_value("emulsion", "profile") == 2 && rt.config.profile_index == 2 && rt.config_dirty,
          "profile change reaches config");

    sl_psim_push(&sim, INPUT_DOWN);
    for (i = 0; i < 20; i++) sl_psim_push(&sim, INPUT_LEFT);
    sl_rt_step(&rt);
    CHECK(sim.q_count == 21 - SL_RT_EVENTS_STEP, "bounded events per step");

    CHECK(sl_rt_submit_develop(&rt, "A.CR2", "A.JPG") == SL_ERR_UNSUPPORTED, "develop needs storage");
    sl_rt_step(&rt);
    CHECK(strcmp(rt.gui->status, "Develop unavailable: no storage") == 0 && shows_model(), "reported on LCD");
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_UNSUPPORTED, "unsaved change reported");
    CHECK(rt.state == SL_RT_STOPPED && released(), "released after session");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "second shutdown is a no-op");
}

/* Caps, not the service's willingness, decide whether storage is used (contract v0.2 §4.1). */
static void test_caps_gate_storage(void)
{
    printf("storage gated by caps\n");
    remove_config();
    fresh(0);
    sim.root = root;                         /* service would answer, but caps deny it */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init");
    CHECK(strcmp(rt.gui->status, "Storage unavailable: defaults") == 0, "storage not used for load");
    open_item(0, 0);
    send(INPUT_DOWN);
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_UNSUPPORTED && released(), "save refused");
    CHECK(!exists(SL_RT_CONFIG_NAME ".s0") && !exists(SL_RT_CONFIG_NAME ".s1") &&
          !exists(SL_RT_CONFIG_NAME), "nothing written");
}

static void test_key_path(void)
{
    printf("30D key messages\n");
    fresh(0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init");
    sl_psim_key(&sim, 0xAA, 0x01);           /* Quick Control Dial CW, one detent */
    sl_rt_step(&rt);
    CHECK(rt.gui->home_focus == 1, "dial CW -> DOWN");
    sl_psim_key(&sim, 0xAA, 0xFE);           /* CCW, two detents: 1 -> 0 -> Live View */
    sl_rt_step(&rt);
    CHECK(rt.gui->home_focus == rt.gui->tile_count, "dial CCW x2 -> UP x2, wraps");
    sl_psim_key(&sim, 0xA6, 0x00);           /* SET */
    sl_rt_step(&rt);
    CHECK(rt.gui->screen == SL_GUI_SCREEN_HOME && strstr(rt.gui->status, "Unavailable") != NULL,
          "SET on Live View reports it unavailable");
    sl_psim_key(&sim, 0xB0, 0x01);           /* not a key this mode decodes */
    CHECK(sim.q_count == 0, "unknown key -> no event");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "shutdown, nothing to save");
}

static void test_persistence(void)
{
    FILE *f;
    char n[SL_RT_NAME_MAX];
    static const char *const sfx[] = { "", ".s0", ".s1", ".bak" };
    static char missing[SL_RT_PATH_MAX];
    size_t i;

    printf("configuration persistence\n");
    remove_config();
    fresh(1);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init");
    CHECK(strcmp(rt.gui->status, "No saved settings: defaults") == 0, "first run uses defaults");
    open_item(0, 0);                         /* Emulsion > Profile */
    send(INPUT_DOWN); send(INPUT_DOWN); send(INPUT_DOWN);
    home();
    open_item(3, 0);                         /* Low Light > NR Strength: Medium -> High */
    send(INPUT_DOWN);
    CHECK(rt.config.profile_index == 3 && rt.config.nr_strength == FX_ONE, "edits in config");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "saved at shutdown");

    fresh(1);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "re-init");
    CHECK(strcmp(rt.gui->status, "Settings loaded") == 0, "settings loaded");
    CHECK(item_value("emulsion", "profile") == 3 && item_value("low_light", "nr_strength") == 3,
          "GUI restored from saved config");
    CHECK(shows_model(), "restored state displayed");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "nothing to save");

    for (i = 0; i < sizeof sfx / sizeof sfx[0]; i++) {
        snprintf(n, sizeof n, "%s%s", SL_RT_CONFIG_NAME, sfx[i]);
        if ((f = fopen(path(n), "r+b")) != NULL) {
            fseek(f, 20, SEEK_SET);
            fputs("corrupt", f);
            fclose(f);
        }
    }
    fresh(1);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init with corrupt settings");
    CHECK(strcmp(rt.gui->status, "Settings unreadable: defaults") == 0, "corruption reported");
    CHECK(item_value("emulsion", "profile") == 0 && rt.config.profile_index == 0, "defaults, no partial apply");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "shutdown");

    fresh(1);
    snprintf(missing, sizeof missing, "%s", path("no-such-dir"));
    sim.root = missing;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init with unwritable storage");
    open_item(0, 0);
    send(INPUT_DOWN);
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_IO, "failed save reported");
    CHECK(rt.state == SL_RT_STOPPED && released(), "released after failed save");
    remove_config();
}

static void alnum_lower(char *d, const char *s)
{
    for (; *s; s++)
        if (isalnum((unsigned char)*s))
            *d++ = (char)tolower((unsigned char)*s);
    *d = 0;
}

static void test_profiles(void)
{
    const sl_gui_item_t *it;
    sl_profile_t p;
    char a[64], b[64];
    int i;

    printf("profile table\n");
    fresh(0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init");
    it = sl_gui_find_item(rt.gui, "emulsion", "profile");
    for (i = 0; it && i < it->option_count; i++) {
        const char *file = sl_rt_profile_file(i);
        CHECK(file && sl_profile_load_file(&p, path(file)) == 0, "profile file loads");
        alnum_lower(a, it->options[i]);
        alnum_lower(b, p.name);
        CHECK(strcmp(a, b) == 0, "profile file matches GUI option");
    }
    CHECK(it && sl_rt_profile_file(it->option_count) == NULL, "one file per option");
    sl_rt_shutdown(&rt);
}

static void test_jobs(void)
{
    int i;

    printf("develop jobs\n");
    fresh(1);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init");
    CHECK(sl_rt_submit_develop(&rt, "", "A.JPG") == SL_ERR_INVALID_ARG, "empty name");
    CHECK(sl_rt_submit_develop(&rt, "NOPE.CR2", "NOPE.JPG") == 1, "queued");
    CHECK(sl_rt_step(&rt) == SL_OK, "step");
    CHECK(rt.last_job_id == 1 && rt.last_job_status == SL_ERR_IO, "missing RAW fails");
    CHECK(!exists("NOPE.JPG") && !exists("NOPE.JPG.sl_tmp"), "no output");
    CHECK(strcmp(rt.gui->status, "Develop failed: NOPE.JPG") == 0 && shows_model(), "failure on LCD");

    CHECK(sl_rt_submit_develop(&rt, "../x.CR2", "X.JPG") == 2, "queued");
    sl_rt_step(&rt);
    CHECK(rt.last_job_status == SL_ERR_INVALID_ARG, "name outside storage refused");

    for (i = 0; i < SL_RT_MAX_JOBS; i++)
        CHECK(sl_rt_submit_develop(&rt, "Q.CR2", "Q.JPG") > 0, "fill queue");
    CHECK(sl_rt_submit_develop(&rt, "Q.CR2", "Q.JPG") == SL_ERR_BUSY, "queue full");
    CHECK(sl_rt_shutdown(&rt) == SL_OK && released(), "shutdown with queued jobs");
    CHECK(strcmp(sim.last_log, "Shutdown: queued jobs dropped") == 0, "drop logged");
    CHECK(!exists("Q.JPG"), "dropped jobs did not run");
}

/* Genuine CR2: the job develops with the profile chosen in the GUI, and a RAW that fails
 * mid-stream leaves no output. */
static void test_develop_fixture(void)
{
    const char *cr2 = getenv("SL_TEST_CR2");
    sl_cr2_meta_t m;
    sl_profile_t p;
    sl_film_t film;
    FILE *in, *out, *a, *b;
    long cut, n;
    int ca, cb, same = 1, c;

    printf("develop job, genuine CR2\n");
    if (!cr2) {
        printf("  (skipped: SL_TEST_CR2 not set)\n");
        return;
    }
    if (sl_cr2_parse_metadata(cr2, &m) != 0) {
        CHECK(0, "fixture parses");
        return;
    }
    /* Copy the fixture in, and a copy cut halfway through the raw data. */
    in = fopen(cr2, "rb");
    out = fopen(path("IN.CR2"), "wb");
    b = fopen(path("CUT.CR2"), "wb");
    cut = (long)m.raw_offset + (long)m.raw_length / 2;
    for (n = 0; in && out && b && (c = fgetc(in)) != EOF; n++) {
        fputc(c, out);
        if (n < cut) fputc(c, b);
    }
    if (in) fclose(in);
    if (out) fclose(out);
    if (b) fclose(b);

    remove(path("DEV.JPG"));
    fresh(1);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK, "init");
    open_item(0, 0);
    send(INPUT_DOWN);                        /* Velvia 50 */
    CHECK(sl_rt_submit_develop(&rt, "IN.CR2", "DEV.JPG") > 0, "queued");
    CHECK(sl_rt_step(&rt) == SL_OK && rt.last_job_status == SL_OK, "develop succeeds");
    CHECK(strcmp(rt.gui->status, "Developed: DEV.JPG") == 0 && shows_model(), "success on LCD");
    CHECK(sl_rt_submit_develop(&rt, "CUT.CR2", "CUT.JPG") > 0, "queued");
    CHECK(sl_rt_step(&rt) == SL_OK && rt.last_job_status == SL_ERR_IO, "truncated RAW fails");
    CHECK(!exists("CUT.JPG") && !exists("CUT.JPG.sl_tmp"), "no partial JPEG");
    sl_rt_shutdown(&rt);
    CHECK(released(), "released");
    remove_config();

    /* Reference: the engine called directly with Velvia 50 gives the same bytes. */
    CHECK(sl_profile_load_file(&p, path("velvia50.film")) == 0, "reference profile");
    sl_film_compile(&film, &p);
    CHECK(sl_raw_develop_film_to_jpeg(path("IN.CR2"), path("REF.JPG"), SL_RT_JPEG_QUALITY, &film) == 0,
          "reference develop");
    a = fopen(path("DEV.JPG"), "rb");
    b = fopen(path("REF.JPG"), "rb");
    CHECK(a && b, "outputs exist");
    if (a && b) {
        ca = fgetc(a);
        CHECK(ca == 0xFF && fgetc(a) == 0xD8, "JPEG SOI");
        rewind(a);
        do {
            ca = fgetc(a);
            cb = fgetc(b);
            same &= ca == cb;
        } while (ca != EOF && cb != EOF);
        CHECK(same, "job output equals reference develop with the GUI's profile");
    }
    if (a) fclose(a);
    if (b) fclose(b);
    remove(path("IN.CR2"));
    remove(path("CUT.CR2"));
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <storage-dir with *.film>\n", argv[0]);
        return 2;
    }
    root = argv[1];
    test_bad_adapter();
    test_refusals();
    test_unwind();
    test_session();
    test_key_path();
    test_caps_gate_storage();
    test_persistence();
    test_profiles();
    test_jobs();
    test_develop_fixture();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
