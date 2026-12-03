#!/bin/bash
# Build the read-only bootloader video capture blob. Needs arm-none-eabi-gcc (WSL is fine).
# Output: $OUT/bootcap.bin, linked at 0x904A00 by link_input.ld (the input blob layout).
# Package and verify with tools/bootcap_fir.py (takes the .elf). sl_text.c and sl_input.c are compiled
# unchanged, with build_input.sh's flags. See docs/BOOTLOADER_CAPTURE_30D.md.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-arm-none-eabi-}
OUT=${OUT:-../../build/bootcap}; mkdir -p "$OUT"
CFLAGS="-march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic -fstack-usage"
for f in sl_text sl_input; do ${CROSS}gcc $CFLAGS -c $f.c -o "$OUT/$f.o"; done
# bootcap.c only: keep AAPCS caller-saved registers clobbered across its own static calls, so
# the static access audit (tools/bootcap_m1_review.py, AAPCS model) sees every value's source.
${CROSS}gcc $CFLAGS -fno-ipa-ra -c bootcap.c -o "$OUT/bootcap.o"
# No -lgcc: any helper call (division, memcpy) fails the link instead of pulling in code.
${CROSS}ld -T link_input.ld "$OUT/sl_text.o" "$OUT/sl_input.o" "$OUT/bootcap.o" -o "$OUT/bootcap.elf"
${CROSS}objcopy -O binary "$OUT/bootcap.elf" "$OUT/bootcap.bin"
${CROSS}nm -n "$OUT/bootcap.elf" | grep -E " (sl_draw|sl_msg7|sl_msg|sl_text_render|sl_input_event|scan|run|pace|pending|load|rom8)$"
cat "$OUT"/*.su
sha256sum "$OUT/bootcap.bin"
