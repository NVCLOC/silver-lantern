/* link.ld -- autoload image linked into the 8 KB reserve [0x17E000,0x180000).
 *
 * The image is loaded elsewhere (AUTOEXEC.BIN, sibling convention 0x00800000) and copies
 * itself here. `.entry` must be first: it holds the three harmless entry points at offsets
 * 0x00, 0x30 and 0x40, followed by the relocation code. GPLv2. Part of Silver Lantern. */
ENTRY(_start)
SECTIONS
{
    . = 0x0017E000;
    .entry : { *(.entry) }
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(4);
    _image_end = .;
    .bss : { _bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .; }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.note*) }
}
