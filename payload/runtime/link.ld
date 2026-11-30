/* link.ld — runtime image lives in the 8 KB that boot.c removes from the VxWorks
 * pool: [0x17E000, 0x180000). entry.o first. GPLv2. Part of Silver Lantern. */
ENTRY(_start)
SECTIONS
{
    . = 0x0017E000;
    .text : { entry.o(.text) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(4);
    _image_end = .;
    .bss : { _bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .; }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.note*) }
}
