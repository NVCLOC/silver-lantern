#!/bin/bash
# Negative controls for the normal-operation GUI display adapter (sl_gui_d30.c).
# Each mutant removes one behaviour the adapter must have; test_gui_d30 must then FAIL.
# Run via `make controls` (WSL/Linux, after the host objects exist). Builds in a temp dir.
# GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
# test_gui_d30 links one client of sl_input.c (sl_30d.c), never the simulator.
OBJS=$(ls build/host/*.o | grep -v -E '/(sl_gui_d30|sl_simpf)\.o$')
n=0

mutant() {   # name, sed expression (sl_gui_d30.c only)
    tr -d '\r' < sl_gui_d30.c > "$T/orig.c"   # CRLF checkouts: the expressions match LF text
    sed "$2" "$T/orig.c" > "$T/sl_gui_d30.c"
    if cmp -s "$T/orig.c" "$T/sl_gui_d30.c"; then
        echo "FAIL control '$1': sed did not apply"; exit 1
    fi
    gcc -O2 -std=c99 -w $CPP -o "$T/t" test_gui_d30.c "$T/sl_gui_d30.c" $OBJS -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

mutant "stock-owner gate removed" \
    's/if (!owner_is_sl(d)) { d->refused_stock++; return SL_GUI_D30_NOT_OWNER; }/if (0) { }/'
mutant "capture pre-gate removed" \
    's/if (d->capture_active(d->svc.ctx)) {/if (0) {/'
mutant "per-row capture check removed" \
    's/if (w->d->capture_active(w->d->svc.ctx)) { w->lost = 1; return 0; }/;/'
mutant "per-row ownership check removed" \
    's/if (!w->d->svc.display_owned(w->d->svc.ctx, w->v->generation)) { w->lost = 1; return 0; }/;/'
mutant "mid-frame loss keeps the display" \
    '/if (w.lost) {/,/}/ s/yield_display(d);/;/'
mutant "closed adapter draws again" \
    's/if (d->closed) { d->refused_closed++; return SL_GUI_D30_NOT_OWNER; }/if (0) { }/'
mutant "close keeps the display" \
    '/^void sl_gui_d30_close/,/^}/ s/yield_display(d);/;/'
mutant "capture signal optional at init" \
    's/if (!d || !svc || !capture_active || !authority) return SL_ERR_INVALID_ARG;/if (!d || !svc || !authority) return SL_ERR_INVALID_ARG;/'
mutant "unverified stride accepted" \
    's/v->stride == SL_30D_LCD_STRIDE \&\&/1 \&\&/'
mutant "window clipping removed" \
    's/left = x0 > v->x ? x0 : v->x;/left = x0;/'
mutant "bad view keeps the GUI lock" \
    '/if (!view_ok(\&v)) {/,/}/ s/d->svc.display_end(d->svc.ctx, v.generation);/;/'
mutant "live palette ignored" \
    's/idx = sl_30d_nearest_palette(v->palette, c.r, c.g, c.b);/idx = 0;/'

echo "controls_gui_d30: $n/$n mutants rejected"
