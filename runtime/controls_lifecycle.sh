#!/bin/bash
# controls_lifecycle.sh -- negative controls for the normal-operation lifecycle test.
# Each mutant of sl_coexist.c removes one behaviour test_lifecycle asserts; the test must
# then fail. Run via `make lifecycle-controls` (WSL/Linux) after the host objects exist.
# GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
# The adapter is the test's platform; the simulator's sl_input_event client is not linked.
ALL=$(ls build/host/*.o | grep -v '/sl_simpf\.o$')
n=0

mutant() {   # name, sed expression on sl_coexist.c
    tr -d '\r' < sl_coexist.c > "$T/orig.c"
    sed "$2" "$T/orig.c" > "$T/mutant.c"
    if cmp -s "$T/orig.c" "$T/mutant.c"; then
        echo "FAIL control '$1': sed did not apply"; exit 1
    fi
    objs=$(echo "$ALL" | grep -v '/sl_coexist\.o$')
    gcc -O2 -std=c99 -w $CPP -o "$T/t" test_lifecycle.c "$T/mutant.c" $objs -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$1': mutant accepted"; exit 1
    fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

# A shot that ends before CANON_READY must not count as start-up: reverting the latch makes
# the pre-ready toggle open a session.
mutant "readiness latch removed" \
    's/cx->state = cx->canon_ready ? SL_CX_BACKGROUND : SL_CX_WAIT_CANON;/cx->state = SL_CX_BACKGROUND;/'
# A Canon event inside sl_rt_init must stop the resumed pass from stepping.
mutant "post-init re-check removed" \
    's/if (cx->state != SL_CX_FOREGROUND || cx->shooting || cx->power_off) {/if (0) {/'
# The guest gate must strip capture services even when the base claims them.
mutant "capture services not withheld" \
    's/o->flags \&= ~(SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO);/o->flags \&= 0xFFFFu;/'
# Hiding must release the session arena, not keep it across background steps.
mutant "session held while hidden" \
    's/if (cx->rt.running) sl_rt_shutdown(&cx->rt);  \/\* releases the session arena \*\//;/'
# Power-off must return the display before the handler returns.
mutant "power-off keeps the display" \
    '/^int sl_cx_power_off/,/^}/ s/cx_set_owner(cx, 0);/;/'
# A shutter key while hidden must not fabricate an SL session.
mutant "hidden shutter opens a session" \
    '/if (ev == SL_INPUT_SHUTTER_HALF/,/return 0;/ s/cx->passed++;/cx->state = SL_CX_FOREGROUND; cx->passed++;/'

echo "controls_lifecycle: $n/$n mutants rejected"
