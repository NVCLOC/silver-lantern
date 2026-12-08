#!/bin/bash
# Negative controls for the integrated 30D adapter + coexistence policy + GUI ownership
# test. Each mutant removes one behaviour the integrated system must have; test_integrated
# must then fail. Run via `make controls` (WSL/Linux) after the host objects exist.
# GPLv2. Part of Silver Lantern.
source "$(dirname "$0")/controls_common.sh"
# sl_simpf.o is the simulator's sl_input_event client; sl_30d.o is the adapter's. Only
# one may be linked, and this test uses the adapter.
ALL=$(ls build/host/*.o | grep -v '/sl_simpf\.o$')

mutant() { mutant_exec test_integrated.c "$1" "$2" "$3" "$ALL"; }

mutant "display gate ignores the authority" sl_coexist.c \
    's/ \&\& cx_guest_owns(cx);/;/'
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
mutant "no reconcile before the step" sl_coexist.c \
    '/static int cx_step_owned/,/^}/ s/    if (!cx_foreground(cx)) {/    if (cx->state != SL_CX_FOREGROUND || cx->shooting) {/'
mutant "session survives a revoked display" sl_coexist.c \
    's/    if (cx->revoke_epoch == epoch) cx_set_owner(cx, 0);/    ;/'

mutant "GUI render ignores the authority" sl_gui_coexist.c \
    's/if (!co || !rgb || !guest_owns(co)) return 0;/if (!co || !rgb) return 0;/'
mutant "JUMP entry does not claim the display" sl_coexist.c \
    '/^int sl_cx_jump/,/^}/ s/cx_set_owner(cx, 1);/;/'
mutant "playback JUMP opens SL" sl_coexist.c \
    's/ \&\& !canon_playback \&\& cx->canon_ready/ \&\& cx->canon_ready/'

mutant "duplicate authority grant counted" sl_gui_display.c \
    's/if (d->owner == (int)owner) return 0;/if (0) return 0;/'
mutant "authority accepts NONE" sl_gui_display.c \
    's/if (!d || (owner != SL_GUI_OWNER_STOCK \&\& owner != SL_GUI_OWNER_SL)) return 0;/if (!d) return 0;/'

echo "controls_integrated: $n/$n mutants rejected"
