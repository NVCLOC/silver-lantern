/* The runtime's develop-job storage over the CF policy (sl_cf_bridge.h). GPLv2. */
#include "sl_cf_bridge.h"

#include <string.h>

/* Handles the bridge hands out for the policy's files. Base fds are small indices. */
enum { FD_ORIGINAL = 0x7FFFFF00, FD_OUTPUT = 0x7FFFFF01 };

static sl_cf_bridge_t *B(void *ctx) { return (sl_cf_bridge_t *)ctx; }
static int on_card(const char *path) { return path && strncmp(path, "A:/", 3) == 0; }

/* "A:/SL/XXXXXXXX.JPG" with uppercase hex: the policy's publication name. 0 = not one. */
static uint32_t output_id(const char *path) {
    uint32_t id = 0;
    if (!path || strlen(path) != 18 || strncmp(path, "A:/SL/", 6) || strcmp(path + 14, ".JPG"))
        return 0;
    for (int i = 6; i < 14; i++) {
        char c = path[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return 0;
        id = id << 4 | (uint32_t)v;
    }
    return id;
}

static void forget(sl_cf_bridge_t *b) {
    if (b->output) b->quarantined = 1;
    b->original = b->output = 0;
}

/* After a policy BUSY: a denied grant (reap is refused unless cancelled) stays BUSY and is
 * retried; a latched cancel is reaped here, which closes our handles, and reads as SL_ERR_IO. */
static sl_status_t outcome(sl_cf_bridge_t *b, sl_status_t st) {
    if (st != SL_ERR_BUSY) return st;
    st = sl_cf_policy_reap(b->policy);
    if (st == SL_ERR_INVALID_ARG) return SL_ERR_BUSY;
    if (st != SL_OK) return st;
    forget(b);
    return SL_ERR_IO;
}

/* ---- files ---- */

static sl_file_t br_open(void *ctx, const char *path, SlFileMode mode) {
    sl_cf_bridge_t *b = B(ctx);
    sl_status_t st;
    if (!on_card(path)) return b->base->file_open(b->base->ctx, path, mode);
    if (mode == SL_FILE_READ && !strncmp(path, "A:/DCIM/", 8)) {
        if (b->original) return SL_ERR_BUSY;
        st = outcome(b, sl_cf_original_open(b->policy, path));
        if (st != SL_OK) return st;
        b->original = 1;
        b->pos = 0;
        return FD_ORIGINAL;
    }
    if (mode == SL_FILE_CREATE_EXCL && output_id(path)) {
        /* Workspace proof: the bytes already lent to this job (0 is refused by the policy). */
        if (b->output || b->quarantined) return SL_ERR_BUSY;
        st = outcome(b, sl_cf_develop_begin(b->policy, output_id(path), b->max_output, b->lent));
        if (st != SL_OK) return st;
        b->id = output_id(path);
        b->output = 1;
        return FD_OUTPUT;
    }
    return SL_ERR_INVALID_ARG;       /* the policy has no generic card path */
}

static sl_status_t br_close(void *ctx, sl_file_t fd) {
    sl_cf_bridge_t *b = B(ctx);
    sl_status_t st;
    if (fd == FD_ORIGINAL) {
        if (!b->original) return SL_OK;          /* closed by the commit or a reap */
        st = sl_cf_original_close(b->policy);
        if (st == SL_ERR_BUSY || st == SL_ERR_UNSUPPORTED) {
            st = sl_cf_policy_reap(b->policy);   /* cancelled or stopped: reap releases it */
            if (st == SL_OK) forget(b);
            else if (st == SL_ERR_INVALID_ARG) st = SL_ERR_BUSY;
        }
        if (st == SL_OK) b->original = 0;
        return st;
    }
    if (fd == FD_OUTPUT) {
        if (!b->output) return SL_OK;            /* published, or already reaped */
        (void)sl_cf_policy_cancel(b->policy);    /* uncommitted: never publish it */
        st = sl_cf_policy_reap(b->policy);
        if (st == SL_OK) forget(b);
        return st;
    }
    return b->base->file_close(b->base->ctx, fd);
}

static sl_status_t br_read_at(void *ctx, sl_file_t fd, uint64_t off, void *buf, size_t len,
                              size_t *got) {
    sl_cf_bridge_t *b = B(ctx);
    if (fd != FD_ORIGINAL) return b->base->file_read_at(b->base->ctx, fd, off, buf, len, got);
    if (!got) return SL_ERR_INVALID_ARG;
    *got = 0;
    if (!b->original) return SL_ERR_INVALID_ARG;
    if (!len || off >= SL_FIO_MAX_OFFSET) return SL_OK;   /* the policy's reachable end */
    return outcome(b, sl_cf_original_read(b->policy, (uint32_t)off, buf, len, got));
}

static sl_status_t br_read(void *ctx, sl_file_t fd, void *buf, size_t len, size_t *got) {
    sl_cf_bridge_t *b = B(ctx);
    sl_status_t st;
    if (fd != FD_ORIGINAL) return b->base->file_read(b->base->ctx, fd, buf, len, got);
    st = br_read_at(ctx, fd, b->pos, buf, len, got);
    if (st == SL_OK) b->pos += (uint32_t)*got;
    return st;
}

static sl_status_t br_write(void *ctx, sl_file_t fd, const void *buf, size_t len, size_t *put) {
    sl_cf_bridge_t *b = B(ctx);
    if (fd != FD_OUTPUT) return b->base->file_write(b->base->ctx, fd, buf, len, put);
    if (!put) return SL_ERR_INVALID_ARG;
    *put = 0;
    if (!b->output) return SL_ERR_INVALID_ARG;
    return outcome(b, sl_cf_develop_write(b->policy, buf, len, put));
}

/* The runtime's commit. Any refusal other than a denied grant leaves the stage unpublished. */
static sl_status_t br_sync(void *ctx, sl_file_t fd) {
    sl_cf_bridge_t *b = B(ctx);
    sl_status_t st;
    if (fd == FD_ORIGINAL) return SL_OK;
    if (fd != FD_OUTPUT) return b->base->file_sync(b->base->ctx, fd);
    if (!b->output) return SL_OK;                /* already published */
    if (b->arenas) return SL_ERR_BUSY;           /* the job still holds the workspace */
    st = sl_cf_develop_finish(b->policy);
    if (st == SL_OK) {
        b->original = b->output = 0;
        return SL_OK;
    }
    st = outcome(b, st);
    if (st == SL_ERR_BUSY) return st;
    (void)sl_cf_policy_cancel(b->policy);        /* a failed or ambiguous finish: release all */
    if (sl_cf_policy_reap(b->policy) == SL_OK) forget(b);
    return st;
}

static sl_status_t br_exists(void *ctx, const char *path) {
    sl_cf_bridge_t *b = B(ctx);
    return on_card(path) ? SL_ERR_UNSUPPORTED : b->base->file_exists(b->base->ctx, path);
}

/* Only the runtime's own unpublished output: its stage is discarded. A published file and
 * the original are never removed. */
static sl_status_t br_remove(void *ctx, const char *path) {
    sl_cf_bridge_t *b = B(ctx);
    sl_status_t st;
    if (!on_card(path)) return b->base->file_remove(b->base->ctx, path);
    if (!b->quarantined || output_id(path) != b->id) return SL_ERR_INVALID_ARG;
    st = sl_cf_develop_discard(b->policy, b->id);
    if (st == SL_ERR_BUSY) return st;
    if (st != SL_OK && st != SL_ERR_NOT_FOUND)  /* stays quarantined on the card, unpublished */
        b->base->log(b->base->ctx, "cf bridge: stage left quarantined");
    b->quarantined = 0;
    b->id = 0;
    return SL_ERR_NOT_FOUND;                     /* the output name was never published */
}

/* ---- memory: lend job arenas from the policy workspace while an original is open ---- */

static sl_status_t br_arena_init(void *ctx, SlArena *a, size_t bytes, SlAllocClass cls) {
    sl_cf_bridge_t *b = B(ctx);
    size_t n = (bytes + 7u) & ~(size_t)7u;
    if (!b->original) return b->base->arena_init(b->base->ctx, a, bytes, cls);
    if (!a || !bytes || n < bytes) return SL_ERR_INVALID_ARG;
    memset(a, 0, sizeof(*a));
    if (b->lent > b->policy->workspace_bytes || n > b->policy->workspace_bytes - b->lent)
        return SL_ERR_NOMEM;
    a->base = (uint8_t *)b->policy->workspace + b->lent;
    a->size = bytes;
    a->cls = cls;
    b->lent += n;
    b->arenas++;
    return SL_OK;
}

static void br_arena_release(void *ctx, SlArena *a) {
    sl_cf_bridge_t *b = B(ctx);
    uintptr_t w = (uintptr_t)b->policy->workspace, p = a ? (uintptr_t)a->base : 0;
    if (b->arenas && p >= w && p < w + b->policy->workspace_bytes) {
        if (--b->arenas == 0) b->lent = 0;       /* reclaimed when every lent arena is back */
        memset(a, 0, sizeof(*a));
        return;
    }
    b->base->arena_release(b->base->ctx, a);
}

/* ---- capabilities and pass-through ---- */

static void br_caps(void *ctx, SlCapabilitySet *out) {
    sl_cf_bridge_t *b = B(ctx);
    b->base->get_capabilities(b->base->ctx, out);
    out->has_cf = 1;
    out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_READ_AT | SL_CAP_FILE_WRITE | SL_CAP_FILE_SYNC |
                  SL_CAP_FILE_CREATE_EXCL;
    out->storage_flags |= SL_STORAGE_FS_MOUNTED | SL_STORAGE_NAMESPACE_SAFE |
                          SL_STORAGE_EXCLUSIVE_CREATE;
    if (out->max_path_bytes < 30) out->max_path_bytes = 30;   /* a DCF original path + NUL */
}

static sl_contract_version_t br_version(void *ctx) {
    return B(ctx)->base->contract_version(B(ctx)->base->ctx);
}
static sl_status_t br_present(void *ctx, const SlFrame *f, int x, int y, int w, int h) {
    return B(ctx)->base->display_present_rect(B(ctx)->base->ctx, f, x, y, w, h);
}
static sl_status_t br_input(void *ctx, SlInputEvent *e, uint32_t *ms) {
    return B(ctx)->base->poll_input_event(B(ctx)->base->ctx, e, ms);
}
static void br_log(void *ctx, const char *msg) { B(ctx)->base->log(B(ctx)->base->ctx, msg); }

sl_status_t sl_cf_bridge_init(sl_cf_bridge_t *b, const sl_platform_t *base,
                              sl_cf_policy_t *policy, uint32_t max_output) {
    const sl_cf_policy_io_t *io = policy ? &policy->io : NULL;
    if (!b || !base || !policy || !max_output) return SL_ERR_INVALID_ARG;
    if (!policy->generation || !io->open_original || !io->read_at || !io->create_stage ||
        !io->write || !io->sync || !io->space || !io->publish || !io->discard_stage ||
        !policy->workspace_bytes)
        return SL_ERR_UNSUPPORTED;               /* no camera card service: no bridge */
    memset(b, 0, sizeof(*b));
    b->base = base;
    b->policy = policy;
    b->max_output = max_output;
    b->pf.ctx = b;
    b->pf.contract_version = br_version;
    b->pf.get_capabilities = br_caps;
    b->pf.arena_init = br_arena_init;
    b->pf.arena_release = br_arena_release;
    b->pf.display_present_rect = br_present;
    b->pf.poll_input_event = br_input;
    b->pf.file_open = br_open;
    b->pf.file_close = br_close;
    b->pf.file_read = br_read;
    b->pf.file_write = br_write;
    b->pf.file_read_at = br_read_at;
    b->pf.file_sync = br_sync;
    b->pf.file_exists = br_exists;
    b->pf.file_remove = br_remove;
    b->pf.log = br_log;
    return SL_OK;
}
