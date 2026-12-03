#!/bin/bash
# Build Q3 route-B passthrough AUTOEXEC.BIN (zero flash writes, reproducible ELF + BIN).
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="${OUT:-/tmp/sl-recovery-passthrough}"
cross="${CROSS:-arm-none-eabi-}"
src="${RECOVERY_TEST_SOURCE:-payload/recovery/passthrough/passthrough.S}"
mkdir -p "$out"

"${cross}gcc" -march=armv5te -marm -mfloat-abi=soft -ffreestanding -nostdlib \
    "-ffile-prefix-map=$PWD=." -c "$src" -o "$out/passthrough.o"
( cd "$out" && "${cross}gcc" -nostdlib -Wl,--gc-sections -Wl,--build-id=none \
    -T "$OLDPWD/payload/recovery/link_800000.ld" passthrough.o -o passthrough.elf )
"${cross}nm" -n "$out/passthrough.elf" > "$out/passthrough.syms"
"${cross}objcopy" -O binary "$out/passthrough.elf" "$out/passthrough.bin"

start=$(awk '$3 == "_start" {print $1}' "$out/passthrough.syms")
[[ "$start" == "00800000" ]] || { echo "ERROR: _start=$start" >&2; exit 1; }
word0=$(od -An -tx4 -N4 "$out/passthrough.bin" | tr -d ' \n')
[[ "$word0" == "ea00000e" ]] || { echo "ERROR: entry word $word0" >&2; exit 1; }
undef=$("${cross}nm" -u "$out/passthrough.elf")
[[ -z "$undef" ]] || { echo "ERROR: undefined symbols: $undef" >&2; exit 1; }
