/* config_file.c — host-side config persistence with interrupted-save recovery.
 * Uses dual-slot files (<path>.s0, <path>.s1) with incrementing sequence numbers.
 * A save writes the inactive slot, fsyncs it, then renames it into place; if
 * rename atomicity is unavailable (e.g. FAT), the target slot may be corrupted but
 * the other slot remains valid. Load picks the highest-sequence valid slot. A
 * legacy single-file/backup path is also consulted for migration/recovery.
 *
 * Portable format; host filesystem implementation. GPLv2. Part of Silver Lantern.
 */
#define _POSIX_C_SOURCE 200809L
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#endif

static int host_fsync(FILE *f) {
    if (!f) return -1;
    if (fflush(f) != 0) return -1;
#if defined(_WIN32)
    return _commit(_fileno(f)) == 0 ? 0 : -1;
#else
    return fsync(fileno(f)) == 0 ? 0 : -1;
#endif
}

static int host_rename_replace(const char *src, const char *dst) {
#if defined(_WIN32)
    if (MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
    return -1;
#else
    if (rename(src, dst) == 0) return 0;
    return -1;
#endif
}

static int make_backup_path(const char *path, const char *backup_path, char *out, size_t cap) {
    int n;
    if (!path || !out || cap == 0) return -1;
    if (backup_path && backup_path[0]) {
        n = snprintf(out, cap, "%s", backup_path);
    } else {
        n = snprintf(out, cap, "%s.bak", path);
    }
    if (n < 0 || (size_t)n >= cap) return -1;
    return 0;
}

static int make_slot_path(const char *path, int slot, char *out, size_t cap) {
    int n;
    if (!path || !out || cap == 0 || (slot != 0 && slot != 1)) return -1;
    n = snprintf(out, cap, "%s.s%d", path, slot);
    if (n < 0 || (size_t)n >= cap) return -1;
    return 0;
}

static int write_file_all(const char *path, const uint8_t *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    size_t wr;
    if (!f) return -1;
    wr = fwrite(buf, 1, len, f);
    if (wr != len) { fclose(f); remove(path); return -1; }
    if (host_fsync(f) != 0) { fclose(f); remove(path); return -1; }
    if (fclose(f) != 0) { remove(path); return -1; }
    return 0;
}

static int read_file_all(const char *path, uint8_t *buf, size_t cap, size_t *out_len) {
    FILE *f;
    long sz;
    size_t n;
    if (out_len) *out_len = 0;
    f = fopen(path, "rb");
    if (!f) return SL_CFG_ERR_NOT_FOUND;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return SL_CFG_ERR_IO; }
    sz = ftell(f);
    if (sz < 0) { fclose(f); return SL_CFG_ERR_IO; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return SL_CFG_ERR_IO; }
    if ((size_t)sz > cap) { fclose(f); return SL_CFG_ERR_TOO_LARGE; }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) return SL_CFG_ERR_IO;
    if (out_len) *out_len = n;
    return SL_CFG_OK;
}

typedef struct {
    sl_config_t cfg;
    sl_config_report_t rep;
    int rc;
    int valid;
} slot_read_t;

static void read_slot(const char *path, slot_read_t *out) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    size_t len = 0;
    memset(out, 0, sizeof *out);
    sl_config_defaults(&out->cfg);
    out->rc = read_file_all(path, buf, sizeof buf, &len);
    if (out->rc != SL_CFG_OK) {
        out->valid = 0;
        return;
    }
    out->rc = sl_config_parse(&out->cfg, buf, len, &out->rep);
    out->valid = (out->rc == SL_CFG_OK);
}

static int pick_best_slot(const slot_read_t *s0, const slot_read_t *s1, const slot_read_t **best) {
    *best = NULL;
    if (s0->valid && s1->valid) {
        /* higher sequence wins; on tie prefer s1 as most recently attempted */
        if (s1->cfg.sequence >= s0->cfg.sequence) *best = s1;
        else *best = s0;
        return 1;
    }
    if (s1->valid) { *best = s1; return 1; }
    if (s0->valid) { *best = s0; return 1; }
    return 0;
}

