#!/bin/bash
# Negative controls for the emulated GUI coexistence layer and its display authority.
# Each mutant removes one guard; test_gui_coexist must then fail.
# Run via `make controls` (WSL/Linux). Builds only inside a temp dir.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}
CFLAGS="-O2 -std=c99 -w -I."
make sl_gui_model.o sl_gui_render.o sl_gui_display.o >/dev/null
n=0

mutant() {   # name, file, sed expression
    tr -d '\r' < "$2" > "$T/orig.c"
    sed "$3" "$T/orig.c" > "$T/$2"
    if cmp -s "$T/orig.c" "$T/$2"; then
        echo "FAIL control '$1': sed did not apply"; exit 1
    fi
    "$CC" $CFLAGS -o "$T/t" test_gui_coexist.c "$T/$2" \
        sl_gui_model.o sl_gui_render.o sl_gui_display.o -lm
    if "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$1': mutant accepted"; exit 1
    fi
    echo "ok   control '$1' rejected ($(grep -c '^  FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

mutant "busy entry allowed" sl_gui_coexist.c \
    's/if (platform && platform->shutter != SL_GUI_SHUTTER_IDLE) {/if (0) {/'
mutant "entry during playback" sl_gui_coexist.c \
    's/if (platform \&\& platform->playback) {/if (0) {/'
mutant "JUMP does not close the guest" sl_gui_coexist.c \
    's/if (ev == SL_GUI_COEX_JUMP ||/if (0 ||/'
mutant "playback JUMP not Canon's" sl_gui_coexist.c \
    's/if (platform->playback) platform->jumps++;/;/'
mutant "guest renders for stock" sl_gui_coexist.c \
    's/if (!co || !rgb || !guest_owns(co)) return 0;/if (!co || !rgb) return 0;/'
mutant "guest backend draws for stock" sl_gui_coexist.c \
    's/if (!co || !backend || !guest_owns(co)) return 0;/if (!co || !backend) return 0;/'
mutant "guest navigation not reset" sl_gui_coexist.c \
    's/sl_gui_reset_navigation(&co->app);/;/'
mutant "stock input not counted" sl_gui_coexist.c \
    's/platform->menu.input_count++;/;/'
mutant "MENU does not reclaim" sl_gui_coexist.c \
    's/ev == SL_GUI_COEX_MENU || ev == SL_GUI_COEX_SHUTTER_HALF ||/ev == SL_GUI_COEX_SHUTTER_HALF ||/'
mutant "fault keeps ownership" sl_gui_coexist.c \
    '/int sl_gui_coexist_fail/,/^}/ s/set_owner(co, SL_GUI_OWNER_STOCK);/;/'
mutant "exit keeps ownership" sl_gui_coexist.c \
    '/int sl_gui_coexist_exit/,/^}/ s/set_owner(co, SL_GUI_OWNER_STOCK);/;/'
mutant "entry does not claim display" sl_gui_coexist.c \
    '/int sl_gui_coexist_enter/,/^}/ s/set_owner(co, SL_GUI_OWNER_SL);/;/'
mutant "revoke keeps ownership" sl_gui_coexist.c \
    '/int sl_gui_coexist_revoke/,/^}/ s/set_owner(co, SL_GUI_OWNER_STOCK);/;/'
mutant "reclaim keeps ownership" sl_gui_coexist.c \
    '/static const char \*stock_reclaim/,/^}/ s/set_owner(co, SL_GUI_OWNER_STOCK);/;/'

# Display-authority mutants: compile the mutant source instead of sl_gui_display.o.
mutant_display() {   # name, sed expression
    tr -d '\r' < sl_gui_display.c > "$T/orig_d.c"
    sed "$2" "$T/orig_d.c" > "$T/sl_gui_display.c"
    if cmp -s "$T/orig_d.c" "$T/sl_gui_display.c"; then
        echo "FAIL control '$1': sed did not apply"; exit 1
    fi
    "$CC" $CFLAGS -o "$T/t" test_gui_coexist.c sl_gui_coexist.c \
        "$T/sl_gui_display.c" sl_gui_model.o sl_gui_render.o -lm
    if "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$1': mutant accepted"; exit 1
    fi
    echo "ok   control '$1' rejected ($(grep -c '^  FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

mutant_display "duplicate grant counted" \
    's/if (d->owner == (int)owner) return 0;/if (0) return 0;/'
mutant_display "NONE accepted" \
    's/if (!d || (owner != SL_GUI_OWNER_STOCK \&\& owner != SL_GUI_OWNER_SL)) return 0;/if (!d) return 0;/'

echo "controls: $n/$n mutants rejected"
