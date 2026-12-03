#!/bin/bash
# Compile the SR Vulkan compute kernels and embed them as C headers.
# Requires glslangValidator (glslang-tools).  Run from this directory.
set -euo pipefail
cd "$(dirname "$0")"
GLSLANG="${GLSLANG:-glslangValidator}"
BUILD=build/spirv
OUT=spirv
mkdir -p "$BUILD" "$OUT"
for entry in stage_a bp_residual bp_accum regularize; do
    macro="SR_ENTRY_$(echo "$entry" | tr '[:lower:]' '[:upper:]')"
    "$GLSLANG" -V --target-env vulkan1.1 -D"$macro" \
        -o "$BUILD/$entry.spv" shaders/sr_tile.comp
done
python3 embed_spv.py "$BUILD" "$OUT"
echo "wrote $OUT/sr_*_spv.h"
