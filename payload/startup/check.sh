#!/bin/bash
# Build the normal-startup payload and run the offline startup-lifecycle check.
#
# ROM must point at the git-ignored decrypted MAIN_FIRMWARE item (the one mapped at
# 0xFF810000), for example the main checkout's artifacts path. It is not committed.
#
#   ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/startup/check.sh
set -e
cd "$(dirname "$0")"
OUT=${OUT:-/tmp/sl_startup}
OUT="$OUT" bash build.sh
ROM=${ROM:-../../artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin}
exec python3 ../../tools/startup_lifecycle_emu.py \
    --rom "$ROM" --payload "$OUT/sl_startup.bin" --symbols "$OUT/sl_startup.syms"
