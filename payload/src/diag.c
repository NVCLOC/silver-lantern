/* diag.c — Silver Lantern volatile hardware-validation payload for the EOS 30D.
 *
 * Runs as the "flasher" of a custom FIR, executed from the in-camera Firmware-update
 * menu. It loads/runs at 0x00800000 (see HARDWARE_MAP §3). It is VOLATILE:
 *   - writes NOTHING persistent (no flash, no NVRAM, no bootflag),
 *   - calls NO Canon ROM routine,
 *   - touches exactly ONE hardware register: the CF access lamp GPIO at 0xC02200A0,
 *     toggling only bit 1 by read-modify-write -- byte-for-byte what the 30D 1.0.6
 *     firmware itself does (ROM 0xFFACD6D0 off / 0xFFACD70C on, called from SRec_Cf,
 *     CFTestTask, ShootMain and the SCap capture-error path). [RE, 30D-specific]
 * Worst case on wrong hardware: the LED doesn't blink. It cannot write to the camera,
 * so it cannot brick it. Power-cycle and the camera is byte-for-byte unchanged.
 *
 * Observable protocol (watch the top-deck/red access LED):
 *   1. THREE quick blinks         -> our code is executing on the camera. [proves EXEC]
 *   2a. slow steady heartbeat      -> firmware fingerprint matched 30D 1.0.6. [good]
 *   2b. rapid stutter bursts       -> executing, but fingerprint mismatch (report it).
 * It then loops forever in that pattern; you power off when done.
 *
 * Addresses are firmware-derived and UNVERIFIED on hardware until this very test
 * confirms them. GPLv2. Part of Silver Lantern.
 */
#include <stdint.h>
#include "stubs_30d_106.h"

#define MEM(a) (*(volatile uint32_t *)(a))
#define LED_RED 0xC02200A0u   /* [RE, 30D 1.0.6] CF access lamp GPIO (see header) */
#define LED_BIT 0x2u          /* data bit; Canon: orr #2 = on, bic #2 = off */

static void busy(int n) {
    volatile int i, j, k = 0;
    for (i = 0; i < n; i++)
        for (j = 0; j < 100000; j++)
            k++;
}

/* Read-modify-write of the data bit only, exactly as the 30D firmware does; the
 * pin's direction/function bits (set up by Canon before the update starts) are kept. */
static void red(int on) {
    uint32_t v = MEM(LED_RED);
    MEM(LED_RED) = on ? (v | LED_BIT) : (v & ~LED_BIT);
}

static void blink(int times, int on_u, int off_u) {
    while (times-- > 0) { red(1); busy(on_u); red(0); busy(off_u); }
}

/* Read-only ROM fingerprint; any mismatch means wrong camera/firmware. Safe (reads only). */
static int fingerprint_ok(void) {
    if (MEM(SL_FP_ADDR0) != SL_FP_WORD0) return 0;
    if (MEM(SL_FP_ADDR1) != SL_FP_WORD1) return 0;
    if (MEM(SL_FP_ADDR2) != SL_FP_WORD2) return 0;
    if (MEM(SL_FP_ADDR3) != SL_FP_WORD3) return 0;
    return 1;
}

void sl_diag_main(void) {
    /* Phase 1: prove execution with no memory-dependent logic. */
    busy(10);
    blink(3, 20, 20);
    busy(40);

    /* Phase 2: identity fingerprint, then loop forever in the matching pattern. */
    if (fingerprint_ok()) {
        for (;;) { red(1); busy(70); red(0); busy(70); }      /* slow heartbeat = good */
    } else {
        for (;;) { blink(5, 7, 7); busy(50); }                /* rapid stutter = mismatch */
    }
}
