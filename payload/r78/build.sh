#!/bin/bash
# Offline native R-78 image. Build outside the release pipeline.
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${OUT:-/tmp/sl-r78-native}"
cross="${CROSS:-arm-none-eabi-}"
mkdir -p "$out"
"${cross}gcc" -march=armv5te -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding \
    -fno-builtin -fno-common -fno-stack-protector -ffunction-sections -fdata-sections \
    -Wall -Wextra -Werror -DSL_TASK_PRIO=30 -DSL_TASK_STACK=0x1000 -DSL_NATIVE_ENTRY \
    -Ipayload/runtime -Igui -Iruntime -Iengine/src -nostdlib -Wl,--gc-sections -T payload/autoload/link.ld \
    payload/autoload/entry.S payload/runtime/boot.c "${R78_TEST_SOURCE:-runtime/sl_r78_30d.c}" \
    gui/sl_gui_render.c -o "$out/r78.elf"
"${cross}nm" -n "$out/r78.elf" > "$out/r78.syms"
"${cross}objcopy" -O binary "$out/r78.elf" "$out/r78.bin"
end=$(awk '$3 == "_bss_end" {print $1}' "$out/r78.syms")
start=$(awk '$3 == "_start" {print $1}' "$out/r78.syms")
[[ $start == 0017e000 && -n $end ]] && (( 16#$end <= 0x180000 )) || {
    echo "native image outside the 8 KiB reserve" >&2
    exit 1
}
