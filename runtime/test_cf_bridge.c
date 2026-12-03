/* Host test: the real runtime develops through sl_cf_bridge and the CF policy over real files,
 * with modelled stock exclusion. The oracle is the same runtime over the SIMULATED platform's
 * flat storage: the bridge must change where bytes go, never which bytes. GPLv2.
 * Usage: test_cf_bridge <scratch dir>   (SL_TEST_CR2=<30D .CR2> adds a genuine RAW job) */
#define _GNU_SOURCE
#include "sl_cf_bridge.h"
#include "sl_runtime.h"
#include "sl_simpf.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PROFILE_DIR
#define PROFILE_DIR "../engine/profiles"
#endif

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static const char ORIGINAL[] = "A:/DCIM/100CANON/IMG_0001.CR2";
static const char OUTPUT[] = "A:/SL/0000002A.JPG";
enum { WORKSPACE = 2u << 20 };
static uint64_t workspace[WORKSPACE / 8];      /* the policy's dedicated, aligned workspace */
static char scratch_root[256];

/* ---- card backend: real files, modelled stock recording ---- */

typedef struct {
    char root[320];
    int recording;               /* stock is recording: every grant is denied */
    int record_after_original;   /* recording starts once the original is released */
    int record_after_create;     /* recording starts once the stage exists */
    int held, live, original_fd, writes, creates, syncs, publications, discards, grants;
    const sl_cf_bridge_t *bridge;
} Card;

static void native(Card *c, const char *path, char out[512]) {
    CHECK(strncmp(path, "A:/", 3) == 0);
    snprintf(out, 512, "%s/%s", c->root, path + 3);
}

static sl_status_t err(void) {
    return errno == ENOENT ? SL_ERR_NOT_FOUND : errno == EEXIST ? SL_ERR_EXISTS : SL_ERR_IO;
}

static sl_status_t c_enter(void *ctx, uint64_t generation) {
    Card *c = ctx;
    CHECK(!c->held && generation == 7);
    if (c->recording) return SL_ERR_BUSY;
    c->held = 1;
    c->grants++;
    return SL_OK;
}
static void c_leave(void *ctx) { Card *c = ctx; CHECK(c->held); c->held = 0; }

