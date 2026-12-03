/* clear.c -- M4 offline-verified erase-free bootflag clear AUTOEXEC.BIN (EOS 30D 1.0.6).
 *
 * Clears the EOS 30D bootflag word at 0xF8000004 (0xFFFFFFFF -> 0x00000000) using
 * ONLY 1 -> 0 halfword unlock-bypass programming via the resident stage-2 bootloader's
 * own primitives (0x101BAC, 0x1017CC, 0x1017BC, 0x1017F4, 0x101BD0).
 *
 * ZERO sector erases are issued:
 *   - Eliminates the R-62 erase-phase tear window completely.
 *   - Every possible power loss (before write, partial bit clear of halfword 0,
 *     between halfwords, partial bit clear of halfword 1, after write) leaves either
 *     FLAGGED_STOCK (word 1 still 0xFFFFFFFF) or STOCK (word 1 != 0xFFFFFFFF), with
 *     update marker (word 0), RAM-exec flag (word 2), word 3, and bytes 16..8191
 *     untouched.
 *
 * Safety invariants:
 *   1. Verifies the first ARM instruction words of resident stage-2 flash primitives;
 *      refuses with 0 flash writes on mismatch.
 *   2. Requires exact flagged-stock precondition: marker clear (w0 != 0xFFFFFFFF),
 *      bootflag set (w1 == 0xFFFFFFFF), RAM-exec clear (w2 == 0xFFFFFFFF). Refuses
 *      with 0 flash writes on any other state.
 *   3. Wraps bypass programming with FLASH_EN (0x101BAC) and FLASH_DIS (0x101BD0),
 *      exits bypass cleanly via BYPASS_OFF (0x1017F4), issues 0x00F0 read-array reset
 *      if DQ5 reports an error, and verifies both halfwords + untouched neighbor words.
 *   4. Signals outcome unambiguously without timers: CF powered down; CF lamp OFF on
 *      verified clear, CF lamp steadily ON on refusal or verification failure.
 *
 * M4 persistent-write image: offline-verified only, NOT authorized for hardware.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdint.h>

#define FLASH_SECTOR0    0xF8000000u
#define GPIO_BASE        0xC0220000u

#define FN_FLASH_POLL    0x10162Cu
#define FN_BYPASS_PROG   0x1017BCu
#define FN_BYPASS_ON     0x1017CCu
#define FN_BYPASS_OFF    0x1017F4u
#define FN_FLASH_EN      0x101BACu
#define FN_FLASH_DIS     0x101BD0u
#define FN_FLAG_WRITE    0x103A50u
#define FN_FLAG_READ     0x103B40u

typedef void (*void_fn)(void);
typedef int  (*bypass_prog_fn)(uint32_t addr, uint32_t val_u16);

static inline uint32_t rd32(uint32_t addr)
{
    return *(const volatile uint32_t *)addr;
}

static inline void wr32(uint32_t addr, uint32_t val)
{
    *(volatile uint32_t *)addr = val;
}

static inline void wr16(uint32_t addr, uint16_t val)
{
    *(volatile uint16_t *)addr = val;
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
        v &= ~2u;   /* CF lamp OFF: verified erase-free clear */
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
    uint32_t w0, w1, w2, w3;
    int r1, r2;

    if (!stage2_verified())
        halt_status(0);

    w0 = rd32(FLASH_SECTOR0 + 0u);
    w1 = rd32(FLASH_SECTOR0 + 4u);
    w2 = rd32(FLASH_SECTOR0 + 8u);
    w3 = rd32(FLASH_SECTOR0 + 12u);

    /* Exact flagged-stock precondition: marker clear, bootflag -1, RAM-exec -1 */
    if (w0 == 0xFFFFFFFFu || w1 != 0xFFFFFFFFu || w2 != 0xFFFFFFFFu)
        halt_status(0);

    /* Erase-free 1 -> 0 halfword programming of [0xF8000004..0xF8000007] := 0 */
    ((void_fn)FN_FLASH_EN)();
    ((void_fn)FN_BYPASS_ON)();
    r1 = ((bypass_prog_fn)FN_BYPASS_PROG)(FLASH_SECTOR0 + 4u, 0u);
    r2 = (r1 == 0) ? ((bypass_prog_fn)FN_BYPASS_PROG)(FLASH_SECTOR0 + 6u, 0u) : 1;
    ((void_fn)FN_BYPASS_OFF)();
    if (r1 != 0 || r2 != 0)
        wr16(FLASH_SECTOR0, 0x00F0u);   /* read-array reset after DQ5 failure */
    ((void_fn)FN_FLASH_DIS)();

    if (r1 != 0 || r2 != 0)
        halt_status(0);

    /* Verify word 1 is 0 and neighboring words 0, 2, 3 are unchanged */
    if (rd32(FLASH_SECTOR0 + 0u) != w0 ||
        rd32(FLASH_SECTOR0 + 4u) != 0u ||
        rd32(FLASH_SECTOR0 + 8u) != w2 ||
        rd32(FLASH_SECTOR0 + 12u) != w3)
        halt_status(0);

    halt_status(1);
}
