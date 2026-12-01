#!/bin/bash
# Build the Silver Lantern input blob (key log client). Needs arm-none-eabi-gcc (WSL is fine).
# Output: $OUT/sl_input.bin, linked at 0x904A00 by link_input.ld. Package with
# tools/sl_input_fir.py. sl_text.c is the verified glue, compiled unchanged with build.sh's flags.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-../../build/input}; mkdir -p "$OUT"
CFLAGS="-march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic -fstack-usage"
for f in sl_text sl_input keytest; do ${CROSS}gcc $CFLAGS -c $f.c -o "$OUT/$f.o"; done
# No -lgcc: any helper call (division, memcpy) fails the link instead of pulling in code.
${CROSS}ld -T link_input.ld "$OUT/sl_text.o" "$OUT/sl_input.o" "$OUT/keytest.o" -o "$OUT/sl_input.elf"
${CROSS}objcopy -O binary "$OUT/sl_input.elf" "$OUT/sl_input.bin"
${CROSS}nm -n "$OUT/sl_input.elf" | grep -E " (sl_draw|sl_msg7|sl_msg|sl_text_render|sl_input_event)$"
cat "$OUT"/*.su
sha256sum "$OUT/sl_input.bin"
