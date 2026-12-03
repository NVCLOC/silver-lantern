/* Independent CF storage policy. GPLv2. Part of Silver Lantern. */
#include "sl_cf_policy.h"

#include <string.h>

enum { IDLE, WRITING, SEALING, CLOSING, PUBLISHING };
enum { SETTINGS_IO_LIMIT = 16 };

static const char *const settings_path[] = { "A:/SL/SLCFG.A", "A:/SL/SLCFG.B" };

static int callable(const sl_cf_policy_t *s) {
    return s && s->generation && !s->in_service;
}

static sl_status_t ready(const sl_cf_policy_t *s) {
    if (!s || !s->generation || s->stopped) return SL_ERR_UNSUPPORTED;
    return !s->in_service && !s->cancelled && s->settings < 0 ? SL_OK : SL_ERR_BUSY;
}

static sl_status_t enter(sl_cf_policy_t *s) {
    sl_status_t st;
    s->in_service = 1;
    st = s->io.enter(s->io.ctx, s->generation);
    if (st != SL_OK) s->in_service = 0;
    return st == SL_ERR_NOT_FOUND || st == SL_ERR_CORRUPT ? SL_ERR_IO : st;
}

static void leave(sl_cf_policy_t *s) {
    s->io.leave(s->io.ctx);
    s->in_service = 0;
}

sl_status_t sl_cf_policy_init(sl_cf_policy_t *s, const sl_cf_policy_io_t *io,
                              uint64_t generation, void *workspace, size_t workspace_bytes) {
    if (!s || !io || !generation || (!workspace && workspace_bytes)) return SL_ERR_INVALID_ARG;
    if (s->generation) return SL_ERR_BUSY;
    if (!io->enter || !io->leave || !io->close) return SL_ERR_UNSUPPORTED;
    s->io = *io;
    s->workspace = workspace;
    s->workspace_bytes = workspace_bytes;
    s->generation = generation;
    s->original = s->output = s->settings = -1;
    return SL_OK;
}

/* A failed close must explicitly say whether ownership ended. The caller can
 * distinguish a denied grant from an error returned after submitting the close. */
static sl_status_t close_file(sl_cf_policy_t *s, sl_file_t *fd, int *attempted) {
    int released = 0;
    sl_status_t st;
    *attempted = 0;
    if (*fd < 0) return SL_OK;
    st = enter(s);
    if (st != SL_OK) return st;
    *attempted = 1;
    st = s->io.close(s->io.ctx, *fd, &released);
    if (released == 1) *fd = -1;
    else if (st == SL_OK) st = SL_ERR_IO;
    leave(s);
    return st;
}

static int digit(char c) { return c >= '0' && c <= '9'; }

static int dcf_char(char c) {
    return digit(c) || (c >= 'A' && c <= 'Z') || c == '_';
}

static int original_path(const char *path) {
    if (!path || strncmp(path, "A:/DCIM/", 8) || path[8] < '1' || path[8] > '9') return 0;
    for (size_t i = 9; i < 25; i++) {
        char c = path[i];
        if (i == 16) {
            if (c != '/') return 0;
        } else if (i < 11 || i >= 21) {
            if (!digit(c)) return 0;
        } else if (!dcf_char(c)) return 0;
    }
    return strcmp(path + 25, ".CR2") == 0;
}

sl_status_t sl_cf_original_open(sl_cf_policy_t *s, const char *path) {
    sl_status_t st = ready(s);
    sl_file_t fd;
    if (st != SL_OK) return st;
    if (s->phase != IDLE || s->original >= 0) return SL_ERR_BUSY;
    if (!original_path(path)) return SL_ERR_INVALID_ARG;
    if (!s->io.open_original || !s->io.read_at) return SL_ERR_UNSUPPORTED;
    st = enter(s);
    if (st != SL_OK) return st;
    fd = s->io.open_original(s->io.ctx, path);
    if (fd >= 0) s->original = fd;
    leave(s);
    return fd < 0 ? fd : SL_OK;
}

static sl_status_t read_file(sl_cf_policy_t *s, sl_file_t fd, uint32_t offset,
                             void *data, size_t len, size_t *got, int *attempted) {
    sl_status_t st;
    *attempted = 0;
    *got = 0;
    st = enter(s);
    if (st != SL_OK) return st;
    *attempted = 1;
    st = s->io.read_at(s->io.ctx, fd, offset, data, len, got);
    if (*got > len) st = SL_ERR_IO;
    if (st != SL_OK) *got = 0;
    leave(s);
    return st;
}

