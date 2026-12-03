/* sl_cf_emu.c -- emulated CF volume behind the Canon FIO service table.  See sl_cf_emu.h.
 * Host only. GPLv2. Part of Silver Lantern.
 */
#include "sl_cf_emu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLK SL_CF_BLOCK_BYTES

static int path_ok(const char *p) {
    size_t n, i;
    if (!p) return 0;
    n = strlen(p);
    if (n < 5 || n >= SL_CF_PATH_MAX) return 0;
    if (p[0] != 'A' || p[1] != ':' || p[2] != '/') return 0;
    for (i = 0; i < n; i++)
        if (p[i] == '\\') return 0;
    return 1;
}

static int find_file(const sl_cf_emu_t *e, const char *path) {
    for (int i = 0; i < SL_CF_MAX_FILES; i++)
        if (e->files[i].used && strcmp(e->files[i].path, path) == 0) return i;
    return -1;
}

static int file_alloc(sl_cf_emu_t *e) {
    for (int i = 0; i < SL_CF_MAX_FILES; i++)
        if (!e->files[i].used) return i;
    return -1;
}

static uint32_t chain_free(const sl_cf_emu_t *e) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < e->blocks; i++) n += e->next[i] == -1;
    return n;
}

/* Allocate n free blocks and link them. Returns the first block, or -1 (nothing taken). */
static int32_t chain_alloc(sl_cf_emu_t *e, uint32_t n, int32_t *out_last) {
    int32_t first = -1, prev = -1;
    uint32_t got = 0;
    *out_last = -1;
    if (n == 0) return -1;
    if (chain_free(e) < n) return -1;
    for (uint32_t i = 0; i < e->blocks && got < n; i++) {
        int32_t b;
        if (e->next[i] != -1) continue;
        b = (int32_t)i;
        e->next[b] = -2;
        if (first < 0) first = b; else e->next[prev] = b;
        prev = b;
        got++;
    }
    *out_last = prev;
    return first;
}

static void chain_free_all(sl_cf_emu_t *e, int32_t first) {
    int32_t b = first;
    while (b >= 0) {
        int32_t nx = e->next[b];
        e->next[b] = -1;
        b = nx;
    }
}

static int32_t block_index(const sl_cf_emu_t *e, int32_t first, uint32_t index) {
    int32_t b = first;
    while (index > 0 && b >= 0) {
        b = e->next[b];
        index--;
    }
    return b;
}

/* Copy n bytes between buf and the file's block chain at pos. */
static void walk_copy(sl_cf_emu_t *e, const sl_cf_file_t *f, uint32_t pos, uint8_t *buf, size_t n, int write) {
    uint32_t off = pos % BLK;
    int32_t b = block_index(e, f->first, pos / BLK);
    while (n > 0 && b >= 0) {
        size_t chunk = BLK - off;
        if (chunk > n) chunk = n;
        if (write) memcpy(e->data + (size_t)b * BLK + off, buf, chunk);
        else memcpy(buf, e->data + (size_t)b * BLK + off, chunk);
        buf += chunk;
        n -= chunk;
        off = 0;
        b = e->next[b];
    }
}

static sl_cf_handle_t *handle_of(sl_cf_emu_t *e, int32_t fd) {
    if (fd < 0 || fd >= SL_CF_MAX_OPEN) return NULL;
    return e->handles[fd].live ? &e->handles[fd] : NULL;
}

/* Canon's recording task owns the card. The model is deliberately blunt: while it runs, every
 * file call is refused before it touches the volume, and the refusal is counted, so a test can
 * prove an SL path made no card call at all. */
static int card_taken(sl_cf_emu_t *e) {
    if (!e->capture) return 0;
    e->blocked++;
    return 1;
}

static int32_t handle_alloc(sl_cf_emu_t *e, int file, int wronly) {
    for (int i = 0; i < SL_CF_MAX_OPEN; i++) {
        if (e->handles[i].live) continue;
        e->handles[i].live = 1;
        e->handles[i].file = file;
        e->handles[i].wronly = wronly;
        e->handles[i].pos = 0;
        return i;
    }
    return -1;
}

/* ---- the FIO-shaped service ---- */

static sl_status_t emu_open(void *ctx, const char *path, int32_t *out_fd) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    int idx, slot;
    if (!e || !out_fd) return SL_ERR_INVALID_ARG;
    *out_fd = -1;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    if ((idx = find_file(e, path)) < 0) { e->opens++; return SL_ERR_NOT_FOUND; }
    if ((slot = handle_alloc(e, idx, 0)) < 0) { e->opens++; return SL_ERR_BUSY; }
    e->opens++;
    *out_fd = slot;
    return SL_OK;
}

