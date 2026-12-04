/* Q7 staged module entry point (A:/SL/ENGINE.BIN).
 * Runs inside Canon's app heap while the resident AUTOEXEC.BIN holds the CF session
 * (CfProtectOn + SRec_Cf parked). Discovers the newest CR2 original(s) in A:/DCIM,
 * allocates a bounded workspace leaving >= Q7_CANON_RESERVE free for Canon, streams
 * CR2 -> JPEG via a 32-byte-isolated uncached bounce buffer into an exclusive new
 * A:/SL/Snnnn_kk.JPG file, and never modifies or deletes any original CR2.
 * Before every card I/O and every developed row it calls ctx->check(); if the session
 * is lost it makes zero further card calls.
 * Q7b adds: a diagnostic record of the first non-GO check (q7.h Q7D_*), saved to
 * A:/SL/Q7DIAGkk.TXT by the next job; a 288x170 luma preview of the developed rows
 * written beside the JPEG as Snnnn_kk.THM; and the VIEW action that shows it.
 * GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "develop.h"
#include "sl_30d_memmap.h"
#include <string.h>

#define WORD(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define BYTE(addr) (*(volatile uint8_t *)(uintptr_t)(addr))
#define Q7_BOUNCE_BYTES 4096u
#define Q7_PATH_MAX 192u
#define Q7_THM_HEADER 16u

/* Canon EOS 30D 1.0.6 ROM entry words verified before any camera call (RESEARCH §4ac, §4ad). */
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
    {0xFFB2FF18u, 0xEE070F5Eu}, /*   mcr p15, 0, r0, c7, c14, 2 */
    {0xFFB1EC24u, 0xE5963008u}, /* GetCurrentTime: ldr r3, [r6, #8] (ms clock [0xE01C]) */
    {0xFFB1EC38u, 0x0000E014u}, /*   literal: timer block 0xE014 */
    {0xFFB1F080u, 0xE584C008u}, /* tick callback: str ip, [r4, #8] (ms += 1e9/rate/1e6) */
    {0xFF825C98u, 0xE3A00261u}, /* GuiMainTask case 3: mov r0, #0x10000006 (RTC minute tick) */
    {0xFF82EF7Cu, 0xEBFFF01Au}, /* Menu 1 s clock timer 0xFF82EF54: bl 0xFF82AFEC */
    {0xFF850C54u, 0xE3540261u}  /* MnMainApp Menu handler: cmp r4, #0x10000006 */
};

enum {
    CANON_TIMER = 0xE014u,       /* [0xE014] == 0: timer running; [0xE01C]: milliseconds */
    CANON_MS = 0xE01Cu,
    CF_PROTECT_GEN = 0x1BECu,
    GUI_MODE = 0x1E90u,
    CTRL_COMMAND_HOLD = 0x597Cu,
    GUI_HALF_HEIGHT = 0x5C2Cu,
    GUI_WINDOW_HEAD = 0x5C48u,
    GUI_BLIT_SUSPENDED = 0x5C6Cu,
    GUI_SUSPENDED = 0x5C74u,
    LCD_ON = 0x8D68u,
    LCD_DISABLED = 0x8E78u,
    MAIN_STATE = 0x27160u,
    SHUTTER_STATE = 0x286C0u,
    CAPTURE_FLAG = 0x286E0u,
    SHOOT_SHUTDOWN = 0x2CA20u
};

static uint32_t canon_now_ms(void) {
    return WORD(CANON_TIMER) == 0 ? WORD(CANON_MS) : 0;
}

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
    .max_arena    = 0,
    .now_ms       = canon_now_ms
};

