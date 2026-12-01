#!/bin/bash
# Negative controls for the emulated GUI coexistence layer.
# Each mutant removes one guard from sl_gui_coexist.c; test_gui_coexist must then
# fail. Run via `make controls` (WSL/Linux). Builds only inside a temp dir.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}
CFLAGS="-O2 -std=c99 -w -I."
make sl_gui_model.o sl_gui_render.o >/dev/null
n=0

mutant() {   # name, sed expression
    tr -d '\r' < sl_gui_coexist.c > "$T/orig.c"
    sed "$2" "$T/orig.c" > "$T/sl_gui_coexist.c"
    if cmp -s "$T/orig.c" "$T/sl_gui_coexist.c"; then
        echo "FAIL control '$1': sed did not apply"; exit 1
    fi
    "$CC" $CFLAGS -o "$T/t" test_gui_coexist.c "$T/sl_gui_coexist.c" \
        sl_gui_model.o sl_gui_render.o -lm
    if "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$1': mutant accepted"; exit 1
    fi
    echo "ok   control '$1' rejected ($(grep -c '^  FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

mutant "busy entry allowed" \
    's/if (platform && platform->shutter != SL_GUI_SHUTTER_IDLE) {/if (0) {/'
mutant "entry without stock menu" \
    's/if (!platform || !platform->menu.open) {/if (0) {/'
mutant "guest renders for stock" \
    's/if (!co || !rgb || co->owner != SL_GUI_OWNER_SL) return 0;/if (!co || !rgb) return 0;/'
mutant "guest backend draws for stock" \
    's/if (!co || !backend || co->owner != SL_GUI_OWNER_SL) return 0;/if (!co || !backend) return 0;/'
mutant "guest navigation not reset" \
    's/sl_gui_reset_navigation(&co->app);/;/'
mutant "stock input not counted" \
    's/platform->menu.input_count++;/;/'
mutant "MENU does not reclaim" \
    's/ev == SL_GUI_COEX_MENU || ev == SL_GUI_COEX_SHUTTER_HALF ||/ev == SL_GUI_COEX_SHUTTER_HALF ||/'
mutant "fault keeps ownership" \
    '/int sl_gui_coexist_fail/,/^}/ s/co->owner = SL_GUI_OWNER_STOCK;/;/'
mutant "exit keeps ownership" \
    '/int sl_gui_coexist_exit/,/^}/ s/co->owner = SL_GUI_OWNER_STOCK;/;/'

echo "controls: $n/$n mutants rejected"
