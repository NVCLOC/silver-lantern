/* Freestanding Silver Lantern runtime image: one static ARM ELF, no hosted libc.
 *
 * Layout: code and read-only data first, then initialised data, BSS, an overflow guard
 * and the runtime's own stack.  The image is loaded by qemu-arm user mode in verification
 * and by a loader in a camera build; nothing here is a firmware image.  The stack is a
 * static region so the runtime's stack requirement is a declared, measured resource
 * instead of the emulator's default process stack.
 *
 * GPLv2. Part of Silver Lantern.
 */
ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5);   /* R-X */
    data PT_LOAD FLAGS(6);   /* RW- */
}

SECTIONS
{
    . = 0x00010000;

    .text : ALIGN(4)
    {
        KEEP(*(.text.start))
        *(.text*)
        *(.rodata*)
        *(.glue_7)
        *(.glue_7t)
    } :text

    .ARM.extab : ALIGN(4) { *(.ARM.extab*) } :text
    .ARM.exidx : ALIGN(4) { *(.ARM.exidx*) } :text

    . = ALIGN(8);
    .data :
    {
        __data_start = .;
        *(.data*)
        __data_end = .;
    } :data

    . = ALIGN(8);
    __bss_start = .;
    .bss (NOLOAD) :
    {
        *(.bss*)
        *(COMMON)
    } :data
    . = ALIGN(8);
    __bss_end = .;

    /* A stack overflow must hit a known, checked region before it reaches anything else. */
    . = ALIGN(8);
    __stack_guard_start = .;
    .stack_guard (NOLOAD) : { . += 64; } :data
    __stack_guard_end = .;

    . = ALIGN(8);
    __stack_bottom = .;
    .stack (NOLOAD) : { . += 8192; } :data
    __stack_top = .;

    /DISCARD/ : { *(.comment) *(.note.GNU-stack) }
}
