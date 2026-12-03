/* disarm.c -- M4 offline-verified erase-free update-marker disarm AUTOEXEC.BIN (EOS 30D 1.0.6).
 *
 * Exit for the one Q2 enabler tear that a marked card can reach and repair_ramexec refuses:
 * power lost after the enabler's sector-0 erase and before its first program (or inside the
 * erase, leaving words 0-2 erased). Sector 0 then reads marker -1, bootflag -1, RAM-exec -1.
 * A card-less power-on enters bootloader update mode (needs Canon's FIR and B-R2); a marked
 * card boots first (stage 1 checks the card whenever the bootflag is -1). This image programs
 * the marker word [0xF8000000] to 0 with 1 -> 0 halfword unlock-bypass programming via the
 * resident stage-2 primitives, the same calls as clear_bootflag. The result is flagged stock
 * {0, -1, -1, -1}: the state the enabler was writing.
 *
 * ZERO sector erases. Every power loss leaves the marker -1 (state unchanged, run again) or
 * != -1 (disarmed); words 1-3 and bytes 16..8191 are never addressed.
 *
 * Use it only after a Q2 enabler session (the main firmware was not written). After an
 * interrupted official Canon update, the armed marker is Canon's way back: use Canon's FIR
 * (docs/Q2_BOOTFLAG_ENABLER_30D.md).
 *
 * Safety invariants:
 *   1. Verifies the first instruction words of the resident stage-2 primitives; refuses with
 *      0 flash writes on mismatch.
 *   2. Requires exactly marker -1, bootflag -1, RAM-exec -1; refuses with 0 flash writes on
 *      any other state.
 *   3. FLASH_EN/BYPASS_ON/PROG x2/BYPASS_OFF/(0x00F0 on DQ5)/FLASH_DIS, as clear_bootflag.
 *   4. CF powered down; CF lamp OFF on a verified disarm, steadily ON on refusal or failure.
 *
 * M4 persistent-write image: offline-verified only, NOT authorized for hardware.
 * Derived from clear_bootflag/clear.c, kept as a separate file so that image stays
 * byte-identical. GPLv2. Part of Silver Lantern.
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
        v &= ~2u;   /* CF lamp OFF: verified disarm */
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

    /* Exact precondition: marker -1, bootflag -1, RAM-exec -1 (the enabler's erased sector) */
    if (w0 != 0xFFFFFFFFu || w1 != 0xFFFFFFFFu || w2 != 0xFFFFFFFFu)
        halt_status(0);

    /* Erase-free 1 -> 0 halfword programming of [0xF8000000..0xF8000003] := 0 */
    ((void_fn)FN_FLASH_EN)();
    ((void_fn)FN_BYPASS_ON)();
    r1 = ((bypass_prog_fn)FN_BYPASS_PROG)(FLASH_SECTOR0 + 0u, 0u);
    r2 = (r1 == 0) ? ((bypass_prog_fn)FN_BYPASS_PROG)(FLASH_SECTOR0 + 2u, 0u) : 1;
    ((void_fn)FN_BYPASS_OFF)();
    if (r1 != 0 || r2 != 0)
        wr16(FLASH_SECTOR0, 0x00F0u);   /* read-array reset after DQ5 failure */
    ((void_fn)FN_FLASH_DIS)();

    if (r1 != 0 || r2 != 0)
        halt_status(0);

    /* Verify word 0 is 0 and words 1, 2, 3 are unchanged */
    if (rd32(FLASH_SECTOR0 + 0u) != 0u ||
        rd32(FLASH_SECTOR0 + 4u) != w1 ||
        rd32(FLASH_SECTOR0 + 8u) != w2 ||
        rd32(FLASH_SECTOR0 + 12u) != w3)
        halt_status(0);

    halt_status(1);
}
