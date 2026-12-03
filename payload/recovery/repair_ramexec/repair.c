/* repair.c -- M4 offline-verified RAM-exec tear repair AUTOEXEC.BIN (EOS 30D 1.0.6).
 *
 * Repairs the R-62 sector-0 RAM-exec tear ([0xF8000008] != 0xFFFFFFFF) using the
 * resident stage-2 bootloader's own FLAG_READ (0x103B40) and FLAG_WRITE (0x103A50).
 *
 * Safety invariants:
 *   1. Verifies the first ARM instruction words of all 9 resident stage-2 flash
 *      primitives before issuing any call; refuses with 0 flash writes on mismatch.
 *   2. Requires [0xF8000008] != 0xFFFFFFFF (and FLAG_READ agreement); refuses with
 *      0 flash writes on healthy, flagged, or update-armed flash.
 *   3. Programs flagged-stock words {0, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF}: update
 *      marker clear, RAM-exec flag clear, bootflag kept SET. A tear inside the erase
 *      leaves the pre-tear words indeterminate, so the repair cannot tell whether the
 *      update marker was armed (an official update interrupted mid-write, main firmware
 *      torn; RESEARCH.md §4d). Clearing marker and bootflag together would then boot
 *      the torn image with no card check and no update mode. Keeping the bootflag set
 *      leaves the marked-card path open; a card-less power-on still reaches Canon after
 *      the card check. Pristine stock is the erase-free clear_bootflag, run only after a
 *      card-less stock boot has been observed (docs/RECOVERY_PAYLOADS_30D.md §5).
 *   4. Verifies rc == 0, all 16 flag bytes directly (closing Canon's DF2 8-byte
 *      verify gap), and all 8,176 remaining sector-0 bytes erased to 0xFF (closing
 *      Canon's DF2 unchecked erase).
 *   5. Signals outcome unambiguously without timers: CF powered down; CF lamp OFF
 *      on verified repair, CF lamp steadily ON on refusal or verification failure.
 *
 * M4 persistent-write image: offline-verified only, NOT authorized for hardware.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdint.h>

#define FLASH_SECTOR0    0xF8000000u
#define SECTOR0_WORDS    (0x2000u / 4u)
#define GPIO_BASE        0xC0220000u

#define FN_FLASH_POLL    0x10162Cu
#define FN_FLASH_ERASE   0x101740u
#define FN_BYPASS_PROG   0x1017BCu
#define FN_BYPASS_ON     0x1017CCu
#define FN_BYPASS_OFF    0x1017F4u
#define FN_FLASH_EN      0x101BACu
#define FN_FLASH_DIS     0x101BD0u
#define FN_FLAG_WRITE    0x103A50u
#define FN_FLAG_READ     0x103B40u

typedef int  (*flag_write_fn)(int region, const void *buf);
typedef void (*flag_read_fn)(int region, void *buf);

static inline uint32_t rd32(uint32_t addr)
{
    return *(const volatile uint32_t *)addr;
}

static inline void wr32(uint32_t addr, uint32_t val)
{
    *(volatile uint32_t *)addr = val;
}

static void cf_power_down(void)
{
    /* Mode 1 exit (0x101CA8): power down CF interface */
    wr32(GPIO_BASE + 0x84u, 0u);
    wr32(GPIO_BASE + 0x88u, 0x40u);
}

static __attribute__((noreturn)) void halt_status(int ok)
{
    uint32_t v;

    cf_power_down();
    v = rd32(GPIO_BASE + 0xA0u);
    if (ok)
        v &= ~2u;   /* CF lamp OFF: verified repair */
    else
        v |= 2u;    /* CF lamp ON: refusal or verify failure */
    wr32(GPIO_BASE + 0xA0u, v);
    for (;;)
        __asm__ volatile ("");
}

static int stage2_verified(void)
{
    static const struct {
        uint32_t addr;
        uint32_t word0;
    } sig[] = {
        { FN_FLASH_POLL,  0xE92D41F0u },
        { FN_FLASH_ERASE, 0xE92D4010u },
        { FN_BYPASS_PROG, 0xE3A020A0u },
        { FN_BYPASS_ON,   0xE3A0033Eu },
        { FN_BYPASS_OFF,  0xE3A0033Eu },
        { FN_FLASH_EN,    0xE3A00103u },
        { FN_FLASH_DIS,   0xE3A01000u },
        { FN_FLAG_WRITE,  0xE92D41F0u },
        { FN_FLAG_READ,   0xE52DE004u },
    };
    unsigned i;

    for (i = 0; i < sizeof(sig) / sizeof(sig[0]); i++) {
        if (rd32(sig[i].addr) != sig[i].word0)
            return 0;
    }
    return 1;
}

void recovery_main(void)
{
    uint32_t cur[4];
    uint32_t want[4];
    int rc;
    unsigned i;

    if (!stage2_verified())
        halt_status(0);

    ((flag_read_fn)FN_FLAG_READ)(0, cur);

    /* Refuse with 0 flash writes unless an actual RAM-exec tear is present */
    if (cur[2] == 0xFFFFFFFFu || rd32(FLASH_SECTOR0 + 8u) != cur[2])
        halt_status(0);

    want[0] = 0u;
    want[1] = 0xFFFFFFFFu;   /* bootflag kept set: the marked-card path stays open */
    want[2] = 0xFFFFFFFFu;
    want[3] = 0xFFFFFFFFu;

    rc = ((flag_write_fn)FN_FLAG_WRITE)(0, want);
    if (rc != 0)
        halt_status(0);

    /* Full 16-byte flag verification (closes Canon DF2 8-byte verify gap) */
    for (i = 0; i < 4u; i++) {
        if (rd32(FLASH_SECTOR0 + i * 4u) != want[i])
            halt_status(0);
    }

    /* Full 8 KiB sector-0 erase verification (closes Canon DF2 unchecked erase) */
    for (i = 4u; i < SECTOR0_WORDS; i++) {
        if (rd32(FLASH_SECTOR0 + i * 4u) != 0xFFFFFFFFu)
            halt_status(0);
    }

    halt_status(1);
}
