/* Host tests using real files and modelled Canon exclusion. GPLv2. */
#define _GNU_SOURCE
#include "sl_cf_policy.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static const char original[] = "A:/DCIM/100CANON/IMG_9955.CR2";
static const char slot_a[] = "A:/SL/SLCFG.A";
static const char slot_b[] = "A:/SL/SLCFG.B";
static const uint8_t payload[] = { 0xff, 0xd8, 1, 2, 3, 4, 0xff, 0xd9 };

typedef struct {
    const char *root;
    uint64_t generation;
    sl_cf_policy_t *policy;
    sl_status_t denial, space_result;
    int mounted, stock_recording, power_off, observation_only;
    int held, live, op_count, after_op_deny;
    int close_retain, close_spent_error, sync_error, rename_uncertain, read_error;
    int publications, synced, creates, writes, removes, original_opened, size_checks;
    size_t max_chunk;
    long write_remaining;
} Host;

static void path_for(Host *h, const char *path, char native[512]) {
    CHECK(strncmp(path, "A:/", 3) == 0);
    int n = snprintf(native, 512, "%s/%s", h->root, path + 3);
    CHECK(n > 0 && n < 512);
}

static sl_status_t error_status(void) {
    switch (errno) {
        case ENOENT: return SL_ERR_NOT_FOUND;
        case EEXIST: return SL_ERR_EXISTS;
        case ENOSPC: return SL_ERR_NO_SPACE;
        default: return SL_ERR_IO;
    }
}

static sl_status_t host_enter(void *ctx, uint64_t generation) {
    Host *h = ctx;
    CHECK(!h->held);
    if (!h->mounted || generation != h->generation) return SL_ERR_UNTRUSTED;
    if (h->observation_only) return SL_ERR_UNSUPPORTED;
    if (h->stock_recording || h->power_off) return SL_ERR_BUSY;
    if (h->denial) return h->denial;
    h->held = 1;
    return SL_OK;
}

static void host_leave(void *ctx) {
    Host *h = ctx;
    CHECK(h->held == 2);
    h->held = 0;
    if (h->op_count == h->after_op_deny) h->stock_recording = 1;
}

static void operation(Host *h) {
    CHECK(h->held == 1);
    h->held++;
    h->op_count++;
}

static sl_file_t open_path(Host *h, const char *path, int flags) {
    char native[512];
    path_for(h, path, native);
    int fd = open(native, flags | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return error_status();
    h->live++;
    CHECK(h->live <= 2);
    return fd;
}

static sl_file_t host_original(void *ctx, const char *path) {
    Host *h = ctx;
    operation(h);
    h->original_opened++;
    CHECK(strcmp(path, original) == 0);
    return open_path(h, path, O_RDONLY);
}

static sl_file_t host_settings(void *ctx, const char *path, SlFileMode mode) {
    Host *h = ctx;
    operation(h);
    CHECK(strcmp(path, slot_a) == 0 || strcmp(path, slot_b) == 0);
    CHECK(mode == SL_FILE_READ || mode == SL_FILE_WRITE);
    return open_path(h, path, mode == SL_FILE_READ ? O_RDONLY : O_WRONLY | O_CREAT | O_TRUNC);
}

static sl_file_t host_stage(void *ctx, const char *path) {
    Host *h = ctx;
    operation(h);
    h->creates++;
    CHECK(strncmp(path, "A:/SL/", 6) == 0 && strcmp(path + 14, ".TMP") == 0);
    return open_path(h, path, O_WRONLY | O_CREAT | O_EXCL);
}

static sl_status_t host_read(void *ctx, sl_file_t fd, uint32_t offset, void *buf,
                             size_t len, size_t *got) {
    Host *h = ctx;
    operation(h);
    CHECK(len <= SL_FIO_MAX_IO && len <= SL_FIO_MAX_OFFSET - offset);
    if (h->read_error) return (sl_status_t)h->read_error;
    if (len > h->max_chunk) len = h->max_chunk;
    ssize_t n = pread(fd, buf, len, offset);
    if (n < 0) return error_status();
    *got = (size_t)n;
    return SL_OK;
}

static sl_status_t host_write(void *ctx, sl_file_t fd, const void *buf, size_t len, size_t *put) {
    Host *h = ctx;
    operation(h);
    h->writes++;
    CHECK(len <= SL_FIO_MAX_IO);
    CHECK(sl_cf_policy_cancel(h->policy) == SL_ERR_BUSY);
    if (len > h->max_chunk) len = h->max_chunk;
    int torn = h->write_remaining >= 0 && (size_t)h->write_remaining < len;
    if (torn) len = (size_t)h->write_remaining;
    ssize_t n = write(fd, buf, len);
    if (n < 0) return error_status();
    *put = (size_t)n;
    if (h->write_remaining >= 0) h->write_remaining -= n;
    return torn ? SL_ERR_NO_SPACE : SL_OK;
}

static int sync_dir(Host *h) {
    char dir[512];
    path_for(h, "A:/SL", dir);
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    CHECK(fd >= 0);
    int err = fsync(fd);
    CHECK(close(fd) == 0);
    return err;
}

static sl_status_t host_sync(void *ctx, sl_file_t fd) {
    Host *h = ctx;
    operation(h);
    h->synced++;
    if (h->sync_error) return SL_ERR_IO;
    return fsync(fd) || sync_dir(h) ? SL_ERR_IO : SL_OK;
}

static sl_status_t host_space(void *ctx, uint32_t bytes) {
    Host *h = ctx;
    operation(h);
    h->size_checks++;
    CHECK(bytes && bytes <= SL_FIO_MAX_OFFSET);
    return h->space_result;
}

static sl_status_t host_publish(void *ctx, const char *stage, const char *final) {
    Host *h = ctx;
    char from[512], to[512];
    operation(h);
    h->publications++;
    CHECK(h->live == 0);
    path_for(h, stage, from);
    path_for(h, final, to);
    if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE)) return error_status();
    return sync_dir(h) || h->rename_uncertain ? SL_ERR_UNTRUSTED : SL_OK;
}