typedef struct {
    const q7_services *svc;
    q7_ctx *ctx;
    q7_ui_state *ui;          /* NULL: no diagnostic record, no DEV action */
    uint8_t *bounce;          /* uncached alias on camera; normal pointer on POSIX */
    int in_fd[4];
    uint64_t pos[4];
    int out_fd;
    unsigned frames;
    unsigned cur_row;
    unsigned max_row;
    int lost;
    int cancelled;
    int io_err;
    int event;                /* the diagnostic event is recorded */
    int prepass;              /* Q7D_T_PREPASS is recorded */
    uint32_t t0, cmd0, draw0;
    int th_ready;
    unsigned th_band, th_rows;
    uint32_t th_acc[Q7_THUMB_W];
    uint16_t th_bound[Q7_THUMB_W + 1u];
    char folder[9];
    char cr2_name[4][13];
    uint16_t cr2_num[4];
    char path[Q7_PATH_MAX];
    char out_path[Q7_PATH_MAX];
} q7_io;

/* Confined to module BSS (zeroed by q7_relocate on every load) to keep sl_task stack tiny. */
static q7_io g_io;
uint8_t q7_thumb[Q7_THUMB_H][Q7_THUMB_W];
volatile uint32_t q7_thumb_out;
volatile uint8_t q7_viewing;

static int rom_ok(void) {
    for (unsigned i = 0; i < sizeof MODULE_ROM_WORDS / sizeof MODULE_ROM_WORDS[0]; ++i)
        if (WORD(MODULE_ROM_WORDS[i][0]) != MODULE_ROM_WORDS[i][1]) return 0;
    return 1;
}

static uint32_t now_ms(const q7_io *io) {
    return io->svc->now_ms ? io->svc->now_ms() : 0u;
}

static const q7_resident_head *resident(const q7_ui_state *u) {
    return (const q7_resident_head *)((uintptr_t)u - Q7_UI_OFFSET);
}

/* Q7b: record the first non-GO check. Canon words are read only on the camera. */
static void diag_event(q7_io *io, int st) {
    q7_ui_state *u = io->ui;
    if (!u || io->event) return;
    io->event = 1;
    volatile uint32_t *d = u->sys;
    const q7_resident_head *h = resident(u);
    uint32_t req = u->dev_req;
    uint32_t head = st == Q7_LOST ? Q7D_LOST : ((uint32_t)st & 0xF0u) << 24;
    if (!h->window) head |= Q7D_NO_WINDOW;
    if (!(req & 1u)) head |= Q7D_EVEN_REQ;
    if (req == h->dismissed) head |= Q7D_DISMISSED;
    if (req == h->blocked_draw) head |= Q7D_BLOCKED;
    if (io->svc == &CANON_SERVICES) {
        if (WORD(LCD_ON) == 1u) head |= Q7D_LCD_ON;
        if (WORD(LCD_DISABLED)) head |= Q7D_LCD_DISABLED;
        if (WORD(GUI_SUSPENDED)) head |= Q7D_GUI_SUSPENDED;
        if (WORD(GUI_BLIT_SUSPENDED)) head |= Q7D_BLIT_SUSPENDED;
        if (BYTE(CTRL_COMMAND_HOLD)) head |= Q7D_CMD_HOLD;
        if ((WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN)) head |= Q7D_POWER_OFF;
        if (!q7_visible_inks()) head |= Q7D_NO_INK;
        uintptr_t flag = WORD(CAPTURE_FLAG);
        d[Q7D_GUI] = (uint32_t)BYTE(CF_PROTECT_GEN) << 24 | (WORD(GUI_HALF_HEIGHT) & 0xFFu) << 16 |
                     (WORD(SHUTTER_STATE) & 0xFFu) << 8 | (WORD(GUI_MODE) & 0xFFu);
        d[Q7D_CAPTURE] = (flag >= SL_MM_SYS_POOL_START && flag <= SL_MM_APP_HEAP_END - 0x14u &&
                          !(flag & 3u)) ? WORD(flag + 8u) : 0xFFFFFFFFu;
        d[Q7D_MAIN_STATE] = WORD(MAIN_STATE);
        d[Q7D_HEAD_WIN] = WORD(GUI_WINDOW_HEAD);
    }
    d[Q7D_HEAD] = head;
    d[Q7D_T_EVENT] = now_ms(io) - io->t0;
    d[Q7D_ROWS] = (io->cur_row & 0xFFFFu) << 16;
    d[Q7D_REQUEST] = u->request;
    d[Q7D_DEV_REQ] = req;
    d[Q7D_LAST_CMD] = u->last_cmd;
    d[Q7D_COUNTS] = (h->cmd_count - io->cmd0) << 16 | ((h->draw_count - io->draw0) & 0xFFFFu);
    d[Q7D_OWN_WIN] = h->window;
}

