#!/bin/bash
# controls_input_30d.sh -- negative controls for the normal-operation input layer.
# Each mutant removes one MENU+SET chord guarantee from sl_input_30d.c; test_input_30d
# must then FAIL. Run through WSL Bash: make normal-input-controls
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
OBJS=$(ls build/host/*.o | grep -v -E '/(sl_input_30d|sl_30d)\.o$')
n=0

mutant() {   # name, sed expressions...
    name=$1; shift
    tr -d '\r' < sl_input_30d.c > "$T/orig.c"   # CRLF checkouts: match LF text
    sed "$@" "$T/orig.c" > "$T/sl_input_30d.c"
    if cmp -s "$T/orig.c" "$T/sl_input_30d.c"; then
        echo "FAIL control '$name': sed did not apply"; exit 1
    fi
    gcc -O2 -std=c99 -w $CPP -o "$T/t" test_input_30d.c "$T/sl_input_30d.c" $OBJS -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$name': mutant accepted"; exit 1
    fi
    echo "ok   control '$name' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

# A gated-off detector must not recognise anything or touch its state.
mutant "press-state gate ignored" \
    's/if (!sl_30d_chord_enabled(c)) return SL_30D_CHORD_NONE;/if (!c) return SL_30D_CHORD_NONE;/'

# One key alone must not toggle.
mutant "first key alone toggles" \
    's/if (c->held == CHORD_BOTH \&\& !c->fired) {/if (c->held != 0 \&\& !c->fired) {/'

# Auto-repeat while both keys stay down must not toggle again.
mutant "held repeat toggles again" \
    's/c->held == CHORD_BOTH \&\& !c->fired/c->held == CHORD_BOTH/'

# A release must arm exactly one new overlap.
mutant "release does not re-arm" \
    's/if ((c->held \& CHORD_BOTH) != CHORD_BOTH) c->fired = 0;/;/'

# The gesture must work whichever key went down first.
mutant "MENU-first only" \
    's/if (c->held == CHORD_BOTH \&\& !c->fired) {/if (c->held == CHORD_BOTH \&\& !c->fired \&\& bit == CHORD_SET_BIT) {/'

# Dials, buttons and hardware/unknown classes must not disturb an overlap.
mutant "unrelated class clears held state" \
    's/else return SL_30D_CHORD_NONE;/else { c->held = 0; return SL_30D_CHORD_NONE; }/'

# An unknown state source must fail closed.
mutant "unknown state source opened" \
    's/: SL_30D_KEY_STATE_UNAVAILABLE;/: SL_30D_KEY_STATE_AVAILABLE;/'

echo "controls_input_30d: $n/$n mutants rejected"
