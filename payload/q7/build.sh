#!/bin/bash
# Build the Q7 route-B pair: A:/SL/ENGINE.BIN (staged ARM module) and paired AUTOEXEC.BIN.
# Pass --module-only to build only SL/ENGINE.BIN and pair.inc.
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD
module_only=0
if [[ "${1:-}" == "--module-only" ]]; then
    module_only=1
fi
out=$(realpath -m "${OUT:-/tmp/sl-q7}")
cross=${CROSS:-arm-none-eabi-}
mkdir -p "$out/frozen" "$out/SL" "$out/objects"
gitcmd=git
if ! git rev-parse --git-dir >/dev/null 2>&1; then gitcmd=git.exe; fi
for path in runtime/sl_cr2src.c runtime/sl_cr2src.h engine/src/cr2_meta.c; do
    "$gitcmd" cat-file blob "580de714471d384fe7c1cd408a2478bbf5ee7bed:$path" </dev/null > "$out/frozen/${path##*/}"
done
# Pull only the bounded HDR weighting and tonemap closure from the integration snapshot.
hdr="$out/frozen/engine/experimental/hdr"
mkdir -p "$hdr" "$hdr/../registration" "$hdr/../../src"
for path in experimental/hdr/sl_hdr.c experimental/hdr/sl_hdr.h experimental/registration/sl_register.h src/fixed.h; do
    "$gitcmd" cat-file blob "a57eda5:engine/$path" </dev/null > "$out/frozen/engine/$path"
done
python3 - "$out/profiles.inc" <<'PY'
import json, pathlib, sys
stocks = (
    "portra400", "ektar100", "gold200", "trix400", "velvia50", "cinestill800t",
    "portra160", "provia100f", "superia400", "ultramax400", "hp5plus",
    "delta3200", "tmax3200",
)
texts = [""] + [pathlib.Path("engine/profiles", s + ".film").read_text(encoding="utf-8") for s in stocks]
pathlib.Path(sys.argv[1]).write_text(
    "static const char *const profiles[] = {\n" +
    ",\n".join(json.dumps("".join(line + "\n" for line in t.splitlines() if not line.startswith("#"))) for t in texts) +
    "\n};\n",
    encoding="utf-8",
)
PY
cflags=(-march=armv5te -marm -mfloat-abi=soft -Os -fno-common -ffreestanding -fno-builtin
    -fno-pie -ffunction-sections -fdata-sections -fstack-usage -DSL_ENGINE_NO_HOST_IO
    -Wall -Wextra
    -I"$hdr" -I"$out/frozen" -I"$out" -Ipayload/q7 -Iruntime -Igui -Iengine/src -Iengine -Ipayload/text
    "-ffile-prefix-map=$root=." "-ffile-prefix-map=$out=.")
# Test-only mutants for negative controls (tools/q8_lab_check.py); empty for every release build.
if [[ -n "${Q8_MUTANT:-}" ]]; then cflags+=("-DQ8_MUTANT_${Q8_MUTANT}"); fi
objects=()
for src in payload/q7/{main,ui,develop,bracket,render,lab,bend,lvfilm,lvprobe}.c "$hdr/sl_hdr.c" "$out"/frozen/{sl_cr2src,cr2_meta}.c \
    runtime/{sl_runtime,sl_denoise_stream}.c engine/src/{lj92,raw_dev,film,expo,color,grain,jpeg,profile_io,lut3d,lv_film}.c \
    arm_alpha/freestanding/{ft_libc,ft_math}.c; do
    obj="$out/objects/$(basename "${src%.c}").o"
    opt=()
    case "${src##*/}" in
        sl_cr2src.c|lj92.c|render.c|color.c|film.c|jpeg.c|lut3d.c|lv_film.c) opt=(-O3) ;;
    esac
    if [[ "$src" == "payload/q7/${Q7_TEST_UNIT:-}.c" ]]; then
        src="${Q7_TEST_SOURCE:?missing mutant source}"
    fi
    "${cross}gcc" "${cflags[@]}" "${opt[@]}" -c "$src" -o "$obj"
    objects+=("$obj")
done
"${cross}gcc" -march=armv5te -nostdlib -T payload/q7/module.ld -Wl,--gc-sections,--emit-relocs,--build-id=none \
    -o "$out/engine.elf" "${objects[@]}" -lgcc
"${cross}nm" -n "$out/engine.elf" > "$out/engine.syms"
python3 payload/q7/pack.py "$cross" "$out"

if [[ "$module_only" -eq 0 ]]; then
    Q7_PAIR_DIR="$out" OUT="$out/boot" bash payload/r78/build.sh
    cp "$out/boot/r78.bin" "$out/AUTOEXEC.BIN"
fi
