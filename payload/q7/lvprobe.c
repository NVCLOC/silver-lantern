/* E1 Live View probe: one diagnostic run inside Canon's own sensor cleaning (lvprobe.h).
 *
 * The owner arms "Live View test" on the Live View page, closes Silver Lantern and starts
 * Canon's MENU -> Sensor cleaning -> OK. Canon raises the mirror and opens the shutter (the MPU
 * does the mechanics; RESEARCH §4an). Only the cleaning dialog's OK requests GUI mode 0x13, so
 * MainCtrl's GUI-lock flag [0x1CA4] marks it; the resident then runs the module's develop entry
 * once with ui->lv_probe set; q7_main disarms it and calls this instead of a develop.
 *
 * Observe Canon's actual LCD handoff. State 0x400 alone is also reached on
 * failed task creation or a readout error. See RESEARCH.md, virtual 30D.
 * GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "lvprobe.h"
#include <string.h>

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))

enum {
    LOCK_FLAG = 0x1CA4u,     /* MainCtrl ReqGuiLock flag: 0 or 1 (GUI mode 0x13) */
    LOCK_COUNT = 0x1C84u,
    GUI_MODE = 0x1E90u,
    LCD_ON = 0x8D68u,
    LV_PARAM = 0xFF98u,      /* Tv index, mode, mode2, buffer, p[1]/p[3] halfwords, handle */
    LV_HANDLE = 0xFFACu,
    LV_IMAGE = 0x265A0u,     /* LiveviewImage's copy of the first four words */
    MAIN_STATE = 0x27160u,   /* 0x400 Live View running, 8 start failed, 2 stopped */
    MAIN_BUSY = 0x27720u,    /* nonzero defers the start (state 0x200) */
    ST_LIVE = 0x400u,
    ST_FAILED = 8u,
    ST_DEFERRED = 0x200u
};

#define FN_POST 0xFF81B5E4u       /* PostMainMessage(type, class, heap copy) */
#define FN_SLEEP_MS 0xFFB21D50u   /* the resident's R_SLEEP_MS */
#define DUMP_BYTES (2u * Q8_PLANE_BYTES)
#define LVP_BOUNCE 4096u          /* bounce buffer, its own cache lines (as main.c) */
#define RAM_TOP 0x02000000u       /* dump only below 32 MiB: the 30D's RAM size is not evidenced */

/* Canon 1.0.6 words the probe depends on (RESEARCH §4an; tools/r78_check.py lv_probe). */
static const uint32_t PROBE_ROM_WORDS[][2] = {
    {FN_POST, 0xE92D45F0u},      /* PostMainMessage */
    {0xFFA0A7C4u, 0xE2822008u}, /* slot 1 = shared base + 1080 */
    {0xFFA0A7DCu, 0xE2822E67u}, /* slot 2 = slot 1 + 0x98670 */
    {0xFF81DAD8u, 0xEBFFF6C1u}, /*   bl PostMainMessage 0xFF81B5E4 */
    {0xFF823E00u, 0xFF824044u}, /* MainCtrl act table [0x83] */
    {0xFF823E04u, 0xFF8240A8u}, /* MainCtrl act table [0x84] */
    {0xFF824044u, 0xE2800001u}, /* act 0x83: add r0, r0, #1 (handler reads copy + 1) */
    {0xFF82404Cu, 0xEBFFF788u}, /*   bl 0xFF821E74 (Live View start) */
    {0xFF821F44u, 0xEB079075u}, /*   bl LiveviewImage 0xFFA06120 */
    {0xFF8240E0u, 0xEBFFF806u}, /* act 0x84: bl 0xFF822100 (Live View stop) */
    {0xFF81C6C8u, 0xE3A03001u}, /* GUI mode 0x13 lock path: [0x1CA4] = 1 */
    {0xFF81C2E8u, 0xE3A03000u}, /* unlock path: [0x1CA4] = 0 */
    {0xFF868158u, 0xEBFEF5F4u}, /* MnSensorClean OK: bl 0xFF825930(0x13, 0) */
    {0xFFB21D50u, 0xE92D4010u}, /* sleep */
};

static const uint32_t SNAP_ADDR[Q8_LVP_SNAP] = {
    MAIN_STATE, GUI_MODE, LOCK_FLAG, LOCK_COUNT, MAIN_BUSY, LCD_ON,
    LV_PARAM, LV_PARAM + 4u, LV_PARAM + 8u, LV_PARAM + 12u, LV_PARAM + 16u, LV_HANDLE,
    LV_IMAGE, LV_IMAGE + 4u, LV_IMAGE + 8u, LV_IMAGE + 12u
};

/* 20Da-style start data (RESEARCH §4an): mode 1, p[1] 0, Tv code 0x60 (1/30 s, index 3),
 * p[3] 0. p[1] and p[3] only reach two halfwords LiveviewImage does not read. */
static const uint8_t START_DATA[4] = {1u, 0u, 0x60u, 0u};

static q8_lvp_head g_head;

typedef int (*post_t)(unsigned type, unsigned cls, void *copy);
typedef void (*sleep_t)(unsigned ms);