static sl_status_t emu_create(void *ctx, const char *path, int32_t *out_fd) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    int idx, slot;
    if (!e || !out_fd) return SL_ERR_INVALID_ARG;
    *out_fd = -1;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    idx = find_file(e, path);
    if (idx < 0) {
        idx = file_alloc(e);
        if (idx < 0) { e->creates++; return SL_ERR_NO_SPACE; }
    } else {
        chain_free_all(e, e->files[idx].first);
    }
    memset(&e->files[idx], 0, sizeof(e->files[idx]));
    e->files[idx].used = 1;
    e->files[idx].first = e->files[idx].last = -1;
    memcpy(e->files[idx].path, path, strlen(path) + 1);
    if ((slot = handle_alloc(e, idx, 1)) < 0) { e->creates++; return SL_ERR_BUSY; }
    e->creates++;
    *out_fd = slot;
    return SL_OK;
}

/* Create-if-absent: an existing file is never truncated (SL-029). */
static sl_status_t emu_create_excl(void *ctx, const char *path, int32_t *out_fd) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    int idx, slot;
    if (!e || !out_fd) return SL_ERR_INVALID_ARG;
    *out_fd = -1;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    if (find_file(e, path) >= 0) { e->creates++; return SL_ERR_EXISTS; }
    idx = file_alloc(e);
    if (idx < 0) { e->creates++; return SL_ERR_NO_SPACE; }
    memset(&e->files[idx], 0, sizeof(e->files[idx]));
    e->files[idx].used = 1;
    e->files[idx].first = e->files[idx].last = -1;
    memcpy(e->files[idx].path, path, strlen(path) + 1);
    if ((slot = handle_alloc(e, idx, 1)) < 0) {
        e->files[idx].used = 0;
        e->creates++;
        return SL_ERR_BUSY;
    }
    e->creates++;
    *out_fd = slot;
    return SL_OK;
}

static sl_status_t emu_read(void *ctx, int32_t fd, void *buf, size_t len, size_t *out_read) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    sl_cf_handle_t *h;
    sl_cf_file_t *f;
    size_t allow;
    if (!e || !out_read) return SL_ERR_INVALID_ARG;
    *out_read = 0;
    if (!buf) return SL_ERR_INVALID_ARG;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!(h = handle_of(e, fd))) return SL_ERR_INVALID_ARG;
    if (h->wronly) return SL_ERR_INVALID_ARG;
    f = &e->files[h->file];
    if (h->pos >= f->size) { e->reads++; return SL_OK; }
    allow = len;
    if (allow > e->max_io) allow = e->max_io;
    if (allow > f->size - h->pos) allow = f->size - h->pos;
    if (allow < len) e->short_reads++;
    if (e->fail_read_block >= 0) {
        uint32_t first = h->pos / BLK, last = (h->pos + (uint32_t)allow - 1) / BLK;
        int32_t b = block_index(e, f->first, first);
        for (uint32_t i = first; i <= last && b >= 0; i++) {
            if (b == e->fail_read_block) { e->reads++; return SL_ERR_IO; }
            b = e->next[b];
        }
    }
    walk_copy(e, f, h->pos, (uint8_t *)buf, allow, 0);
    h->pos += (uint32_t)allow;
    *out_read = allow;
    e->reads++;
    e->bytes_read += allow;
    if (allow > e->max_chunk) e->max_chunk = allow;
    return SL_OK;
}

static sl_status_t emu_write(void *ctx, int32_t fd, const void *buf, size_t len, size_t *out_written) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    sl_cf_handle_t *h;
    sl_cf_file_t *f;
    uint32_t have, freeb, need;
    uint64_t cap_end;
    size_t want;
    int32_t first, last;
    sl_status_t limited = SL_OK;
    if (!e || !out_written) return SL_ERR_INVALID_ARG;
    *out_written = 0;
    if (!buf) return SL_ERR_INVALID_ARG;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!(h = handle_of(e, fd))) return SL_ERR_INVALID_ARG;
    if (!h->wronly) return SL_ERR_INVALID_ARG;
    f = &e->files[h->file];
    if (e->fail_write_after >= 0 && e->written >= e->fail_write_after) { e->writes++; return SL_ERR_IO; }

    want = len > e->max_io ? e->max_io : len;
    have = (f->size + BLK - 1) / BLK;
    freeb = chain_free(e);
    cap_end = (uint64_t)(have + freeb) * (uint64_t)BLK;
    if ((uint64_t)h->pos + want > cap_end) {          /* the card is full: short write */
        want = cap_end > h->pos ? (size_t)(cap_end - h->pos) : 0;
        limited = SL_ERR_NO_SPACE;
    }
    if (e->fail_write_after >= 0) {                   /* simulated power loss mid-write */
        long room = e->fail_write_after - e->written;
        if ((size_t)room < want) {
            want = room > 0 ? (size_t)room : 0;
            limited = SL_ERR_IO;
        }
    }
    need = (uint32_t)((h->pos + want + BLK - 1) / BLK);
    need = need > have ? need - have : 0;
    if (need > 0) {
        first = chain_alloc(e, need, &last);
        if (first < 0) { e->writes++; return SL_ERR_NO_SPACE; }
        if (f->last < 0) f->first = first; else e->next[f->last] = first;
        f->last = last;
    }
    if (want > 0) {
        walk_copy(e, f, h->pos, (uint8_t *)(uintptr_t)buf, want, 1);
        h->pos += (uint32_t)want;
        if (h->pos > f->size) f->size = h->pos;
        e->written += (long)want;
    }
    *out_written = want;
    e->writes++;
    e->bytes_written += want;
    if (want > e->max_chunk) e->max_chunk = want;
    if (want < len && limited == SL_OK) e->short_writes++;
    return limited;
}

