/* entry.S -- Silver Lantern autoload entry (route B: AUTOEXEC.BIN at normal power-on).
 *
 * The DIGIC II bootloader loads AUTOEXEC.BIN as a raw ARM binary at 0x00800000 and jumps to
 * offset 0 (sibling evidence: ML 5Dc/400D/30D-era notes; the 30D bootloader itself is not in
 * any image this project holds). This image is linked at SL_RESV_BASE (0x0017E000), so it
 * must be position-independent until it has copied itself to its link address.
 *
 * Entry points, all deliberately harmless:
 *   0x00  b sl_entry        the observed AUTOEXEC convention (jump to offset 0)
 *   0x30  b sl_entry        the FIR header convention, if a loader jumps past a 0x30 header
 *   0x40  sl_entry          direct entry
 * Executing any address in 0x04..0x3F simply falls through the zero words to one of those.
 *
 * Steps:
 *   1. Canon's own warm-reset block, transcribed from ROM 0xFF81017C..0xFF810244:
 *      caches/MPU off, drain+invalidate, TCM regions, SVC + IRQ/FIQ off, mask all interrupt
 *      sources (0xC0200000), peripheral clock reset.
 *   2. Copy this image to its link address with memmove semantics (the load base is not
 *      assumed; a load below or above the link address must both work).
 *   3. sp = 0x1900 exactly like the ROM, jump to sl_boot_c (boot.c).
 *
 * No store targets flash, NVRAM or the bootflag. GPLv2. Part of Silver Lantern. */
    .section .entry,"ax"
    .arm
    .globl _start
_start:
    b       sl_entry                /* 0x00: observed AUTOEXEC entry */
    .space  0x2C                    /* 0x04..0x2F */
    b       sl_entry                /* 0x30: FIR-style code offset */
    .space  0x0C                    /* 0x34..0x3F */

sl_entry:                           /* 0x40 */
    /* 1. Canon warm-reset state (ROM 0xFF81017C..) */
    mov     r1, #0x78
    mcr     p15, 0, r1, c1, c0, 0
    mov     r1, #0
    mcr     p15, 0, r1, c7, c10, 4
    mcr     p15, 0, r1, c7, c5, 0
    mcr     p15, 0, r1, c7, c6, 0
    mrc     p15, 0, r1, c9, c1, 0
    mov     r2, #0x40000000
    orr     r1, r2, #6
    mcr     p15, 0, r1, c9, c1, 0
    mrc     p15, 0, r1, c9, c1, 1
    orr     r1, r1, #6
    mcr     p15, 0, r1, c9, c1, 1
    mrs     r1, cpsr
    bic     r1, r1, #0x3f
    orr     r1, r1, #0xd3
    msr     cpsr_fc, r1
    ldr     r2, =0xC0200000
    mvn     r1, #0
    str     r1, [r2, #0x10c]
    str     r1, [r2, #0x0c]
    str     r1, [r2, #0x1c]
    str     r1, [r2, #0x2c]
    str     r1, [r2, #0x3c]
    str     r1, [r2, #0x4c]
    str     r1, [r2, #0x5c]
    str     r1, [r2, #0x6c]
    str     r1, [r2, #0x7c]
    str     r1, [r2, #0x8c]
    str     r1, [r2, #0x9c]
    str     r1, [r2, #0xac]
    str     r1, [r2, #0xbc]
    str     r1, [r2, #0xcc]
    str     r1, [r2, #0xdc]
    str     r1, [r2, #0xec]
    str     r1, [r2, #0xfc]
    ldr     r1, =0xC0400000
    ldr     r2, [r1, #4]
    orr     r2, r2, #2
    str     r2, [r1, #4]
    mov     r3, #0xf
1:  mov     r0, r0
    sub     r3, r3, #1
    cmp     r3, #0
    bne     1b
    ldr     r1, =0xC0400000
    ldr     r2, =0x00430005
    str     r2, [r1, #8]
    ldr     r0, =0xC0400000
    ldr     r1, =0x00430005
    str     r1, [r0, #8]
    mov     r0, #0xC0000000
    ldr     r1, =0xD9C50000
    str     r1, [r0, #0x10]

    /* 2. Relocate this image to its link address.  r0 = load base, r1 = link base,
     *    r2 = image end.  Forward copy when link <= load; backward copy otherwise, so a
     *    load base that overlaps the destination cannot corrupt unread source words. */
    adr     r0, _start
    ldr     r1, =_start
    ldr     r2, =_image_end
    cmp     r1, r0
    beq     3f                      /* already at the link address */
    bhi     2f                      /* link > load: copy downward */
    /* forward copy: [r0,r2) -> [r1,...) */
1:  ldr     r3, [r0], #4
    str     r3, [r1], #4
    cmp     r1, r2
    blo     1b
    b       3f
    /* backward copy: last word first */
2:  sub     r3, r2, r1              /* size in bytes */
    add     r0, r0, r3              /* src end */
    mov     r1, r2                  /* dst end */
    ldr     r12, =_start            /* dst start */
4:  ldr     r3, [r0, #-4]!
    str     r3, [r1, #-4]!
    cmp     r1, r12
    bhi     4b

    /* 3. ROM-identical stack, then C at its link address */
3:  ldr     sp, =0x00001900
    mov     fp, #0
    ldr     pc, =sl_boot_c
    .ltorg
