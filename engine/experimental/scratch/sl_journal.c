/* sl_journal.c — see sl_journal.h. GPLv2. Part of Silver Lantern. */
#include "sl_journal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SL_JOB_REC 32
#define SL_JOB_MAGIC 0x314A4C53u   /* "SLJ1" */
#define SL_JOB_HEADER_TILE 0xFFFFFFFFu

struct sl_job {
    sl_store *store;
    sl_scratch *cache;
    sl_job_ops ops;
    int instance;
    int job_id;
    uint64_t signature;
    int n_tiles;
    size_t tile_bytes;
    char out_name[SL_SCRATCH_NAME_MAX];
    char jnl_name[SL_SCRATCH_NAME_MAX];
    uint64_t journal_len;
    int done;
    uint8_t *verify;
};

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void rec_build(uint8_t *rec, uint32_t seq, uint32_t tile,
                      uint32_t crc, uint32_t len, uint64_t signature) {
    put32(rec + 0, SL_JOB_MAGIC);
    put32(rec + 4, seq);
    put32(rec + 8, tile);
    put32(rec + 12, crc);
    put32(rec + 16, len);
    put32(rec + 20, (uint32_t)(signature & 0xFFFFFFFFu));
    put32(rec + 24, (uint32_t)(signature >> 32));
    put32(rec + 28, sl_crc32(rec, SL_JOB_REC - 4));
}

typedef struct {
    uint32_t magic, seq, tile, crc, len, sig_lo, sig_hi, rec_crc;
} sl_rec;

static int rec_parse(const uint8_t *buf, sl_rec *r) {
    r->magic = get32(buf + 0);
    r->seq = get32(buf + 4);
    r->tile = get32(buf + 8);
    r->crc = get32(buf + 12);
    r->len = get32(buf + 16);
    r->sig_lo = get32(buf + 20);
    r->sig_hi = get32(buf + 24);
    r->rec_crc = get32(buf + 28);
    if (r->magic != SL_JOB_MAGIC) return SL_SCR_ECORRUPT;
    if (sl_crc32(buf, SL_JOB_REC - 4) != r->rec_crc) return SL_SCR_ECORRUPT;
    return SL_SCR_OK;
}

static uint64_t rec_signature(const sl_rec *r) {
    return (uint64_t)r->sig_lo | ((uint64_t)r->sig_hi << 32);
}

static int job_append(sl_job *j, uint32_t seq, uint32_t tile, uint32_t crc) {
    uint8_t rec[SL_JOB_REC];
    int st;
    rec_build(rec, seq, tile, crc, (uint32_t)j->tile_bytes, j->signature);
    st = j->store->write(j->store->ctx, j->jnl_name, j->journal_len,
                         rec, SL_JOB_REC);
    if (st) return st;
    j->journal_len += SL_JOB_REC;
    return SL_SCR_OK;
}

/* Write the finished cache tile to the output file, then journal it. Ordering
 * matters: a crash after the write but before the record only costs one tile's
 * recomputation; a record is never trusted without its verified output. */
static int job_commit(sl_job *j, int tile) {
    uint8_t *px = NULL;
    uint32_t crc;
    uint64_t off = (uint64_t)tile * (uint64_t)j->tile_bytes;
    int st = sl_scratch_tile(j->cache, tile, SL_TILE_READ, &px);
    if (st) return st;
    crc = sl_crc32(px, j->tile_bytes);
    st = j->store->write(j->store->ctx, j->out_name, off, px, j->tile_bytes);
    sl_scratch_release(j->cache, tile);
    if (st) return st;
    return job_append(j, (uint32_t)(j->done + 1), (uint32_t)tile, crc);
}

static int make_names(sl_job *j) {
    int n = snprintf(j->out_name, sizeof(j->out_name), "slj%08x_j%d.out",
                     j->instance, j->job_id);
    if (n <= 0 || (size_t)n >= sizeof(j->out_name)) return SL_SCR_EINVAL;
    n = snprintf(j->jnl_name, sizeof(j->jnl_name), "slj%08x_j%d.jnl",
                 j->instance, j->job_id);
    if (n <= 0 || (size_t)n >= sizeof(j->jnl_name)) return SL_SCR_EINVAL;
    return SL_SCR_OK;
}