static sl_status_t emu_seek(void *ctx, int32_t fd, int32_t offset, int whence, uint32_t *out_pos) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    sl_cf_handle_t *h;
    sl_cf_file_t *f;
    int64_t np;
    if (!e || !out_pos) return SL_ERR_INVALID_ARG;
    *out_pos = 0;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!(h = handle_of(e, fd))) return SL_ERR_INVALID_ARG;
    f = &e->files[h->file];
    switch (whence) {
    case SL_FIO_SEEK_SET: np = offset; break;
    case SL_FIO_SEEK_CUR: np = (int64_t)h->pos + offset; break;
    case SL_FIO_SEEK_END: np = (int64_t)f->size + offset; break;
    default: return SL_ERR_INVALID_ARG;
    }
    if (np < 0 || np > 0xFFFFFFFFLL) return SL_ERR_INVALID_ARG;
    if (h->wronly && (uint64_t)np > f->size) return SL_ERR_INVALID_ARG;   /* no holes */
    h->pos = (uint32_t)np;
    *out_pos = h->pos;
    e->seeks++;
    return SL_OK;
}

static sl_status_t emu_close(void *ctx, int32_t fd) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    sl_cf_handle_t *h;
    if (!e) return SL_ERR_INVALID_ARG;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!(h = handle_of(e, fd))) { e->rejects++; return SL_ERR_INVALID_ARG; }
    h->live = 0;
    e->closes++;
    return SL_OK;
}

static sl_status_t emu_size(void *ctx, const char *path, uint32_t *out_size) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    int idx;
    if (!e || !out_size) return SL_ERR_INVALID_ARG;
    *out_size = 0;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    e->sizes++;
    if ((idx = find_file(e, path)) < 0) return SL_ERR_NOT_FOUND;
    *out_size = e->files[idx].size;
    return SL_OK;
}

static sl_status_t emu_remove(void *ctx, const char *path) {
    sl_cf_emu_t *e = (sl_cf_emu_t *)ctx;
    int idx;
    if (!e) return SL_ERR_INVALID_ARG;
    if (!e->card) return SL_ERR_IO;
    if (card_taken(e)) return SL_ERR_BUSY;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    e->removes++;
    if ((idx = find_file(e, path)) < 0) return SL_ERR_NOT_FOUND;
    for (int i = 0; i < SL_CF_MAX_OPEN; i++)
        if (e->handles[i].live && e->handles[i].file == idx) return SL_ERR_BUSY;
    chain_free_all(e, e->files[idx].first);
    memset(&e->files[idx], 0, sizeof(e->files[idx]));
    return SL_OK;
}

/* ---- public ---- */

sl_status_t sl_cf_emu_init(sl_cf_emu_t *e, uint32_t blocks) {
    if (!e || blocks == 0 || blocks > SL_CF_MAX_BLOCKS) return SL_ERR_INVALID_ARG;
    memset(e, 0, sizeof(*e));
    e->data = (uint8_t *)malloc((size_t)blocks * BLK);
    e->next = (int32_t *)malloc((size_t)blocks * sizeof(int32_t));
    if (!e->data || !e->next) {
        free(e->data);
        free(e->next);
        memset(e, 0, sizeof(*e));
        return SL_ERR_NOMEM;
    }
    for (uint32_t i = 0; i < blocks; i++) e->next[i] = -1;
    e->blocks = blocks;
    e->card = 1;
    e->max_io = SL_CF_IO_MAX;
    e->fail_read_block = -1;
    e->fail_write_after = -1;
    memcpy(e->root, "A:/SL/", 7);
    return SL_OK;
}