sl_status_t sl_cf_original_read(sl_cf_policy_t *s, uint32_t offset,
                                void *data, size_t len, size_t *got) {
    int attempted;
    sl_status_t st = ready(s);
    if (!got) return SL_ERR_INVALID_ARG;
    *got = 0;
    if (st != SL_OK) return st;
    if (s->phase >= SEALING) return SL_ERR_BUSY;
    if (!data || !len || s->original < 0 || offset >= SL_FIO_MAX_OFFSET)
        return SL_ERR_INVALID_ARG;
    if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;
    if (len > SL_FIO_MAX_OFFSET - offset) len = SL_FIO_MAX_OFFSET - offset;
    st = read_file(s, s->original, offset, data, len, got, &attempted);
    if (st != SL_OK && attempted) s->cancelled = 1;
    return st;
}

sl_status_t sl_cf_original_close(sl_cf_policy_t *s) {
    int attempted;
    sl_status_t st = ready(s);
    if (st != SL_OK) return st;
    if (s->phase >= SEALING) return SL_ERR_BUSY;
    st = close_file(s, &s->original, &attempted);
    if (st != SL_OK && attempted) s->cancelled = 1;
    return st;
}

static void output_path(char path[19], uint32_t id, const char ext[5]) {
    static const char hex[] = "0123456789ABCDEF";
    memcpy(path, "A:/SL/", 6);
    for (unsigned i = 0; i < 8; i++)
        path[6 + i] = hex[(id >> (28 - 4 * i)) & 15u];
    memcpy(path + 14, ext, 5);
}

static sl_status_t check_space(sl_cf_policy_t *s, uint32_t bytes) {
    sl_status_t st = enter(s);
    if (st != SL_OK) return st;
    st = s->io.space(s->io.ctx, bytes);
    leave(s);
    return st;
}

sl_status_t sl_cf_develop_begin(sl_cf_policy_t *s, uint32_t id, uint32_t max_bytes,
                               size_t required_workspace) {
    char path[19];
    sl_file_t fd;
    sl_status_t st = ready(s);
    if (st != SL_OK) return st;
    if (s->phase != IDLE) return SL_ERR_BUSY;
    if (!id || !max_bytes || max_bytes > SL_FIO_MAX_OFFSET || !required_workspace ||
        s->original < 0) return SL_ERR_INVALID_ARG;
    if (!s->io.create_stage || !s->io.write || !s->io.sync || !s->io.space || !s->io.publish)
        return SL_ERR_UNSUPPORTED;
    if (required_workspace > s->workspace_bytes) return SL_ERR_NOMEM;
    st = check_space(s, max_bytes);
    if (st != SL_OK) return st;
    output_path(path, id, ".TMP");
    st = enter(s);
    if (st != SL_OK) return st;
    fd = s->io.create_stage(s->io.ctx, path);
    if (fd >= 0) {
        s->output = fd;
        s->id = id;
        s->limit = max_bytes;
        s->written = 0;
        s->phase = WRITING;
    }
    leave(s);
    return fd < 0 ? fd : SL_OK;
}

static sl_status_t write_file(sl_cf_policy_t *s, sl_file_t fd, const void *data, size_t len,
                              size_t *put, int *attempted) {
    sl_status_t st;
    *put = 0;
    *attempted = 0;
    st = enter(s);
    if (st != SL_OK) return st;
    *attempted = 1;
    st = s->io.write(s->io.ctx, fd, data, len, put);
    if (*put > len || (st == SL_OK && *put == 0)) {
        *put = 0;
        st = SL_ERR_IO;
    }
    leave(s);
    return st;
}

sl_status_t sl_cf_develop_write(sl_cf_policy_t *s, const void *data, size_t len, size_t *put) {
    int attempted;
    sl_status_t st = ready(s);
    if (!put) return SL_ERR_INVALID_ARG;
    *put = 0;
    if (st != SL_OK) return st;
    if (!data || !len || s->phase != WRITING) return SL_ERR_INVALID_ARG;
    if (len > s->limit - s->written) {
        s->cancelled = 1;
        return SL_ERR_NO_SPACE;
    }
    if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;
    st = write_file(s, s->output, data, len, put, &attempted);
    s->written += (uint32_t)*put;
    if (st != SL_OK && attempted) s->cancelled = 1;
    return st;
}

static sl_status_t sync_file(sl_cf_policy_t *s, sl_file_t fd, int *attempted) {
    sl_status_t st;
    *attempted = 0;
    st = enter(s);
    if (st != SL_OK) return st;
    *attempted = 1;
    st = s->io.sync(s->io.ctx, fd);
    leave(s);
    return st;
}

