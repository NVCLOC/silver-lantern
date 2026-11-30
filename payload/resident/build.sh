#!/bin/bash
# Build the Silver Lantern resident payload (cache-hook approach).
# Env: OUT (default /tmp/sl_res), OFFICIAL_DEC/K1/K2 (optional, to package FIR).
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-/tmp/sl_res}; mkdir -p "$OUT"
CFLAGS="-march=armv5te -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -fno-builtin -fno-stack-protector -fno-common"
${CROSS}gcc $CFLAGS -c entry.S -o "$OUT/entry.o"
${CROSS}gcc $CFLAGS -c task.c  -o "$OUT/task.o"
( cd "$OUT" && ${CROSS}gcc -nostdlib -Wl,-T,"$OLDPWD/link.ld" entry.o task.o -o sl_res.elf -lgcc )
${CROSS}objcopy -O binary "$OUT/sl_res.elf" "$OUT/sl_res.bin"
${CROSS}nm -n "$OUT/sl_res.elf" | grep -E " (_start|sl_hook|sl_task|_image_end|_bss_start|_bss_end)$"
SZ=$(${CROSS}size "$OUT/sl_res.elf" | awk 'NR==2{print $1+$2+$3}')
echo "image size: $SZ B"
if [ "$SZ" -gt 8192 ]; then echo "ERROR: image ${SZ} B exceeds 8192 B reserve" >&2; exit 1; fi
ls -l "$OUT/sl_res.bin"
if [ -n "$OFFICIAL_DEC" ]; then
  python3 ../../tools/fir_build.py "$OFFICIAL_DEC" "$OUT/sl_res.bin" "$K1" "$K2" "$OUT/30D00107.FIR" 1.0.7
fi