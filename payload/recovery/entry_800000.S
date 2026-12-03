/* entry_800000.S -- mode-6 AUTOEXEC.BIN entry stub for offline-verified recovery
 * utilities linked at 0x00800000. Keeps stage 1's c1/c9 and stage 2's DTCM stack
 * (aligned down to 8 B for ARM EABI), clears .bss, and calls recovery_main().
 * GPLv2. Part of Silver Lantern. */
    .section .entry,"ax"
    .arm
    .globl _start
_start:
    b       sl_entry                /* 0x00: AUTOEXEC.BIN entry */
    .space  0x2C                    /* 0x04..0x2F */
    b       sl_entry                /* 0x30: FIR-style code offset */
    .space  0x0C                    /* 0x34..0x3F */

sl_entry:                           /* 0x40 */
    msr     cpsr_c, #0xd3           /* SVC, IRQ/FIQ masked; c1/c9 untouched */
    bic     sp, sp, #7              /* 8-byte align stage 2's DTCM stack */
    mov     fp, #0
    ldr     r0, =_bss_start
    ldr     r1, =_bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b
    bl      recovery_main
    b       .
    .ltorg
