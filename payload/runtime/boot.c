/* boot.c — restart Canon's firmware with the Silver Lantern task attached.
 *
 * No ROM is patched. We replay the 30D's own boot:
 *   cold-boot .data copy (ROM routine) -> a RAM clone of usrInit with exactly two
 *   changes: (1) kernelInit's memPoolEnd = sysMemTop() - 8 KB, which reserves our
 *   image's RAM [0x17E000,0x180000) so VxWorks never allocates it; (2) kernelInit's
 *   root routine = sl_root, which calls Canon's usrRoot unchanged and, when it
 *   returns (Canon app started), creates our task.
 * The ROM words the integrity gate covers are verified before use; on any mismatch we never
 * start the firmware and just signal on the CF lamp (still volatile: power-cycle = stock).
 * SL_NATIVE_ENTRY (route B, payload/autoload) runs with the loader's caches on: the clone is
 * cleaned to memory before it is executed and usrInit gets the ROM's start type (R-63), and a
 * refusal holds the lamp on instead of blinking it from an uncalibrated loop. Without it (the
 * historical payload/runtime and payload/startup builds) those paths are unchanged.
 * Every build (docs/NATIVE_STARTUP_REVIEW_30D.md): CreateTask's result is read as Canon reads
 * it (task object, or an odd error code), the root task never runs SL code, and once Canon
 * runs the lamp is driven only through Canon's own routines as a non-holding user.
 * GPLv2. Part of Silver Lantern. */
#include "rom30d.h"

extern uint32_t _bss_start[], _bss_end[];
void sl_task(void *arg);

#define msleep(ms) ((int (*)(int))ROM_msleep)(ms)
#define CLONE_WORDS ((ROM_USRINIT_END - ROM_USRINIT) / 4)
static uint32_t usrinit_clone[CLONE_WORDS] __attribute__((aligned(32)));

/* Before Canon runs, the lamp is ours alone: a plain read-modify-write of bit 1. */
static void lamp(int on) { uint32_t v = MEM(LED_CF); MEM(LED_CF) = on ? (v | 2) : (v & ~2u); }

#ifdef SL_NATIVE_ENTRY
/* Refuse to boot: the CF lamp held on, the LCD blank, forever. Nothing is started, nothing
 * written. A held lamp needs no timing; a busy-wait blink would run with the loader's caches on,
 * an estimated order of magnitude faster than in the uncached historical builds (R-77). */
static void __attribute__((noreturn)) refuse(void) {
    lamp(1);
    for (;;) ;
}
#else
static void spin(int n) { volatile int i; for (i = 0; i < n * 100000; i++) ; }

/* Refuse to boot: fast double-blink forever. Nothing is started, nothing written. */
static void __attribute__((noreturn)) refuse(void) {
    for (;;) { lamp(1); spin(5); lamp(0); spin(5); lamp(1); spin(5); lamp(0); spin(40); }
}
#endif

/* Once usrRoot has returned the lamp is Canon's. Its routines keep a hold word [0xD254]: a
 * holder passes 1, and "off" with 0 leaves the lamp lit while a hold is set. SL passes 0 to
 * both, as a non-holding user, so it never darkens the lamp during a Canon card access. */
typedef void (*lamp_fn)(int hold);
static void canon_blink(int n) {
    int i;
    for (i = 0; i < n; i++) {
        ((lamp_fn)ROM_CFLampOn)(0);  msleep(200);
        ((lamp_fn)ROM_CFLampOff)(0); msleep(200);
    }
}

typedef void (*root_fn)(uint32_t, uint32_t);

/* The diagnostic build keeps the historical 0x19 / stack 0 values. The normal-startup
 * build overrides both: priority 30 is below every shooting, GUI and watchdog task, and
 * 0x1000 is the smallest stack the coexistence policy has been gated against. */
#ifndef SL_TASK_PRIO
#define SL_TASK_PRIO 0x19
#endif
#ifndef SL_TASK_STACK
#define SL_TASK_STACK 0
#endif