sl_status_t sl_cf_develop_finish(sl_cf_policy_t *s) {
    char stage[19], final[19];
    int attempted;
    sl_status_t st = ready(s);
    if (st != SL_OK) return st;
    if (s->phase == IDLE || !s->written) return SL_ERR_INVALID_ARG;
    if (s->phase == WRITING) s->phase = SEALING;
    if (s->phase == SEALING) {
        st = close_file(s, &s->original, &attempted);
        if (st == SL_OK) st = sync_file(s, s->output, &attempted);
        if (st != SL_OK) {
            if (attempted) s->cancelled = 1;
            return st;
        }
        s->phase = CLOSING;
    }
    if (s->phase == CLOSING) {
        st = close_file(s, &s->output, &attempted);
        if (st != SL_OK) {
            if (attempted) s->cancelled = 1;
            return st;
        }
        s->phase = PUBLISHING;
    }
    output_path(stage, s->id, ".TMP");
    output_path(final, s->id, ".JPG");
    st = enter(s);
    if (st != SL_OK) return st;
    st = s->io.publish(s->io.ctx, stage, final);
    s->phase = IDLE;                           /* never replay an attempted publication */
    leave(s);
    return st;
}

sl_status_t sl_cf_policy_cancel(sl_cf_policy_t *s) {
    if (!callable(s)) return SL_ERR_BUSY;
    s->cancelled = 1;
    return SL_OK;
}

sl_status_t sl_cf_policy_stop(sl_cf_policy_t *s) {
    if (!callable(s)) return SL_ERR_BUSY;
    s->stopped = s->cancelled = 1;
    return SL_OK;
}

sl_status_t sl_cf_policy_reap(sl_cf_policy_t *s) {
    int attempted;
    sl_status_t st;
    if (!callable(s)) return SL_ERR_BUSY;
    if (!s->cancelled && s->settings < 0) return s->stopped ? SL_OK : SL_ERR_INVALID_ARG;
    st = close_file(s, &s->output, &attempted);
    if (st == SL_OK) st = close_file(s, &s->original, &attempted);
    if (st == SL_OK) st = close_file(s, &s->settings, &attempted);
    if (st != SL_OK) return st;
    s->phase = IDLE;
    s->cancelled = 0;
    if (s->stopped) {
        s->workspace = NULL;
        s->workspace_bytes = 0;
    }
    return SL_OK;
}

sl_status_t sl_cf_develop_discard(sl_cf_policy_t *s, uint32_t id) {
    char path[19];
    sl_status_t st = ready(s);
    if (st != SL_OK) return st;
    if (!id) return SL_ERR_INVALID_ARG;
    if (s->phase != IDLE || s->original >= 0) return SL_ERR_BUSY;
    if (!s->io.discard_stage) return SL_ERR_UNSUPPORTED;
    output_path(path, id, ".TMP");
    st = enter(s);
    if (st != SL_OK) return st;
    st = s->io.discard_stage(s->io.ctx, path);
    leave(s);
    return st;
}

static sl_status_t settings_ready(sl_cf_policy_t *s) {
    sl_status_t st = ready(s);
    if (st != SL_OK) return st;
    if (s->phase != IDLE || s->original >= 0) return SL_ERR_BUSY;
    if (!s->io.open_settings || !s->io.read_at) return SL_ERR_UNSUPPORTED;
    return s->workspace_bytes >= SL_CF_SETTINGS_WORKSPACE ? SL_OK : SL_ERR_NOMEM;
}

static sl_status_t open_slot(sl_cf_policy_t *s, int slot, SlFileMode mode) {
    sl_file_t fd;
    sl_status_t st = enter(s);
    if (st != SL_OK) return st;
    fd = s->io.open_settings(s->io.ctx, settings_path[slot], mode);
    if (fd >= 0) s->settings = fd;
    leave(s);
    return fd < 0 ? fd : SL_OK;
}

