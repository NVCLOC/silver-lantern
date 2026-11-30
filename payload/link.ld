/* link.ld — place the diagnostic payload at the FIR flasher load address 0x00800000.
 * entry.o must come first so the bootloader's jump to 0x800000 lands on _start.
 * GPLv2. Part of Silver Lantern. */
ENTRY(_start)
SECTIONS
{
    . = 0x00800000;
    .text : {
        entry.o(.text)
        *(.text*)
    }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    .bss    : { *(.bss*) *(COMMON) }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.note*) }
}
