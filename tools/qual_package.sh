#!/bin/bash
# Build every physical-qualification candidate of docs/QUALIFICATION_PACKAGE_30D.md into $1 and
# write $1/SHA256SUMS. Offline only: nothing here touches a camera or a card.
#
#   ART=<dir with the Canon inputs> bash tools/qual_package.sh <out dir>
#
# Canon inputs (never in git): $FIR 30d00106.fir, $DEC its decryption, $BL the 30D bootloader
# window 30D_F87F0000_64K.bin, $MAIN item1_MAIN_FIRMWARE.bin; defaults under $ART as in
# tools/bootloader_check.py. Needs arm-none-eabi-gcc and python3 with unicorn + capstone (WSL).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=$(mkdir -p "${1:?usage: qual_package.sh <out dir>}" && cd "$1" && pwd)
ART=${ART:-$ROOT/artifacts}
FIR=${FIR:-$ART/recovered_scratchpad/fw_dl/fir/30d00106.fir}
DEC=${DEC:-$ART/recovery/30d106.dec}
BL=${BL:-$ART/bootloader_30d_106/30D_F87F0000_64K.bin}
MAIN=${MAIN:-$ART/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin}
cd "$ROOT"
echo "1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722  $FIR" | sha256sum -c --quiet
B=$OUT/build
for p in passthrough repair_ramexec clear_bootflag disarm_marker; do
    OUT=$B/$p bash payload/recovery/$p/build.sh > /dev/null
done
OUT=$B/autoload bash payload/autoload/build.sh > /dev/null
OUT=$B/bootflag bash payload/text/build_bootflag.sh > /dev/null

mkdir -p "$OUT/Q2"
python3 -I tools/bootflag_fir.py "$FIR" "$DEC" "$B/bootflag/bootflag.bin" "$BL" "$OUT/Q2/30D00107.FIR"
card() { python3 -I tools/autoload_card.py build --payload "$1" --out "$OUT/cards/$2" | head -1; }
python3 -I tools/autoload_card.py build-dflags0 --out "$OUT/cards/Q1_dflags0.img" | head -1
card "$B/repair_ramexec/repair_ramexec.bin" R1_repair_ramexec.img
card "$B/disarm_marker/disarm_marker.bin"   R2_disarm_marker.img
card "$B/clear_bootflag/clear_bootflag.bin" C_clear_bootflag.img
card "$B/passthrough/passthrough.bin"       Q3_passthrough.img
card "$B/autoload/sl_autoload.bin"          Q4_autoload.img
python3 -I tools/loader_contract_check.py "$BL" --main "$MAIN" --payload "$B/autoload/sl_autoload.bin" \
    --symbols "$B/autoload/sl_autoload.syms" | tail -1
python3 -I tools/recovery_payloads_check.py "$BL" --main "$MAIN" --no-controls | tail -1

cd "$OUT"
sha256sum Q2/30D00107.FIR cards/*.img build/bootflag/bootflag.bin build/*/*.bin build/autoload/sl_autoload.bin \
    | sort -k2 -u > SHA256SUMS
cat SHA256SUMS
