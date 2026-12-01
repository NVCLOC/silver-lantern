/* link_input.ld -- Silver Lantern input blob (keytest). Same placement as link.ld (RAM 0x904A00,
 * right after the FIR data index), but the blob starts with two words that the packager
 * (tools/sl_input_fir.py) reads to patch the flasher: the dialog draw callback and the message-task
 * case-7 hook. link.ld and the verified text blob are unchanged. GPLv2. */
ENTRY(sl_draw)
SECTIONS
{
    . = 0x00904A00;
    .blob : {
        LONG(sl_draw) LONG(sl_msg7)
        *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON)
        . = ALIGN(4);
    }
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) *(.note*) }
}
