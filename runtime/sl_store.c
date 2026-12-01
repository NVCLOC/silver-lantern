/* sl_store.c -- storage arbitration over the CF file adapter. See sl_store.h.
 * Portable C: no libc file I/O and no allocator. GPLv2. Part of Silver Lantern.
 */
#include "sl_store.h"

#include <string.h>

/* Drop the whole queue: only the ring bookkeeping and the byte count matter. */
static void queue_clear(sl_store_t *s) {
    s->head = 0;
    s->count = 0;
    s->pending_bytes = 0;
}

/* Copy a write into the tail of the ring. Whole or nothing: the caller is told it was accepted
 * only when every byte fits, so no partial write can hide in the queue. */
static int queue_write(sl_store_t *s, sl_file_t fd, const void *buf, size_t len) {
    size_t left = len, off = 0;
    unsigned incoming = (unsigned)((len + SL_STORE_CHUNK_BYTES - 1u) / SL_STORE_CHUNK_BYTES);
    if (len == 0 || len > SL_STORE_PENDING_BYTES - s->pending_bytes) return 0;
    if (incoming > SL_STORE_CHUNKS - s->count) return 0;
    while (left > 0) {
        size_t n = left > SL_STORE_CHUNK_BYTES ? SL_STORE_CHUNK_BYTES : left;
        sl_store_chunk_t *c = &s->chunks[(s->head + s->count) % SL_STORE_CHUNKS];
        c->fd = fd;
        c->len = n;
        memcpy(c->data, (const uint8_t *)buf + off, n);
        s->count++;
        s->pending_bytes += n;
        left -= n;
        off += n;
    }
    return 1;
}

static int handle_write_ok(const sl_store_t *s, sl_file_t fd) {
    return fd >= 0 && fd < SL_FIO_MAX_FILES && s->live[fd] && s->wronly[fd];
}

static int handle_live(const sl_store_t *s, sl_file_t fd) {
    return fd >= 0 && fd < SL_FIO_MAX_FILES && s->live[fd];
}

/* Bracket one service call. The capture check happens inside the bracket, so a signal that
 * arrives between the check and the call is still observed (SL-027). This is as close to an
 * interlock as SL can get without one: the remaining window is the two increments. */
static sl_status_t card_begin(sl_store_t *s, sl_file_t fd) {
    s->in_call++;
    s->in_call_fd = fd;
    s->call_raced = 0;
    if (s->capture) {
        s->in_call--;
        s->in_call_fd = -1;
        s->refused++;
        return SL_ERR_BUSY;
    }
    return SL_OK;
}

static void card_end(sl_store_t *s) {
    s->in_call--;
    s->in_call_fd = -1;
}

sl_status_t sl_store_init(sl_store_t *s, sl_fio_t *fio) {
    if (!s || !fio) return SL_ERR_INVALID_ARG;
    if (s->running) return SL_ERR_BUSY;
    if (!fio->running) return SL_ERR_INVALID_ARG;   /* nothing to arbitrate for */
    memset(s, 0, sizeof(*s));
    s->fio = fio;
    s->in_call_fd = -1;
    s->running = 1;
    return SL_OK;
}

sl_status_t sl_store_drain(sl_store_t *s) {
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    if (s->capture) return SL_ERR_BUSY;             /* Canon owns the card: touch nothing */
    while (s->count > 0) {
        sl_store_chunk_t *c = &s->chunks[s->head];
        size_t put = 0;
        sl_status_t st;
        if ((st = card_begin(s, c->fd)) != SL_OK) return st;   /* a shot started between calls */
        st = sl_fio_file_write(s->fio, c->fd, c->data, c->len, &put);
        if (s->call_raced && c->fd >= 0 && c->fd < SL_FIO_MAX_FILES && s->wronly[c->fd])
            s->suspect[c->fd] = 1;                  /* bytes may have interleaved with Canon */
        card_end(s);
        s->drains++;
        if (put > c->len) {                         /* a service that over-reports: no progress */
            s->drain_errors++;
            return SL_ERR_IO;
        }
        if (put > 0) {                              /* a short write leaves the rest queued */
            memmove(c->data, c->data + put, c->len - put);
            c->len -= put;
            s->pending_bytes -= put;
        }
        if (c->len == 0) {
            s->count--;
            s->head = (s->head + 1u) % SL_STORE_CHUNKS;
        }
        if (st != SL_OK) {
            s->drain_errors++;
            return st;                              /* the bytes that landed are accounted */
        }
        if (put == 0) {                             /* success with no progress: do not spin */
            s->drain_errors++;
            return SL_ERR_IO;
        }
    }
    return SL_OK;
}

