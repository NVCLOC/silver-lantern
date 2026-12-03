#!/usr/bin/env bash
# controls_interleave.sh -- negative controls for test_cx_interleave (SL-015..SL-018).
# Each mutant removes one correction; the interleaving test must then fail. The objects come
# from `make interleave` (ASan, policy seams); the mutated source replaces its one object.
# Run via WSL Bash:  make interleave-controls
set -u
cd "$(dirname "$0")"
IL=${IL:-build/interleave}
CC=${CC:-cc}
FLAGS="-O1 -g -std=c99 -w -fsanitize=address -fno-omit-frame-pointer -DSL_CX_TEST_SEAMS"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
n=0

# mutant NAME FILE PERL-EXPR: FILE is sl_coexist.c, sl_coexist.h or sl_30d.c
mutant() {
    name=$1 file=$2 expr=$3
    rm -rf "$T/m" && mkdir -p "$T/m"
    for f in sl_coexist.c sl_coexist.h sl_30d.c sl_30d.h sl_30d_emu.c sl_30d_emu.h test_cx_interleave.c; do tr -d '\r' < "$f" > "$T/m/$f"; done
    cp "$T/m/$file" "$T/orig"
    perl -0pi -e "$expr" "$T/m/$file"
    if cmp -s "$T/orig" "$T/m/$file"; then echo "FAIL control '$name': mutation did not apply"; exit 1; fi
    inc="-I$T/m -I. -I../engine/src -I../gui -I../payload/text"
    objs=""
    for o in "$IL"/*.o; do
        case "$o" in */sl_coexist.o|*/sl_30d.o|*/sl_30d_emu.o) continue;; esac
        objs="$objs $o"
    done
    $CC $FLAGS $inc -c -o "$T/sl_coexist.o" "$T/m/sl_coexist.c" &&
    $CC $FLAGS $inc -c -o "$T/sl_30d.o" "$T/m/sl_30d.c" &&
    $CC $FLAGS $inc -c -o "$T/sl_30d_emu.o" "$T/m/sl_30d_emu.c" &&
    $CC $FLAGS $inc -o "$T/t" "$T/m/test_cx_interleave.c" "$T/sl_coexist.o" "$T/sl_30d.o" "$T/sl_30d_emu.o" $objs -lm \
        2> "$T/build.log"
    if [ $? -ne 0 ]; then
        cat "$T/build.log"; echo "FAIL control '$name': build failed"; exit 1
    fi
    if "$T/t" > "$T/log" 2>&1; then echo "FAIL control '$name': mutant accepted"; exit 1; fi
    echo "ok   control '$name' rejected: $(grep '^FAIL' "$T/log" | head -1 | cut -c1-60) $(grep -E '^     [a-zA-Z(-]+.*=' "$T/log" | head -3 | tr -s ' ' | tr '\n' ';')"
    n=$((n + 1))
}

# SL-015: one lifetime owner
mutant "power-off releases under a suspended step" sl_coexist.c \
    's/    if \(!cx->rt_busy\) cx_release\(cx\);/    if (1) cx_release(cx);/'
mutant "runtime use not bracketed by rt_busy" sl_coexist.c \
    's/    cx->rt_busy = 1;\n/    ;\n/'
mutant "deferred release not taken on the way out" sl_coexist.c \
    's/    if \(r >= 0 && cx->power_off\) return sl_cx_iterate\(cx\);/    ;/'
mutant "suspended runtime reaches Canon memory after power-off" sl_coexist.c \
    's/    if \(CX\(c\)->power_off\) return SL_ERR_BUSY;/    ;/'
# SL-016: direct power-off returns the display
mutant "direct power-off keeps the display" sl_coexist.c \
    's/    cx_set_owner\(cx, 0\);( +\/\* Canon.s screen, with or without notify)/    ;$1/'
# SL-017: the pixel layer re-checks the authority under its lock
mutant "adapter ignores the authority" sl_30d.c \
    's/return !a->authority \|\| /return 1 || /'
# SL-018: single writer per field, ordered key ring, volatile inventory
mutant "SL overrides Canon's ownership decision on close" sl_coexist.c \
    's/(        cx_release\(cx\);)( +\/\* releases the session arena \*\/)/$1 cx_set_owner(cx, 0);$2/'
mutant "SL writes the session state on close" sl_coexist.c \
    's/(        cx_release\(cx\);)( +\/\* releases the session arena \*\/)/$1 cx->state = SL_CX_BACKGROUND;$2/'
mutant "SL yields over a newer Canon decision" sl_coexist.c \
    's/    if \(cx->revoke_epoch == epoch\) cx_set_owner\(cx, 0\);/    cx_set_owner(cx, 0);/'
mutant "consumer frees the slot before reading it" sl_coexist.c \
    's/(    CX_SEAM\(cx, SL_CX_SEAM_POLL\);\n)(    \*out = cx->keyq\[tail % SL_CX_KEYQ\];\n)(    cx->keyq_tail = tail \+ 1;\n)/$3$1$2/'
mutant "key ring tail not volatile" sl_coexist.h \
    's/    volatile unsigned keyq_tail;/    unsigned keyq_tail;/'

echo "controls_interleave: $n/$n mutants rejected"
