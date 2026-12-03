#!/bin/bash
# Build M4 offline-verified erase-free bootflag clear AUTOEXEC.BIN (reproducible ELF + BIN).
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="${OUT:-/tmp/sl-recovery-clear}"
cross="${CROSS:-arm-none-eabi-}"
src="${RECOVERY_TEST_SOURCE:-payload/recovery/clear_bootflag/clear.c}"
max_frame="${RECOVERY_MAX_FRAME:-128}"
mkdir -p "$out"

cflags=(
    -march=armv5te -marm -mfloat-abi=soft -Os -Wall -Wextra -Werror
    -ffreestanding -fno-builtin -fno-stack-protector -ffunction-sections -fdata-sections
    -fstack-usage "-ffile-prefix-map=$PWD=."
)

"${cross}gcc" -march=armv5te -marm -mfloat-abi=soft -ffreestanding -nostdlib \
    "-ffile-prefix-map=$PWD=." -c payload/recovery/entry_800000.S -o "$out/entry.o"
"${cross}gcc" "${cflags[@]}" -c "$src" -o "$out/clear.o"

( cd "$out" && "${cross}gcc" -nostdlib -Wl,--gc-sections -Wl,--build-id=none \
    -T "$OLDPWD/payload/recovery/link_800000.ld" entry.o clear.o -o clear_bootflag.elf )

"${cross}nm" -n "$out/clear_bootflag.elf" > "$out/clear_bootflag.syms"
"${cross}objcopy" -O binary "$out/clear_bootflag.elf" "$out/clear_bootflag.bin"
cp "$out/clear.su" "$out/clear_bootflag.su"

start=$(awk '$3 == "_start" {print $1}' "$out/clear_bootflag.syms")
[[ "$start" == "00800000" ]] || { echo "ERROR: _start=$start" >&2; exit 1; }
word0=$(od -An -tx4 -N4 "$out/clear_bootflag.bin" | tr -d ' \n')
[[ "$word0" == "ea00000e" ]] || { echo "ERROR: entry word $word0" >&2; exit 1; }
undef=$("${cross}nm" -u "$out/clear_bootflag.elf")
[[ -z "$undef" ]] || { echo "ERROR: undefined symbols: $undef" >&2; exit 1; }

python3 - "$out/clear_bootflag.syms" "$out/clear_bootflag.su" "$max_frame" <<'PY'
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
    sys.exit(f"ERROR: missing .su entries for linked functions: {missing}")
PY
