#!/bin/bash
# Build the Silver Lantern runtime FIR (test A). Needs arm-none-eabi-gcc.
# Env: OUT (default /tmp/sl_rt), OFFICIAL_DEC, K1, K2 (to package the FIR). GPLv2.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-/tmp/sl_rt}; mkdir -p "$OUT"
DRAW=${DRAW:-1}
CFLAGS="-march=armv5te -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -fno-builtin -fno-stack-protector -fno-common -DSL_DRAW_BANDS=${DRAW}"
${CROSS}gcc $CFLAGS -c entry.S -o "$OUT/entry.o"
${CROSS}gcc $CFLAGS -c boot.c  -o "$OUT/boot.o"
${CROSS}gcc $CFLAGS -c task.c  -o "$OUT/task.o"
( cd "$OUT" && ${CROSS}gcc -nostdlib -Wl,-T,"$OLDPWD/link.ld" entry.o boot.o task.o -o sl_rt.elf -lgcc )
${CROSS}objcopy -O binary "$OUT/sl_rt.elf" "$OUT/sl_rt.bin"
${CROSS}nm -n "$OUT/sl_rt.elf" | grep -E " (_start|sl_boot_c|sl_root|sl_task|_image_end|_bss_start|_bss_end|usrinit_clone)$"
ls -l "$OUT/sl_rt.bin"
# size guard: image (code+data+bss) must fit in the 8 KB reserve
SZ=$(${CROSS}size "$OUT/sl_rt.elf" | awk 'NR==2{print $1+$2+$3}')
if [ "$SZ" -gt 8192 ]; then echo "ERROR: image ${SZ} B exceeds 8192 B reserve" >&2; exit 1; fi
if [ -n "$OFFICIAL_DEC" ]; then
  python3 ../../tools/fir_build.py "$OFFICIAL_DEC" "$OUT/sl_rt.bin" "$K1" "$K2" "$OUT/30D00107.FIR" 1.0.7
fi
