#!/bin/bash
# Build the Silver Lantern text blob (payload/text). Needs arm-none-eabi-gcc (WSL is fine).
# Output: $OUT/sl_text.bin, linked at 0x904A00. Package with tools/sl_text_fir.py.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-../../build/text}; mkdir -p "$OUT"
# armv5t, not armv5te: no LDRD/STRD, which need 8-byte alignment; Canon (old APCS) keeps sp 4-aligned.
CFLAGS="-march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic -fstack-usage"
for f in sl_text demo; do ${CROSS}gcc $CFLAGS -c $f.c -o "$OUT/$f.o"; done
# No -lgcc: any helper call (division, memcpy) fails the link instead of pulling in code.
${CROSS}ld -T link.ld "$OUT/sl_text.o" "$OUT/demo.o" -o "$OUT/sl_text.elf"
${CROSS}objcopy -O binary "$OUT/sl_text.elf" "$OUT/sl_text.bin"
${CROSS}nm -n "$OUT/sl_text.elf" | grep -E " (sl_draw|sl_text_render)$"
cat "$OUT"/*.su
sha256sum "$OUT/sl_text.bin"
