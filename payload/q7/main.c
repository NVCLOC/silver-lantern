/* Q7 staged module entry point (A:/SL/ENGINE.BIN).
 * Runs inside Canon's app heap while the resident AUTOEXEC.BIN holds the CF session
 * (CfProtectOn + SRec_Cf parked). Discovers the newest CR2 original(s) in A:/DCIM,
 * allocates a bounded workspace leaving >= Q7_CANON_RESERVE free for Canon, streams
 * CR2 -> JPEG via a 32-byte-isolated uncached bounce buffer into an exclusive new
 * A:/SL/Snnnn_kk.JPG file, and never modifies or deletes any original CR2.
 * Before every card I/O and every developed row it calls ctx->check(); if the session
 * is lost it makes zero further card calls. GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "develop.h"
#include "sl_30d_memmap.h"
#include <string.h>

#define WORD(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define Q7_BOUNCE_BYTES 4096u
#define Q7_PATH_MAX 192u

/* Canon EOS 30D 1.0.6 ROM entry words verified before any camera call (RESEARCH §4ac). */
static const uint32_t MODULE_ROM_WORDS[][2] = {
    {0xFFAAEBA4u, 0xE3A02F69u}, /* FIO_OpenFile: mov r2, #0x1a4 */
    {0xFFAAEBB4u, 0xE3A01F69u}, /* FIO_CreateFile: mov r1, #0x1a4 */
    {0xFFAAEBC4u, 0xE52DE004u}, /* FIO_RemoveFile */
    {0xFFAAEBC8u, 0xEB0260CEu}, /*   bl remove */
    {0xFFAAEBDCu, 0xE52DE004u}, /* FIO_ReadFile */
    {0xFFAAEBE4u, 0xEA02603Au}, /*   b read */
    {0xFFAAEBE8u, 0xE52DE004u}, /* FIO_SeekFile */
    {0xFFAAEBF0u, 0xEA025FE6u}, /*   b lseek */
    {0xFFAAEBF4u, 0xE52DE004u}, /* FIO_WriteFile */
    {0xFFAAEBFCu, 0xEA026016u}, /*   b write */
    {0xFFAAEC00u, 0xE52DE004u}, /* FIO_CloseFile */
    {0xFFAAEC04u, 0xEB02606Fu}, /*   bl close */
    {0xFFAAEC18u, 0xE92D4010u}, /* FIO_GetFileSize */
    {0xFFB4A324u, 0xE92D4070u}, /* opendir */
    {0xFFB4A2F8u, 0xE92D4010u}, /* readdir */
    {0xFFB4A2C0u, 0xE92D4030u}, /* closedir */
    {SL_MM_FN_ALLOC, 0xE52DE004u},
    {SL_MM_FN_FREE,  0xE52DE004u},
    {0xFFB2FEF4u, 0xE51F10C4u}, /* DC_CLEAN_INV_ALL */
    {0xFFB2FF18u, 0xEE070F5Eu}  /*   mcr p15, 0, r0, c7, c14, 2 */
};

static const q7_services CANON_SERVICES = {
    .root         = "A:",
    .open         = (int (*)(const char *, int, int))0xFFAAEBA4u,
    .read         = (int (*)(int, void *, int))0xFFAAEBDCu,
    .seek         = (int (*)(int, int, int))0xFFAAEBE8u,
    .close        = (int (*)(int))0xFFAAEC00u,
    .size         = (int (*)(const char *, uint32_t *))0xFFAAEC18u,
    .create       = (int (*)(const char *, int))0xFFAAEBB4u,
    .write        = (int (*)(int, const void *, int))0xFFAAEBF4u,
    .remove       = (int (*)(const char *))0xFFAAEBC4u,
    .opendir      = (void *(*)(const char *))0xFFB4A324u,
    .readdir      = (const char *(*)(void *))0xFFB4A2F8u,
    .closedir     = (int (*)(void *))0xFFB4A2C0u,
    .alloc        = (void *(*)(unsigned))SL_MM_FN_ALLOC,
    .free         = (void (*)(void *))SL_MM_FN_FREE,
    .dcache_flush = (void (*)(void))0xFFB2FEF4u,
    .uncached     = 0x10000000u,
    .heap         = SL_MM_APP_HEAP_ID_ADDR,
    .reserve      = Q7_CANON_RESERVE,
    .max_arena    = 0
};