void sl_cf_emu_free(sl_cf_emu_t *e) {
    if (!e) return;
    free(e->data);
    free(e->next);
    memset(e, 0, sizeof(*e));
}

sl_fio_services_t sl_cf_emu_services(sl_cf_emu_t *e) {
    sl_fio_services_t s;
    memset(&s, 0, sizeof(s));
    s.ctx = e;
    s.root = e ? e->root : NULL;
    s.open = emu_open;
    s.create = emu_create;
    s.create_excl = emu_create_excl;
    s.read = emu_read;
    s.write = emu_write;
    s.seek = emu_seek;
    s.close = emu_close;
    s.size = emu_size;
    s.remove = emu_remove;
    return s;
}

sl_status_t sl_cf_emu_put(sl_cf_emu_t *e, const char *path, const void *data, size_t len) {
    int idx;
    uint32_t need;
    int32_t first = -1, last = -1;
    sl_cf_file_t f;
    if (!e || !e->data || !path) return SL_ERR_INVALID_ARG;
    if (len > 0 && !data) return SL_ERR_INVALID_ARG;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    if (!e->card) return SL_ERR_IO;
    idx = find_file(e, path);
    if (idx < 0) {
        idx = file_alloc(e);
        if (idx < 0) return SL_ERR_NO_SPACE;
    } else {
        chain_free_all(e, e->files[idx].first);
    }
    memset(&e->files[idx], 0, sizeof(e->files[idx]));
    e->files[idx].used = 1;
    e->files[idx].first = e->files[idx].last = -1;
    memcpy(e->files[idx].path, path, strlen(path) + 1);
    if (len == 0) return SL_OK;
    need = (uint32_t)((len + BLK - 1) / BLK);
    if (need > chain_free(e)) {
        e->files[idx].used = 0;
        return SL_ERR_NO_SPACE;
    }
    first = chain_alloc(e, need, &last);
    if (first < 0) {
        e->files[idx].used = 0;
        return SL_ERR_NO_SPACE;
    }
    f = e->files[idx];
    f.first = first;
    f.last = last;
    f.size = (uint32_t)len;
    walk_copy(e, &f, 0, (uint8_t *)(uintptr_t)data, len, 1);
    e->files[idx] = f;
    return SL_OK;
}

sl_status_t sl_cf_emu_load(sl_cf_emu_t *e, const char *path, const char *host_path) {
    FILE *f;
    long n;
    uint8_t *buf;
    sl_status_t st;
    if (!e || !path || !host_path) return SL_ERR_INVALID_ARG;
    f = fopen(host_path, "rb");
    if (!f) return SL_ERR_NOT_FOUND;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return SL_ERR_IO;
    }
    buf = (uint8_t *)malloc((size_t)n ? (size_t)n : 1);
    if (!buf) { fclose(f); return SL_ERR_NOMEM; }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return SL_ERR_IO;
    }
    fclose(f);
    st = sl_cf_emu_put(e, path, buf, (size_t)n);
    free(buf);
    return st;
}

sl_status_t sl_cf_emu_get(sl_cf_emu_t *e, const char *path, void *buf, size_t cap, size_t *out_len) {
    int idx;
    if (!e || !path || !out_len) return SL_ERR_INVALID_ARG;
    *out_len = 0;
    if (!path_ok(path)) return SL_ERR_INVALID_ARG;
    if ((idx = find_file(e, path)) < 0) return SL_ERR_NOT_FOUND;
    *out_len = e->files[idx].size;
    if (e->files[idx].size > cap) return SL_ERR_NO_SPACE;
    if (!buf && e->files[idx].size > 0) return SL_ERR_INVALID_ARG;
    walk_copy(e, &e->files[idx], 0, (uint8_t *)buf, e->files[idx].size, 0);
    return SL_OK;
}

int64_t sl_cf_emu_size(const sl_cf_emu_t *e, const char *path) {
    int idx;
    if (!e || !path || !path_ok(path)) return -1;
    if ((idx = find_file(e, path)) < 0) return -1;
    return (int64_t)e->files[idx].size;
}

int sl_cf_emu_exists(const sl_cf_emu_t *e, const char *path) {
    return sl_cf_emu_size(e, path) >= 0;
}

int sl_cf_emu_open_handles(const sl_cf_emu_t *e) {
    int n = 0;
    if (!e) return 0;
    for (int i = 0; i < SL_CF_MAX_OPEN; i++) n += e->handles[i].live;
    return n;
}

int sl_cf_emu_files(const sl_cf_emu_t *e) {
    int n = 0;
    if (!e) return 0;
    for (int i = 0; i < SL_CF_MAX_FILES; i++) n += e->files[i].used;
    return n;
}
