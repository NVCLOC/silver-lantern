#!/bin/bash
# Build the Q2 bootflag enabler blob (M4). Needs arm-none-eabi-gcc (WSL is fine).
# Output: $OUT/bootflag.bin, linked at 0x904A00 by link_input.ld (the input blob layout).
# Package and verify with tools/bootflag_fir.py. sl_text.c and sl_input.c are compiled
# unchanged, with build_input.sh's flags. See docs/Q2_BOOTFLAG_ENABLER_30D.md.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-../../build/bootflag}; mkdir -p "$OUT"
CFLAGS="-march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic -fstack-usage"
for f in sl_text sl_input bootflag; do ${CROSS}gcc $CFLAGS -c $f.c -o "$OUT/$f.o"; done
# No -lgcc: any helper call (division, memcpy) fails the link instead of pulling in code.
${CROSS}ld -T link_input.ld "$OUT/sl_text.o" "$OUT/sl_input.o" "$OUT/bootflag.o" -o "$OUT/bootflag.elf"
${CROSS}objcopy -O binary "$OUT/bootflag.elf" "$OUT/bootflag.bin"
${CROSS}nm -n "$OUT/bootflag.elf" | grep -E " (sl_draw|sl_msg7|sl_msg|sl_text_render|sl_input_event|enable|decide)$"
cat "$OUT"/*.su
sha256sum "$OUT/bootflag.bin"