static sl_status_t host_discard(void *ctx, const char *path) {
    Host *h = ctx;
    char native[512];
    operation(h);
    h->removes++;
    CHECK(h->live == 0 && strcmp(path + 14, ".TMP") == 0);
    path_for(h, path, native);
    return unlink(native) ? error_status() : SL_OK;
}

static sl_status_t host_close(void *ctx, sl_file_t fd, int *released) {
    Host *h = ctx;
    operation(h);
    if (h->close_retain) { h->close_retain--; return SL_ERR_IO; }
    CHECK(close(fd) == 0);
    h->live--;
    *released = 1;
    if (h->close_spent_error) { h->close_spent_error--; return SL_ERR_IO; }
    return SL_OK;
}

static sl_cf_policy_io_t services(Host *h) {
    return (sl_cf_policy_io_t){
        .ctx = h, .enter = host_enter, .leave = host_leave, .open_original = host_original,
        .read_at = host_read, .open_settings = host_settings, .create_stage = host_stage,
        .write = host_write, .sync = host_sync, .space = host_space, .publish = host_publish,
        .discard_stage = host_discard, .close = host_close
    };
}

static void put(Host *h, const char *path, const void *data, size_t len) {
    char native[512];
    path_for(h, path, native);
    int fd = open(native, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && (size_t)write(fd, data, len) == len && close(fd) == 0);
}

static int exists(Host *h, const char *path) {
    char native[512];
    path_for(h, path, native);
    return access(native, F_OK) == 0;
}

static void bytes_are(Host *h, const char *path, const void *data, size_t len) {
    char native[512];
    uint8_t buf[SL_CONFIG_MAX_BYTES + 1];
    path_for(h, path, native);
    int fd = open(native, O_RDONLY);
    CHECK(fd >= 0 && len < sizeof(buf));
    CHECK(read(fd, buf, sizeof(buf)) == (ssize_t)len && !memcmp(buf, data, len));
    CHECK(close(fd) == 0);
}

static void original_is_unchanged(Host *h, sl_cf_policy_t *s, const char *fixture) {
    uint8_t expected[SL_FIO_MAX_IO], actual[SL_FIO_MAX_IO];
    uint32_t offset = 0;
    size_t got;
    CHECK(sl_cf_original_open(s, original) == SL_OK);
    if (!fixture) {
        CHECK(sl_cf_original_read(s, 0, actual, sizeof(actual), &got) == SL_OK);
        CHECK(got == sizeof(payload) && memcmp(actual, payload, got) == 0);
    } else {
        int fd = open(fixture, O_RDONLY);
        CHECK(fd >= 0);
        for (;;) {
            ssize_t n = read(fd, expected, sizeof(expected));
            CHECK(n >= 0);
            CHECK(sl_cf_original_read(s, offset, actual, sizeof(actual), &got) == SL_OK);
            CHECK(got == (size_t)n && memcmp(actual, expected, got) == 0);
            if (!got) break;
            offset += (uint32_t)got;
        }
        CHECK(close(fd) == 0 && offset > SL_FIO_MAX_IO);
    }
    CHECK(sl_cf_original_close(s) == SL_OK && h->live == 0);
}

