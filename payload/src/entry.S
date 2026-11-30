/* entry.S — first bytes of the custom FIR "flasher". The bootloader loads this
 * image to 0x00800000 and jumps to offset 0 (see HARDWARE_MAP §3). We set up our
 * own stack (the bootloader does not leave a usable one) and call the C diagnostic.
 * GPLv2. Part of Silver Lantern. */
    .text
    .globl _start
    .globl start
start:
_start:
    b       _setup

_setup:
    mrs     r0, cpsr            /* mask IRQ+FIQ: CPU-only, touches no peripheral; keeps */
    orr     r0, r0, #0xC0       /* the OS/ISRs off our stack while the blink loop runs  */
    msr     cpsr_c, r0
    ldr     sp, =0x00810000     /* stack in the flasher RAM region, 64 KB above our code */
    mov     fp, #0
    bl      sl_diag_main        /* never returns */
_hang:
    b       _hang
