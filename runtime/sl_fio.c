/* sl_fio.c -- Platform Contract v0.2 file calls over the evidenced Canon FIO interface.
 * See sl_fio.h for the evidence trail, the scope rule and the status caveat.
 * Portable C: no libc file I/O and no allocator. GPLv2. Part of Silver Lantern.
 */
#include "sl_fio.h"

#include <string.h>

/* A service may only report contract statuses; anything else is an I/O failure. */
static sl_status_t service_status(sl_status_t st) {
    if (st == SL_OK) return SL_OK;
    return (st <= SL_ERR_UNSUPPORTED && st >= SL_ERR_EXISTS) ? st : SL_ERR_IO;
}

/* Canon's card paths are absolute and drive-qualified: a letter, ':', '/'. The root must
 * name a directory below the card root, so SL names cannot land in Canon's own namespace. */
static int root_ok(const char *r) {
    size_t n, i;
    if (!r) return 0;
    n = strlen(r);
    if (n < 5 || n >= SL_FIO_ROOT_MAX) return 0;
    if (!((r[0] >= 'A' && r[0] <= 'Z') || (r[0] >= 'a' && r[0] <= 'z'))) return 0;
    if (r[1] != ':' || r[2] != '/') return 0;
    if (r[n - 1] != '/') return 0;
    for (i = 3; i < n; i++) {
        char c = r[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '/' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

/* Flat SL name: 1..SL_FIO_NAME_MAX-1 bytes of [A-Za-z0-9._-], not starting with '.'. */
static int name_ok(const char *n) {
    size_t i;
    if (!n || !n[0] || n[0] == '.') return 0;
    for (i = 0; n[i]; i++) {
        char c = n[i];
        if (i + 1 >= SL_FIO_NAME_MAX) return 0;
        if (c == '/' || c == '\\' || c == ':') return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int build_path(const sl_fio_t *f, const char *name, char *out) {
    size_t r, n, i;
    if (!name_ok(name)) return 0;
    r = strlen(f->root);
    n = strlen(name);
    if (r + n + 1 > SL_FIO_PATH_MAX) return 0;
    for (i = 0; i < r; i++) out[i] = f->root[i];
    for (i = 0; i <= n; i++) out[r + i] = name[i];
    return 1;
}

static sl_fio_slot_t *slot_of(sl_fio_t *f, sl_file_t fd) {
    if (fd < 0 || fd >= SL_FIO_MAX_FILES) return NULL;
    return f->slots[fd].live ? &f->slots[fd] : NULL;
}

sl_status_t sl_fio_init(sl_fio_t *f, const sl_fio_services_t *svc) {
    if (!f) return SL_ERR_INVALID_ARG;
    if (f->running) return SL_ERR_BUSY;
    memset(f, 0, sizeof(*f));
    if (!svc || !svc->root || !svc->open || !svc->create || !svc->read || !svc->write ||
        !svc->seek || !svc->close || !svc->size || !svc->remove)
        return SL_ERR_INVALID_ARG;
    if (!root_ok(svc->root)) return SL_ERR_INVALID_ARG;
    f->svc = *svc;
    {   /* the service's root must stay valid while the adapter lives: keep our own copy */
        size_t n = strlen(svc->root), i;
        for (i = 0; i < n; i++) f->root[i] = svc->root[i];
        f->root[n] = '\0';
        f->svc.root = f->root;
    }
    f->running = 1;
    return SL_OK;
}

sl_status_t sl_fio_shutdown(sl_fio_t *f) {
    if (!f) return SL_ERR_INVALID_ARG;
    if (!f->running) return SL_OK;
    if (f->files_live > 0) return SL_ERR_BUSY;   /* ownership: the caller still holds a handle */
    f->running = 0;
    memset(&f->svc, 0, sizeof(f->svc));
    return SL_OK;
}

int sl_fio_files_live(const sl_fio_t *f) {
    return f ? f->files_live : 0;
}

/* ---- open / close ---- */

sl_file_t sl_fio_file_open(sl_fio_t *f, const char *name, SlFileMode mode) {
    char path[SL_FIO_PATH_MAX];
    sl_status_t st;
    int32_t sfd = -1;
    int slot = -1;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    if (mode == SL_FILE_APPEND || mode == SL_FILE_RDWR) {
        f->unsupported++;                       /* not evidenced and not needed by the runtime */
        return SL_ERR_UNSUPPORTED;
    }
    if (mode != SL_FILE_READ && mode != SL_FILE_WRITE && mode != SL_FILE_CREATE_EXCL) {
        f->rejects++;
        return SL_ERR_INVALID_ARG;
    }
    if (mode == SL_FILE_CREATE_EXCL && !f->svc.create_excl) {
        /* Never emulate create-if-absent with exists+create (SL-029): the winner's file would
         * be truncated. The platform reports the capability clear instead. */
        f->unsupported++;
        return SL_ERR_UNSUPPORTED;
    }
    if (!build_path(f, name, path)) {
        f->rejects++;
        return SL_ERR_INVALID_ARG;
    }
    for (int i = 0; i < SL_FIO_MAX_FILES; i++) {
        if (!f->slots[i].live) { slot = i; break; }
    }
    if (slot < 0) {
        f->rejects++;                           /* a handle budget, not a service error */
        return SL_ERR_BUSY;
    }
    if (mode == SL_FILE_READ) st = f->svc.open(f->svc.ctx, path, &sfd);
    else if (mode == SL_FILE_CREATE_EXCL) st = f->svc.create_excl(f->svc.ctx, path, &sfd);
    else st = f->svc.create(f->svc.ctx, path, &sfd);
    if (mode == SL_FILE_READ) f->opens++;
    else if (mode == SL_FILE_CREATE_EXCL) { f->creates++; f->excl_creates++; }
    else f->creates++;
    if (st != SL_OK) return service_status(st);
    if (sfd < 0) {                              /* a service that reports no error but no fd */
        f->io_errors++;
        return SL_ERR_IO;
    }
    f->slots[slot].live = 1;
    f->slots[slot].wronly = mode != SL_FILE_READ;
    f->slots[slot].sfd = sfd;
    f->files_live++;
    return slot;
}

/* A handle is spent when the service closes it or says it no longer exists. Any other failure
 * leaves the service state unknown, so SL keeps ownership and the caller may retry (SL-031). */
static int close_status_spent(sl_status_t st) {
    return st == SL_OK || st == SL_ERR_NOT_FOUND || st == SL_ERR_INVALID_ARG;
}

sl_status_t sl_fio_file_close(sl_fio_t *f, sl_file_t fd) {
    sl_fio_slot_t *s;
    int32_t sfd;
    sl_status_t st;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    s = slot_of(f, fd);
    if (!s) {
        f->rejects++;                           /* unknown, or already closed: never double close */
        return SL_ERR_INVALID_ARG;
    }
    sfd = s->sfd;
    st = f->svc.close(f->svc.ctx, sfd);
    f->closes++;
    if (!close_status_spent(st)) {
        f->io_errors++;
        f->close_retained++;
        return service_status(st);              /* retained: the slot and sfd stay owned */
    }
    if (st != SL_OK) f->io_errors++;            /* the service reports the fd already gone */
    s->live = 0;
    s->sfd = -1;
    f->files_live--;
    return service_status(st);
}

/* ---- sequential read / write ---- */

sl_status_t sl_fio_file_read(sl_fio_t *f, sl_file_t fd, void *buf, size_t len, size_t *out_read) {
    sl_fio_slot_t *s;
    size_t got = 0;
    sl_status_t st;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    if (!out_read) return SL_ERR_INVALID_ARG;
    *out_read = 0;
    if (!buf) { f->rejects++; return SL_ERR_INVALID_ARG; }
    s = slot_of(f, fd);
    if (!s) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (s->wronly) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (len == 0) return SL_OK;                 /* nothing asked, nothing read */
    if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;   /* bounded per call; short reads are legal */
    st = f->svc.read(f->svc.ctx, s->sfd, buf, len, &got);
    f->reads++;
    if (st == SL_OK && got > len) { f->io_errors++; return SL_ERR_IO; }
    if (st == SL_OK) {
        *out_read = got;
        f->bytes_read += got;
        if (got > f->max_chunk) f->max_chunk = got;
    } else {
        f->io_errors++;
    }
    return service_status(st);
}

sl_status_t sl_fio_file_write(sl_fio_t *f, sl_file_t fd, const void *buf, size_t len, size_t *out_written) {
    sl_fio_slot_t *s;
    size_t put = 0;
    sl_status_t st;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    if (!out_written) return SL_ERR_INVALID_ARG;
    *out_written = 0;
    if (!buf) { f->rejects++; return SL_ERR_INVALID_ARG; }
    s = slot_of(f, fd);
    if (!s) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (!s->wronly) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (len == 0) return SL_OK;
    if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;
    st = f->svc.write(f->svc.ctx, s->sfd, buf, len, &put);
    f->writes++;
    if (put > len) { f->io_errors++; return SL_ERR_IO; }
    /* A short write is legal, and a write that failed part-way still reports the bytes that
     * landed (FIO_WriteFile returns a count); the status says why it stopped. */
    *out_written = put;
    f->bytes_written += put;
    if (put > f->max_chunk) f->max_chunk = put;
    if (st != SL_OK && st != SL_ERR_NO_SPACE) f->io_errors++;
    return service_status(st);
}

/* ---- positional read: seek, read, seek back (Canon has lseek + read, no pread) ---- */

sl_status_t sl_fio_file_read_at(sl_fio_t *f, sl_file_t fd, uint64_t offset, void *buf, size_t len,
                                size_t *out_read) {
    sl_fio_slot_t *s;
    size_t got = 0;
    uint32_t pos = 0, dummy = 0;
    sl_status_t st, rstr;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    if (!out_read) return SL_ERR_INVALID_ARG;
    *out_read = 0;
    if (!buf) { f->rejects++; return SL_ERR_INVALID_ARG; }
    s = slot_of(f, fd);
    if (!s) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (s->wronly) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (offset > SL_FIO_MAX_OFFSET) { f->rejects++; return SL_ERR_INVALID_ARG; }
    if (len == 0) return SL_OK;
    if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;

    st = f->svc.seek(f->svc.ctx, s->sfd, 0, SL_FIO_SEEK_CUR, &pos);
    f->seeks++;
    if (st != SL_OK) { f->io_errors++; return service_status(st); }
    st = f->svc.seek(f->svc.ctx, s->sfd, (int32_t)offset, SL_FIO_SEEK_SET, &dummy);
    f->seeks++;
    if (st != SL_OK) {
        /* A failed seek may still have moved the position: put it back before reporting. */
        sl_status_t back = f->svc.seek(f->svc.ctx, s->sfd, (int32_t)pos, SL_FIO_SEEK_SET, &dummy);
        f->seeks++;
        f->io_errors++;
        return back == SL_OK ? service_status(st) : SL_ERR_IO;
    }
    st = f->svc.read(f->svc.ctx, s->sfd, buf, len, &got);
    f->reads++;
    if (st == SL_OK && got > len) { f->io_errors++; st = SL_ERR_IO; }
    else if (st == SL_OK) {
        *out_read = got;
        f->bytes_read += got;
        if (got > f->max_chunk) f->max_chunk = got;
    } else {
        f->io_errors++;
    }
    /* The sequential position belongs to the caller: put it back even after a read error. */
    rstr = f->svc.seek(f->svc.ctx, s->sfd, (int32_t)pos, SL_FIO_SEEK_SET, &dummy);
    f->seeks++;
    if (rstr != SL_OK) {
        f->io_errors++;
        return SL_ERR_IO;                       /* the handle's position is no longer known */
    }
    return service_status(st);
}

/* ---- metadata ---- */

sl_status_t sl_fio_file_sync(sl_fio_t *f, sl_file_t fd) {
    (void)fd;
    if (!f) return SL_ERR_INVALID_ARG;
    f->unsupported++;                            /* the evidenced interface has no sync call */
    return SL_ERR_UNSUPPORTED;
}

sl_status_t sl_fio_file_exists(sl_fio_t *f, const char *name) {
    char path[SL_FIO_PATH_MAX];
    uint32_t size = 0;
    sl_status_t st;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    if (!build_path(f, name, path)) { f->rejects++; return SL_ERR_INVALID_ARG; }
    st = f->svc.size(f->svc.ctx, path, &size);
    f->sizes++;
    if (st != SL_OK) return service_status(st);
    return SL_OK;
}

sl_status_t sl_fio_file_remove(sl_fio_t *f, const char *name) {
    char path[SL_FIO_PATH_MAX];
    sl_status_t st;
    if (!f || !f->running) return SL_ERR_UNSUPPORTED;
    if (!build_path(f, name, path)) { f->rejects++; return SL_ERR_INVALID_ARG; }
    st = f->svc.remove(f->svc.ctx, path);
    f->removes++;
    return service_status(st);
}
