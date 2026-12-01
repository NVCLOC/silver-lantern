#!/bin/bash
# Build the autoload image and the bootable card, then run the offline check.
#
# ROM must point at the git-ignored decrypted MAIN_FIRMWARE item (mapped at 0xFF810000).
# Nothing is written to a camera, card, flash or NVRAM.
#
#   ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/autoload/check.sh
set -e
cd "$(dirname "$0")"
OUT=${OUT:-/tmp/sl_autoload}
OUT="$OUT" bash build.sh
ROM=${ROM:-../../artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin}
exec python3 ../../tools/autoload_check.py \
    --rom "$ROM" \
    --payload "$OUT/sl_autoload.bin" \
    --symbols "$OUT/sl_autoload.syms" \
    --image "$OUT/card.img"