int sl_config_save_file(const sl_config_t *c, const char *path, const char *backup_path) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    char tmp[1024];
    char bak[1024];
    char s0p[1024];
    char s1p[1024];
    slot_read_t s0, s1;
    const slot_read_t *best;
    sl_config_t tmpcfg;
    int n, rc, target_slot;
    size_t len;

    if (!c || !path) return SL_CFG_ERR_INVALID_ARG;
    if (make_backup_path(path, backup_path, bak, sizeof bak) != 0) return SL_CFG_ERR_INVALID_ARG;
    if (make_slot_path(path, 0, s0p, sizeof s0p) != 0) return SL_CFG_ERR_INVALID_ARG;
    if (make_slot_path(path, 1, s1p, sizeof s1p) != 0) return SL_CFG_ERR_INVALID_ARG;

    read_slot(s0p, &s0);
    read_slot(s1p, &s1);
    pick_best_slot(&s0, &s1, &best);

    tmpcfg = *c;
    sl_config_validate(&tmpcfg);
    if (best) {
        tmpcfg.sequence = best->cfg.sequence + 1u;
        /* write to the slot that is NOT the best/current one */
        target_slot = (best == &s1) ? 0 : 1;
    } else {
        /* no valid slot; start sequence at 1 and write slot 0 */
        if (tmpcfg.sequence == 0) tmpcfg.sequence = 1u;
        target_slot = 0;
    }

    rc = sl_config_serialize(&tmpcfg, buf, sizeof buf);
    if (rc < 0) return rc;
    len = (size_t)rc;

    n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof tmp) return SL_CFG_ERR_INVALID_ARG;

    /* Write temp file, fsync, then rename to target slot. If rename is not atomic,
     * the target slot may be corrupted, but the other slot remains valid. */
    if (write_file_all(tmp, buf, len) != 0) return SL_CFG_ERR_IO;
    if (host_rename_replace(tmp, (target_slot == 0) ? s0p : s1p) != 0) {
        /* Fallback: try direct write to slot */
        remove(tmp);
        if (write_file_all((target_slot == 0) ? s0p : s1p, buf, len) != 0) return SL_CFG_ERR_IO;
    }

    /* Best-effort legacy backup/primary for migration and extra recovery. */
    (void)write_file_all(bak, buf, len);
    (void)write_file_all(path, buf, len);

    return SL_CFG_OK;
}

int sl_config_load_file(sl_config_t *c, const char *path, const char *backup_path, sl_config_report_t *report) {
    char bak[1024];
    char s0p[1024];
    char s1p[1024];
    slot_read_t s0, s1;
    const slot_read_t *best;
    sl_config_report_t rep;
    int any_found = 0;
    int any_bad = 0;
    int last_err = SL_CFG_ERR_NOT_FOUND;

    memset(&rep, 0, sizeof rep);
    if (report) memset(report, 0, sizeof *report);
    if (!c || !path) {
        if (c) sl_config_defaults(c);
        return SL_CFG_ERR_INVALID_ARG;
    }
    sl_config_defaults(c);

    if (make_backup_path(path, backup_path, bak, sizeof bak) != 0) return SL_CFG_ERR_INVALID_ARG;
    if (make_slot_path(path, 0, s0p, sizeof s0p) != 0) return SL_CFG_ERR_INVALID_ARG;
    if (make_slot_path(path, 1, s1p, sizeof s1p) != 0) return SL_CFG_ERR_INVALID_ARG;

    read_slot(s0p, &s0);
    read_slot(s1p, &s1);
    if (s0.rc != SL_CFG_ERR_NOT_FOUND) any_found = 1;
    if (s1.rc != SL_CFG_ERR_NOT_FOUND) any_found = 1;
    if (s0.rc != SL_CFG_ERR_NOT_FOUND && !s0.valid) { any_bad = 1; last_err = s0.rc; rep = s0.rep; }
    if (s1.rc != SL_CFG_ERR_NOT_FOUND && !s1.valid) { any_bad = 1; last_err = s1.rc; rep = s1.rep; }

    if (pick_best_slot(&s0, &s1, &best)) {
        *c = best->cfg;
        if (report) *report = best->rep;
        return SL_CFG_OK;
    }

    /* Try legacy backup */
    {
        slot_read_t sb;
        read_slot(bak, &sb);
        if (sb.rc != SL_CFG_ERR_NOT_FOUND) any_found = 1;
        if (sb.valid) { *c = sb.cfg; if (report) *report = sb.rep; return SL_CFG_OK; }
        if (sb.rc != SL_CFG_ERR_NOT_FOUND) { any_bad = 1; last_err = sb.rc; rep = sb.rep; }
    }

    /* Try legacy primary single-file path */
    {
        slot_read_t sp;
        read_slot(path, &sp);
        if (sp.rc != SL_CFG_ERR_NOT_FOUND) any_found = 1;
        if (sp.valid) { *c = sp.cfg; if (report) *report = sp.rep; return SL_CFG_OK; }
        if (sp.rc != SL_CFG_ERR_NOT_FOUND) { any_bad = 1; last_err = sp.rc; rep = sp.rep; }
    }

    sl_config_defaults(c);
    rep.defaults_used = 1;
    if (report) *report = rep;
    if (!any_found) return SL_CFG_ERR_NOT_FOUND;
    if (any_bad) return last_err;
    return SL_CFG_ERR_NOT_FOUND;
}

const char *sl_config_strerror(int rc) {
    switch (rc) {
    case SL_CFG_OK: return "ok";
    case SL_CFG_ERR_INVALID_ARG: return "invalid argument";
    case SL_CFG_ERR_BAD_MAGIC: return "bad magic";
    case SL_CFG_ERR_UNSUPPORTED: return "unsupported version";
    case SL_CFG_ERR_TOO_SMALL: return "too small";
    case SL_CFG_ERR_TOO_LARGE: return "too large";
    case SL_CFG_ERR_CHECKSUM: return "checksum mismatch";
    case SL_CFG_ERR_MALFORMED: return "malformed";
    case SL_CFG_ERR_IO: return "io error";
    case SL_CFG_ERR_NOT_FOUND: return "not found";
    case SL_CFG_ERR_STORAGE: return "storage unavailable";
    default: return "unknown error";
    }
}
