#!/bin/bash
# controls_input_30d.sh -- negative controls for the normal-operation input layer.
# Each mutant removes one JUMP-toggle guarantee from sl_input_30d.c (the class map) or
# sl_coexist.c (sl_cx_jump); test_input_30d must then FAIL.
# Run through WSL Bash: make normal-input-controls
source "$(dirname "$0")/controls_common.sh"
OBJS=$(ls build/host/*.o | grep -v '/sl_30d\.o$')

mutant() { mutant_exec test_input_30d.c "$1" "$2" "$3" "$OBJS"; }

# JUMP must be classified as SL's toggle key, not as a Canon status class.
mutant "JUMP classified as hardware" sl_input_30d.c \
    's/case SL_30D_KEY_CLASS_JUMP: return key(SL_30D_KEY_JUMP, SL_INPUT_NONE, 1);/case SL_30D_KEY_CLASS_JUMP: return key(SL_30D_KEY_HARDWARE, SL_INPUT_NONE, 0);/'

# The toggle must come from 0xA2, the class Canon's own JUMP chain starts from.
mutant "JUMP read from another class" sl_input_30d.c \
    's/case SL_30D_KEY_CLASS_JUMP:/case 0xAD:/'

# Canon's playback keeps JUMP (its image jump).
mutant "playback JUMP taken by SL" sl_coexist.c \
    's/ \&\& !canon_playback \&\& cx->canon_ready/ \&\& cx->canon_ready/'

# The decision must read the effective state, or a revoked SL swallows a press (R-58).
mutant "raw state decides the direction" sl_coexist.c \
    '/^int sl_cx_jump/,/^}/ s/s = sl_cx_state(cx);/s = cx->state;/'

# A JUMP SL used must not also reach Canon.
mutant "used JUMP passed to Canon" sl_coexist.c \
    '/^int sl_cx_jump/,/^}/ s/    return 1;/    return 0;/'

# Closing must give the screen back.
mutant "close keeps the screen" sl_coexist.c \
    '/^int sl_cx_jump/,/^}/ s/cx_set_owner(cx, 0);/;/'

# Opening must take the screen.
mutant "open does not take the screen" sl_coexist.c \
    '/^int sl_cx_jump/,/^}/ s/cx_set_owner(cx, 1);/;/'

echo "controls_input_30d: $n/$n mutants rejected"
