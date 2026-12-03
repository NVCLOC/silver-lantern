/* passthrough.S -- Q3 route-B passthrough AUTOEXEC.BIN (EOS 30D 1.0.6).
 *
 * Offline qualification image (docs/NATIVE_STARTUP_REVIEW_30D.md §8 Q3,
 * docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md §7 step 4a).
 * Zero flash writes, zero RAM writes, zero reserve, zero usrInit clone, zero SL task.
 * Replays mode 1's CF power-down (0x101CA8), verifies 30D 1.0.6 cold-entry + usrInit
 * words (timing-free steady CF-lamp refusal on mismatch), and enters 0xFF810000 with
 * stage 1's c1/c9 untouched. GPLv2. Part of Silver Lantern. */
    .section .entry,"ax"
    .arm
    .globl _start
    .globl sl_entry
    .globl refuse
_start:
    b       sl_entry                /* 0x00: AUTOEXEC.BIN entry */
    .space  0x2C                    /* 0x04..0x2F */
    b       sl_entry                /* 0x30: FIR-style code offset */
    .space  0x0C                    /* 0x34..0x3F */

sl_entry:                           /* 0x40 */
    msr     cpsr_c, #0xd3           /* SVC, IRQ/FIQ masked; c1/c9 untouched */

    /* Mode 1's exit 0x101CA8: power down CF interface identically to stock fallback */
    ldr     r1, =0xC0220000
    mov     r2, #0
    str     r2, [r1, #0x84]
    mov     r2, #0x40
    str     r2, [r1, #0x88]

    /* Verify EOS 30D 1.0.6 cold-entry and usrInit identity words before jumping */
    ldr     r0, =0xFF810000
    ldr     r2, [r0]
    ldr     r3, =0xE3A00002         /* mov r0, #2 */
    cmp     r2, r3
    bne     refuse
    ldr     r2, [r0, #4]
    ldr     r3, =0xEA000012         /* b 0xFF810054 */
    cmp     r2, r3
    bne     refuse
    ldr     r0, =0xFF810C0C
    ldr     r2, [r0]
    ldr     r3, =0xE1A03000         /* mov r3, r0 */
    cmp     r2, r3
    bne     refuse
    ldr     r0, =0xFF810C60
    ldr     r2, [r0]
    ldr     r3, =0xFF810A10         /* usrRoot literal */
    cmp     r2, r3
    bne     refuse

    /* Hand off directly to Canon's unmodified cold start */
    ldr     pc, =0xFF810000

refuse:
    /* Timing-free refusal: CF lamp held lit, LCD blank, IRQ/FIQ masked */
    ldr     r2, [r1, #0xA0]
    orr     r2, r2, #2
    str     r2, [r1, #0xA0]
    b       .
    .ltorg