/* Every entry point except the capture signal drains first, so a handle's position can never
 * jump over bytes the card has not seen yet. */
static sl_status_t ready(sl_store_t *s) {
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    if (s->pending_bytes > 0) return sl_store_drain(s);
    return SL_OK;
}

int sl_store_set_capture(sl_store_t *s, int active) {
    int raced = 0;
    if (!s || !s->running) return 0;
    if (active && s->in_call) {
        /* Delivered inside a card call: the call cannot be recalled, so record that
         * exclusion was lost for the handle it belongs to. */
        raced = 1;
        s->call_raced = 1;
        s->exclusion_lost++;
        if (s->in_call_fd >= 0 && s->in_call_fd < SL_FIO_MAX_FILES && s->wronly[s->in_call_fd])
            s->suspect[s->in_call_fd] = 1;
    }
    s->capture = active ? 1 : 0;
    return raced;
}

size_t sl_store_abandon(sl_store_t *s) {
    size_t dropped;
    if (!s) return 0;
    dropped = s->pending_bytes;
    queue_clear(s);
    s->abandoned += (unsigned long)dropped;
    return dropped;
}

int sl_store_capture_active(const sl_store_t *s) { return s ? s->capture : 0; }
size_t sl_store_pending_bytes(const sl_store_t *s) { return s ? s->pending_bytes : 0; }
int sl_store_files_live(const sl_store_t *s) { return s ? s->files_live : 0; }

sl_status_t sl_store_shutdown(sl_store_t *s) {
    sl_status_t st;
    if (!s) return SL_ERR_INVALID_ARG;
    if (!s->running) return SL_OK;
    if (s->capture) return SL_ERR_BUSY;             /* do not touch the card Canon is writing */
    if (s->pending_bytes > 0) {
        st = sl_store_drain(s);
        if (s->pending_bytes > 0) return st != SL_OK ? st : SL_ERR_BUSY;
    }
    if (s->files_live > 0) return SL_ERR_BUSY;      /* ownership: the caller still holds a file */
    st = sl_fio_shutdown(s->fio);
    if (st != SL_OK) return st;
    s->fio = NULL;
    s->running = 0;
    queue_clear(s);
    memset(s->live, 0, sizeof(s->live));
    memset(s->wronly, 0, sizeof(s->wronly));
    memset(s->suspect, 0, sizeof(s->suspect));
    s->files_live = 0;
    return SL_OK;
}

/* ---- the contract's file calls ---- */

sl_file_t sl_store_file_open(sl_store_t *s, const char *name, SlFileMode mode) {
    sl_file_t fd;
    sl_status_t st;
    int raced;
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    st = ready(s);
    if (st != SL_OK) return st;
    if ((st = card_begin(s, -1)) != SL_OK) return st;   /* a handle needs the card now */
    fd = sl_fio_file_open(s->fio, name, mode);
    raced = s->call_raced;
    card_end(s);
    if (fd < 0) return fd;                          /* the adapter's status, unchanged */
    if (fd >= SL_FIO_MAX_FILES) return SL_ERR_IO;   /* the adapter never does this */
    s->live[fd] = 1;
    s->wronly[fd] = (uint8_t)(mode != SL_FILE_READ);
    if (raced && s->wronly[fd]) s->suspect[fd] = 1; /* a shot started while it was created */
    s->files_live++;
    return fd;
}

sl_status_t sl_store_file_close(sl_store_t *s, sl_file_t fd) {
    sl_status_t st;
    int suspect;
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    if (s->capture) {
        s->refused++;
        return SL_ERR_BUSY;                         /* queued bytes must land before the release */
    }
    st = ready(s);
    if (st != SL_OK) return st;
    if (!handle_live(s, fd)) return SL_ERR_INVALID_ARG;   /* unknown, or already closed */
    if ((st = card_begin(s, fd)) != SL_OK) return st;
    st = sl_fio_file_close(s->fio, fd);
    card_end(s);
    /* Retained unless the adapter reports the handle spent (SL-031). */
    if (st != SL_OK && st != SL_ERR_NOT_FOUND && st != SL_ERR_INVALID_ARG) {
        s->close_retained++;
        return st;
    }
    suspect = s->suspect[fd];
    s->live[fd] = 0;
    s->wronly[fd] = 0;
    s->suspect[fd] = 0;
    s->files_live--;
    if (suspect) return SL_ERR_UNTRUSTED;   /* closed, but the bytes may have interleaved */
    return st;
}

