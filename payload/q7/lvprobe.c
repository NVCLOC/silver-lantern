/* E1 Live View probe: one diagnostic run inside Canon's own sensor cleaning (lvprobe.h).
 *
 * The owner arms "Live View test" on the Live View page, closes Silver Lantern and starts
 * Canon's MENU -> Sensor cleaning -> OK. Canon raises the mirror and opens the shutter (the MPU
 * does the mechanics; RESEARCH §4an). Only the cleaning dialog's OK requests GUI mode 0x13, so
 * MainCtrl's GUI-lock flag [0x1CA4] marks it; the resident then runs the module's develop entry
 * once with ui->lv_probe set; q7_main disarms it and calls this instead of a develop.
 *
 * The probe adds only what the 20Da's MPU would send: MainCtrl act 0x83 through IFControl,
 * which runs Canon's own Live View start (memory suite, LiveviewImage, release inhibit). It
 * waits for MainCtrl's state, writes the first 1 MiB of Canon's Live View buffer to the card,
 * then sends act 0x84, Canon's own stop. It never writes Canon state, MMIO, flash or the
 * bootflag. Every ROM word it relies on is checked first. Power-off ends the cleaning as
 * Canon designed. Nothing here is evidence that Live View works until the card file says so.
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

#define FN_IFCONTROL 0xFF81DA80u  /* (class, data, len): heap copy {len-1, data}, MainCtrl msg 4 */
#define FN_SLEEP_MS 0xFFB21D50u   /* the resident's R_SLEEP_MS */
#define DUMP_BYTES 0x100000u
#define LVP_BOUNCE 4096u          /* bounce buffer, its own cache lines (as main.c) */
#define RAM_TOP 0x02000000u       /* dump only below 32 MiB: the 30D's RAM size is not evidenced */

