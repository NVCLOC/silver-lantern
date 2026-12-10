/* sl_store_file.c — see sl_store_file.h.
 * Host store (POSIX, or the Windows CRT): one directory, flat names, no
 * symlink or path handling.
 * GPLv2. Part of Silver Lantern. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "sl_store_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
/* Windows host build (MSVC / MinGW) for the desktop darkroom. */
#include <io.h>
#include <direct.h>
typedef __int64 sl_off_t;
#define SL_OFF_MAX  ((uint64_t)0x7fffffffffffffffULL)
#define sl_fseek    _fseeki64
#define sl_ftell    _ftelli64
#else
#include <dirent.h>
#include <unistd.h>
typedef long sl_off_t;
#define SL_OFF_MAX  ((uint64_t)LONG_MAX)
#define sl_fseek    fseek
#define sl_ftell    ftell
#endif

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
    if (!valid_name(name)) return SL_SCR_EINVAL;
    rl = strlen(fs->root);
    if (rl == 0 || rl + 1 + strlen(name) + 1 > cap) return SL_SCR_EINVAL;
    n = snprintf(out, cap, "%s/%s", fs->root, name);
    return (n > 0 && (size_t)n < cap) ? SL_SCR_OK : SL_SCR_EINVAL;
}

static int map_errno(void) {
    return errno == ENOENT ? SL_SCR_ENOENT : SL_SCR_EIO;
}

static int file_read(void *ctx, const char *name, uint64_t off,
                     void *buf, size_t len) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    size_t got;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (off > SL_OFF_MAX) return SL_SCR_EINVAL;
    f = fopen(path, "rb");
    if (!f) return map_errno();
    if (sl_fseek(f, (sl_off_t)off, SEEK_SET) != 0) { fclose(f); return SL_SCR_EIO; }
    got = fread(buf, 1, len, f);
    if (got != len) { fclose(f); return SL_SCR_EIO; }
    fclose(f);
    return SL_SCR_OK;
}

static int open_for_write(const char *path, FILE **out) {
    FILE *f = fopen(path, "r+b");
    if (!f) f = fopen(path, "w+b");
    if (!f) return map_errno();
    *out = f;
    return SL_SCR_OK;
}

static int file_write(void *ctx, const char *name, uint64_t off,
                      const void *buf, size_t len) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    size_t put;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (off > SL_OFF_MAX) return SL_SCR_EINVAL;
    st = open_for_write(path, &f);
    if (st) return st;
    if (sl_fseek(f, (sl_off_t)off, SEEK_SET) != 0) { fclose(f); return SL_SCR_EIO; }
    put = fwrite(buf, 1, len, f);
    if (put != len || fflush(f) != 0) { fclose(f); return SL_SCR_EIO; }
    if (fclose(f) != 0) return SL_SCR_EIO;
    return SL_SCR_OK;
}

static int file_truncate(void *ctx, const char *name, uint64_t size) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (size > (uint64_t)LLONG_MAX) return SL_SCR_EINVAL;
    st = open_for_write(path, &f);
    if (st) return st;
#ifdef _WIN32
    if (_chsize_s(_fileno(f), (__int64)size) != 0) { fclose(f); return SL_SCR_EIO; }
#else
    if (ftruncate(fileno(f), (off_t)size) != 0) { fclose(f); return SL_SCR_EIO; }
#endif
    if (fclose(f) != 0) return SL_SCR_EIO;
    return SL_SCR_OK;
}

static int file_size(void *ctx, const char *name, uint64_t *size) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    FILE *f;
    sl_off_t end;
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    f = fopen(path, "rb");
    if (!f) return map_errno();
    if (sl_fseek(f, 0, SEEK_END) != 0) { fclose(f); return SL_SCR_EIO; }
    end = sl_ftell(f);
    fclose(f);
    if (end < 0) return SL_SCR_EIO;
    *size = (uint64_t)end;
    return SL_SCR_OK;
}

static int file_remove(void *ctx, const char *name) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char path[1200];
    int st = build_path(fs, name, path, sizeof(path));
    if (st) return st;
    if (remove(path) != 0) return map_errno();
    return SL_SCR_OK;
}

#ifdef _WIN32
static int file_list(void *ctx, int index, char *name, size_t cap) {
    sl_file_store *fs = (sl_file_store *)ctx;
    char pattern[1200];
    struct _finddata_t fd;
    intptr_t h;
    int seen = 0;
    if (index < 0) return SL_SCR_EINVAL;
    {
        int n = snprintf(pattern, sizeof(pattern), "%s/*", fs->root);
        if (n <= 0 || (size_t)n >= sizeof(pattern)) return SL_SCR_EINVAL;
    }
    h = _findfirst(pattern, &fd);
    if (h == -1) return errno == ENOENT ? 0 : SL_SCR_EIO;
    do {
        if (fd.attrib & _A_SUBDIR) continue;
        if (seen == index) {
            if (name && cap > 0) {
                if (strlen(fd.name) >= cap) { _findclose(h); return SL_SCR_EINVAL; }
                strcpy(name, fd.name);
            }
            _findclose(h);
            return 1;
        }
        seen++;
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
    return 0;
}
#else
static int file_list(void *ctx, int index, char *name, size_t cap) {
    sl_file_store *fs = (sl_file_store *)ctx;
    DIR *d;
    struct dirent *e;
    int seen = 0;
    if (index < 0) return SL_SCR_EINVAL;
    d = opendir(fs->root);
    if (!d) return map_errno();
    while ((e = readdir(d)) != NULL) {
        char path[1200];
        struct stat stbuf;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        {
            int n = snprintf(path, sizeof(path), "%s/%s", fs->root, e->d_name);
            if (n <= 0 || (size_t)n >= sizeof(path)) { closedir(d); return SL_SCR_EINVAL; }
        }
        if (stat(path, &stbuf) != 0 || !S_ISREG(stbuf.st_mode)) continue;
        if (seen == index) {
            if (name && cap > 0) {
                if (strlen(e->d_name) >= cap) { closedir(d); return SL_SCR_EINVAL; }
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
#endif

int sl_file_store_init(sl_file_store *fs, const char *root) {
    size_t n;
    if (!fs || !root || !*root) return SL_SCR_EINVAL;
    n = strlen(root);
    if (n >= sizeof(fs->root)) return SL_SCR_EINVAL;
    strcpy(fs->root, root);
    while (n > 1 && fs->root[n - 1] == '/') fs->root[--n] = 0;
#ifdef _WIN32
    while (n > 1 && fs->root[n - 1] == '\\') fs->root[--n] = 0;
    if (_mkdir(fs->root) != 0 && errno != EEXIST) return SL_SCR_EIO;
#else
    if (mkdir(fs->root, 0777) != 0 && errno != EEXIST) return SL_SCR_EIO;
#endif
    return SL_SCR_OK;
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
