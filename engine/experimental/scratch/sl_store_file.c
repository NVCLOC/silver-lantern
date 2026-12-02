/* sl_store_file.c — see sl_store_file.h.
 * POSIX host store: one directory, flat names, no symlink or path handling.
 * GPLv2. Part of Silver Lantern. */
#define _POSIX_C_SOURCE 200809L
#include "sl_store_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>

static int valid_name(const char *name) {
    size_t n;
    if (!name) return 0;
    n = strlen(name);
    if (n == 0 || n >= SL_SCRATCH_NAME_MAX) return 0;
    if (strchr(name, '/') || strchr(name, '\\')) return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
    return 1;
}

static int build_path(const sl_file_store *fs, const char *name,
                      char *out, size_t cap) {
    size_t rl;
    int n;
    if (!valid_name(name)) return SL_EINVAL;
    rl = strlen(fs->root);
    if (rl == 0 || rl + 1 + strlen(name) + 1 > cap) return SL_EINVAL;
    n = snprintf(out, cap, "%s/%s", fs->root, name);
    return (n > 0 && (size_t)n < cap) ? SL_OK : SL_EINVAL;
}

static int map_errno(void) {
    return errno == ENOENT ? SL_ENOENT : SL_EIO;
}

static int file_read(void *ctx, const char *name, uint64_t off,
                     void *buf, size_t len) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    size_t got;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (off > (uint64_t)LONG_MAX) return SL_EINVAL;
    f = fopen(path, "rb");
    if (!f) return map_errno();
    if (fseek(f, (long)off, SEEK_SET) != 0) { fclose(f); return SL_EIO; }
    got = fread(buf, 1, len, f);
    if (got != len) { fclose(f); return SL_EIO; }
    fclose(f);
    return SL_OK;
}

static int open_for_write(const char *path, FILE **out) {
    FILE *f = fopen(path, "r+b");
    if (!f) f = fopen(path, "w+b");
    if (!f) return map_errno();
    *out = f;
    return SL_OK;
}

static int file_write(void *ctx, const char *name, uint64_t off,
                      const void *buf, size_t len) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    size_t put;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (off > (uint64_t)LONG_MAX) return SL_EINVAL;
    st = open_for_write(path, &f);
    if (st) return st;
    if (fseek(f, (long)off, SEEK_SET) != 0) { fclose(f); return SL_EIO; }
    put = fwrite(buf, 1, len, f);
    if (put != len || fflush(f) != 0) { fclose(f); return SL_EIO; }
    if (fclose(f) != 0) return SL_EIO;
    return SL_OK;
}

static int file_truncate(void *ctx, const char *name, uint64_t size) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (size > (uint64_t)LLONG_MAX) return SL_EINVAL;
    st = open_for_write(path, &f);
    if (st) return st;
    if (ftruncate(fileno(f), (off_t)size) != 0) { fclose(f); return SL_EIO; }
    if (fclose(f) != 0) return SL_EIO;
    return SL_OK;
}

static int file_size(void *ctx, const char *name, uint64_t *size) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    long end;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    f = fopen(path, "rb");
    if (!f) return map_errno();
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return SL_EIO; }
    end = ftell(f);
    fclose(f);
    if (end < 0) return SL_EIO;
    *size = (uint64_t)end;
    return SL_OK;
}

static int file_remove(void *ctx, const char *name) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (remove(path) != 0) return map_errno();
    return SL_OK;
}

static int file_list(void *ctx, int index, char *name, size_t cap) {
    sl_file_store *fs = (sl_file_store *)ctx;
    DIR *d;
    struct dirent *e;
    int seen = 0;
    if (index < 0) return SL_EINVAL;
    d = opendir(fs->root);
    if (!d) return map_errno();
    while ((e = readdir(d)) != NULL) {
        char path[1200];
        struct stat stbuf;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        if (snprintf(path, sizeof(path), "%s/%s", fs->root, e->d_name) <= 0)
            continue;
        if (stat(path, &stbuf) != 0 || !S_ISREG(stbuf.st_mode)) continue;
        if (seen == index) {
            if (name && cap > 0) {
                if (strlen(e->d_name) >= cap) { closedir(d); return SL_EINVAL; }
                strcpy(name, e->d_name);
            }
            closedir(d);
            return 1;
        }
        seen++;
    }
    closedir(d);
    return 0;
}

int sl_file_store_init(sl_file_store *fs, const char *root) {
    size_t n;
    if (!fs || !root || !*root) return SL_EINVAL;
    n = strlen(root);
    if (n >= sizeof(fs->root)) return SL_EINVAL;
    strcpy(fs->root, root);
    while (n > 1 && fs->root[n - 1] == '/') fs->root[--n] = 0;
    if (mkdir(fs->root, 0777) != 0 && errno != EEXIST) return SL_EIO;
    return SL_OK;
}

sl_store sl_file_store_ops(sl_file_store *fs) {
    sl_store s;
    memset(&s, 0, sizeof(s));
    s.ctx = fs;
    s.read = file_read;
    s.write = file_write;
    s.truncate = file_truncate;
    s.remove_file = file_remove;
    s.file_size = file_size;
    s.list = file_list;
    s.capacity_bytes = 0;
    return s;
}
