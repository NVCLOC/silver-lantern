/* Freestanding entry point: no C library, no crt0, no semihosting.
 *
 * The loader provides the image (qemu-arm user mode in verification).  _start switches to
 * the declared static stack, zeroes .bss, fills the stack guard, runs ft_main and leaves
 * through the verification exit (Linux syscall under qemu; a camera build supplies its own
 * exit).  .data is placed by the loader at its link address; nothing is copied by crt0.
 *
 * GPLv2. Part of Silver Lantern.
 */
    .syntax unified
    .arm
    .section .text.start, "ax", %progbits
    .global _start
    .type   _start, %function
_start:
    ldr     sp, =__stack_top          /* the runtime's declared stack, not the host's */

    ldr     r0, =__bss_start          /* zero .bss */
    ldr     r1, =__bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b

    ldr     r0, =__stack_guard_start  /* canary below the stack */
    ldr     r1, =__stack_guard_end
    ldr     r2, =0xA5A5A5A5
2:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     2b

    bl      ft_main
    mov     r7, #1                    /* exit(code): verification only */
    svc     #0
3:  b       3b

    .ltorg
    .size   _start, . - _start
