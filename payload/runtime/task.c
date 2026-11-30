/* task.c — Silver Lantern runtime task, test S2 ("read-only checks, reported safely").
 * Reads only: boot-flag word (flash 0xF8000004), two bootloader entry words, and Canon's
 * display-register shadow table (RAM 0x1B7D8..0x1BAC8, words only — never dereferenced in
 * bulk). The only writes are pixels into a buffer that (a) a shadow entry points to and
 * (b) whose first 64 bytes contain 2..12 distinct byte values (a small, safe probe; the
 * earlier 86400-byte probe is what crashed the camera). Bands drawn at the top:
 *   band 1 (rows 0-23):  solid  = the two words at 0xFFFF8AE0/0xFFFF89F0 equal the 5D/400D
 *                        constants (SIBLING COMPARISON ONLY; not verified as 30D values)
 *                        fine stripes = they do not (also expected, since unverified)
 *   band 2 (rows 32-47): solid  = boot flag currently OFF (0, stock)
 *                        stripes = boot flag currently ON (~0); absent = other value
 * If no safe buffer is found, no screen write happens and the result is reported with the
 * CF lamp instead (see below). GPLv2. Part of Silver Lantern. */
#include "rom30d.h"

/* Diagnostic switch: 0 disables all framebuffer writes (isolates the frozen-menu cause). */
#ifndef SL_DRAW_BANDS
#define SL_DRAW_BANDS 1
#endif

#define msleep(ms) ((int (*)(int))ROM_msleep)(ms)
#define BMP_W   360
#define BMP_H   240
#define BMP_SZ  (BMP_W * BMP_H)
#define PROBE   64

static void lamp(int on) { uint32_t v = MEM(LED_CF); MEM(LED_CF) = on ? (v | 2) : (v & ~2u); }

static int plausible(uint32_t a) {
    a &= ~0x10000000u;                       /* accept the uncached alias too */
    return a >= 0x00200000u && a + BMP_SZ <= 0x02000000u && (a & 3) == 0;
}

/* small, safe probe: only PROBE bytes, so we can never run past a guard page */
static int looks_like_bitmap(uint32_t a) {
    const volatile uint8_t *p = (const volatile uint8_t *)(a & ~0x10000000u);
    int i, hist[16]; /* 16 buckets is enough for a distinct-count on 64 bytes */
    for (i = 0; i < 16; i++) hist[i] = 0;
    int distinct = 0;
    for (i = 0; i < PROBE; i++) {
        int b = p[i] >> 4;
        if (!hist[b]) { hist[b] = 1; distinct++; }
    }
    /* need at least 2 distinct high-nibbles and not all one value */
    return distinct >= 2 && distinct <= 12;
}

static void band(uint32_t a, int row0, int rows, int solid, uint8_t fg, uint8_t bg) {
    volatile uint8_t *p = (volatile uint8_t *)((a & ~0x10000000u) | 0x10000000u); /* uncached */
    int r, x;
    for (r = row0; r < row0 + rows; r++)
        for (x = 0; x < BMP_W; x++)
            p[r * BMP_W + x] = (solid || ((x >> 3) & 1)) ? fg : bg;
}

static void blink_n(int n) {
    int i;
    for (i = 0; i < n; i++) { lamp(1); msleep(150); lamp(0); msleep(250); }
}

void sl_task(void *arg) {
    (void)arg;
    int i;
    for (i = 0; i < 3; i++) { lamp(1); msleep(150); lamp(0); msleep(250); }
    msleep(30000);                                    /* let the menu appear */

    /* read-only checks (all safe: ROM words + one flash word) */
    int bl_match = MEM(0xFFFF8AE0u) == 0xE52DE004u && MEM(0xFFFF89F0u) == 0xE92D41F0u;
    uint32_t flag = MEM(0xF8000004u);

    /* find a bitmap buffer via Canon's display shadow table (pointers only first) */
    uint32_t buf = 0;
    int nplausible = 0;
    for (i = 0x0001B7D8u; i < 0x0001BAC8u && !buf; i += 4) {
        uint32_t v = MEM(i);
        if (plausible(v)) {
            nplausible++;
            if (looks_like_bitmap(v)) buf = v;
        }
    }

    /* status report via lamp (measured evidence): 1/2 = bl_match, 1/2/3 = flag, 1/2 = buf found */
    blink_n(bl_match ? 1 : 2); msleep(300); blink_n(flag == 0u ? 1 : (flag == ~0u ? 2 : 3)); msleep(300);
    blink_n(buf ? 1 : 2); msleep(1000);

    if (buf && SL_DRAW_BANDS) {
        /* draw bands; fg/bg approximated from the probe's most common byte */
        uint8_t fg = 0x80, bg = 0x00;
        const volatile uint8_t *p = (const volatile uint8_t *)(buf & ~0x10000000u);
        int hist[256], hi = 0, hi2 = 0, v1 = 0, v2 = 1;
        for (i = 0; i < 256; i++) hist[i] = 0;
        for (i = 0; i < PROBE; i++) hist[p[i]]++;
        for (i = 0; i < 256; i++) {
            if (hist[i] > hi) { hi2 = hi; v2 = v1; hi = hist[i]; v1 = i; }
            else if (hist[i] > hi2) { hi2 = hist[i]; v2 = i; }
        }
        bg = (uint8_t)v1; fg = (uint8_t)v2;
        for (i = 0; i < 30; i++) {
            band(buf, 0, 24, bl_match, fg, bg);
            if (flag == 0u)          band(buf, 32, 16, 1, fg, bg);
            else if (flag == ~0u)    band(buf, 32, 16, 0, fg, bg);
            msleep(2000);
        }
        return;
    }

    /* no safe buffer: report via lamp.
     *   4 blinks   = no buffer found (nplausible = count of plausible pointers, reported next)
     *   then nplausible blinks
     *   then 1/2 blinks = bl_match yes/no
     *   then 1/2/3 blinks = flag 0 / ~0 / other
     * repeated 10 times */
    for (i = 0; i < 10; i++) {
        blink_n(4); msleep(700);
        blink_n(nplausible > 8 ? 8 : nplausible); msleep(700);
        blink_n(bl_match ? 1 : 2); msleep(700);
        if (flag == 0u)       blink_n(1);
        else if (flag == ~0u) blink_n(2);
        else                  blink_n(3);
        msleep(2500);
    }
}