static void gates(Host *h, sl_cf_policy_t *s) {
    sl_cf_policy_t unavailable = {0};
    sl_cf_policy_io_t io = services(h);
    sl_config_t config;
    uint8_t buf[8];
    size_t got;
    int before = h->op_count;
    io.enter = NULL;
    CHECK(sl_cf_policy_init(&unavailable, &io, h->generation, NULL, 0) == SL_ERR_UNSUPPORTED);
    h->observation_only = 1;
    CHECK(sl_cf_original_open(s, original) == SL_ERR_UNSUPPORTED);
    CHECK(sl_cf_settings_load(s, &config) == SL_ERR_UNSUPPORTED);
    h->observation_only = 0;
    h->stock_recording = 1;
    CHECK(sl_cf_original_open(s, original) == SL_ERR_BUSY);
    CHECK(sl_cf_develop_discard(s, 1) == SL_ERR_BUSY);
    h->stock_recording = 0;
    h->power_off = 1;
    CHECK(sl_cf_original_open(s, original) == SL_ERR_BUSY);
    h->power_off = 0;
    h->mounted = 0;
    CHECK(sl_cf_original_open(s, original) == SL_ERR_UNTRUSTED);
    h->mounted = 1;
    const char *bad[] = { "", "A:/DCIM/", "A:/DCIM/000CANON/IMG_9955.CR2",
                          "A:/DCIM/100CANON/../IMG_9955.CR2", "A:/SL/IMG_9955.CR2",
                          "A:/DCIM/100CANON/IMG_9955.cr2", "A:/DCIM/100CANON/IMG_9955.CR2/" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        CHECK(sl_cf_original_open(s, bad[i]) == SL_ERR_INVALID_ARG);
    CHECK(h->op_count == before);
    CHECK(sl_cf_original_open(s, original) == SL_OK);
    CHECK(sl_cf_original_open(s, original) == SL_ERR_BUSY);
    CHECK(sl_cf_original_read(s, SL_FIO_MAX_OFFSET, buf, sizeof(buf), &got) == SL_ERR_INVALID_ARG);
    h->stock_recording = 1;
    before = h->op_count;
    CHECK(sl_cf_original_read(s, 0, buf, sizeof(buf), &got) == SL_ERR_BUSY && got == 0);
    CHECK(sl_cf_original_close(s) == SL_ERR_BUSY && h->live == 1 && h->op_count == before);
    h->stock_recording = 0;
    h->generation++;
    CHECK(sl_cf_original_close(s) == SL_ERR_UNTRUSTED && h->live == 1 && h->op_count == before);
    h->generation--; /* Re-enable the original simulated session for test cleanup. */
    CHECK(sl_cf_original_close(s) == SL_OK);
}

static void write_payload(Host *h, sl_cf_policy_t *s, uint32_t id) {
    size_t put_bytes;
    CHECK(sl_cf_original_open(s, original) == SL_OK);
    CHECK(sl_cf_develop_begin(s, id, sizeof(payload), 1024) == SL_OK);
    h->max_chunk = 3;
    for (size_t off = 0; off < sizeof(payload); off += put_bytes)
        CHECK(sl_cf_develop_write(s, payload + off, sizeof(payload) - off, &put_bytes) == SL_OK);
    h->max_chunk = SL_FIO_MAX_IO;
}

static void develop(Host *h, sl_cf_policy_t *s, void *workspace, size_t cap) {
    sl_cf_policy_t restarted = {0};
    sl_cf_policy_io_t io = services(h);
    size_t put_bytes;
    int before;
    CHECK(sl_cf_original_open(s, original) == SL_OK);
    before = h->op_count;
    CHECK(sl_cf_develop_begin(s, 1, sizeof(payload), cap + 1) == SL_ERR_NOMEM);
    CHECK(h->op_count == before);
    h->space_result = SL_ERR_NO_SPACE;
    CHECK(sl_cf_develop_begin(s, 1, sizeof(payload), 1024) == SL_ERR_NO_SPACE);
    CHECK(h->creates == 0);
    h->space_result = SL_ERR_UNSUPPORTED;
    CHECK(sl_cf_develop_begin(s, 1, sizeof(payload), 1024) == SL_ERR_UNSUPPORTED);
    CHECK(h->creates == 0);
    h->space_result = SL_OK;
    h->after_op_deny = h->op_count + 1; /* space succeeded, create would race recording */
    CHECK(sl_cf_develop_begin(s, 1, sizeof(payload), 1024) == SL_ERR_BUSY && h->creates == 0);
    h->stock_recording = 0;
    CHECK(sl_cf_original_close(s) == SL_OK);
    write_payload(h, s, 1);
    CHECK(exists(h, "A:/SL/00000001.TMP") && !exists(h, "A:/SL/00000001.JPG"));
    h->after_op_deny = h->op_count + 2; /* close original, then sync; deny the next close */
    CHECK(sl_cf_develop_finish(s) == SL_ERR_BUSY && h->synced == 1 && h->live == 1);
    CHECK(sl_cf_develop_write(s, payload, 1, &put_bytes) == SL_ERR_INVALID_ARG);
    h->stock_recording = 0;
    h->after_op_deny = h->op_count + 1; /* close output, deny publication */
    CHECK(sl_cf_develop_finish(s) == SL_ERR_BUSY && h->synced == 1 && h->live == 0);
    CHECK(h->publications == 0);
    h->stock_recording = 0;
    CHECK(sl_cf_develop_finish(s) == SL_OK && h->synced == 1);
    CHECK(!exists(h, "A:/SL/00000001.TMP"));
    bytes_are(h, "A:/SL/00000001.JPG", payload, sizeof(payload));

    put(h, "A:/SL/00000002.JPG", "old", 3);
    write_payload(h, s, 2);
    CHECK(sl_cf_develop_finish(s) == SL_ERR_EXISTS);
    bytes_are(h, "A:/SL/00000002.JPG", "old", 3);
    CHECK(sl_cf_original_open(s, original) == SL_OK);
    CHECK(sl_cf_develop_begin(s, 2, sizeof(payload), 1024) == SL_ERR_EXISTS);
    bytes_are(h, "A:/SL/00000002.TMP", payload, sizeof(payload));
    CHECK(sl_cf_original_close(s) == SL_OK);

    CHECK(sl_cf_original_open(s, original) == SL_OK);
    CHECK(sl_cf_develop_begin(s, 3, sizeof(payload), 1024) == SL_OK);
    h->write_remaining = 3;
    CHECK(sl_cf_develop_write(s, payload, sizeof(payload), &put_bytes) == SL_ERR_NO_SPACE && put_bytes == 3);
    h->write_remaining = -1;
    before = h->op_count;
    CHECK(sl_cf_develop_finish(s) == SL_ERR_BUSY && h->op_count == before);
    h->power_off = 1;
    CHECK(sl_cf_policy_cancel(s) == SL_OK && sl_cf_policy_reap(s) == SL_ERR_BUSY);
    CHECK(h->op_count == before && h->live == 2);
    h->power_off = 0;
    h->close_retain = 1;
    CHECK(sl_cf_policy_reap(s) == SL_ERR_IO && h->live == 2);
    CHECK(sl_cf_develop_discard(s, 3) == SL_ERR_BUSY);
    CHECK(sl_cf_policy_reap(s) == SL_OK && h->live == 0);
    bytes_are(h, "A:/SL/00000003.TMP", payload, 3);

    write_payload(h, s, 4);
    h->sync_error = 1;
    CHECK(sl_cf_develop_finish(s) == SL_ERR_IO && h->live == 1);
    CHECK(sl_cf_policy_reap(s) == SL_OK && !exists(h, "A:/SL/00000004.JPG"));
    h->sync_error = 0;

    write_payload(h, s, 5);
    h->rename_uncertain = 1;
    CHECK(sl_cf_develop_finish(s) == SL_ERR_UNTRUSTED);
    before = h->publications;
    CHECK(sl_cf_develop_finish(s) == SL_ERR_INVALID_ARG && h->publications == before);
    bytes_are(h, "A:/SL/00000005.JPG", payload, sizeof(payload));
    h->rename_uncertain = 0;

    CHECK(sl_cf_original_open(s, original) == SL_OK);
    CHECK(sl_cf_develop_begin(s, 6, sizeof(payload), 1024) == SL_OK);
    before = h->writes;
    CHECK(sl_cf_develop_write(s, payload, sizeof(payload) + 1, &put_bytes) == SL_ERR_NO_SPACE);
    CHECK(h->writes == before && put_bytes == 0);
    CHECK(sl_cf_policy_reap(s) == SL_OK);

    write_payload(h, s, 8);
    h->read_error = SL_ERR_IO;
    uint8_t byte;
    CHECK(sl_cf_original_read(s, 0, &byte, 1, &put_bytes) == SL_ERR_IO && put_bytes == 0);
    CHECK(sl_cf_develop_finish(s) == SL_ERR_BUSY);
    h->read_error = 0;
    CHECK(sl_cf_policy_stop(s) == SL_OK);
    h->observation_only = 1;
    before = h->op_count;
    CHECK(sl_cf_policy_reap(s) == SL_ERR_UNSUPPORTED && h->live == 2 && h->op_count == before);
    h->observation_only = 0;
    CHECK(sl_cf_policy_reap(s) == SL_OK && h->live == 0 && !exists(h, "A:/SL/00000008.JPG"));
    CHECK(sl_cf_policy_reap(s) == SL_OK);
    CHECK(sl_cf_original_open(s, original) == SL_ERR_UNSUPPORTED);
    CHECK(sl_cf_policy_init(&restarted, &io, h->generation, workspace, cap) == SL_OK);
    h->policy = &restarted;
    CHECK(sl_cf_develop_finish(&restarted) == SL_ERR_INVALID_ARG);
    CHECK(sl_cf_develop_discard(&restarted, 3) == SL_OK);
    CHECK(!exists(h, "A:/SL/00000003.TMP") && !exists(h, "A:/SL/00000003.JPG"));
    CHECK(sl_cf_develop_discard(&restarted, 1) == SL_ERR_NOT_FOUND);
    bytes_are(h, "A:/SL/00000001.JPG", payload, sizeof(payload));
    CHECK(sl_cf_policy_stop(&restarted) == SL_OK && sl_cf_policy_reap(&restarted) == SL_OK);
    h->policy = s;
}

static void settings(Host *h, sl_cf_policy_t *s) {
    sl_config_t cfg, loaded, wire;
    uint8_t data[SL_CONFIG_MAX_BYTES];
    int len, before;
    CHECK(sl_cf_settings_load(s, &cfg) == SL_ERR_NOT_FOUND && cfg.sequence == 0);
    cfg.ev_comp_milli = 500;
    h->max_chunk = 40;
    CHECK(sl_cf_settings_save(s, &cfg) == SL_OK);
    CHECK(sl_cf_settings_load(s, &loaded) == SL_OK && loaded.sequence == 1 && loaded.ev_comp_milli == 500);

    h->read_error = SL_ERR_CORRUPT;  /* backend error is not a proven invalid slot */
    before = h->writes;
    CHECK(sl_cf_settings_save(s, &cfg) == SL_ERR_IO && h->writes == before);
    h->read_error = 0;
    cfg.ev_comp_milli = -500;
    h->write_remaining = 80;
    CHECK(sl_cf_settings_save(s, &cfg) == SL_ERR_NO_SPACE);
    h->write_remaining = -1;
    CHECK(sl_cf_settings_load(s, &loaded) == SL_OK && loaded.sequence == 1 && loaded.ev_comp_milli == 500);
    CHECK(sl_cf_settings_save(s, &cfg) == SL_OK);
    CHECK(sl_cf_settings_load(s, &loaded) == SL_OK && loaded.sequence == 2 && loaded.ev_comp_milli == -500);
    h->max_chunk = SL_FIO_MAX_IO;

    h->close_retain = 1;
    CHECK(sl_cf_settings_load(s, &loaded) == SL_ERR_IO && h->live == 1);
    CHECK(sl_cf_settings_save(s, &cfg) == SL_ERR_BUSY);
    CHECK(sl_cf_policy_reap(s) == SL_OK && h->live == 0);
    h->close_spent_error = 1;
    CHECK(sl_cf_settings_load(s, &loaded) == SL_ERR_IO && h->live == 0);
    CHECK(sl_cf_settings_load(s, &loaded) == SL_OK && loaded.sequence == 2);
    h->max_chunk = 1;
    before = h->op_count;
    CHECK(sl_cf_settings_load(s, &loaded) == SL_ERR_IO && h->live == 0);
    CHECK(h->op_count == before + 18 && loaded.sequence == 2);
    h->max_chunk = SL_FIO_MAX_IO;

    wire = loaded;
    len = sl_config_serialize(&wire, data, sizeof(data));
    CHECK(len > 0);
    data[4] = SL_CONFIG_VERSION + 1;
    put(h, slot_a, data, (size_t)len);
    before = h->writes;
    CHECK(sl_cf_settings_save(s, &cfg) == SL_ERR_UNSUPPORTED && h->writes == before);
    bytes_are(h, slot_a, data, (size_t)len);
    data[4] = SL_CONFIG_VERSION;
    put(h, slot_a, data, (size_t)len);
    CHECK(sl_cf_settings_load(s, &loaded) == SL_ERR_UNTRUSTED);
    CHECK(sl_cf_settings_save(s, &cfg) == SL_ERR_UNTRUSTED && h->writes == before);

    wire.sequence = UINT32_MAX;
    len = sl_config_serialize(&wire, data, sizeof(data));
    CHECK(len > 0);
    put(h, slot_a, data, (size_t)len);
    CHECK(sl_cf_settings_save(s, &cfg) == SL_ERR_NO_SPACE && h->writes == before);
    CHECK(sl_cf_settings_load(s, &loaded) == SL_OK && loaded.sequence == UINT32_MAX);
    CHECK(sl_cf_policy_stop(s) == SL_OK && sl_cf_policy_reap(s) == SL_OK);
}

static void provision_original(Host *h, const char *fixture) {
    char to[512];
    uint8_t data[SL_FIO_MAX_IO];
    if (!fixture) { put(h, original, payload, sizeof(payload)); return; }
    path_for(h, original, to);
    int fd = open(to, O_WRONLY | O_CREAT | O_EXCL, 0600);
    int source = open(fixture, O_RDONLY);
    CHECK(fd >= 0 && source >= 0);
    for (;;) {
        ssize_t n = read(source, data, sizeof(data));
        CHECK(n >= 0);
        if (!n) break;
        CHECK(write(fd, data, (size_t)n) == n);
    }
    CHECK(close(source) == 0 && close(fd) == 0);
}

int main(int argc, char **argv) {
    char dir[512];
    union { uint64_t align; uint8_t bytes[SL_CF_SETTINGS_WORKSPACE]; } workspace;
    const char *fixture = getenv("CF_POLICY_CR2");
    sl_cf_policy_t s = {0}, other = {0};
    CHECK(argc == 2);
    Host h = { .root = argv[1], .mounted = 1, .generation = 1, .max_chunk = SL_FIO_MAX_IO,
               .write_remaining = -1, .policy = &s };
    const char *dirs[] = { "A:/DCIM", "A:/DCIM/100CANON", "A:/SL" };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); i++) {
        path_for(&h, dirs[i], dir);
        CHECK(mkdir(dir, 0700) == 0);
    }
    provision_original(&h, fixture);
    sl_cf_policy_io_t io = services(&h);
    CHECK(sl_cf_policy_init(&s, &io, h.generation, workspace.bytes, sizeof(workspace.bytes)) == SL_OK);
    gates(&h, &s);
    original_is_unchanged(&h, &s, fixture);
    develop(&h, &s, workspace.bytes, sizeof(workspace.bytes));

    io.publish = NULL;
    CHECK(sl_cf_policy_init(&other, &io, h.generation, NULL, 0) == SL_OK);
    CHECK(sl_cf_original_open(&other, original) == SL_OK);
    int before = h.op_count;
    CHECK(sl_cf_develop_begin(&other, 7, sizeof(payload), 1) == SL_ERR_UNSUPPORTED);
    CHECK(h.op_count == before);
    CHECK(sl_cf_original_close(&other) == SL_OK);
    sl_config_t cfg;
    CHECK(sl_cf_settings_load(&other, &cfg) == SL_ERR_NOMEM);
    CHECK(sl_cf_policy_stop(&other) == SL_OK && sl_cf_policy_reap(&other) == SL_OK);

    memset(&other, 0, sizeof(other));
    io = services(&h);
    h.policy = &other;
    CHECK(sl_cf_policy_init(&other, &io, h.generation, workspace.bytes, sizeof(workspace.bytes)) == SL_OK);
    original_is_unchanged(&h, &other, fixture);
    settings(&h, &other);
    CHECK(h.live == 0 && h.held == 0);
    printf("CF policy: %u assertions, zero failures (%s original)\n", checks,
           fixture ? "genuine fixture" : "synthetic");
    return 0;
}
