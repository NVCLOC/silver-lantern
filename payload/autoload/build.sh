#!/bin/bash
# Build the Silver Lantern autoload image (route B: AUTOEXEC.BIN at normal power-on).
#
# The image is linked in the 8 KB reserve at 0x0017E000 and is loaded by the bootloader at
# the sibling AUTOEXEC base (0x00800000); entry.S relocates it with memmove semantics, so
# the load base is not baked in. The task body is the real coexistence policy
# (../../runtime/sl_coexist.c), exactly as in payload/startup.
#
# Env: OUT (default /tmp/sl_autoload), CROSS (default arm-none-eabi-).
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-/tmp/sl_autoload}; mkdir -p "$OUT"
CFLAGS="-march=armv5te -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib \
-Wall -Wextra -fno-builtin -fno-stack-protector -fno-common \
-DSL_TASK_PRIO=30 -DSL_TASK_STACK=0x1000"
INC="-I../runtime -I../../runtime -I../../gui -I../../engine/src -I../text"

${CROSS}gcc $CFLAGS $INC -c entry.S                 -o "$OUT/entry.o"
${CROSS}gcc $CFLAGS $INC -c ../runtime/boot.c       -o "$OUT/boot.o"
${CROSS}gcc $CFLAGS $INC -c ../startup/task.c       -o "$OUT/task.o"
${CROSS}gcc $CFLAGS $INC -c ../../runtime/sl_coexist.c -o "$OUT/coexist.o"
${CROSS}gcc $CFLAGS $INC -c ../../gui/sl_gui_display.c -o "$OUT/display.o"

( cd "$OUT" && ${CROSS}gcc -nostdlib -Wl,-T,"$OLDPWD/link.ld" \
    entry.o boot.o task.o coexist.o display.o -o sl_autoload.elf -lgcc )
${CROSS}objcopy -O binary "$OUT/sl_autoload.elf" "$OUT/sl_autoload.bin"
${CROSS}nm -n "$OUT/sl_autoload.elf" > "$OUT/sl_autoload.syms"

grep -E " (_start|sl_entry|sl_root|sl_boot_c|sl_task|_image_end|_bss_start|_bss_end|sl_start_cx|sl_start_pf_calls|sl_start_state)$" \
    "$OUT/sl_autoload.syms" || true

# The link base, the entry points and the reserve are hard requirements.
start=$(${CROSS}nm "$OUT/sl_autoload.elf" | awk '$3=="_start"{print $1}')
[ "$start" = "0017e000" ] || { echo "ERROR: _start=$start, expected 0017e000" >&2; exit 1; }
word0=$(od -An -tx4 -N4 "$OUT/sl_autoload.bin" | tr -d ' \n')
[ "$word0" = "ea00000e" ] || { echo "ERROR: entry word $word0 is not 'b sl_entry'" >&2; exit 1; }
SZ=$(${CROSS}size "$OUT/sl_autoload.elf" | awk 'NR==2{print $1+$2+$3}')
echo "image footprint: $SZ B (8 KB reserve)"
if [ "$SZ" -gt 8192 ]; then echo "ERROR: image ${SZ} B exceeds 8192 B reserve" >&2; exit 1; fi
ls -l "$OUT/sl_autoload.bin"