sl_status_t sl_store_file_read(sl_store_t *s, sl_file_t fd, void *buf, size_t len, size_t *out_read) {
    sl_status_t st;
    if (!s || !s->running) {
        if (out_read) *out_read = 0;
        return SL_ERR_UNSUPPORTED;
    }
    if (!out_read) return SL_ERR_INVALID_ARG;
    *out_read = 0;
    st = ready(s);
    if (st != SL_OK) return st;
    if ((st = card_begin(s, fd)) != SL_OK) return st;    /* data cannot be invented from RAM */
    st = sl_fio_file_read(s->fio, fd, buf, len, out_read);
    card_end(s);
    return st;
}

sl_status_t sl_store_file_write(sl_store_t *s, sl_file_t fd, const void *buf, size_t len, size_t *out_written) {
    sl_status_t st;
    if (!s || !s->running) {
        if (out_written) *out_written = 0;
        return SL_ERR_UNSUPPORTED;
    }
    if (!out_written) return SL_ERR_INVALID_ARG;
    *out_written = 0;
    if (!buf) return SL_ERR_INVALID_ARG;
    if (s->capture) {
        if (!handle_write_ok(s, fd)) {
            s->refused++;
            return SL_ERR_INVALID_ARG;              /* same rule as the adapter, before the queue */
        }
        if (len == 0) return SL_OK;
        if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;    /* the adapter's per-call bound */
        if (!queue_write(s, fd, buf, len)) {
            s->refused++;                           /* no room: refuse whole, never half */
            return SL_ERR_BUSY;
        }
        s->deferred++;
        *out_written = len;
        return SL_OK;
    }
    st = ready(s);
    if (st != SL_OK) return st;                     /* an undrainable queue blocks new writes */
    if ((st = card_begin(s, fd)) != SL_OK) return st;
    st = sl_fio_file_write(s->fio, fd, buf, len, out_written);
    if (s->call_raced && handle_write_ok(s, fd)) s->suspect[fd] = 1;
    card_end(s);
    return st;
}

sl_status_t sl_store_file_read_at(sl_store_t *s, sl_file_t fd, uint64_t offset, void *buf, size_t len,
                                  size_t *out_read) {
    sl_status_t st;
    if (!s || !s->running) {
        if (out_read) *out_read = 0;
        return SL_ERR_UNSUPPORTED;
    }
    if (!out_read) return SL_ERR_INVALID_ARG;
    *out_read = 0;
    st = ready(s);
    if (st != SL_OK) return st;
    if ((st = card_begin(s, fd)) != SL_OK) return st;
    st = sl_fio_file_read_at(s->fio, fd, offset, buf, len, out_read);
    card_end(s);
    return st;
}

sl_status_t sl_store_file_sync(sl_store_t *s, sl_file_t fd) {
    sl_status_t st;
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    st = ready(s);
    if (st != SL_OK) return st;
    if ((st = card_begin(s, fd)) != SL_OK) return st;
    st = sl_fio_file_sync(s->fio, fd);              /* still unsupported: no sync wrapper */
    card_end(s);
    return st;
}

sl_status_t sl_store_file_exists(sl_store_t *s, const char *name) {
    sl_status_t st;
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    st = ready(s);
    if (st != SL_OK) return st;
    if ((st = card_begin(s, -1)) != SL_OK) return st;
    st = sl_fio_file_exists(s->fio, name);
    card_end(s);
    return st;
}

sl_status_t sl_store_file_remove(sl_store_t *s, const char *name) {
    sl_status_t st;
    if (!s || !s->running) return SL_ERR_UNSUPPORTED;
    st = ready(s);
    if (st != SL_OK) return st;
    if ((st = card_begin(s, -1)) != SL_OK) return st;    /* a remove is a card write */
    st = sl_fio_file_remove(s->fio, name);
    card_end(s);
    return st;
}
