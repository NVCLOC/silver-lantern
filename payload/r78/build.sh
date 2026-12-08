#!/bin/bash
# Offline native R-78 image. Build outside the release pipeline.
# Compiles deterministic named objects for byte-identical ELF + BIN outputs,
# enforces the 8 KiB reserve, zero external closure, and static stack budgets.
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${OUT:-/tmp/sl-r78-native}"
cross="${CROSS:-arm-none-eabi-}"
src_r78="${R78_TEST_SOURCE:-runtime/sl_r78_30d.c}"
max_frame="${R78_MAX_FRAME:-128}"
mkdir -p "$out"

pair_dir="${Q7_PAIR_DIR:-}"
if [[ -z "$pair_dir" ]]; then
    pair_dir="$out/q7_mod"
    OUT="$pair_dir" CROSS="$cross" bash payload/q7/build.sh --module-only
fi

cflags=(
    -march=armv5te -marm -mthumb-interwork -mfloat-abi=soft -std=c99 -Os -ffreestanding
    -fno-builtin -fno-common -fno-stack-protector -ffunction-sections -fdata-sections
    -fstack-usage -Wall -Wextra -Werror
    -DSL_TASK_PRIO=30 -DSL_TASK_STACK=0x1000 -DSL_NATIVE_ENTRY
    -I"$pair_dir" -Ipayload/q7 -Ipayload/runtime -Igui -Iruntime -Iengine/src
    "-ffile-prefix-map=$PWD=." "-ffile-prefix-map=$pair_dir=."
)
[[ -z "${SL_LV_DIAG:-}" ]] || cflags+=(-DSL_LV_DIAG)   # CF-lamp gate code during cleaning
if [[ "$src_r78" != "runtime/sl_r78_30d.c" ]]; then
    cflags+=("-ffile-prefix-map=$(dirname "$src_r78")=.")
fi

"${cross}gcc" "${cflags[@]}" -c payload/autoload/entry.S -o "$out/entry.o"
"${cross}gcc" "${cflags[@]}" -c payload/runtime/boot.c -o "$out/boot.o"
"${cross}gcc" "${cflags[@]}" -c "$src_r78" -o "$out/sl_r78_30d.o"
"${cross}gcc" "${cflags[@]}" -c gui/sl_gui_render.c -o "$out/sl_gui_render.o"

( cd "$out" && "${cross}gcc" -march=armv5te -nostdlib -Wl,--gc-sections -Wl,--build-id=none \
    -Wl,--use-blx -T "$OLDPWD/payload/autoload/link.ld" \
    entry.o boot.o sl_r78_30d.o sl_gui_render.o -o r78.elf )

"${cross}nm" -n "$out/r78.elf" > "$out/r78.syms"
img_end=$(awk '$3 == "_image_end" {print $1}' "$out/r78.syms")
[[ -n "$img_end" ]] || { echo "ERROR: missing _image_end symbol" >&2; exit 1; }
"${cross}objcopy" -O binary --pad-to="0x$img_end" "$out/r78.elf" "$out/r78.bin"

