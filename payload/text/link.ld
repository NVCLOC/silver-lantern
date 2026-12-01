/* link.ld -- Silver Lantern text blob. Placed in the FIR right after the 0x18-byte data index
 * (file offset 0x104A00, RAM 0x904A00): inside the range Canon's own 1.0.6 FIR occupies while
 * its flasher runs. Everything, including .data/.bss, is emitted into the blob. GPLv2. */
ENTRY(sl_draw)
SECTIONS
{
    . = 0x00904A00;
    .blob : {
        KEEP(*(.text.sl_entry))
        *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON)
        . = ALIGN(4);
    }
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) *(.note*) }
}