static sl_file_t c_open(Card *c, const char *path, int flags) {
    char p[512];
    native(c, path, p);
    int fd = open(p, flags | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return err();
    c->live++;
    return fd;
}
static sl_file_t c_original(void *ctx, const char *path) {
    Card *c = ctx;
    CHECK(c->held);
    c->original_fd = c_open(c, path, O_RDONLY);
    return c->original_fd;
}
static sl_file_t c_stage(void *ctx, const char *path) {
    Card *c = ctx;
    CHECK(c->held && strcmp(path + 14, ".TMP") == 0);
    c->creates++;
    sl_file_t fd = c_open(c, path, O_WRONLY | O_CREAT | O_EXCL);
    if (fd >= 0 && c->record_after_create) c->recording = 1;
    return fd;
}
static sl_status_t c_read(void *ctx, sl_file_t fd, uint32_t off, void *buf, size_t n, size_t *got) {
    Card *c = ctx;
    CHECK(c->held && n <= SL_FIO_MAX_IO);
    ssize_t r = pread(fd, buf, n, off);
    if (r < 0) return err();
    *got = (size_t)r;
    return SL_OK;
}
static sl_status_t c_write(void *ctx, sl_file_t fd, const void *buf, size_t n, size_t *put) {
    Card *c = ctx;
    CHECK(c->held && n <= SL_FIO_MAX_IO);
    ssize_t r = write(fd, buf, n);
    if (r < 0) return err();
    *put = (size_t)r;
    c->writes++;
    return SL_OK;
}
static sl_status_t c_sync(void *ctx, sl_file_t fd) {
    Card *c = ctx;
    CHECK(c->held);
    c->syncs++;
    return fsync(fd) ? SL_ERR_IO : SL_OK;
}
static sl_status_t c_space(void *ctx, uint32_t bytes) { (void)bytes; CHECK(((Card *)ctx)->held); return SL_OK; }
static sl_status_t c_publish(void *ctx, const char *stage, const char *final) {
    Card *c = ctx;
    char a[512], b[512];
    CHECK(c->held && c->live == 0);             /* every handle closed before publication */
    native(c, stage, a);
    native(c, final, b);
    if (renameat2(AT_FDCWD, a, AT_FDCWD, b, RENAME_NOREPLACE)) return err();
    c->publications++;
    return SL_OK;
}
static sl_status_t c_discard(void *ctx, const char *path) {
    Card *c = ctx;
    char p[512];
    CHECK(c->held && strcmp(path + 14, ".TMP") == 0);
    native(c, path, p);
    if (unlink(p)) return err();
    c->discards++;
    return SL_OK;
}
static sl_status_t c_close(void *ctx, sl_file_t fd, int *released) {
    Card *c = ctx;
    CHECK(c->held);
    /* The workspace goes back to the policy before the original is released. */
    if (fd == c->original_fd) {
        CHECK(c->bridge->arenas == 0);
        c->original_fd = -1;
        if (c->record_after_original) c->recording = 1;
    }
    CHECK(close(fd) == 0);
    c->live--;
    *released = 1;
    return SL_OK;
}

static sl_cf_policy_io_t card_io(Card *c) {
    return (sl_cf_policy_io_t){
        .ctx = c, .enter = c_enter, .leave = c_leave, .open_original = c_original,
        .read_at = c_read, .create_stage = c_stage, .write = c_write, .sync = c_sync,
        .space = c_space, .publish = c_publish, .discard_stage = c_discard, .close = c_close
    };
}

/* ---- files ---- */

/* fmt names its one argument as %1$s, any number of times. */
static void sh(const char *fmt, const char *a) {
    char cmd[1400];
    snprintf(cmd, sizeof(cmd), fmt, a);
    CHECK(system(cmd) == 0);
}
static void put(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(data, 1, n, f) == n && fclose(f) == 0);
}
static size_t get(const char *path, uint8_t **data) {
    FILE *f = fopen(path, "rb");
    long n;
    if (!f) { *data = NULL; return 0; }
    CHECK(fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) >= 0 && fseek(f, 0, SEEK_SET) == 0);
    *data = malloc((size_t)n + 1);
    CHECK(*data && fread(*data, 1, (size_t)n, f) == (size_t)n && fclose(f) == 0);
    return (size_t)n;
}
static int exists(const char *path) { return access(path, F_OK) == 0; }
static void profiles(const char *dir) {
    char cmd[1400];
    snprintf(cmd, sizeof(cmd), "cp '%s'/*.film '%s'/", PROFILE_DIR, dir);
    CHECK(system(cmd) == 0);
}

/* ---- runs ---- */

static int run(sl_runtime_t *rt, int max) {
    int n = 0;
    while (n < max && !sl_rt_idle(rt)) { CHECK(sl_rt_step(rt) == SL_OK); n++; }
    return n;
}

/* Oracle: the same runtime and input over the SIMULATED platform's flat storage. */
static size_t oracle(const uint8_t *in, size_t n, uint8_t **jpeg) {
    static sl_simpf_t sim;
    sl_runtime_t rt;
    char dir[600], p[700];
    snprintf(dir, sizeof(dir), "%s/oracle", scratch_root);
    sh("rm -rf '%1$s' && mkdir -p '%1$s'", dir);
    profiles(dir);
    snprintf(p, sizeof(p), "%s/in.raw", dir);
    put(p, in, n);
    sl_simpf_init(&sim);
    sim.storage_dir = dir;
    sim.ram_budget = 8u << 20;
    sl_platform_t pf = sl_simpf_platform(&sim);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    int id = sl_rt_submit_develop(&rt, "in.raw", "out.jpg");
    CHECK(id > 0);
    run(&rt, 200000);
    CHECK(rt.last_job_id == id && rt.last_job_status == SL_OK);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    snprintf(p, sizeof(p), "%s/out.jpg", dir);
    return get(p, jpeg);
}

typedef struct {
    Card card;
    sl_cf_policy_t policy;
    sl_cf_bridge_t bridge;
    sl_simpf_t sim;
    sl_platform_t base;
    sl_runtime_t rt;
    char dir[300], stage[512], final[512];
} Rig;

static Rig rig;

