#!/bin/bash
# Build the read-only bootloader fact probe blob. Needs arm-none-eabi-gcc (WSL is fine).
# Output: $OUT/bootprobe.bin, linked at 0x904A00 by link_input.ld (the input blob layout).
# Package and verify with tools/bootprobe_fir.py. sl_text.c and sl_input.c are compiled
# unchanged, with build_input.sh's flags. See docs/BOOTLOADER_PROBE_30D.md.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-../../build/bootprobe}; mkdir -p "$OUT"
CFLAGS="-march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic -fstack-usage"
for f in sl_text sl_input bootprobe; do ${CROSS}gcc $CFLAGS -c $f.c -o "$OUT/$f.o"; done
# No -lgcc: any helper call (division, memcpy) fails the link instead of pulling in code.
${CROSS}ld -T link_input.ld "$OUT/sl_text.o" "$OUT/sl_input.o" "$OUT/bootprobe.o" -o "$OUT/bootprobe.elf"
${CROSS}objcopy -O binary "$OUT/bootprobe.elf" "$OUT/bootprobe.bin"
${CROSS}nm -n "$OUT/bootprobe.elf" | grep -E " (sl_draw|sl_msg7|sl_msg|sl_text_render|sl_input_event|scan)$"
cat "$OUT"/*.su
sha256sum "$OUT/bootprobe.bin"
