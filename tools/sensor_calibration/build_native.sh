#!/bin/sh
# Build the small engine-backed CR2 sensor decoder used by the calibration
# tools.  Output: tools/sensor_calibration/build/libslcr2.so (gitignored).
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)
OUT_DIR="$SCRIPT_DIR/build"
OUT="$OUT_DIR/libslcr2.so"
CC=${CC:-cc}

mkdir -p "$OUT_DIR"
"$CC" -O2 -std=c99 -fPIC -shared -Wall -Wextra -Wno-unused-parameter \
    -I "$REPO_ROOT/engine/src" \
    "$REPO_ROOT/engine/src/cr2_meta.c" \
    "$REPO_ROOT/engine/src/lj92.c" \
    "$REPO_ROOT/engine/src/cr2_decode.c" \
    "$REPO_ROOT/engine/src/image.c" \
    "$REPO_ROOT/engine/src/color.c" \
    -o "$OUT" -lm

echo "built $OUT"
sha256sum "$OUT"