/* A fresh card with the input as a DCF original, and a runtime over the bridge. */
static void setup(const uint8_t *in, size_t n, size_t workspace_bytes, uint32_t max_output) {
    char p[512];
    memset(&rig, 0, sizeof(rig));
    snprintf(rig.dir, sizeof(rig.dir), "%s/rig", scratch_root);
    sh("rm -rf '%1$s' && mkdir -p '%1$s'/card/DCIM/100CANON '%1$s'/card/SL '%1$s'/flat", rig.dir);
    snprintf(p, sizeof(p), "%s/flat", rig.dir);
    profiles(p);
    snprintf(rig.card.root, sizeof(rig.card.root), "%s/card", rig.dir);
    snprintf(p, sizeof(p), "%s/DCIM/100CANON/IMG_0001.CR2", rig.card.root);
    put(p, in, n);
    snprintf(rig.stage, sizeof(rig.stage), "%s/SL/0000002A.TMP", rig.card.root);
    snprintf(rig.final, sizeof(rig.final), "%s/SL/0000002A.JPG", rig.card.root);
    rig.card.original_fd = -1;
    rig.card.bridge = &rig.bridge;

    sl_cf_policy_io_t io = card_io(&rig.card);
    CHECK(sl_cf_policy_init(&rig.policy, &io, 7, workspace, workspace_bytes) == SL_OK);
    sl_simpf_init(&rig.sim);
    snprintf(p, sizeof(p), "%s/flat", rig.dir);
    rig.sim.storage_dir = strdup(p);
    rig.sim.ram_budget = 64u << 10;              /* the session; job arenas never come from here */
    rig.base = sl_simpf_platform(&rig.sim);
    CHECK(sl_cf_bridge_init(&rig.bridge, &rig.base, &rig.policy, max_output) == SL_OK);
    CHECK(sl_rt_init(&rig.rt, &rig.bridge.pf) == SL_OK);
}

/* Every handle, lent arena and stage is gone; the original is byte-identical. */
static void released(const uint8_t *in, size_t n) {
    uint8_t *now;
    char p[700];
    CHECK(rig.card.live == 0 && rig.bridge.arenas == 0 && rig.bridge.lent == 0);
    CHECK(!rig.bridge.original && !rig.bridge.output && !rig.bridge.quarantined);
    CHECK(!exists(rig.stage));
    CHECK(rig.sim.arena_peak == rig.rt.session_bytes && rig.sim.arenas_live == 1);
    snprintf(p, sizeof(p), "%s/DCIM/100CANON/IMG_0001.CR2", rig.card.root);
    CHECK(get(p, &now) == n && memcmp(now, in, n) == 0);
    free(now);
}

static void finish(void) {
    CHECK(sl_rt_shutdown(&rig.rt) == SL_OK && rig.sim.arenas_live == 0);
    free((void *)rig.sim.storage_dir);
}

static void same_jpeg(const uint8_t *want, size_t n) {
    uint8_t *got;
    CHECK(get(rig.final, &got) == n && n > 4 && memcmp(got, want, n) == 0);
    CHECK(got[0] == 0xFF && got[1] == 0xD8 && got[n - 2] == 0xFF && got[n - 1] == 0xD9);
    free(got);
}

static int develop(const char *in, const char *out) {
    int id = sl_rt_submit_develop(&rig.rt, in, out);
    CHECK(id > 0);
    return id;
}

/* ---- scenarios ---- */

static void gates(const uint8_t *in, size_t n) {
    sl_cf_policy_t none = {0}, partial = {0};
    sl_cf_bridge_t b;
    sl_cf_policy_io_t io = card_io(&rig.card);
    sl_platform_t base = rig.base;
    /* No card service: no bridge, so the runtime never sees card capabilities. */
    CHECK(sl_cf_bridge_init(&b, &base, &none, 1) == SL_ERR_UNSUPPORTED);
    io.discard_stage = NULL;
    CHECK(sl_cf_policy_init(&partial, &io, 7, workspace, WORKSPACE) == SL_OK);
    CHECK(sl_cf_bridge_init(&b, &base, &partial, 1) == SL_ERR_UNSUPPORTED);
    CHECK(sl_cf_bridge_init(&b, &base, &rig.policy, 0) == SL_ERR_INVALID_ARG);

    /* Only the policy's typed names reach the card. */
    int id = develop("A:/DCIM/100CANON/IMG_0001.CR2", "A:/SL/IMG.JPG");
    run(&rig.rt, 1000);
    CHECK(rig.rt.last_job_id == id && rig.rt.last_job_status == SL_ERR_INVALID_ARG);
    id = develop("A:/DCIM/x.CR2", OUTPUT);
    run(&rig.rt, 1000);
    CHECK(rig.rt.last_job_id == id && rig.rt.last_job_status == SL_ERR_INVALID_ARG);
    CHECK(rig.card.creates == 0 && !exists(rig.final));
    released(in, n);
}

