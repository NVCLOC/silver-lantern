ENTRY(q7_entry)
SECTIONS {
    . = 0;
    .text : { *(.text.q7_entry) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(8);
    image_end = .;
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
    . = ALIGN(8);
    memory_end = .;
    /DISCARD/ : { *(.debug*) *(.comment) *(.note*) *(.ARM.exidx*) *(.ARM.extab*) }
}
