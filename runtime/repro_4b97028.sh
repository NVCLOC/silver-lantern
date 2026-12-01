#!/usr/bin/env bash
# repro_4b97028.sh -- reproduce SL-015..SL-018 against the pre-fix sources.
#
# Rebuilds test_cx_interleave.c with sl_coexist.{c,h} and sl_30d.{c,h} exactly as they were
# at 4b97028 (git show), everything else from this tree, AddressSanitizer on. The original
# policy has no seams, so only the platform and display-service preemption points are
# explored; that is enough to reproduce each defect. Expected result: the test FAILS. This
# script succeeds only if it does, and prints the failure table. Run via WSL Bash:
#   make interleave-repro
set -u -o pipefail
cd "$(dirname "$0")"
BASE=${SL_REPRO_BASE:-4b97028}
CC=${CC:-cc}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
# Quoted includes resolve from the including file's directory first, so the runtime sources
# are built from a copy in which the four pre-fix files replace the current ones.
for f in *.c *.h; do tr -d '\015' < "$f" > "$T/$f"; done
# WSL git cannot open a worktree whose .git points at a Windows path; use git.exe then.
GIT=git; $GIT rev-parse -q --verify "$BASE^{commit}" >/dev/null 2>&1 || GIT=git.exe
for f in sl_coexist.c sl_coexist.h sl_30d.c sl_30d.h; do
    $GIT show "$BASE:runtime/$f" | tr -d '\015' > "$T/$f" && [ -s "$T/$f" ] ||
        { echo "cannot read $BASE:runtime/$f"; exit 2; }
done
cat > "$T/shim.h" <<'EOF'
/* The 4b97028 API lacks these; map them to what it had. */
#define SL_CX_REPRO_LEGACY 1
#define sl_cx_state(c) ((c)->state)
#define sl_30d_bind_display(a, d) ((void)(a), (void)(d))
enum { SL_CX_SEAM_ENTERED, SL_CX_SEAM_DECIDED, SL_CX_SEAM_STEP, SL_CX_SEAM_YIELD,
       SL_CX_SEAM_LEFT, SL_CX_SEAM_ROW, SL_CX_SEAM_POLL, SL_CX_SEAM_COUNT };
EOF
FLAGS="-O1 -g -std=c99 -w -fsanitize=address -fno-omit-frame-pointer"
INC="-I$T -I. -I../engine/src -I../gui -I../payload/text"
SRC="$T/sl_runtime.c $T/sl_input_30d.c $T/sl_cr2src.c $T/sl_fio.c ../gui/sl_gui_model.c ../gui/sl_gui_render.c
     ../gui/sl_gui_display.c ../engine/src/jpeg.c ../engine/src/film.c ../engine/src/color.c
     ../engine/src/grain.c ../engine/src/profile_io.c ../engine/src/config.c ../engine/src/raw_dev.c
     ../engine/src/cr2_decode.c ../engine/src/cr2_meta.c ../engine/src/lj92.c ../engine/src/image.c
     $T/sl_30d_emu.c ../payload/text/sl_input.c $T/sl_coexist.c $T/sl_30d.c"
objs=""
for s in $SRC; do
    o="$T/$(basename "${s%.c}").o"
    $CC $FLAGS $INC -c -o "$o" "$s" || { echo "BUILD FAILED $s"; exit 2; }
    objs="$objs $o"
done
$CC $FLAGS $INC -DSL_CX_REPRO_SHIM='"shim.h"' -o "$T/t" "$T/test_cx_interleave.c" $objs -lm ||
    { echo "BUILD FAILED test"; exit 2; }
if "$T/t" > "$T/log" 2>&1; then
    cat "$T/log"
    echo "NOT REPRODUCED: the $BASE sources pass the interleaving test"
    exit 1
fi
grep -E '^(FAIL|     )' "$T/log"
echo "REPRODUCED: the $BASE sources fail the interleaving test ($(grep -c '^FAIL' "$T/log") failing checks)"
