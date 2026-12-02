/* rom30d.h — EOS 30D fw 1.0.6 addresses used by the Silver Lantern runtime.
 * Every entry is [RE] from the decrypted 1.0.6 ROM (see HARDWARE_MAP.md "Runtime boot").
 * GPLv2. Part of Silver Lantern. */
#ifndef ROM30D_H
#define ROM30D_H
#include <stdint.h>

/* --- boot path ------------------------------------------------------------- */
#define ROM_DMA_COPY        0xFF8100BCu /* (src,dst,words) cold-boot .data copy        */
#define ROM_DATA_SRC        0xFFB58FD0u /* .data image in ROM                          */
#define ROM_DATA_DST        0x00001900u /* .data in RAM                                */
#define ROM_DATA_LEN        0x0000D5F0u /* bytes                                       */
#define ROM_USRINIT         0xFF810B6Cu /* usrInit(bootType)                           */
#define ROM_START_TYPE      0xC0000000u /* r0 at usrInit on the cold path: the IO base set
                                           at 0xFF810054/60 overwrites the 2 (LC2)      */
#define ROM_USRINIT_END     0xFF810C64u /* end of usrInit incl. literal pool           */
#define ROM_USRROOT         0xFF810A10u /* usrRoot(memPoolStart, memPoolSize); returns */
#define ROM_SYSMEMTOP       0x00180000u /* sysMemTop() result (.data 0x1994 = 0)       */

/* words we expect in usrInit before patching (refuse to boot on mismatch) */
#define USRINIT_MOVR3R0_AT  0xFF810C0Cu /* mov r3, r0  (memPoolEnd = sysMemTop())      */
#define USRINIT_MOVR3R0     0xE1A03000u
#define USRINIT_LDRROOT_AT  0xFF810C18u /* ldr r0, [pc,#0x40]  (rootRtn)               */
#define USRINIT_LDRROOT     0xE59F0040u
#define USRINIT_ROOTLIT_AT  0xFF810C60u /* literal = usrRoot                           */
#define USRINIT_SUBR3_RESV  0xE2403A02u /* sub r3, r0, #0x2000   -> reserve 8 KB       */

/* our reserved RAM: [ROM_SYSMEMTOP - 8K, ROM_SYSMEMTOP) — see link.ld.
 * Test A (64 KB) booted our task but Canon's app never came up: likely VxWorks pool
 * exhaustion (pool is only ~1.3 MB), so the reservation is now 8 KB. */
#define SL_RESV_BASE        0x0017E000u

/* --- Canon services (call only after usrRoot has returned) ---------------- */
#define ROM_CreateTask      0xFFB171C0u /* (name, prio 1..32, stack, entry, arg) -> the new
                                           task object, or odd 3 (bad argument) / 5 (no
                                           memory, not created): 0xFFB171F8, 0xFFB1725C,
                                           0xFFB17320, 0xFFB17380; Canon's callers test bit 0 */
#define CANON_TASK_CREATED(rc) ((rc) != 0 && ((uint32_t)(rc) & 1u) == 0)
#define ROM_CFLampOn        0xFFACD70Cu /* (hold) bit 1 of LED_CF on; hold 1 also sets the
                                           hold word, as Canon's own long accesses do       */
#define ROM_CFLampOff       0xFFACD6D0u /* (hold) hold 1 clears the hold word; bit 1 is
                                           cleared only while the hold word is 0            */
#define CFLAMP_ON_W0        0xE3A020A0u /* first word of each routine (mov rN, #0xA0)      */
#define CFLAMP_OFF_W0       0xE3A010A0u
#define CFLAMP_ON_LIT_AT    0xFFACD734u /* both literals name the hold word                */
#define CFLAMP_OFF_LIT_AT   0xFFACD708u
#define CFLAMP_HOLD         0x0000D254u
#define ROM_msleep          0xFFB21D50u /* (ms) -> taskDelay                           */
#define ROM_FIO_Remove      0xFFAAEBC4u /* (name)            Canon wrapper, CFTestTask */
#define ROM_FIO_Create      0xFFAAEBB4u /* (name) -> fd<0 err                          */
#define ROM_FIO_Write       0xFFAAEBF4u /* (fd, buf, len) -> len                       */
#define ROM_FIO_Close       0xFFAAEC00u /* (fd)                                        */

/* --- hardware ---------------------------------------------------------------- */
#define LED_CF              0xC02200A0u /* [EXEC] bit 1 = CF access lamp; after Canon
                                           starts, only through ROM_CFLampOn/Off with
                                           hold 0, so Canon's hold is honoured            */
#define DISP_REGS           0xC0F14000u /* DispCon register block (from .data table)   */

#define MEM(a) (*(volatile uint32_t *)(a))
#endif