static void diag_begin(q7_io *io) {
    q7_ui_state *u = io->ui;
    io->t0 = now_ms(io);
    if (!u) return;
    for (unsigned i = 0; i < Q7D_WORDS; ++i) u->sys[i] = 0;
    io->cmd0 = resident(u)->cmd_count;
    io->draw0 = resident(u)->draw_count;
}

static void diag_end(q7_io *io, int rc) {
    q7_ui_state *u = io->ui;
    if (!u) return;
    volatile uint32_t *d = u->sys;
    d[Q7D_HEAD] = (d[Q7D_HEAD] & 0xFFFF0000u) | ((uint32_t)rc & 0xFFFFu);
    d[Q7D_ROWS] = (d[Q7D_ROWS] & 0xFFFF0000u) | (io->max_row & 0xFFFFu);
    d[Q7D_T_TOTAL] = now_ms(io) - io->t0;
    if (!io->event) {
        const q7_resident_head *h = resident(u);
        d[Q7D_COUNTS] = (h->cmd_count - io->cmd0) << 16 | ((h->draw_count - io->draw0) & 0xFFFFu);
    }
    u->diag_flags |= Q7D_UNSAVED;
}

static int poll_session(q7_io *io, unsigned row) {
    if (io->lost) return Q7_LOST;
    int st = io->ctx->check(row);
    if (st != Q7_GO) diag_event(io, st);
    if (st == Q7_LOST) { io->lost = 1; return Q7_LOST; }
    if (st != Q7_GO)   { io->cancelled = 1; return Q7_CANCEL; }
    return Q7_GO;
}

static int session_alive(q7_io *io) {
    if (io->lost) return 0;
    int st = io->ctx->check(io->cur_row);
    if (st == Q7_LOST) { diag_event(io, st); io->lost = 1; return 0; }
    return 1;
}

