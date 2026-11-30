/* entry.S — resident payload (cache-hook approach, multi-line cache fake).
 * Fixed per Skeptic Review Resident: Bugs A, B, C. GPLv2. */
    .text
    .globl _start
_start:
    b       real_entry
    .space  0xB8
real_entry:                     /* 0x8000BC */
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
    /* zero BSS */
    ldr     r0, =_bss_start
    ldr     r1, =_bss_end
    mov     r2, #0
0:  cmp     r0, r1
    beq     1f
    str     r2, [r0], #4
    b       0b
1:
    /* stack */
    ldr     sp, =0x00001900
    /* disable interrupts */
    mrs     r0, cpsr
    orr     r0, r0, #0xC0
    msr     cpsr_fc, r0
    /* disable I-cache and D-cache (Bug B fix) */
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #0x1000
    bic     r0, r0, #0x0004
    mcr     p15, 0, r0, c1, c0, 0
    /* invalidate I-cache and D-cache all */
    mov     r0, #0
    mcr     p15, 0, r0, c7, c5, 0
    mcr     p15, 0, r0, c7, c6, 0
    /* drain write buffer */
    mcr     p15, 0, r0, c7, c10, #4
    /* enable I-cache and D-cache */
    mrc     p15, 0, r0, c1, c0, 0
    orr     r0, r0, #0x1000
    orr     r0, r0, #0x0004
    mcr     p15, 0, r0, c1, c0, 0
    /* load target lines into cache (read them) */
    ldr     r0, =0xFF81018C
    ldr     r1, [r0]
    ldr     r0, =0xFF810190
    ldr     r1, [r0]
    ldr     r0, =0xFF811328
    ldr     r1, [r0]
    /* write fakes (into cached lines) */
    ldr     r0, =0xFF81018C
    ldr     r1, =0xE1A00000
    str     r1, [r0]
    ldr     r0, =0xFF810190
    str     r1, [r0]
    ldr     r0, =0xFF811328
    ldr     r1, =0xE51FF004        /* Bug A fix: LDR PC,[PC,#-4] */
    str     r1, [r0]
    ldr     r1, =sl_hook
    str     r1, [r0, #4]
    /* drain write buffer */
    mov     r0, #0
    mcr     p15, 0, r0, c7, c10, #4
    /* restore interrupts */
    mrs     r0, cpsr
    bic     r0, r0, #0xC0
    msr     cpsr_fc, r0
    /* jump to Canon's reset vector */
    ldr     pc, =0xFF810000

    .globl sl_hook
sl_hook:
    stmfd   sp!, {r0-r3, ip, lr}
    /* create our task */
    ldr     r0, =sl_task_name
    mov     r1, #0x19
    mov     r2, #0x2000
    ldr     r3, =sl_task
    mov     ip, #0
    str     ip, [sp, #-4]!
    bl      0xFFB171C0             /* CreateTask */
    add     sp, sp, #4
    /* call original CreateTask for "Startup" */
    ldr     r0, =startup_str
    mov     r1, #0x19
    mov     r2, #0x2000
    ldr     r3, =0xFF810F9C
    mov     ip, #0
    str     ip, [sp, #-4]!
    bl      0xFFB171C0             /* CreateTask */
    add     sp, sp, #4
    ldmfd   sp!, {r0-r3, ip, lr}   /* Bug C fix: restore regs */
    add     sp, sp, #4             /* dealloc F's arg slot */
    ldmfd   sp!, {pc}              /* pop saved lr -> pc */

sl_task_name:
    .asciz  "SilverLantern"
startup_str:
    .asciz  "Startup"
    .align  4

    .extern sl_task