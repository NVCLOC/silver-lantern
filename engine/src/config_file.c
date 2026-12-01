/* config_file.c — host-side config persistence with interrupted-save recovery.
 * Uses stdio + temp/rename/backup. Portable format; host filesystem implementation.
 * GPLv2. Part of Silver Lantern. */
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

int sl_config_save_file(const sl_config_t *c, const char *path, const char *backup_path) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    char tmp[1024];
    char bak[1024];
    int n, rc;
    size_t len;
    FILE *f;
    if (!c || !path) return SL_CFG_ERR_INVALID_ARG;
    rc = sl_config_serialize(c, buf, sizeof buf);
    if (rc < 0) return rc;
    len = (size_t)rc;

    n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof tmp) return SL_CFG_ERR_INVALID_ARG;
    if (make_backup_path(path, backup_path, bak, sizeof bak) != 0) return SL_CFG_ERR_INVALID_ARG;

    /* Write temp file */
    if (write_file_all(tmp, buf, len) != 0) return SL_CFG_ERR_IO;

    /* Best-effort backup of existing primary (for recovery if rename fails mid-way on exotic FS) */
    {
        FILE *src = fopen(path, "rb");
        if (src) {
            FILE *dst = fopen(bak, "wb");
            if (dst) {
                char xfer[512]; size_t r;
                int ok = 1;
                while ((r = fread(xfer, 1, sizeof xfer, src)) > 0) {
                    if (fwrite(xfer, 1, r, dst) != r) { ok = 0; break; }
                }
                if (ok) ok = (host_fsync(dst) == 0);
                if (fclose(dst) != 0) ok = 0;
                if (!ok) remove(bak);
            }
            fclose(src);
        }
    }

    /* Atomic-ish replace */
    if (host_rename_replace(tmp, path) != 0) {
        remove(tmp);
        return SL_CFG_ERR_IO;
    }

    /* Update backup with new known-good content */
    f = fopen(bak, "wb");
    if (f) {
        if (fwrite(buf, 1, len, f) == len) {
            host_fsync(f);
        }
        fclose(f);
    }
    return SL_CFG_OK;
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

int sl_config_load_file(sl_config_t *c, const char *path, const char *backup_path, sl_config_report_t *report) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    size_t len = 0;
    sl_config_report_t rep, rep2;
    char bak[1024];
    int rc;
    memset(&rep, 0, sizeof rep);
    memset(&rep2, 0, sizeof rep2);
    if (report) memset(report, 0, sizeof *report);
    if (!c || !path) {
        if (c) sl_config_defaults(c);
        return SL_CFG_ERR_INVALID_ARG;
    }
    sl_config_defaults(c);

    rc = read_file_all(path, buf, sizeof buf, &len);
    if (rc == SL_CFG_OK) {
        rc = sl_config_parse(c, buf, len, &rep);
        if (rc == SL_CFG_OK) {
            if (report) *report = rep;
            return SL_CFG_OK;
        }
    } else {
        rep.defaults_used = 1;
        if (rc == SL_CFG_ERR_NOT_FOUND) rep.bad_size = 0;
    }

    /* Try backup */
    if (make_backup_path(path, backup_path, bak, sizeof bak) == 0) {
        size_t len2 = 0;
        int rc2 = read_file_all(bak, buf, sizeof buf, &len2);
        if (rc2 == SL_CFG_OK) {
            rc2 = sl_config_parse(c, buf, len2, &rep2);
            if (rc2 == SL_CFG_OK) {
                rep2.unknown_fields |= rep.unknown_fields;
                if (report) *report = rep2;
                return SL_CFG_OK;
            }
        }
    }

    sl_config_defaults(c);
    if (report) *report = rep;
    if (rc == SL_CFG_ERR_NOT_FOUND) return SL_CFG_ERR_NOT_FOUND;
    return rc;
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
