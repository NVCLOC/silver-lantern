#!/bin/bash
# Build the Silver Lantern normal-startup payload.
#
# The payload reuses the cold-start replay (../runtime/entry.S + ../runtime/boot.c) and adds
# the real coexistence policy (../../runtime/sl_coexist.c) as the task body. It links in the
# 8 KB that the replay reserves at the top of the VxWorks pool.
#
# Env: OUT (default /tmp/sl_startup), CROSS (default arm-none-eabi-).
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-/tmp/sl_startup}; mkdir -p "$OUT"
CFLAGS="-march=armv5te -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib \
-Wall -Wextra -fno-builtin -fno-stack-protector -fno-common \
-DSL_TASK_PRIO=30 -DSL_TASK_STACK=0x1000"
INC="-I../runtime -I../../runtime -I../../gui -I../../engine/src -I../text"

${CROSS}gcc $CFLAGS $INC -c ../runtime/entry.S -o "$OUT/entry.o"
${CROSS}gcc $CFLAGS $INC -c ../runtime/boot.c  -o "$OUT/boot.o"
${CROSS}gcc $CFLAGS $INC -c task.c             -o "$OUT/task.o"
${CROSS}gcc $CFLAGS $INC -c ../../runtime/sl_coexist.c -o "$OUT/coexist.o"
# The policy writes the one display authority (gui/sl_gui_display.c, 4b97028).
${CROSS}gcc $CFLAGS $INC -c ../../gui/sl_gui_display.c -o "$OUT/display.o"

( cd "$OUT" && ${CROSS}gcc -nostdlib -Wl,-T,"$OLDPWD/../runtime/link.ld" \
    entry.o boot.o task.o coexist.o display.o -o sl_startup.elf -lgcc )
${CROSS}objcopy -O binary "$OUT/sl_startup.elf" "$OUT/sl_startup.bin"
${CROSS}nm -n "$OUT/sl_startup.elf" > "$OUT/sl_startup.syms"

cat "$OUT/sl_startup.syms" | grep -E " (_start|sl_root|sl_boot_c|sl_task|_image_end|_bss_start|_bss_end|sl_start_cx|sl_start_pf_calls|sl_start_state)$" || true
SZ=$(${CROSS}size "$OUT/sl_startup.elf" | awk 'NR==2{print $1+$2+$3}')
echo "image footprint: $SZ B (8 KB reserve)"
if [ "$SZ" -gt 8192 ]; then echo "ERROR: image ${SZ} B exceeds 8192 B reserve" >&2; exit 1; fi
ls -l "$OUT/sl_startup.bin"
