/* link_800000.ld -- mode-6 AUTOEXEC.BIN utility linked directly at 0x00800000.
 * Used by non-resident Q3 passthrough and M4 recovery/clear images.
 * GPLv2. Part of Silver Lantern. */
ENTRY(_start)
SECTIONS
{
    . = 0x00800000;
    .entry : { *(.entry) }
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(4);
    _image_end = .;
    .bss : { _bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .; }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.note*) }
}
