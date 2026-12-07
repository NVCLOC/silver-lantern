/* sl_store_sim.c — see sl_store_sim.h. GPLv2. Part of Silver Lantern. */
#include "sl_store_sim.h"

#include <string.h>

static int ends_with(const char *name, const char *suffix) {
    size_t n, m;
    if (!suffix || !*suffix) return 1;
    n = strlen(name);
    m = strlen(suffix);
    return n >= m && strcmp(name + n - m, suffix) == 0;
}

static sl_sim_file *find_file(sl_sim_store *s, const char *name, int create) {
    int i;
    for (i = 0; i < s->nfiles; i++)
        if (strcmp(s->files[i].name, name) == 0) return &s->files[i];
    if (!create || s->nfiles >= SL_SIM_MAX_FILES) return NULL;
    strncpy(s->files[s->nfiles].name, name, SL_SCRATCH_NAME_MAX - 1);
    s->files[s->nfiles].name[SL_SCRATCH_NAME_MAX - 1] = 0;
    s->files[s->nfiles].size = 0;
    return &s->files[s->nfiles++];
}

static void note_bytes(sl_sim_store *s, size_t len, int writing) {
    if (s->bytes_per_sec > 0.0)
        s->io_seconds += (double)len / s->bytes_per_sec;
    if (writing) {
        s->writes++;
        s->bytes_written += len;
    } else {
        s->reads++;
        s->bytes_read += len;
    }
}

static int sim_read(void *ctx, const char *name, uint64_t off,
                    void *buf, size_t len) {
    sl_sim_store *s = (sl_sim_store *)ctx;
    sl_sim_file *f = find_file(s, name, 0);
    int st;
    if (!f) return SL_SCR_ENOENT;
    if (s->pending_read_status && ends_with(name, s->pending_read_suffix)) {
        st = s->pending_read_status;
        s->pending_read_status = 0;
        s->pending_read_suffix[0] = 0;
        return st;
    }
    st = s->base->read(s->base->ctx, name, off, buf, len);
    if (st) return st;
    note_bytes(s, len, 0);
    return SL_SCR_OK;
}

static int sim_write(void *ctx, const char *name, uint64_t off,
                     const void *buf, size_t len) {
    sl_sim_store *s = (sl_sim_store *)ctx;
    sl_sim_file *f = find_file(s, name, 1);
    uint64_t end, old, delta;
    int st;
    if (!f) return SL_SCR_EINVAL;
    end = off + len;
    if (end < off) return SL_SCR_EINVAL;
    old = f->size;
    delta = end > old ? end - old : 0;
    if (s->capacity && s->used + delta > s->capacity) return SL_SCR_ENOSPC;

    if (s->pending_write_status && ends_with(name, s->pending_write_suffix)) {
        int status = s->pending_write_status;
        int partial = s->pending_write_partial;
        s->pending_write_status = 0;
        s->pending_write_partial = -1;
        s->pending_write_suffix[0] = 0;
        if (partial >= 0 && (size_t)partial < len) {
            /* The prefix reaches the device before it fails. */
            if (partial > 0) {
                st = s->base->write(s->base->ctx, name, off, buf,
                                    (size_t)partial);
                if (st) return st;
                end = off + (uint64_t)partial;
                if (end > f->size) {
                    s->used += end - f->size;
                    f->size = end;
                }
                note_bytes(s, (size_t)partial, 1);
            }
            return status;
        }
        return status;
    }

    st = s->base->write(s->base->ctx, name, off, buf, len);
    if (st) return st;
    if (end > f->size) {
        s->used += end - f->size;
        f->size = end;
    }
    note_bytes(s, len, 1);
    return SL_SCR_OK;
}

static int sim_truncate(void *ctx, const char *name, uint64_t size) {
    sl_sim_store *s = (sl_sim_store *)ctx;
    sl_sim_file *f = find_file(s, name, 1);
    int st;
    if (!f) return SL_SCR_EINVAL;
    if (size > f->size && s->capacity &&
        s->used + (size - f->size) > s->capacity)
        return SL_SCR_ENOSPC;
    st = s->base->truncate(s->base->ctx, name, size);
    if (st) return st;
    if (size >= f->size) s->used += size - f->size;
    else s->used -= f->size - size;
    f->size = size;
    return SL_SCR_OK;
}

static int sim_remove(void *ctx, const char *name) {
    sl_sim_store *s = (sl_sim_store *)ctx;
    int i, st = s->base->remove_file(s->base->ctx, name);
    if (st) return st;
    for (i = 0; i < s->nfiles; i++) {
        if (strcmp(s->files[i].name, name) == 0) {
            if (s->used >= s->files[i].size) s->used -= s->files[i].size;
            s->files[i] = s->files[--s->nfiles];
            break;
        }
    }
    return SL_SCR_OK;
}

static int sim_size(void *ctx, const char *name, uint64_t *size) {
    sl_sim_store *s = (sl_sim_store *)ctx;
    sl_sim_file *f = find_file(s, name, 0);
    if (!f) return SL_SCR_ENOENT;
    *size = f->size;
    return SL_SCR_OK;
}

static int sim_list(void *ctx, int index, char *name, size_t cap) {
    sl_sim_store *s = (sl_sim_store *)ctx;
    if (!s->base->list) return SL_SCR_EINVAL;
    return s->base->list(s->base->ctx, index, name, cap);
}

void sl_sim_init(sl_sim_store *s, sl_store *base, uint64_t capacity,
                 double bytes_per_sec) {
    memset(s, 0, sizeof(*s));
    s->base = base;
    s->capacity = capacity;
    s->bytes_per_sec = bytes_per_sec;
    s->pending_write_partial = -1;
}

sl_store sl_sim_ops(sl_sim_store *s) {
    sl_store st;
    memset(&st, 0, sizeof(st));
    st.ctx = s;
    st.read = sim_read;
    st.write = sim_write;
    st.truncate = sim_truncate;
    st.remove_file = sim_remove;
    st.file_size = sim_size;
    st.list = sim_list;
    st.capacity_bytes = s->capacity;
    return st;
}

void sl_sim_set_capacity(sl_sim_store *s, uint64_t capacity) {
    s->capacity = capacity;
}

void sl_sim_reset_stats(sl_sim_store *s) {
    s->io_seconds = 0.0;
    s->reads = s->writes = 0;
    s->bytes_read = s->bytes_written = 0;
}

void sl_sim_fail_next_write(sl_sim_store *s, const char *suffix, int status,
                            int partial) {
    s->pending_write_status = status;
    s->pending_write_partial = partial;
    s->pending_write_suffix[0] = 0;
    if (suffix) {
        strncpy(s->pending_write_suffix, suffix,
                sizeof(s->pending_write_suffix) - 1);
        s->pending_write_suffix[sizeof(s->pending_write_suffix) - 1] = 0;
    }
}

void sl_sim_fail_next_read(sl_sim_store *s, const char *suffix, int status) {
    s->pending_read_status = status;
    s->pending_read_suffix[0] = 0;
    if (suffix) {
        strncpy(s->pending_read_suffix, suffix,
                sizeof(s->pending_read_suffix) - 1);
        s->pending_read_suffix[sizeof(s->pending_read_suffix) - 1] = 0;
    }
}