typedef struct {
    const q7_services *svc;
    q7_ctx *ctx;
    uint8_t *bounce;          /* uncached alias on camera; normal pointer on POSIX */
    int in_fd[4];
    uint64_t pos[4];
    int out_fd;
    unsigned frames;
    unsigned cur_row;
    int lost;
    int cancelled;
    int io_err;
    char folder[9];
    char cr2_name[4][13];
    uint16_t cr2_num[4];
    char path[Q7_PATH_MAX];
    char out_path[Q7_PATH_MAX];
} q7_io;

/* Confined to module BSS (zeroed by q7_relocate on every load) to keep sl_task stack tiny. */
static q7_io g_io;

static int rom_ok(void) {
    for (unsigned i = 0; i < sizeof MODULE_ROM_WORDS / sizeof MODULE_ROM_WORDS[0]; ++i)
        if (WORD(MODULE_ROM_WORDS[i][0]) != MODULE_ROM_WORDS[i][1]) return 0;
    return 1;
}

static int poll_session(q7_io *io, unsigned row) {
    if (io->lost) return Q7_LOST;
    int st = io->ctx->check(row);
    if (st == Q7_LOST) { io->lost = 1; return Q7_LOST; }
    if (st != Q7_GO)   { io->cancelled = 1; return Q7_CANCEL; }
    return Q7_GO;
}

static int session_alive(q7_io *io) {
    if (io->lost) return 0;
    if (io->ctx->check(io->cur_row) == Q7_LOST) { io->lost = 1; return 0; }
    return 1;
}

static int is_alnum_u(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || c == '_';
}

static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static int parse_digits(const char *s, unsigned n, unsigned *out) {
    unsigned v = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10u + (unsigned)(s[i] - '0');
    }
    *out = v;
    return 1;
}

static int join_path(char *dst, size_t cap, const char *a, const char *b,
                     const char *c, const char *d) {
    const char *parts[4] = {a, b, c, d};
    size_t pos = 0;
    for (unsigned i = 0; i < 4u && parts[i]; ++i) {
        size_t len = strlen(parts[i]);
        if (pos + (i ? 1u : 0u) + len + 1u > cap) return -1;
        if (i) dst[pos++] = '/';
        memcpy(dst + pos, parts[i], len);
        pos += len;
    }
    dst[pos] = '\0';
    return 0;
}

static int find_newest_folder(q7_io *io) {
    if (join_path(io->path, sizeof io->path, io->svc->root, "DCIM", NULL, NULL) != 0) return Q7_E_INPUT;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL;
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q7_E_INPUT;
    unsigned best_num = 0;
    io->folder[0] = '\0';
    for (unsigned guard = 0; guard < 1024u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL;
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        if (strlen(name) != 8u) continue;
        unsigned num = 0;
        if (!parse_digits(name, 3u, &num) || num < 100u || num > 999u) continue;
        int ok = 1;
        for (unsigned k = 3u; k < 8u; ++k) if (!is_alnum_u(name[k])) ok = 0;
        if (!ok) continue;
        if (num > best_num || (num == best_num && best_num && strcmp(name, io->folder) > 0)) {
            best_num = num;
            memcpy(io->folder, name, 9u);
        }
    }
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->closedir(dir);
    return best_num ? Q7_DONE : Q7_E_INPUT;
}

