#!/bin/bash
# Negative controls for the simulated camera platform: each mutant removes one integration
# behaviour from sl_camera.c or sl_runtime.c, and test_camera must then FAIL. Run via
# `make controls` (WSL/Linux; needs the host objects from `make test`). Builds only inside a
# temp dir. GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
# test_camera links no adapter objects. A camera mutant replaces build/host/sl_camera.o with
# the mutated source below; a runtime mutant keeps the camera object and replaces sl_runtime.o.
OBJS=$(ls build/host/*.o | grep -v -E '/sl_30d(_emu)?\.o$')
n=0

mutant() {   # name, file, sed expression
    tr -d '\r' < "$2" > "$T/orig.c"   # CRLF checkouts: the expressions match LF text
    sed "$3" "$T/orig.c" > "$T/$2"
    if cmp -s "$T/orig.c" "$T/$2"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    gcc -O2 -std=c99 -w $CPP -o "$T/t" \
        test_camera.c "$T/$2" $(echo "$OBJS" | grep -v "/${2%.c}\.o$") -lm
    if timeout 300 "$T/t" "$T/store" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

C=sl_camera.c
mutant "guest settings not synced to configuration" $C 's/sl_rt_sync_gui(&cam->rt);/;/'
mutant "guest may draw while stock owns the LCD"    $C 's/!= SL_GUI_OWNER_SL) {/== SL_GUI_OWNER_NONE) {/'
mutant "runtime polls Canon controls directly"      $C 's/(void)ctx;/{ sl_camera_t *c = (sl_camera_t *)ctx; return c->base.poll_input_event(c->base.ctx, out, out_timestamp_ms); }/'
mutant "stock screen not redrawn"                   $C 's/stock_render(cam);/;/'
mutant "shutter phases never advance"               $C 's/stock_advance(cam);/;/'
mutant "guest BACK ignored"                         $C 's/sl_gui_coexist_event(&cam->coexist, &cam->stock, SL_GUI_COEX_BACK);/;/'
mutant "power off leaves the runtime running"       $C 's/st = sl_rt_shutdown(&cam->rt);/st = SL_OK;/'
mutant "caller-owned GUI ignored"           sl_runtime.c 's/return rt_init(rt, pf, gui);/return rt_init(rt, pf, NULL);/'

echo "controls: $n/$n camera mutants rejected"