static sl_status_t read_slot(sl_cf_policy_t *s, int slot, sl_config_t *config) {
    uint8_t *data = s->workspace;
    size_t count = 0, got;
    int attempted;
    sl_status_t st = open_slot(s, slot, SL_FILE_READ), closed;
    if (st != SL_OK) return st == SL_ERR_CORRUPT ? SL_ERR_IO : st;
    for (unsigned i = 0; i < SETTINGS_IO_LIMIT; i++) {
        size_t room = SL_CF_SETTINGS_WORKSPACE - count;
        st = read_file(s, s->settings, (uint32_t)count, data + count,
                       room > SL_FIO_MAX_IO ? SL_FIO_MAX_IO : room, &got, &attempted);
        count += got;
        if (st != SL_OK || !got || count == SL_CF_SETTINGS_WORKSPACE) break;
        if (i == SETTINGS_IO_LIMIT - 1) st = SL_ERR_IO;
    }
    closed = close_file(s, &s->settings, &attempted);
    if (closed != SL_OK) return closed == SL_ERR_NOT_FOUND || closed == SL_ERR_CORRUPT
                                    ? SL_ERR_IO : closed;
    if (st != SL_OK) return st == SL_ERR_NOT_FOUND || st == SL_ERR_CORRUPT ? SL_ERR_IO : st;
    if (count < SL_CONFIG_HEADER_BYTES || count > SL_CONFIG_MAX_BYTES) return SL_ERR_CORRUPT;
    uint32_t declared = (uint32_t)data[8] | ((uint32_t)data[9] << 8) |
                        ((uint32_t)data[10] << 16) | ((uint32_t)data[11] << 24);
    if (declared != count) return SL_ERR_CORRUPT;
    int parsed = sl_config_parse(config, data, count, NULL);
    if (parsed == SL_CFG_ERR_UNSUPPORTED) return SL_ERR_UNSUPPORTED;
    return parsed == SL_CFG_OK ? SL_OK : SL_ERR_CORRUPT;
}

static sl_status_t recover_settings(sl_cf_policy_t *s, sl_config_t *best, int *current) {
    int corrupt = 0;
    *current = -1;
    sl_config_defaults(best);
    for (int slot = 0; slot < 2; slot++) {
        sl_config_t candidate;
        sl_status_t st = read_slot(s, slot, &candidate);
        if (st == SL_ERR_NOT_FOUND) continue;
        if (st == SL_ERR_CORRUPT && s->settings < 0) { corrupt = 1; continue; }
        if (st != SL_OK) return st;
        if (*current >= 0 && candidate.sequence == best->sequence) return SL_ERR_UNTRUSTED;
        if (*current < 0 || candidate.sequence > best->sequence) {
            *best = candidate;
            *current = slot;
        }
    }
    if (*current >= 0) return SL_OK;
    return corrupt ? SL_ERR_CORRUPT : SL_ERR_NOT_FOUND;
}

sl_status_t sl_cf_settings_load(sl_cf_policy_t *s, sl_config_t *out) {
    sl_config_t best;
    int current;
    sl_status_t st = settings_ready(s);
    if (!out) return SL_ERR_INVALID_ARG;
    if (st != SL_OK) return st;
    st = recover_settings(s, &best, &current);
    if (st == SL_OK || ((st == SL_ERR_NOT_FOUND || st == SL_ERR_CORRUPT) && current < 0 &&
        s->settings < 0)) *out = best;
    return st;
}

sl_status_t sl_cf_settings_save(sl_cf_policy_t *s, const sl_config_t *config) {
    sl_config_t record;
    int current, attempted;
    size_t count = 0, put;
    sl_status_t st = settings_ready(s), closed;
    if (!config) return SL_ERR_INVALID_ARG;
    if (st != SL_OK) return st;
    if (!s->io.write || !s->io.sync || !s->io.space) return SL_ERR_UNSUPPORTED;
    st = recover_settings(s, &record, &current);
    if (st != SL_OK && st != SL_ERR_NOT_FOUND &&
        !(st == SL_ERR_CORRUPT && current < 0 && s->settings < 0)) return st;
    if (record.sequence == UINT32_MAX) return SL_ERR_NO_SPACE;
    uint32_t seq = record.sequence + 1;
    record = *config;
    record.sequence = seq;
    int bytes = sl_config_serialize(&record, s->workspace, SL_CONFIG_MAX_BYTES);
    if (bytes <= 0) return SL_ERR_CORRUPT;
    st = check_space(s, (uint32_t)bytes);
    if (st != SL_OK) return st;
    st = open_slot(s, current == 0 ? 1 : 0, SL_FILE_WRITE);
    if (st != SL_OK) return st;
    for (unsigned i = 0; i < SETTINGS_IO_LIMIT && count < (size_t)bytes; i++) {
        st = write_file(s, s->settings, (uint8_t *)s->workspace + count,
                        (size_t)bytes - count, &put, &attempted);
        count += put;
        if (st != SL_OK) break;
    }
    if (st == SL_OK) st = count == (size_t)bytes ? sync_file(s, s->settings, &attempted) : SL_ERR_IO;
    closed = close_file(s, &s->settings, &attempted);
    return st == SL_OK ? closed : st;
}
