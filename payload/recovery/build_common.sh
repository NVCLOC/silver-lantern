#!/bin/bash
# Shared M4 recovery payload builder.
# Usage: recovery_build <name> <default_out> <default_src>
set -euo pipefail
name="$1"
out="${OUT:-$2}"
src="${RECOVERY_TEST_SOURCE:-$3}"
cross="${CROSS:-arm-none-eabi-}"
max_frame="${RECOVERY_MAX_FRAME:-128}"
mkdir -p "$out"

cflags=(
    -march=armv5te -marm -mfloat-abi=soft -Os -Wall -Wextra -Werror
    -ffreestanding -fno-builtin -fno-stack-protector -ffunction-sections -fdata-sections
    -fstack-usage "-ffile-prefix-map=$PWD=."
)

"${cross}gcc" -march=armv5te -marm -mfloat-abi=soft -ffreestanding -nostdlib \
    "-ffile-prefix-map=$PWD=." -c payload/recovery/entry_800000.S -o "$out/entry.o"
"${cross}gcc" "${cflags[@]}" -c "$src" -o "$out/${name}.o"

( cd "$out" && "${cross}gcc" -nostdlib -Wl,--gc-sections -Wl,--build-id=none \
    -T "$OLDPWD/payload/recovery/link_800000.ld" entry.o "${name}.o" -o "${name}.elf" )

"${cross}nm" -n "$out/${name}.elf" > "$out/${name}.syms"
"${cross}objcopy" -O binary "$out/${name}.elf" "$out/${name}.bin"
cp "$out/${name}.su" "$out/${name}_su.tmp" && mv "$out/${name}_su.tmp" "$out/${name}.su"

start=$(awk '$3 == "_start" {print $1}' "$out/${name}.syms")
[[ "$start" == "00800000" ]] || { echo "ERROR: _start=$start" >&2; exit 1; }
word0=$(od -An -tx4 -N4 "$out/${name}.bin" | tr -d ' \n')
[[ "$word0" == "ea00000e" ]] || { echo "ERROR: entry word $word0" >&2; exit 1; }
undef=$("${cross}nm" -u "$out/${name}.elf")
[[ -z "$undef" ]] || { echo "ERROR: undefined symbols: $undef" >&2; exit 1; }

python3 - "$out/${name}.syms" "$out/${name}.su" "$max_frame" <<'PY'
import sys

syms_path, su_path, limit = sys.argv[1], sys.argv[2], int(sys.argv[3])
asm_syms = {"_start", "sl_entry"}
linked = set()
for line in open(syms_path, encoding="utf-8"):
    parts = line.split()
    if len(parts) == 3 and parts[1] in ("T", "t") and parts[2] not in asm_syms:
        linked.add(parts[2].split(".")[0])

seen = {}
for line in open(su_path, encoding="utf-8"):
    parts = line.strip().split("\t")
    if len(parts) != 3:
        continue
    fn = parts[0].rsplit(":", 1)[-1].split(".")[0]
    sz = int(parts[1])
    kind = parts[2]
    if kind != "static":
        sys.exit(f"ERROR: non-static stack usage in {fn}: {sz} ({kind})")
    if sz > limit:
        sys.exit(f"ERROR: stack frame {fn}={sz} B exceeds {limit} B")
    seen[fn] = max(seen.get(fn, 0), sz)

missing = sorted(linked - set(seen))
if missing:
    sys.exit(f"ERROR: missing stack usage for {missing}")
PY

sha256sum "$out/${name}.bin"