static int find_newest_cr2s(q7_io *io) {
    if (join_path(io->path, sizeof io->path, io->svc->root, "DCIM", io->folder, NULL) != 0)
        return Q7_E_INPUT;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL;
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q7_E_INPUT;
    unsigned found = 0;
    for (unsigned guard = 0; guard < 10000u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL;
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        if (strlen(name) != 12u) continue;
        if (name[8] != '.' || up(name[9]) != 'C' || up(name[10]) != 'R' || name[11] != '2')
            continue;
        int ok = 1;
        for (unsigned k = 0; k < 4u; ++k) if (!is_alnum_u(name[k])) ok = 0;
        unsigned num = 0;
        if (!ok || !parse_digits(name + 4, 4u, &num) || num == 0u) continue;
        /* Insert into descending top-N array (N = io->frames <= 4). */
        unsigned slot = found < io->frames ? found : io->frames;
        for (unsigned k = 0; k < found; ++k) {
            if (num > io->cr2_num[k] ||
                (num == io->cr2_num[k] && strcmp(name, io->cr2_name[k]) > 0)) {
                slot = k;
                break;
            }
        }
        if (slot < io->frames) {
            unsigned last = found < io->frames ? found : io->frames - 1u;
            for (unsigned k = last; k > slot; --k) {
                io->cr2_num[k] = io->cr2_num[k - 1u];
                memcpy(io->cr2_name[k], io->cr2_name[k - 1u], 13u);
            }
            io->cr2_num[slot] = (uint16_t)num;
            memcpy(io->cr2_name[slot], name, 13u);
            if (found < io->frames) found++;
        }
    }
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->closedir(dir);
    return found == io->frames ? Q7_DONE : Q7_E_INPUT;
}

static uint32_t pack_bcd(unsigned num, unsigned slot) {
    unsigned d3 = (num / 1000u) % 10u, d2 = (num / 100u) % 10u;
    unsigned d1 = (num / 10u) % 10u,   d0 = num % 10u;
    unsigned k1 = (slot / 10u) % 10u,  k0 = slot % 10u;
    return (d3 << 20) | (d2 << 16) | (d1 << 12) | (d0 << 8) | (k1 << 4) | k0;
}

static int pick_exclusive_output(q7_io *io, unsigned num, unsigned *slot_out) {
    char name[13];
    name[0] = 'S';
    name[1] = (char)('0' + (num / 1000u) % 10u);
    name[2] = (char)('0' + (num / 100u) % 10u);
    name[3] = (char)('0' + (num / 10u) % 10u);
    name[4] = (char)('0' + (num % 10u));
    name[5] = '_';
    name[8] = '.'; name[9] = 'J'; name[10] = 'P'; name[11] = 'G'; name[12] = '\0';

    for (unsigned s = 0; s < 100u; ++s) {
        name[6] = (char)('0' + s / 10u);
        name[7] = (char)('0' + s % 10u);
        if (join_path(io->out_path, sizeof io->out_path, io->svc->root, "SL", name, NULL) != 0)
            return Q7_E_NAME;
        int st = poll_session(io, 0);
        if (st != Q7_GO) return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL;
        uint32_t sz = 0;
        if (io->svc->size(io->out_path, &sz) == 0) continue;
        st = poll_session(io, 0);
        if (st != Q7_GO) return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL;
        int probe = io->svc->open(io->out_path, 0, 0);
        if (probe >= 0) {
            if (!session_alive(io)) return Q7_E_LOST;
            io->svc->close(probe);
            continue;
        }
        *slot_out = s;
        return Q7_DONE;
    }
    return Q7_E_NAME;
}

static sl_status_t io_read_at(void *ctx, sl_file_t file, uint64_t pos,
                              void *buf, size_t n, size_t *got) {
    q7_io *io = ctx;
    *got = 0;
    if (file < 0 || (unsigned)file >= io->frames || io->in_fd[file] < 0 || pos > INT32_MAX)
        return SL_ERR_IO;
    uint8_t *dst = buf;
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, io->cur_row);
        if (st != Q7_GO) return SL_ERR_BUSY;
        if (io->pos[file] != pos + done) {
            int target = (int)(pos + done);
            if (io->svc->seek(io->in_fd[file], target, 0) != target) return SL_ERR_IO;
            io->pos[file] = pos + done;
            st = poll_session(io, io->cur_row);
            if (st != Q7_GO) return SL_ERR_BUSY;
        }
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        int rd = io->svc->read(io->in_fd[file], io->bounce, (int)chunk);
        if (rd < 0 || (size_t)rd > chunk) return SL_ERR_IO;
        if (rd == 0) break;
        memcpy(dst + done, io->bounce, (size_t)rd);
        done += (size_t)rd;
        io->pos[file] += (size_t)rd;
    }
    *got = done;
    return SL_OK;
}