# Hard reserve, word-alignment, and entry-vector invariants.
end=$(awk '$3 == "_bss_end" {print $1}' "$out/r78.syms")
start=$(awk '$3 == "_start" {print $1}' "$out/r78.syms")
[[ "$start" == "0017e000" && -n "$end" ]] && (( 16#$end <= 0x180000 )) || {
    echo "ERROR: native image outside the 8 KiB reserve (_start=$start _bss_end=$end)" >&2
    exit 1
}
bin_sz=$(stat -c %s "$out/r78.bin")
(( bin_sz == (16#$img_end - 16#$start) && bin_sz % 4 == 0 )) || {
    echo "ERROR: r78.bin size $bin_sz is not word-aligned to _image_end (0x$img_end)" >&2
    exit 1
}
word0=$(od -An -tx4 -N4 "$out/r78.bin" | tr -d ' \n')
[[ "$word0" == "ea00000e" ]] || {
    echo "ERROR: entry word $word0 is not 'b sl_entry'" >&2
    exit 1
}

# Complete closure: zero undefined symbols (no libc, libm, or libgcc helpers).
undef=$("${cross}nm" -u "$out/r78.elf")
if [[ -n "$undef" ]]; then
    echo "ERROR: unresolved external symbols in r78.elf:" >&2
    echo "$undef" >&2
    exit 1
fi

# Static stack-usage gate for every linked function.
python3 - "$out/r78.syms" "$out/boot.su" "$out/sl_r78_30d.su" "$out/sl_gui_render.su" "$out/r78.su" "$max_frame" <<'PY'
import sys
syms_path, su_boot, su_r78, su_gui, su_out, max_frame_s = sys.argv[1:7]
max_frame = int(max_frame_s)
linked = {}
for line in open(syms_path, encoding="utf-8"):
    parts = line.split()
    if len(parts) == 3 and parts[1] in ("T", "t"):
        linked[parts[2]] = parts[2].split(".")[0]
frames = {}
for p in (su_boot, su_r78, su_gui):
    for line in open(p, encoding="utf-8"):
        parts = line.strip().split("\t")
        if len(parts) != 3:
            continue
        fn = parts[0].split(":")[-1].split(".")[0]
        if fn in linked.values():
            sz, kind = int(parts[1]), parts[2]
            if kind != "static":
                raise SystemExit(f"ERROR: non-static stack usage in {fn}: {sz} {kind}")
            frames[fn] = max(frames.get(fn, 0), sz)
missing = sorted(sym for sym, base in linked.items()
                 if base not in frames and base not in ("_start", "sl_entry"))
if missing:
    raise SystemExit(f"ERROR: linked C functions missing .su records: {missing}")
with open(su_out, "w", encoding="utf-8") as f:
    for fn in sorted(frames):
        f.write(f"{fn}\t{frames[fn]}\tstatic\n")
worst_fn = max(frames, key=frames.get)
if frames[worst_fn] > max_frame:
    raise SystemExit(f"ERROR: stack frame {worst_fn}={frames[worst_fn]} B exceeds {max_frame} B")
PY

# ARMv5TE interwork boundary gate: every Canon callback must be ARM, zero non-lr
# bx tail-calls (prevents Thumb lr leaking into Canon ROM), and zero indirect
# calls (blx r*) inside Thumb functions.
python3 - "$out/r78.elf" "$cross" <<'PY'
import re, subprocess, sys
elf, cross = sys.argv[1:3]
canon_entries = {"sl_root", "sl_boot_c", "sl_task", "observe_command", "menu_controller", "draw_panel", "q7_check"}
sym_out = subprocess.check_output([cross + "readelf", "-sW", elf], text=True)
thumb_fns = set()
for line in sym_out.splitlines():
    parts = line.split()
    if len(parts) >= 8 and parts[3] == "FUNC":
        addr, name = int(parts[1], 16), parts[7]
        if addr & 1:
            thumb_fns.add(name)
            if name in canon_entries:
                raise SystemExit(f"ERROR: Canon entry {name} compiled as Thumb ({addr:#x})")
dis = subprocess.check_output([cross + "objdump", "-d", elf], text=True)
cur = None
for line in dis.splitlines():
    m = re.match(r"^[0-9a-f]+ <([^>]+)>:$", line)
    if m:
        cur = m.group(1)
        continue
    if cur in ("_start", "sl_entry") or not cur:
        continue
    if re.search(r"\bbx\s+(?!lr\b)r", line):
        raise SystemExit(f"ERROR: indirect bx tail-call in {cur}: {line.strip()}")
    if cur in thumb_fns and re.search(r"\bblx\s+r", line):
        raise SystemExit(f"ERROR: indirect blx in Thumb function {cur}: {line.strip()}")
PY