static void transparent(const uint8_t *in, size_t n, const uint8_t *want, size_t want_n,
                        const char *label) {
    setup(in, n, WORKSPACE, 32u << 20);
    int id = develop(ORIGINAL, OUTPUT);
    int steps = run(&rig.rt, 400000);
    CHECK(rig.rt.last_job_id == id && rig.rt.last_job_status == SL_OK);
    CHECK(rig.card.creates == 1 && rig.card.publications == 1 && rig.card.discards == 0);
    same_jpeg(want, want_n);
    released(in, n);
    printf("%s: %zu B JPEG published through the policy, identical to the flat platform;"
           " job arenas %zu B lent from the policy workspace; %d runtime steps,"
           " %d card grants (%d writes)\n", label, want_n, rig.rt.job_bytes_peak, steps,
           rig.card.grants, rig.card.writes);
    finish();
}

static void no_workspace(const uint8_t *in, size_t n) {
    setup(in, n, WORKSPACE, 32u << 20);
    gates(in, n);
    finish();
    setup(in, n, 64, 32u << 20);
    int id = develop(ORIGINAL, OUTPUT);
    run(&rig.rt, 1000);
    CHECK(rig.rt.last_job_id == id && rig.rt.last_job_status == SL_ERR_NOMEM);
    CHECK(rig.card.creates == 0);                 /* no stage without the encoder's memory */
    released(in, n);
    finish();
}

static void over_ceiling(const uint8_t *in, size_t n) {
    setup(in, n, WORKSPACE, 64);
    int id = develop(ORIGINAL, OUTPUT);
    run(&rig.rt, 400000);
    CHECK(rig.rt.last_job_id == id && rig.rt.last_job_status != SL_OK);
    CHECK(rig.card.creates == 1 && rig.card.publications == 0 && rig.card.discards == 1);
    CHECK(!exists(rig.final));
    released(in, n);
    finish();
}

/* Stock recording starts as the finished job releases its original: the commit waits. */
static void commit_waits(const uint8_t *in, size_t n, const uint8_t *want, size_t want_n) {
    setup(in, n, WORKSPACE, 32u << 20);
    rig.card.record_after_original = 1;
    int id = develop(ORIGINAL, OUTPUT);
    for (int i = 0; i < 400000 && !rig.card.recording; i++) CHECK(sl_rt_step(&rig.rt) == SL_OK);
    CHECK(!sl_rt_idle(&rig.rt) && rig.card.recording && rig.bridge.output);
    run(&rig.rt, 50);
    CHECK(!sl_rt_idle(&rig.rt) && rig.card.publications == 0 && !exists(rig.final));
    rig.card.recording = 0;
    rig.card.record_after_original = 0;
    run(&rig.rt, 10);
    CHECK(sl_rt_idle(&rig.rt) && rig.rt.last_job_id == id && rig.rt.last_job_status == SL_OK);
    CHECK(rig.card.publications == 1);
    same_jpeg(want, want_n);
    released(in, n);
    finish();
}

/* Stock recording starts mid-job: the job fails and its stage waits for the card, then goes. */
static void interrupted(const uint8_t *in, size_t n) {
    setup(in, n, WORKSPACE, 32u << 20);
    rig.card.record_after_create = 1;
    int id = develop(ORIGINAL, OUTPUT);
    run(&rig.rt, 400);
    CHECK(!sl_rt_idle(&rig.rt) && rig.card.live == 2 && rig.bridge.arenas == 0);
    rig.card.recording = 0;
    run(&rig.rt, 10);
    CHECK(sl_rt_idle(&rig.rt) && rig.rt.last_job_id == id && rig.rt.last_job_status == SL_ERR_BUSY);
    CHECK(rig.card.publications == 0 && rig.card.discards == 1 && !exists(rig.final));
    released(in, n);
    finish();
}