static int io_write_stage(void *ctx, const uint8_t *buf, size_t n) {
    q7_io *io = ctx;
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, io->cur_row);
        if (st != Q7_GO) return -1;
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        memcpy(io->bounce, buf + done, chunk);
        int wr = io->svc->write(io->out_fd, io->bounce, (int)chunk);
        if (wr != (int)chunk) { io->io_err = 1; return -1; }
        done += chunk;
    }
    return 0;
}

static int io_cancelled(void *ctx, unsigned row) {
    q7_io *io = ctx;
    io->cur_row = row;
    return poll_session(io, row) != Q7_GO;
}

static void *alloc_workspace(const q7_services *svc, size_t total, uint8_t **bounce_out,
                             void **arena_out, size_t arena_bytes) {
    uintptr_t heap = 0;
    if (svc->heap) {
        heap = WORD(svc->heap);
        if (heap < SL_MM_APP_HEAP_START || heap > SL_MM_APP_HEAP_END - 0x4Cu || (heap & 3u))
            return NULL;
        uint32_t free_bytes = WORD(heap + 0x20);
        if (free_bytes > SL_MM_APP_HEAP_END - SL_MM_APP_HEAP_START ||
            free_bytes < svc->reserve || free_bytes - svc->reserve < total + 32u)
            return NULL;
    }
    void *raw = svc->alloc((unsigned)total);
    if (!raw) return NULL;
    if (svc->heap) {
        uintptr_t p = (uintptr_t)raw;
        if (p < SL_MM_APP_HEAP_START || p > SL_MM_APP_HEAP_END - total || (p & 3u))
            return NULL; /* never free an out-of-partition address */
        if (WORD(heap + 0x20) < svc->reserve) {
            svc->free(raw);
            return NULL;
        }
    }
    /* Isolate the 4 KiB bounce buffer to its own 32-byte ARM946E-S cache lines. */
    uintptr_t aligned = ((uintptr_t)raw + 31u) & ~(uintptr_t)31u;
    if (svc->dcache_flush) svc->dcache_flush();
    *bounce_out = (uint8_t *)(aligned | svc->uncached);
    *arena_out = (void *)(aligned + Q7_BOUNCE_BYTES + 32u);
    (void)arena_bytes;
    return raw;
}

int __attribute__((section(".text.q7_entry"))) q7_entry(unsigned op, void *arg) {
    if (!arg) return Q7_E_ABI;
    if (op == Q7_OP_CMD) return q7_menu_cmd((q7_cmd_arg *)arg);
    if (op == Q7_OP_PREP) return (int)q7_prep_draw((q7_prep_arg *)arg);
    if (op == Q7_OP_PAINT) { q7_paint_row((const q7_paint_arg *)arg); return 0; }
    if (op == Q7_OP_DEVELOP) return q7_main((q7_ctx *)arg);
    return Q7_E_ABI;
}

