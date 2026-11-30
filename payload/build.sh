#!/bin/bash
# Build the Silver Lantern volatile diagnostic payload + custom FIR.
# Requires arm-none-eabi-gcc. Outputs to $OUT (default: scratchpad, not the repo —
# the .FIR contains Canon-derived header/encryption and is a flashable artifact).
#
# Env: OFFICIAL_DEC = decrypted official 1.0.6 FIR, K1/K2 = fw2 key files, OUT = out dir.
# GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-/tmp/sl_build}
mkdir -p "$OUT"
CFLAGS="-march=armv5te -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -fno-builtin -fno-stack-protector"

${CROSS}gcc $CFLAGS -c src/entry.S -o "$OUT/entry.o"
${CROSS}gcc $CFLAGS -c src/diag.c  -o "$OUT/diag.o"
( cd "$OUT" && ${CROSS}gcc -nostdlib -Wl,-T,"$OLDPWD/link.ld" entry.o diag.o -o sl_diag.elf -lgcc )
${CROSS}objcopy -O binary "$OUT/sl_diag.elf" "$OUT/sl_diag.bin"

echo "=== payload entry disassembly ==="
${CROSS}objdump -d "$OUT/sl_diag.elf" | sed -n '/<_start>:/,/^$/p' | head -20
echo "=== payload size ==="
ls -l "$OUT/sl_diag.bin"

if [ -n "$OFFICIAL_DEC" ] && [ -n "$K1" ] && [ -n "$K2" ]; then
  python3 ../tools/fir_build.py "$OFFICIAL_DEC" "$OUT/sl_diag.bin" "$K1" "$K2" "$OUT/30D00107.FIR" 1.0.7
fi
