#!/usr/bin/env bash
# controls_coexist.sh -- negative controls for the coexistence policy.
# Each mutant of sl_coexist.c must make test_coexist fail. Run through WSL Bash:
#   make coexist-controls
set -u
cd "$(dirname "$0")"
CC=${CC:-cc}
CFLAGS=${CFLAGS:--O2 -std=c99 -Wall -Wextra -Wno-unused-parameter}
CPPFLAGS=${CPPFLAGS:--I. -I../engine/src -I../gui -I../payload/text}
OUT=build/coexist_controls
mkdir -p "$OUT"

# All runtime objects except the policy; the mutant replaces that one.
OBJS=""
for o in build/host/*.o; do
    case "$o" in */sl_coexist.o|*/sl_30d.o|*/sl_30d_emu.o) continue;; esac
    OBJS="$OBJS $o"
done

build_and_run() {
    name=$1
    if ! "$CC" $CFLAGS $CPPFLAGS -c -o "$OUT/sl_coexist.o" "$OUT/sl_coexist.c"; then
        echo "BUILD FAILED $name"; exit 1
    fi
    "$CC" $CFLAGS $CPPFLAGS -o "$OUT/test_coexist" test_coexist.c "$OUT/sl_coexist.o" $OBJS -lm || {
        echo "LINK FAILED $name"; exit 1; }
    rm -rf "$OUT/storage" && mkdir -p "$OUT/storage"
    if "$OUT/test_coexist" "$OUT/storage" >"$OUT/run.log" 2>&1; then
        echo "ACCEPTED $name"
        exit 1
    else
        echo "rejected $name"
    fi
}

mutant() {
    name=$1; shift
    cp sl_coexist.c "$OUT/sl_coexist.c"
    "$@" || { echo "MUTATION FAILED $name"; exit 1; }
    if cmp -s sl_coexist.c "$OUT/sl_coexist.c"; then
        echo "MUTATION DID NOT APPLY $name"; exit 1
    fi
    build_and_run "$name"
}

mutant "display gate removed" \
    sed -i -e 's/if (cx->state != SL_CX_FOREGROUND || cx->shooting) { cx->refused_presents++; return SL_ERR_BUSY; }/if (0) { cx->refused_presents++; return SL_ERR_BUSY; }/' \
           -e 's/if (cx->state != SL_CX_FOREGROUND || cx->shooting || cx->revoke_epoch != epoch) {/if (0) {/' \
           "$OUT/sl_coexist.c"

mutant "capture gate removed" \
    sed -i 's/cx->shooting = 1;/cx->shooting = 0;/' "$OUT/sl_coexist.c"

mutant "storage gate removed" \
    sed -i -e 's/o->flags &= ~(SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |/o->flags \&= ~(0 |/' \
           -e 's/o->storage_flags &= ~(SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |/o->storage_flags \&= ~(0 |/' \
           -e 's/o->max_path_bytes = 0;/o->max_path_bytes = 255;/' \
           "$OUT/sl_coexist.c"

mutant "power cleanup removed" \
    perl -0pi -e 's/(int sl_cx_power_off\(sl_cx_t \*cx\) \{.*?)if \(cx->rt\.running\) sl_rt_shutdown\(&cx->rt\);/$1/s' \
         "$OUT/sl_coexist.c"

mutant "shutter key eaten" \
    perl -0pi -e 's/(ev == SL_INPUT_SHUTTER_HALF \|\| ev == SL_INPUT_SHUTTER_FULL\) \{.*?)cx->passed\+\+;\r?\n        return 0;/$1return 1;/s' \
         "$OUT/sl_coexist.c"

echo "RESULT: PASS (all coexistence controls rejected)"