int q8_lvp_rom_ok(void) {
    for (unsigned i = 0; i < sizeof PROBE_ROM_WORDS / sizeof PROBE_ROM_WORDS[0]; ++i)
        if (WORD(PROBE_ROM_WORDS[i][0]) != PROBE_ROM_WORDS[i][1]) return 0;
    return 1;
}

static void snap(uint32_t out[Q8_LVP_SNAP]) {
    for (unsigned i = 0; i < Q8_LVP_SNAP; ++i) out[i] = WORD(SNAP_ADDR[i]);
}

static uint32_t now(const q7_services *svc) { return svc->now_ms ? svc->now_ms() : 0u; }

/* MainCtrl frees the act copy at FF823F5C. IFControl reads that copy
 * again at FF81DAF8 after posting, even if MainCtrl has already freed it.
 * Queue its exact messages directly, reserving the stop before the start. */
static uint8_t *message(const q7_services *svc, unsigned size) {
    void *block;
    return q7_alloc_workspace(svc, size, NULL, &block);
}

static int cancelled(q7_ctx *ctx) {
    int status = ctx->check(0);
    if (status == Q7_LOST) return Q7_LOST;
    uint32_t cmd = ctx->ui->last_cmd;
    if (cmd == 0x80Fu || cmd == 0x10000000u) return Q7_CANCEL; /* MENU or PLAY */
    /* No panel is open, so the normal panel and stock cancellation bits are expected. */
    if (WORD(LOCK_FLAG) != 1u || (WORD(0x286C0u) & 7u) || (status & Q7_WHY_CAPTURE) ||
        (ctx->ui->request & 1u))
        return Q7_CANCEL;
    return Q7_GO;
}

/* Canon's LiveviewImage task sets up two VRAM slots at FFA0A790. Only
 * accept the exact LCD geometry, pointer table and last latched slot. */
static uintptr_t plane(uintptr_t base) {
    uintptr_t a = base + Q8_PLANE_STRIDE, b = a + 0x98670u;
    if (WORD(MAIN_STATE) != ST_LIVE || !WORD(LV_HANDLE) || WORD(LCD_ON) != 1u ||
        WORD(0x8D60u) || WORD(LV_PARAM + 12u) != base || WORD(LV_IMAGE + 12u) != base ||
        WORD(0x1B648u) != base || WORD(0x1B64Cu) != a || WORD(0x1B650u) != b ||
        WORD(0x1BAF8u) != Q8_PLANE_W || WORD(0x1BAFCu) != Q8_PLANE_H)
        return 0;
    uintptr_t p = WORD(0x1BAECu);
    return p == a || p == b ? p : 0;
}

/* Copy while the slot stays latched. Never make FIO calls with the readout
 * running. A slot switch during a copy invalidates that sample. */
static int observe(q7_ctx *ctx, const q7_services *svc, uint8_t *frames) {
    uintptr_t base = WORD(LV_PARAM + 12u);
    uintptr_t phys = base & ~svc->uncached;
    g_head.result = Q8_LVP_NO_FRAME;
    if (phys < 0x800000u || phys > RAM_TOP - 0x130CE0u || (phys & 3u)) return Q7_GO;
    for (unsigned i = 0; i < 50; ++i) {
        ((sleep_t)FN_SLEEP_MS)(20u);
        int status = cancelled(ctx);
        if (status) return status;
        if (WORD(MAIN_STATE) != ST_LIVE || WORD(LV_PARAM + 12u) != base) {
            g_head.result |= Q8_LVP_STALE;
            break;
        }
        if (g_head.dumped == DUMP_BYTES) continue; /* observe for the full second */
        uintptr_t p = plane(base);
        if (!p || p == g_head.buffer) continue;
        memcpy(frames + g_head.dumped, (const void *)(p | svc->uncached), Q8_PLANE_BYTES);
        if (plane(base) != p) continue;
        if (!g_head.dumped) g_head.buffer = p;
        g_head.dumped += Q8_PLANE_BYTES;
        if (g_head.dumped == DUMP_BYTES) g_head.result = Q8_LVP_LIVE;
    }
    return Q7_GO;
}

/* FIO is append-only. Losing the CF session forbids all further card calls,
 * even close. Neither readout nor shutdown waits for a file write. */
typedef struct {
    int fd;
    uint8_t *bounce;
    int bad, lost;
} probe_file;

/* The session check before each card call: after a loss, no further card call. */
static int held(probe_file *f, q7_ctx *ctx) {
    if (!f->lost && ctx->check(0) == Q7_LOST) f->bad = f->lost = 1;
    return !f->lost;
}

static void file_open(probe_file *f, q7_ctx *ctx, const q7_services *svc) {
    char path[24];
    static const char base[] = "A:/SL/LVPRB00.BIN";
    f->fd = -1;
    f->bad = 1;
    f->lost = 0;
    for (unsigned slot = 0; slot < 100u && f->fd < 0 && !f->lost; ++slot) {
        uint32_t size = 0;
        memcpy(path, base, sizeof base);
        path[11] = (char)('0' + slot / 10u);
        path[12] = (char)('0' + slot % 10u);
        if (!held(f, ctx) || svc->size(path, &size) == 0) continue;
        if (held(f, ctx)) f->fd = svc->create(path, 0x1A4);
    }
    f->bad = f->lost || f->fd < 0;
}