/* Publication never replaces a file: an existing name fails the job and is left as it was. */
static void no_replace(const uint8_t *in, size_t n) {
    static const char keep[] = "keep";
    uint8_t *now;
    setup(in, n, WORKSPACE, 32u << 20);
    put(rig.final, keep, 4);
    int id = develop(ORIGINAL, OUTPUT);
    run(&rig.rt, 400000);
    CHECK(rig.rt.last_job_id == id && rig.rt.last_job_status == SL_ERR_EXISTS);
    CHECK(rig.card.discards == 1 && get(rig.final, &now) == 4 && memcmp(now, keep, 4) == 0);
    free(now);
    released(in, n);
    finish();
}

/* The session ends mid-job (power-off): the stage holds bytes and is never published. */
static void aborted(const uint8_t *in, size_t n) {
    uint8_t *now;
    char p[512];
    setup(in, n, WORKSPACE, 32u << 20);
    develop(ORIGINAL, OUTPUT);
    for (int i = 0; i < 1000 && !rig.card.writes; i++) CHECK(sl_rt_step(&rig.rt) == SL_OK);
    CHECK(rig.card.writes > 0 && !sl_rt_idle(&rig.rt) && rig.bridge.output);
    CHECK(sl_rt_shutdown(&rig.rt) == SL_OK && rig.sim.arenas_live == 0);
    CHECK(rig.card.publications == 0 && rig.card.discards == 1 && !exists(rig.final));
    CHECK(rig.card.live == 0 && !exists(rig.stage) && rig.bridge.arenas == 0);
    CHECK(!rig.bridge.original && !rig.bridge.output && !rig.bridge.quarantined);
    snprintf(p, sizeof(p), "%s/DCIM/100CANON/IMG_0001.CR2", rig.card.root);
    CHECK(get(p, &now) == n && memcmp(now, in, n) == 0);
    free(now);
    free((void *)rig.sim.storage_dir);
}

/* A synthetic P6 image: the runtime tells formats apart by content, not by name. */
static uint8_t *make_ppm(int w, int h, size_t *n) {
    char head[32];
    int hl = snprintf(head, sizeof(head), "P6\n%d %d\n255\n", w, h);
    uint8_t *ppm = malloc((size_t)hl + (size_t)w * h * 3);
    CHECK(ppm);
    memcpy(ppm, head, (size_t)hl);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *q = ppm + hl + ((size_t)y * w + x) * 3;
            q[0] = (uint8_t)(x * 255 / w); q[1] = (uint8_t)(y * 255 / h); q[2] = (uint8_t)(x ^ y);
        }
    *n = (size_t)hl + (size_t)w * h * 3;
    return ppm;
}

int main(int argc, char **argv) {
    uint8_t *ppm, *want, *raw;
    size_t n, want_n;
    const char *cr2 = getenv("SL_TEST_CR2");
    if (argc != 2) { fprintf(stderr, "usage: %s <scratch dir>\n", argv[0]); return 2; }
    snprintf(scratch_root, sizeof(scratch_root), "%s", argv[1]);

    ppm = make_ppm(96, 64, &n);
    want_n = oracle(ppm, n, &want);
    CHECK(want_n > 4);

    no_workspace(ppm, n);
    transparent(ppm, n, want, want_n, "synthetic original");
    over_ceiling(ppm, n);
    commit_waits(ppm, n, want, want_n);
    interrupted(ppm, n);
    no_replace(ppm, n);
    free(want);
    free(ppm);
    ppm = make_ppm(640, 480, &n);                 /* large enough to flush before the end */
    aborted(ppm, n);

    if (cr2 && *cr2) {
        n = get(cr2, &raw);
        CHECK(n > 0);
        want_n = oracle(raw, n, &want);
        transparent(raw, n, want, want_n, "genuine CR2");
        free(want);
        free(raw);
    } else {
        printf("genuine CR2 job skipped (set SL_TEST_CR2)\n");
    }
    free(ppm);
    printf("CF bridge: %u checks, 0 failures\n", checks);
    return 0;
}