/* Runs as Canon's tRootTask, which kernelInit creates at priority 0 (0xFFB3B22C). After the
 * signal it returns, so the root task ends as it does on a stock boot: SL code never runs at
 * the root's priority, whether or not CreateTask succeeded. */
void sl_root(uint32_t pool_start, uint32_t pool_size) {
    ((root_fn)ROM_USRROOT)(pool_start, pool_size);   /* Canon boot, unchanged */
    msleep(1000);
    int (*create)(const char *, int, int, void (*)(void *), void *) = (void *)ROM_CreateTask;
    int rc = create("SilverLantern", SL_TASK_PRIO, SL_TASK_STACK, sl_task, 0);
    canon_blink(CANON_TASK_CREATED(rc) ? 1 : 2);    /* 1 = task created, 2 = not created */
}

static int is_branch(uint32_t w) { return (w >> 28) != 0xF && ((w >> 25) & 7) == 5; }

void __attribute__((noreturn)) sl_boot_c(void) {
    uint32_t *p;
    for (p = _bss_start; p < _bss_end; p++) *p = 0;

    /* integrity: this must be the 30D 1.0.6 usrInit and CF-lamp routines we analysed */
    if (MEM(USRINIT_MOVR3R0_AT) != USRINIT_MOVR3R0 ||
        MEM(USRINIT_LDRROOT_AT) != USRINIT_LDRROOT ||
        MEM(USRINIT_ROOTLIT_AT) != ROM_USRROOT ||
        MEM(ROM_CFLampOn) != CFLAMP_ON_W0 || MEM(CFLAMP_ON_LIT_AT) != CFLAMP_HOLD ||
        MEM(ROM_CFLampOff) != CFLAMP_OFF_W0 || MEM(CFLAMP_OFF_LIT_AT) != CFLAMP_HOLD ||
        (uint32_t)_bss_end > ROM_SYSMEMTOP)
        refuse();

    /* cold-boot .data copy, using Canon's own routine (as ROM 0xFF81008C does) */
    ((void (*)(uint32_t, uint32_t, uint32_t))ROM_DMA_COPY)(ROM_DATA_SRC, ROM_DATA_DST, ROM_DATA_LEN >> 2);

    /* clone usrInit; re-target every branch that leaves the copied range */
    uint32_t i, dst = (uint32_t)usrinit_clone;
    for (i = 0; i < CLONE_WORDS; i++) {
        uint32_t src = ROM_USRINIT + 4 * i, w = MEM(src);
        if (is_branch(w)) {
            int32_t off = (int32_t)(w << 8) >> 6;           /* sign-extended byte offset */
            uint32_t target = src + 8 + off;
            if (target < ROM_USRINIT || target >= ROM_USRINIT_END) {
                int32_t noff = (int32_t)(target - (dst + 4 * i + 8));
                if (noff < -0x2000000 || noff >= 0x2000000) refuse();
                w = (w & 0xFF000000u) | (((uint32_t)noff >> 2) & 0x00FFFFFFu);
            }
        }
        usrinit_clone[i] = w;
    }
    usrinit_clone[(USRINIT_MOVR3R0_AT - ROM_USRINIT) / 4] = USRINIT_SUBR3_RESV;
    usrinit_clone[(USRINIT_ROOTLIT_AT - ROM_USRINIT) / 4] = (uint32_t)sl_root;

#ifdef SL_NATIVE_ENTRY
    /* Route B keeps the loader's write-back caches (payload/autoload/entry.S, R-63): the clone
     * was written through the D-cache, so clean its lines to memory, drain the write buffer and
     * invalidate the I-cache before running it (ARM946E-S c7, as the 30D bootloader does). */
    for (i = dst & ~31u; i < dst + sizeof usrinit_clone; i += 32)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"(i) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\tmcr p15, 0, %0, c7, c5, 0" : : "r"(0) : "memory");
    ((void (*)(uint32_t))dst)(ROM_START_TYPE);       /* what the ROM passes at 0xFF81008C */
#else
    /* caches are off (warm-reset block), so the clone is executable as written */
    ((void (*)(int))dst)(2);                         /* historical value; the ROM passes ROM_START_TYPE */
#endif
    refuse();                                        /* unreachable */
}