/* Canon 1.0.6 words the probe depends on (RESEARCH §4an; tools/r78_check.py lv_probe). */
static const uint32_t PROBE_ROM_WORDS[][2] = {
    {0xFF81DA80u, 0xE92D40F0u}, /* IFControl: push {r4-r7, lr} */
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
static const uint8_t STOP_DATA[1] = {0u};

static q8_lvp_head g_head;

typedef void (*ifcontrol_t)(unsigned cls, const void *data, unsigned len);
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

/* Wait up to `ms` for MainCtrl's state to satisfy want(); returns the last state. */
static uint32_t wait_state(unsigned ms, int started) {
    sleep_t sleep_ms = (sleep_t)FN_SLEEP_MS;
    uint32_t st = WORD(MAIN_STATE);
    for (unsigned t = 0; t < ms; t += 20u) {
        st = WORD(MAIN_STATE);
        if (started ? (st & ST_LIVE) || st == ST_FAILED : !(st & (ST_LIVE | ST_DEFERRED))) break;
        sleep_ms(20u);
    }
    return st;
}

/* The card file A:/SL/LVPRBnn.BIN: the header (lvprobe.h) as it stood while Live View ran,
 * then `dumped` bytes of Canon's buffer read through the uncached alias and copied through a
 * cache-isolated bounce buffer, then the final header after the stop. The file is only ever
 * appended (no seek on a write handle). Every card call follows a session check: after a
 * loss (Canon took the card) no further card call is made, not even the close, as the develop
 * path does. The Live View stop never depends on the card. */
typedef struct {
    int fd;
    void *raw;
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
    f->raw = svc->alloc(LVP_BOUNCE + 64u);
    if (!f->raw) return;
    if (svc->dcache_flush) svc->dcache_flush();
    f->bounce = (uint8_t *)((((uintptr_t)f->raw + 31u) & ~(uintptr_t)31u) | svc->uncached);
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
                       uint32_t bytes, int uncached) {
    for (uint32_t done = 0; !f->bad && done < bytes; done += LVP_BOUNCE) {
        uint32_t n = bytes - done < LVP_BOUNCE ? bytes - done : LVP_BOUNCE;
        if (ctx->check(done >> 12) == Q7_LOST) { f->bad = f->lost = 1; break; }
        memcpy(f->bounce, (const void *)((src + done) | (uncached ? svc->uncached : 0u)), n);
        if (svc->write(f->fd, f->bounce, (int)n) != (int)n) f->bad = 1;
    }
}

static int file_close(probe_file *f, q7_ctx *ctx, const q7_services *svc) {
    if (f->fd >= 0) {
        file_write(f, ctx, svc, (uintptr_t)&g_head, sizeof g_head, 0);   /* final header */
        if (held(f, ctx) && svc->close(f->fd) != 0) f->bad = 1;
    }
    if (f->raw) svc->free(f->raw);
    return f->lost ? Q7_E_LOST : f->bad ? Q7_E_OUTPUT : Q7_DONE;
}

int q8_lv_probe(q7_ctx *ctx, const q7_services *svc) {
    if (ctx->services) return Q7_E_ABI;      /* camera only: it calls Canon's MainCtrl */
    if (!q8_lvp_rom_ok()) return Q7_E_ROM;

    ifcontrol_t ifcontrol = (ifcontrol_t)FN_IFCONTROL;
    sleep_t sleep_ms = (sleep_t)FN_SLEEP_MS;
    memset(&g_head, 0, sizeof g_head);
    g_head.magic = Q8_LVP_MAGIC;
    g_head.version = 1u;
    g_head.t0 = now(svc);
    snap(g_head.before);

    /* Canon's dialog waits 200 ms between the lock and mode 0; give the MPU time to finish
     * the mirror and the shutter before the start. */
    sleep_ms(1500u);
    snap(g_head.settled);
    probe_file f;
    if (WORD(LOCK_FLAG) != 1u || (WORD(MAIN_STATE) & (ST_LIVE | ST_DEFERRED))) {
        g_head.result = Q8_LVP_NOT_CLEANING;   /* no Canon message is sent */
        file_open(&f, ctx, svc);
        file_write(&f, ctx, svc, (uintptr_t)&g_head, sizeof g_head, 0);
        return file_close(&f, ctx, svc);
    }

    g_head.t_start = now(svc);
    ifcontrol(0x83u, START_DATA, 5u);        /* len 5: the handler reads 4 data bytes */
    /* Up to 10 s, so the stop below is decided on how MainCtrl handled this start. */
    uint32_t st = wait_state(10000u, 1);
    g_head.t_state = now(svc);
    g_head.result = (st & ST_LIVE) ? Q8_LVP_LIVE : st == ST_FAILED ? Q8_LVP_START_FAILED
                                                                   : Q8_LVP_NO_START;
    uintptr_t buf = 0;
    if (g_head.result == Q8_LVP_LIVE) {
        sleep_ms(1000u);                     /* let frames reach the buffer */
        buf = WORD(LV_PARAM + 12u);
        if (buf >= 0x100000u && buf <= RAM_TOP - DUMP_BYTES && !(buf & 31u))
            g_head.dumped = DUMP_BYTES;
    }
    snap(g_head.live);
    g_head.buffer = (uint32_t)buf;
    file_open(&f, ctx, svc);
    file_write(&f, ctx, svc, (uintptr_t)&g_head, sizeof g_head, 0);
    file_write(&f, ctx, svc, buf, g_head.dumped, 1);
    /* Only Canon (power-off) can stop Live View during the dump; then the copy is stale RAM,
     * never a fault (plain DRAM through the uncached alias). Flag it for the analysis. */
    if (g_head.dumped && (!(WORD(MAIN_STATE) & ST_LIVE) || WORD(LV_PARAM + 12u) != buf))
        g_head.result |= Q8_LVP_STALE;

    /* MainCtrl's queue is FIFO, so a stop posted after the start is handled after it, even if
     * the start is still queued after the 10 s wait. Its handler 0xFF822100 stops state 0x400,
     * cancels a deferred 0x200, and otherwise rewrites the state (0xFF824134), so the stop is
     * skipped only when Canon handled the start and refused it (state 8). */
    if (WORD(MAIN_STATE) != ST_FAILED) {
        ifcontrol(0x84u, STOP_DATA, 2u);     /* Canon's stop: act 0x84 ignores its data */
        wait_state(2000u, 0);
    }
    g_head.t_stop = now(svc);
    snap(g_head.after);
    return file_close(&f, ctx, svc);
}