int q7_main(q7_ctx *ctx) {
    if (!ctx || ctx->abi != Q7_ABI || !ctx->check) return Q7_E_ABI;
    ctx->output = 0;
    ctx->high_water = 0;
    const q7_services *svc = ctx->services;
    if (!svc) {
        if (!rom_ok()) return Q7_E_ROM;
        svc = &CANON_SERVICES;
    } else {
        if (!svc->root || !svc->open || !svc->read || !svc->seek || !svc->close ||
            !svc->size || !svc->create || !svc->write || !svc->remove ||
            !svc->opendir || !svc->readdir || !svc->closedir || !svc->alloc || !svc->free)
            return Q7_E_ABI;
    }
    if (!q7_options_valid(ctx->options)) return SL_ERR_UNSUPPORTED;

    memset(&g_io, 0, sizeof g_io);
    g_io.svc = svc;
    g_io.ctx = ctx;
    g_io.frames = q7_frames(ctx->options);
    g_io.out_fd = -1;
    for (unsigned i = 0; i < 4u; ++i) g_io.in_fd[i] = -1;

    int rc = find_newest_folder(&g_io);
    if (rc != Q7_DONE) return rc;
    rc = find_newest_cr2s(&g_io);
    if (rc != Q7_DONE) return rc;

    unsigned out_slot = 0;
    rc = pick_exclusive_output(&g_io, g_io.cr2_num[0], &out_slot);
    if (rc != Q7_DONE) return rc;

    size_t arena_bytes = svc->max_arena ? (size_t)svc->max_arena : q7_arena_need(ctx->options);
    if (!arena_bytes) return SL_ERR_UNSUPPORTED;
    size_t total_alloc = arena_bytes + Q7_BOUNCE_BYTES + 96u;
    void *arena_ptr = NULL;
    void *raw_ws = alloc_workspace(svc, total_alloc, &g_io.bounce, &arena_ptr, arena_bytes);
    if (!raw_ws) return Q7_E_ARENA;

    int out_created = 0;
    for (unsigned i = 0; i < g_io.frames; ++i) {
        if (join_path(g_io.path, sizeof g_io.path, svc->root, "DCIM",
                      g_io.folder, g_io.cr2_name[i]) != 0) {
            rc = Q7_E_INPUT;
            goto cleanup;
        }
        int st = poll_session(&g_io, 0);
        if (st != Q7_GO) { rc = st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL; goto cleanup; }
        g_io.in_fd[i] = svc->open(g_io.path, 0, 0);
        if (g_io.in_fd[i] < 0) { rc = Q7_E_INPUT; goto cleanup; }
        g_io.pos[i] = 0;
    }

    int st = poll_session(&g_io, 0);
    if (st != Q7_GO) { rc = st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL; goto cleanup; }
    g_io.out_fd = svc->create(g_io.out_path, 0x1A4);
    if (g_io.out_fd < 0) { rc = Q7_E_OUTPUT; goto cleanup; }
    out_created = 1;

    q7_request req;
    memset(&req, 0, sizeof req);
    memcpy(req.options, ctx->options, sizeof req.options);
    req.frames = (uint8_t)g_io.frames;
    req.ctx = &g_io;
    req.read_at = io_read_at;
    req.write_stage = io_write_stage;
    req.cancelled = io_cancelled;

    rc = q7_develop(&req, arena_ptr, arena_bytes);
    ctx->high_water = (uint32_t)req.high_water;
    if (g_io.lost) rc = Q7_E_LOST;
    else if (g_io.cancelled) rc = Q7_E_CANCEL;
    else if (g_io.io_err && rc != SL_OK) rc = Q7_E_OUTPUT;

cleanup:
    /* If the session was lost, make ZERO further card calls (no close, no remove). */
    if (!g_io.lost) {
        if (g_io.out_fd >= 0) {
            if (!session_alive(&g_io)) {
                rc = Q7_E_LOST;
            } else if (svc->close(g_io.out_fd) != 0 && rc == Q7_DONE) {
                rc = Q7_E_OUTPUT;
            }
            g_io.out_fd = -1;
        }
        for (unsigned i = 0; i < g_io.frames; ++i) {
            if (g_io.in_fd[i] >= 0) {
                if (!session_alive(&g_io)) { rc = Q7_E_LOST; break; }
                svc->close(g_io.in_fd[i]);
                g_io.in_fd[i] = -1;
            }
        }
        if (out_created && rc != Q7_DONE && !g_io.lost) {
            if (!session_alive(&g_io)) rc = Q7_E_LOST;
            else svc->remove(g_io.out_path);
        }
    }
    svc->free(raw_ws);
    if (rc == Q7_DONE) ctx->output = pack_bcd(g_io.cr2_num[0], out_slot);
    return rc;
}
