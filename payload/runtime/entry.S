/* entry.S — Silver Lantern runtime boot. Loaded by the FIR updater at 0x00800000,
 * linked at SL_RESV_BASE (0x0017E000). Steps:
 *  1. Canon's own warm-reset block, transcribed from ROM 0xFF81017C..0xFF810244:
 *     caches/MPU off, drain+invalidate, TCM regions, SVC + IRQ/FIQ off, mask all
 *     interrupt sources (0xC0200000), peripheral clock reset.
 *  2. Canon's cold-boot clock writes (ROM 0xFF810054..0xFF810068).
 *  3. Copy this image to its link address (position-independent loop).
 *  4. sp = 0x1900 exactly like the ROM, jump to sl_boot_c (boot.c).
 * GPLv2. Part of Silver Lantern. */
    .text
    .globl _start
_start:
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
    /* 2. cold-boot clock writes */
    ldr     r0, =0xC0400000
    ldr     r1, =0x00430005
    str     r1, [r0, #8]
    mov     r0, #0xC0000000
    ldr     r1, =0xD9C50000
    str     r1, [r0, #0x10]
    /* 3. relocate: [load _start, +size) -> [link _start, ...) */
    adr     r0, _start
    ldr     r1, =_start
    ldr     r2, =_image_end
2:  ldr     r3, [r0], #4
    str     r3, [r1], #4
    cmp     r1, r2
    blo     2b
    /* 4. ROM-identical stack, then C at its link address */
    ldr     sp, =0x00001900
    mov     fp, #0
    ldr     pc, =sl_boot_c
    .ltorg
