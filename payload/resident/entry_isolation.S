/* entry_isolation.S — minimal: jump to Canon's reset vector, NO cache fake, NO ROM writes.
 * Isolates whether jumping to 0xFF810000 from the FIR context works at all. GPLv2. */
    .text
    .globl _start
_start:
    b       real_entry
    .space  0xB8
real_entry:
    /* MMIO setup (flasher cstart) */
    ldr     r1, =0xC0400000
    ldr     r2, [r1, #4]
    orr     r2, r2, #2
    str     r2, [r1, #4]
    mov     r3, #0xF
1:  mov     r0, r0
    subs    r3, r3, #1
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
    /* stack */
    ldr     sp, =0x00001900
    /* NO cache fake, NO ROM writes */
    /* jump to Canon's reset vector */
    ldr     pc, =0xFF810000