static int recover(sl_job *j, int *resumed) {
    uint64_t size = 0, pos = 0, total = (uint64_t)j->n_tiles * j->tile_bytes;
    int st, header_seen = 0, expected = 0;

    st = j->store->file_size(j->store->ctx, j->out_name, &size);
    if (st == SL_SCR_ENOENT) {
        st = j->store->truncate(j->store->ctx, j->out_name, total);
        if (st) return st;
    } else if (st) {
        return st;
    } else if (size != total) {
        st = j->store->truncate(j->store->ctx, j->out_name, total);
        if (st) return st;
    }

    st = j->store->file_size(j->store->ctx, j->jnl_name, &size);
    if (st == SL_SCR_ENOENT) {
        st = j->store->truncate(j->store->ctx, j->jnl_name, 0);
        if (st) return st;
        size = 0;
    } else if (st) {
        return st;
    }

    while (pos + SL_JOB_REC <= size) {
        uint8_t buf[SL_JOB_REC];
        sl_rec r;
        st = j->store->read(j->store->ctx, j->jnl_name, pos, buf, SL_JOB_REC);
        if (st) return st;
        if (rec_parse(buf, &r) != SL_SCR_OK) break;
        if (rec_signature(&r) != j->signature) {
            /* A valid record from another job: never overwrite its state. */
            return SL_SCR_ECORRUPT;
        }
        if (r.len != (uint32_t)j->tile_bytes) break;
        if (r.seq == 0) {
            if (header_seen || r.tile != SL_JOB_HEADER_TILE) break;
            header_seen = 1;
        } else {
            uint64_t off;
            uint32_t crc;
            if (!header_seen) break;
            if (r.tile != (uint32_t)expected) break;
            if (r.seq != (uint32_t)(expected + 1)) break;
            off = (uint64_t)expected * (uint64_t)j->tile_bytes;
            st = j->store->read(j->store->ctx, j->out_name, off,
                                j->verify, j->tile_bytes);
            if (st) break;
            crc = sl_crc32(j->verify, j->tile_bytes);
            if (crc != r.crc) break;
            expected++;
        }
        pos += SL_JOB_REC;
    }
    /* Drop a torn or unverifiable tail; the journal is append-only, so this is
     * the only repair needed. */
    st = j->store->truncate(j->store->ctx, j->jnl_name, pos);
    if (st) return st;
    j->journal_len = pos;
    j->done = expected;
    if (!header_seen) {
        st = job_append(j, 0, SL_JOB_HEADER_TILE, 0);
        if (st) return st;
    }
    *resumed = expected;
    return SL_SCR_OK;
}

int sl_job_open(sl_store *store, sl_scratch *cache, int job_id,
                uint64_t signature, const sl_job_ops *ops,
                sl_job **out, int *resumed) {
    sl_job *j;
    int st, done = 0;
    if (!out) return SL_SCR_EINVAL;
    *out = NULL;
    if (resumed) *resumed = 0;
    if (!store || !cache || !ops || !ops->render || job_id < 0) return SL_SCR_EINVAL;
    if (!store->read || !store->write || !store->truncate || !store->remove_file ||
        !store->file_size)
        return SL_SCR_EINVAL;

    j = (sl_job *)calloc(1, sizeof(*j));
    if (!j) return SL_SCR_EINVAL;
    j->store = store;
    j->cache = cache;
    j->ops = *ops;
    j->instance = sl_scratch_instance(cache);
    j->job_id = job_id;
    j->signature = signature;
    j->n_tiles = sl_scratch_tile_count(cache);
    j->tile_bytes = sl_scratch_tile_bytes(cache);
    if (j->n_tiles <= 0 || j->tile_bytes == 0) goto invalid;
    if (make_names(j) != SL_SCR_OK) goto invalid;
    j->verify = (uint8_t *)malloc(j->tile_bytes);
    if (!j->verify) goto invalid;

    st = recover(j, &done);
    if (st) {
        sl_job_close(j);
        return st;
    }
    if (resumed) *resumed = done;
    *out = j;
    return SL_SCR_OK;

invalid:
    sl_job_close(j);
    return SL_SCR_EINVAL;
}

int sl_job_run(sl_job *j, int *cancel) {
    int i, st;
    if (!j) return SL_SCR_EINVAL;
    for (i = j->done; i < j->n_tiles; i++) {
        if (cancel && *cancel) return SL_SCR_ECANCEL;
        st = j->ops.render(j->ops.ctx, j, j->cache, i, cancel);
        if (st) return st;
        st = job_commit(j, i);
        if (st) return st;
        j->done++;
        /* The durable copy is in the output file; release the working slot so
         * the bounded scratch does not accumulate finished tiles. */
        st = sl_scratch_drop(j->cache, i);
        if (st) return st;
    }
    return SL_SCR_OK;
}

int sl_job_read_output(sl_job *j, int tile, void *buf, size_t cap,
                       uint32_t *crc) {
    uint64_t off, size;
    int st;
    /* tiles render in order, so [0, done) are the finished ones */
    if (!j || !buf || tile < 0 || tile >= j->done ||
        cap < j->tile_bytes)
        return SL_SCR_EINVAL;
    st = j->store->file_size(j->store->ctx, j->out_name, &size);
    if (st) return st;
    off = (uint64_t)tile * (uint64_t)j->tile_bytes;
    if (size < off + j->tile_bytes) return SL_SCR_ECORRUPT;
    st = j->store->read(j->store->ctx, j->out_name, off, buf, j->tile_bytes);
    if (st) return st;
    if (crc) *crc = sl_crc32(buf, j->tile_bytes);
    return SL_SCR_OK;
}

int sl_job_done(const sl_job *j) { return j ? j->done : 0; }
int sl_job_total(const sl_job *j) { return j ? j->n_tiles : 0; }
size_t sl_job_tile_bytes(const sl_job *j) { return j ? j->tile_bytes : 0; }

void sl_job_close(sl_job *j) {
    if (!j) return;
    free(j->verify);
    free(j);
}

int sl_job_discard(sl_job *j) {
    int st = SL_SCR_OK, r;
    if (!j) return SL_SCR_EINVAL;
    r = j->store->remove_file(j->store->ctx, j->out_name);
    if (r && r != SL_SCR_ENOENT) st = r;
    r = j->store->remove_file(j->store->ctx, j->jnl_name);
    if (r && r != SL_SCR_ENOENT) st = r;
    j->done = 0;
    j->journal_len = 0;
    sl_job_close(j);
    return st;
}
