#!/bin/bash
# Negative controls for the EOS 30D Platform Contract v0.2 adapter (sl_30d.c).
# Each mutant removes one behaviour the adapter must have; test_30d must then FAIL.
# Run via `make controls` (WSL/Linux, after the host objects exist). Builds in a temp dir.
# GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
# test_30d links exactly one sl_input_event client (the adapter), never the simulator.
OBJS=$(ls build/host/*.o | grep -v -E '/(sl_30d|sl_simpf)\.o$')
n=0

mutant() {   # name, file, sed expression
    tr -d '\r' < "$2" > "$T/orig.c"   # CRLF checkouts: the expressions match LF text
    sed "$3" "$T/orig.c" > "$T/$2"
    if cmp -s "$T/orig.c" "$T/$2"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    gcc -O2 -std=c99 -w $CPP -o "$T/t" test_30d.c "$T/$2" $OBJS -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

A=sl_30d.c
mutant "Live View claimed"                   $A 's/out->has_live_view = 0;/out->has_live_view = 1;/'
mutant "mounted filesystem claimed"          $A 's/out->storage_flags = SL_STORAGE_UPDATER_CONTEXT;/out->storage_flags = SL_STORAGE_FS_MOUNTED | SL_STORAGE_WRITE_SAFE;/'
mutant "RAM budget overclaimed"              $A 's/out->ram_budget_bytes = a->reserve ? a->reserve_size : 0;/out->ram_budget_bytes = a->reserve ? 2 * a->reserve_size : 0;/'
mutant "unverified LEFT event advertised"    $A 's/(1u << SL_INPUT_SET);/(1u << SL_INPUT_SET) | (1u << SL_INPUT_LEFT);/'
mutant "SET emitted as MENU"                 $A 's/case SL_BTN_SET:  ev = SL_INPUT_SET;  break;/case SL_BTN_SET:  ev = SL_INPUT_MENU; break;/'
mutant "read-only card still reports files"     $A 's/if (a->has_fs) {/if (1) {/'
mutant "released grant stays allocated"      $A 's/g->live = 0;/;/'
mutant "live grant not counted"              $A 's/a->grants_live++;/;/'
mutant "right/bottom display bounds dropped" $A 's/x > SL_30D_LCD_W - w || //'
mutant "display context never released"      $A 's/a->svc.display_end(a->svc.ctx, v.generation);/;/g'
mutant "contract minor reported as 1"        $A 's/v.minor = SL_CONTRACT_MINOR;/v.minor = 1;/'
mutant "window clipping ignored"             $A 's/rx = x > v.x ? x : v.x;/rx = x;/'
mutant "per-row ownership not rechecked"     $A 's/if (!a->svc.display_owned(a->svc.ctx, v.generation) || !guest_permitted(a)) {/if (0) {/'

# The pixel mapping is one shared module (sl_30d_pixel.c); mutate it instead of sl_30d.o.
P=sl_30d_pixel.c
mutant_pixel() {   # name, sed expression
    tr -d '\r' < "$P" > "$T/orig_p.c"
    sed "$2" "$T/orig_p.c" > "$T/$P"
    if cmp -s "$T/orig_p.c" "$T/$P"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    POBJS=$(ls build/host/*.o | grep -v -E '/(sl_30d_pixel|sl_simpf)\.o$')
    gcc -O2 -std=c99 -w $CPP -o "$T/t" test_30d.c "$T/$P" $POBJS -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}
mutant_pixel "packed nibble order swapped"   's/if (px & 1u)/if (!(px \& 1u))/'
mutant_pixel "live palette ignored"          's/unsigned idx = sl_30d_nearest_palette(/unsigned idx = 0 * sl_30d_nearest_palette(/'

echo "controls_30d: $n/$n mutants rejected"
