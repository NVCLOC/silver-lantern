#!/bin/bash
# Negative controls for the integrated 30D adapter + coexistence policy + GUI ownership
# test. Each mutant removes one behaviour the integrated system must have; test_integrated
# must then fail. Run via `make controls` (WSL/Linux) after the host objects exist.
# GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
# sl_simpf.o is the simulator's sl_input_event client; sl_30d.o is the adapter's. Only
# one may be linked, and this test uses the adapter.
ALL=$(ls build/host/*.o | grep -v '/sl_simpf\.o$')
n=0

mutant() {   # name, source file (runtime/ or gui/), sed expression
    src="$2"
    [ -f "$src" ] || src="../gui/$2"
    tr -d '\r' < "$src" > "$T/orig.c"
    sed "$3" "$T/orig.c" > "$T/mutant.c"
    if cmp -s "$T/orig.c" "$T/mutant.c"; then
        echo "FAIL control '$1': sed did not apply"; exit 1
    fi
    objs=$(echo "$ALL" | grep -v "/$(basename "$2" .c)\.o$")
    gcc -O2 -std=c99 -w $CPP -o "$T/t" test_integrated.c "$T/mutant.c" $objs -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$1': mutant accepted"; exit 1
    fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

mutant "display gate ignores the authority" sl_coexist.c \
    's/ || !cx_guest_owns(cx)//'
mutant "key dispatch ignores the authority" sl_coexist.c \
    's/if (cx->state == SL_CX_FOREGROUND \&\& cx_guest_owns(cx)) {/if (cx->state == SL_CX_FOREGROUND) {/'
mutant "shutter key fabricates a capture" sl_coexist.c \
    '/if (ev == SL_INPUT_SHUTTER_HALF/,/return 0;/ s/cx->state = SL_CX_BACKGROUND;/cx->state = SL_CX_BACKGROUND; sl_cx_notify(cx, SL_CX_EV_SHOOT_BEGIN);/'
mutant "shutter key keeps the display" sl_coexist.c \
    '/if (ev == SL_INPUT_SHUTTER_HALF/,/return 0;/ s/cx_set_owner(cx, 0);/;/'
mutant "shutter begin keeps the display" sl_coexist.c \
    '/case SL_CX_EV_SHOOT_BEGIN:/,/break;/ s/cx_set_owner(cx, 0);/;/'
mutant "power-off keeps the display" sl_coexist.c \
    '/case SL_CX_EV_POWER_OFF:/,/break;/ s/cx_set_owner(cx, 0);/;/'
mutant "direct power-off keeps the display" sl_coexist.c \
    '/^int sl_cx_power_off/,/^}/ s/cx_set_owner(cx, 0);/;/'
mutant "power-off frees under a suspended step" sl_coexist.c \
    's/if (!cx->in_step \&\& cx->rt.running) sl_rt_shutdown/if (cx->rt.running) sl_rt_shutdown/'
mutant "deferred release never runs" sl_coexist.c \
    '/^static int cx_stop/,/^}/ s/if (cx->rt.running) sl_rt_shutdown(\&cx->rt);/;/'
mutant "no reconcile before the step" sl_coexist.c \
    's/if (cx->state == SL_CX_FOREGROUND \&\& !cx_guest_owns(cx)) {/if (0) {/'
mutant "session survives a revoked display" sl_coexist.c \
    's/if (!cx->shooting \&\& !cx->power_off) {/if (0) {/'

mutant "GUI render ignores the authority" sl_gui_coexist.c \
    's/if (!co || !rgb || !guest_owns(co)) return 0;/if (!co || !rgb) return 0;/'
mutant "GUI entry does not claim the display" sl_gui_coexist.c \
    '/int sl_gui_coexist_enter/,/^}/ s/set_owner(co, SL_GUI_OWNER_SL);/;/'

mutant "duplicate authority grant counted" sl_gui_display.c \
    's/if (d->owner == (int)owner) return 0;/if (0) return 0;/'
mutant "authority accepts NONE" sl_gui_display.c \
    's/if (!d || (owner != SL_GUI_OWNER_STOCK \&\& owner != SL_GUI_OWNER_SL)) return 0;/if (!d) return 0;/'

echo "controls_integrated: $n/$n mutants rejected"