static int status_of(int st) { return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL; }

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
    if (st != Q7_GO) return status_of(st);
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q7_E_INPUT;
    unsigned best_num = 0;
    io->folder[0] = '\0';
    for (unsigned guard = 0; guard < 1024u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return status_of(st);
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
    if (st != Q7_GO) return status_of(st);
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q7_E_INPUT;
    unsigned found = 0;
    for (unsigned guard = 0; guard < 10000u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return status_of(st);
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

/* 8.3 name "Snnnn_kk.JPG" (or .THM) from a BCD output word. */
static void bcd_name(char name[13], uint32_t bcd, const char *ext) {
    name[0] = 'S';
    for (unsigned i = 0; i < 4u; ++i) name[1 + i] = (char)('0' + ((bcd >> (20u - 4u * i)) & 15u));
    name[5] = '_';
    name[6] = (char)('0' + ((bcd >> 4) & 15u));
    name[7] = (char)('0' + (bcd & 15u));
    name[8] = '.';
    memcpy(name + 9, ext, 4u);
}

/* 1: stat or open finds path; 0: neither does; < 0: -(session status). */
static int probe_exists(q7_io *io, const char *path) {
    int st = poll_session(io, 0);
    if (st != Q7_GO) return -status_of(st);
    uint32_t sz = 0;
    if (io->svc->size(path, &sz) == 0) return 1;
    st = poll_session(io, 0);
    if (st != Q7_GO) return -status_of(st);
    int probe = io->svc->open(path, 0, 0);
    if (probe < 0) return 0;
    if (!session_alive(io)) return -Q7_E_LOST;
    io->svc->close(probe);
    return 1;
}

/* Exclusive "XXXXXXkk.EXT" (kk at [6],[7]) in A:/SL into dst. With also != NULL the
 * companion "XXXXXXkk.<also>" must be absent too, so a JPEG's preview never overwrites. */
static int pick_exclusive(q7_io *io, char name[13], char *dst, const char *also, unsigned *slot_out) {
    char alt[13];
    for (unsigned s = 0; s < 100u; ++s) {
        name[6] = (char)('0' + s / 10u);
        name[7] = (char)('0' + s % 10u);
        if (join_path(dst, Q7_PATH_MAX, io->svc->root, "SL", name, NULL) != 0)
            return Q7_E_NAME;
        int e = probe_exists(io, dst);
        if (e < 0) return -e;
        if (e) continue;
        if (also) {
            memcpy(alt, name, 9u);
            memcpy(alt + 9, also, 4u);
            if (join_path(io->path, sizeof io->path, io->svc->root, "SL", alt, NULL) != 0)
                return Q7_E_NAME;
            e = probe_exists(io, io->path);
            if (e < 0) return -e;
            if (e) continue;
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

/* Every write goes through the uncached bounce buffer, polled before each card call. */
static int io_write_fd(q7_io *io, int fd, const uint8_t *buf, size_t n) {
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, io->cur_row);
        if (st != Q7_GO) return -1;
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        memcpy(io->bounce, buf + done, chunk);
        int wr = io->svc->write(fd, io->bounce, (int)chunk);
        if (wr != (int)chunk) { io->io_err = 1; return -1; }
        done += chunk;
    }
    return 0;
}

static int io_write_stage(void *ctx, const uint8_t *buf, size_t n) {
    q7_io *io = ctx;
    return io_write_fd(io, io->out_fd, buf, n);
}

static int io_cancelled(void *ctx, unsigned row) {
    q7_io *io = ctx;
    io->cur_row = row;
    if (row > io->max_row) io->max_row = row;
    if (row && !io->prepass && io->ui) {
        io->prepass = 1;
        io->ui->sys[Q7D_T_PREPASS] = now_ms(io) - io->t0;
    }
    return poll_session(io, row) != Q7_GO;
}

/* Box-average the final sRGB rows into q7_thumb (BT.601 luma, gamma-encoded). */
static void thumb_flush(q7_io *io) {
    if (!io->th_rows || io->th_band >= Q7_THUMB_H) return;
    for (unsigned tx = 0; tx < Q7_THUMB_W; ++tx) {
        uint32_t n = (uint32_t)(io->th_bound[tx + 1u] - io->th_bound[tx]) * io->th_rows * 256u;
        q7_thumb[io->th_band][tx] = n ? (uint8_t)((io->th_acc[tx] + n / 2u) / n) : 0u;
        io->th_acc[tx] = 0;
    }
    io->th_rows = 0;
}

static void thumb_row(void *ctx, int y, const uint8_t *rgb, int width, int height) {
    q7_io *io = ctx;
    if (width < (int)Q7_THUMB_W || height < (int)Q7_THUMB_H || y < 0 || y >= height) return;
    if (!io->th_ready) {
        for (unsigned t = 0; t <= Q7_THUMB_W; ++t)
            io->th_bound[t] = (uint16_t)((t * (unsigned)width + Q7_THUMB_W - 1u) / Q7_THUMB_W);
        memset(io->th_acc, 0, sizeof io->th_acc);
        io->th_band = 0;
        io->th_rows = 0;
        io->th_ready = 1;
    }
    unsigned band = (unsigned)y * Q7_THUMB_H / (unsigned)height;
    if (band != io->th_band) {
        thumb_flush(io);
        io->th_band = band;
    }
    const uint8_t *p = rgb;
    for (unsigned tx = 0; tx < Q7_THUMB_W; ++tx) {
        uint32_t sum = 0;
        for (unsigned x = io->th_bound[tx]; x < io->th_bound[tx + 1u]; ++x, p += 3)
            sum += 77u * p[0] + 150u * p[1] + 29u * p[2];
        io->th_acc[tx] += sum;
    }
    io->th_rows++;
    if (y == height - 1) {
        thumb_flush(io);
        io->th_band = Q7_THUMB_H;
    }
}

static void *alloc_workspace(const q7_services *svc, size_t total, uint8_t **bounce_out,
                             void **arena_out) {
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
    return raw;
}

/* Create dst exclusively-named file, write n bytes, close; remove it on a failed write.
 * Returns Q7_DONE, Q7_E_OUTPUT, or the session status. */
static int write_small_file(q7_io *io, const char *dst, const uint8_t *a, size_t na,
                            const uint8_t *b, size_t nb) {
    int st = poll_session(io, io->cur_row);
    if (st != Q7_GO) return status_of(st);
    int fd = io->svc->create(dst, 0x1A4);
    if (fd < 0) return Q7_E_OUTPUT;
    int bad = io_write_fd(io, fd, a, na) || (nb && io_write_fd(io, fd, b, nb));
    if (!session_alive(io)) return Q7_E_LOST;
    if (io->svc->close(fd) != 0) bad = 1;
    if (!bad) return Q7_DONE;
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->remove(dst);
    return io->cancelled ? Q7_E_CANCEL : Q7_E_OUTPUT;
}

static char hex_digit(unsigned v) { return (char)(v < 10u ? '0' + v : 'A' + v - 10u); }

/* Q7b: the previous job's record becomes one text line in A:/SL/Q7DIAGkk.TXT. */
static uint8_t g_diag_text[4u + Q7D_WORDS * 9u + 2u];

static void save_diag(q7_io *io) {
    q7_ui_state *u = io->ui;
    uint8_t *text = g_diag_text;
    unsigned n = 0;
    io->event = 1; /* a cancel while saving must not overwrite the record being saved */
    text[n++] = 'Q'; text[n++] = '7'; text[n++] = 'D'; text[n++] = '1';
    for (unsigned i = 0; i < Q7D_WORDS; ++i) {
        text[n++] = ' ';
        for (unsigned k = 0; k < 8u; ++k) text[n++] = (uint8_t)hex_digit((u->sys[i] >> (28u - 4u * k)) & 15u);
    }
    text[n++] = '\r';
    text[n++] = '\n';
    void *arena = NULL;
    void *raw = alloc_workspace(io->svc, Q7_BOUNCE_BYTES + 96u, &io->bounce, &arena);
    if (!raw) return;
    char name[13] = "Q7DIAG00.TXT";
    unsigned slot = 0;
    if (pick_exclusive(io, name, io->out_path, NULL, &slot) == Q7_DONE &&
        write_small_file(io, io->out_path, text, n, NULL, 0) == Q7_DONE)
        u->diag_flags &= (uint8_t)~Q7D_UNSAVED;
    io->svc->free(raw);
    io->bounce = NULL;
    io->cancelled = 0;
}

static int develop_job(q7_ctx *ctx, q7_io *io) {
    const q7_services *svc = io->svc;
    if (!q7_options_valid(ctx->options)) return SL_ERR_UNSUPPORTED;
    io->frames = q7_frames(ctx->options);

    int rc = find_newest_folder(io);
    if (rc != Q7_DONE) return rc;
    rc = find_newest_cr2s(io);
    if (rc != Q7_DONE) return rc;

    char out_name[13];
    bcd_name(out_name, pack_bcd(io->cr2_num[0], 0), "JPG");
    unsigned out_slot = 0;
    rc = pick_exclusive(io, out_name, io->out_path, "THM", &out_slot);
    if (rc != Q7_DONE) return rc;

    size_t arena_bytes = svc->max_arena ? (size_t)svc->max_arena : q7_arena_need(ctx->options);
    if (!arena_bytes) return SL_ERR_UNSUPPORTED;
    size_t total_alloc = arena_bytes + Q7_BOUNCE_BYTES + 96u;
    void *arena_ptr = NULL;
    void *raw_ws = alloc_workspace(svc, total_alloc, &io->bounce, &arena_ptr);
    if (!raw_ws) return Q7_E_ARENA;

    int out_created = 0;
    for (unsigned i = 0; i < io->frames; ++i) {
        if (join_path(io->path, sizeof io->path, svc->root, "DCIM",
                      io->folder, io->cr2_name[i]) != 0) {
            rc = Q7_E_INPUT;
            goto cleanup;
        }
        int st = poll_session(io, 0);
        if (st != Q7_GO) { rc = status_of(st); goto cleanup; }
        io->in_fd[i] = svc->open(io->path, 0, 0);
        if (io->in_fd[i] < 0) { rc = Q7_E_INPUT; goto cleanup; }
        io->pos[i] = 0;
    }

    int st = poll_session(io, 0);
    if (st != Q7_GO) { rc = status_of(st); goto cleanup; }
    io->out_fd = svc->create(io->out_path, 0x1A4);
    if (io->out_fd < 0) { rc = Q7_E_OUTPUT; goto cleanup; }
    out_created = 1;

    q7_request req;
    memset(&req, 0, sizeof req);
    memcpy(req.options, ctx->options, sizeof req.options);
    req.frames = (uint8_t)io->frames;
    req.ctx = io;
    req.read_at = io_read_at;
    req.write_stage = io_write_stage;
    req.cancelled = io_cancelled;
    req.thumb_row = thumb_row;
    q7_thumb_out = 0;

    rc = q7_develop(&req, arena_ptr, arena_bytes);
    ctx->high_water = (uint32_t)req.high_water;
    if (io->lost) rc = Q7_E_LOST;
    else if (io->cancelled) rc = Q7_E_CANCEL;
    else if (io->io_err && rc != SL_OK) rc = Q7_E_OUTPUT;

cleanup:
    /* If the session was lost, make ZERO further card calls (no close, no remove). */
    if (!io->lost) {
        if (io->out_fd >= 0) {
            if (!session_alive(io)) {
                rc = Q7_E_LOST;
            } else if (svc->close(io->out_fd) != 0 && rc == Q7_DONE) {
                rc = Q7_E_OUTPUT;
            }
            io->out_fd = -1;
        }
        for (unsigned i = 0; i < io->frames; ++i) {
            if (io->in_fd[i] >= 0) {
                if (!session_alive(io)) { rc = Q7_E_LOST; break; }
                svc->close(io->in_fd[i]);
                io->in_fd[i] = -1;
            }
        }
        if (out_created && rc != Q7_DONE && !io->lost) {
            if (!session_alive(io)) rc = Q7_E_LOST;
            else svc->remove(io->out_path);
        }
    }
    if (rc == Q7_DONE) {
        uint32_t bcd = pack_bcd(io->cr2_num[0], out_slot);
        ctx->output = bcd;
        /* Preview beside the JPEG. Best effort: the JPEG stands even if this fails. */
        if (io->th_ready && io->th_band >= Q7_THUMB_H && !io->lost) {
            uint32_t hdr[Q7_THM_HEADER / 4u] = {Q7_THUMB_MAGIC, Q7_THUMB_W | Q7_THUMB_H << 16, bcd, 0};
            char thm_name[13];
            bcd_name(thm_name, bcd, "THM");
            if (join_path(io->path, sizeof io->path, svc->root, "SL", thm_name, NULL) == 0 &&
                write_small_file(io, io->path, (const uint8_t *)hdr, sizeof hdr,
                                 &q7_thumb[0][0], sizeof q7_thumb) == Q7_DONE)
                q7_thumb_out = bcd;
            io->cancelled = 0;
        }
    }
    svc->free(raw_ws);
    io->bounce = NULL;
    return rc;
}

/* Newest A:/SL/Snnnn_kk.THM by (nnnn, kk); 0 when none. */
static uint32_t newest_thm(q7_io *io, int *status) {
    *status = Q7_DONE;
    if (join_path(io->path, sizeof io->path, io->svc->root, "SL", NULL, NULL) != 0) return 0;
    int st = poll_session(io, 0);
    if (st != Q7_GO) { *status = status_of(st); return 0; }
    void *dir = io->svc->opendir(io->path);
    if (!dir) return 0;
    uint32_t best = 0, best_key = 0;
    for (unsigned guard = 0; guard < 4096u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            *status = status_of(st);
            return 0;
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        unsigned num = 0, slot = 0;
        if (strlen(name) != 12u || up(name[0]) != 'S' || name[5] != '_' || name[8] != '.' ||
            up(name[9]) != 'T' || up(name[10]) != 'H' || up(name[11]) != 'M' ||
            !parse_digits(name + 1, 4u, &num) || !parse_digits(name + 6, 2u, &slot))
            continue;
        uint32_t key = num * 100u + slot + 1u;
        if (key > best_key) { best_key = key; best = pack_bcd(num, slot); }
    }
    if (!session_alive(io)) { *status = Q7_E_LOST; return 0; }
    io->svc->closedir(dir);
    return best_key ? best : 0;
}

static int read_exact(q7_io *io, int fd, uint8_t *dst, size_t n) {
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, 0);
        if (st != Q7_GO) return status_of(st);
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        int rd = io->svc->read(fd, io->bounce, (int)chunk);
        if (rd <= 0 || (size_t)rd > chunk) return Q7_E_VIEW;
        memcpy(dst + done, io->bounce, (size_t)rd);
        done += (size_t)rd;
    }
    return Q7_DONE;
}

/* VIEW: show the preview already in module BSS (developed or loaded during this menu
 * session), else load the newest A:/SL/Snnnn_kk.THM. The resident clears dev_out before
 * every job, so the module BSS (zeroed on each load) is the only in-session memory. */
static int view_job(q7_ctx *ctx, q7_io *io) {
    uint32_t want = q7_thumb_out;
    if (want) {
        ctx->output = want;
        q7_viewing = 1;
        return Q7_DONE;
    }
    int rc = Q7_DONE;
    want = newest_thm(io, &rc);
    if (rc != Q7_DONE) return rc;
    if (!want) return Q7_E_VIEW;
    char name[13];
    bcd_name(name, want, "THM");
    if (join_path(io->path, sizeof io->path, io->svc->root, "SL", name, NULL) != 0) return Q7_E_VIEW;
    void *arena = NULL;
    void *raw = alloc_workspace(io->svc, Q7_BOUNCE_BYTES + 96u, &io->bounce, &arena);
    if (!raw) return Q7_E_ARENA;
    q7_thumb_out = 0;
    int st = poll_session(io, 0);
    int fd = -1;
    if (st != Q7_GO) {
        rc = status_of(st);
    } else if ((fd = io->svc->open(io->path, 0, 0)) < 0) {
        rc = Q7_E_VIEW;
    } else {
        uint32_t hdr[Q7_THM_HEADER / 4u];
        rc = read_exact(io, fd, (uint8_t *)hdr, sizeof hdr);
        if (rc == Q7_DONE && (hdr[0] != Q7_THUMB_MAGIC || hdr[1] != (Q7_THUMB_W | Q7_THUMB_H << 16) ||
                              hdr[2] != want))
            rc = Q7_E_VIEW;
        if (rc == Q7_DONE) rc = read_exact(io, fd, &q7_thumb[0][0], sizeof q7_thumb);
        if (!session_alive(io)) rc = Q7_E_LOST;
        else io->svc->close(fd);
    }
    io->svc->free(raw);
    io->bounce = NULL;
    if (rc != Q7_DONE) return rc;
    q7_thumb_out = want;
    ctx->output = want;
    q7_viewing = 1;
    return Q7_DONE;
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

    memset(&g_io, 0, sizeof g_io);
    g_io.svc = svc;
    g_io.ctx = ctx;
    g_io.ui = ctx->ui;
    g_io.out_fd = -1;
    for (unsigned i = 0; i < 4u; ++i) g_io.in_fd[i] = -1;

    q7_viewing = 0;
    q7_ui_state *u = ctx->ui;
    if (u && (u->diag_flags & Q7D_UNSAVED)) save_diag(&g_io);
    g_io.event = 0;
    diag_begin(&g_io);
    if (g_io.lost) diag_event(&g_io, Q7_LOST);
    int rc = (u && u->dev_act == Q7_ACT_VIEW) ? view_job(ctx, &g_io) : develop_job(ctx, &g_io);
    diag_end(&g_io, rc);
    return rc;
}