static void file_write(probe_file *f, q7_ctx *ctx, const q7_services *svc, uintptr_t src,
                       uint32_t bytes) {
    for (uint32_t done = 0; !f->bad && done < bytes; done += LVP_BOUNCE) {
        uint32_t n = bytes - done < LVP_BOUNCE ? bytes - done : LVP_BOUNCE;
        if (ctx->check(done >> 12) == Q7_LOST) { f->bad = f->lost = 1; break; }
        memcpy(f->bounce, (const void *)(src + done), n);
        if (svc->write(f->fd, f->bounce, (int)n) != (int)n) f->bad = 1;
    }
}

static int run_probe(q7_ctx *ctx, const q7_services *svc, uint8_t *frames) {
    sleep_t sleep_ms = (sleep_t)FN_SLEEP_MS;
    post_t post = (post_t)FN_POST;
    int status = Q7_GO;
    for (unsigned i = 0; i < 75; ++i) {
        sleep_ms(20u);
        status = cancelled(ctx);
        if (status) break;
    }
    snap(g_head.settled);
    /* Never stop someone else's readout or open a diagnostic file over it. */
    if (WORD(MAIN_STATE) & (ST_LIVE | ST_DEFERRED)) return Q7_E_CANCEL;
    if (status) {
        g_head.result = Q8_LVP_NOT_CLEANING;
        return status;
    }
    uint8_t *stop = message(svc, 2u);
    if (!stop) return Q7_E_HEAP;
    uint8_t *start = message(svc, 5u);
    if (!start) { svc->free(stop); return Q7_E_HEAP; }
    stop[0] = 1u;
    stop[1] = 0u;
    start[0] = sizeof START_DATA;
    memcpy(start + 1, START_DATA, sizeof START_DATA);
    g_head.t_start = now(svc);
    status = cancelled(ctx);
    if (status || post(4u, 0x83u, start) != 0) {
        svc->free(start);
        svc->free(stop);
        g_head.result = Q8_LVP_ABORTED;
        return status ? status : Q7_E_CANCEL;
    }
    for (unsigned t = 0; t < 500; ++t) {
        status = cancelled(ctx);
        if (status || WORD(MAIN_STATE) == ST_LIVE || WORD(MAIN_STATE) == ST_FAILED) break;
        sleep_ms(20u);
    }
    g_head.t_state = now(svc);
    if (!status && WORD(MAIN_STATE) == ST_LIVE) status = observe(ctx, svc, frames);
    else g_head.result = WORD(MAIN_STATE) == ST_FAILED ? Q8_LVP_START_FAILED : Q8_LVP_NO_START;
    if (status) g_head.result = Q8_LVP_ABORTED;
    snap(g_head.live);

    /* FIFO: queue a stop even if the start is delayed, unless explicitly refused. */
    if (WORD(MAIN_STATE) != ST_FAILED) {
        if (post(4u, 0x84u, stop) != 0) {
            svc->free(stop);
            return Q7_E_CANCEL;
        }
        for (unsigned t = 0; t < 100 && (WORD(MAIN_STATE) & (ST_LIVE | ST_DEFERRED)); ++t)
            sleep_ms(20u);
        if (WORD(MAIN_STATE) & (ST_LIVE | ST_DEFERRED)) return Q7_E_CANCEL;
    } else svc->free(stop);
    g_head.t_stop = now(svc);
    return status;
}

int q8_lv_probe(q7_ctx *ctx, const q7_services *svc) {
    if (ctx->services || !ctx->ui) return Q7_E_ABI;
    if (!q8_lvp_rom_ok()) return Q7_E_ROM;
    probe_file f;
    void *frames;
    void *raw = q7_alloc_workspace(svc, DUMP_BYTES + LVP_BOUNCE + 64u, &f.bounce, &frames);
    if (!raw) return Q7_E_HEAP;
    memset(&g_head, 0, sizeof g_head);
    g_head.magic = Q8_LVP_MAGIC;
    g_head.version = 2u;
    /* The command which closed the panel can itself have been MENU. */
    ctx->ui->last_cmd = 0;
    g_head.t0 = now(svc);
    snap(g_head.before);
    int rc = run_probe(ctx, svc, frames);
    snap(g_head.after);
    if (rc == Q7_LOST) rc = Q7_E_LOST;
    if (rc == Q7_GO || rc == Q7_CANCEL) {
        file_open(&f, ctx, svc);
        file_write(&f, ctx, svc, (uintptr_t)&g_head, sizeof g_head);
        file_write(&f, ctx, svc, (uintptr_t)frames, g_head.dumped);
        if (f.fd >= 0 && held(&f, ctx) && svc->close(f.fd) != 0) f.bad = 1;
        rc = f.lost ? Q7_E_LOST : f.bad ? Q7_E_OUTPUT : Q7_DONE;
    }
    svc->free(raw);
    return rc;
}
