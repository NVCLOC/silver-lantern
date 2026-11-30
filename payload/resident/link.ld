/* link.ld — resident payload loaded by Canon's bootflag at 0x00800000.
 * Runs within Canon's normal boot (cache-hook at 0xFF811328). GPLv2. */
ENTRY(_start)
SECTIONS
{
    . = 0x00800000;
    .text : { entry.o(.text) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(4);
    _image_end = .;
    .bss : { _bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .; }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.note*) }
}