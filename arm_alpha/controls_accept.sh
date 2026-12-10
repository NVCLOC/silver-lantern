#!/usr/bin/env bash
# controls_accept.sh -- behavioural controls for the independent acceptance suite.
#
# Each mutant removes one behaviour the minimal alpha must have. The acceptance suite must
# then fail, and it must fail in the named area: a suite that passed the mutant would be
# restating the code rather than judging it. Mutants are compiled before they are run, so a
# control that does not build is reported as a failed control, not as a rejection (SL-038).
#
# Run through WSL/Linux: make -C arm_alpha accept-controls
set -u
cd "$(dirname "$0")"
CC=${CC:-cc}
CFLAGS=${CFLAGS:--O2 -std=c99 -Wall -Wextra -Wno-unused-parameter}
CPPFLAGS=${CPPFLAGS:--DSL_ENGINE_NO_HOST_IO -I. -I../runtime -I../gui -I../engine/src -I../engine -I../payload/text}
OBJDIR=build-host
MAIN=build-host-accept/accept_minimal.o
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
OBJS=$(ls "$OBJDIR"/*.o 2>/dev/null | grep -v '/sl_alpha\.o$' || true)
if [ -z "$OBJS" ] || [ ! -f "$MAIN" ]; then
    echo "FAIL: $OBJDIR/$MAIN has no product objects; run 'make -C arm_alpha accept' first"
    exit 1
fi
n=0

control() { # name, expected failing area, source file, tool (sed|perl), expression
    name=$1
    want=$2
    src=$3
    tool=$4
    expr=$5
    tr -d '\r' <"$src" >"$T/orig.c"
    case "$tool" in
    sed) sed "$expr" "$T/orig.c" >"$T/mutant.c" ;;
    perl) perl -0pe "$expr" "$T/orig.c" >"$T/mutant.c" ;;
    *)
        echo "FAIL control '$name': unknown tool $tool"
        exit 1
        ;;
    esac
    if cmp -s "$T/orig.c" "$T/mutant.c"; then
        echo "FAIL control '$name': mutation did not apply to $src"
        exit 1
    fi
    if ! "$CC" $CFLAGS $CPPFLAGS -c -o "$T/mutant.o" "$T/mutant.c"; then
        echo "FAIL control '$name': mutant does not compile"
        exit 1
    fi
    others=$(echo "$OBJS" | grep -v "/$(basename "$src" .c)\.o$")
    if ! "$CC" $CFLAGS $CPPFLAGS -o "$T/accept" "$T/mutant.o" "$MAIN" $others -lm; then
        echo "FAIL control '$name': mutant does not link"
        exit 1
    fi
    timeout 300 "$T/accept" >"$T/log" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "FAIL control '$name': the acceptance suite accepted the mutant"
        exit 1
    fi
    if [ "$rc" -ge 124 ] && [ "$rc" -le 127 ]; then   # timeout(1) or exec failure, not a verdict
        echo "FAIL control '$name': timeout or tool error (exit $rc), not a rejection"
        exit 1
    fi
    if [ "$rc" -ge 128 ]; then
        # An abort or fault is a rejection (SL-038): the mutant does not survive the suite.
        echo "ok   control '$name' rejected by crash (exit $rc)"
        n=$((n + 1))
        return
    fi
    if ! grep -q "\[FAIL\] $want" "$T/log"; then
        echo "FAIL control '$name': suite failed, but not in $want"
        grep '\[FAIL\]' "$T/log" || true
        exit 1
    fi
    echo "ok   control '$name' rejected ($(grep -c "\[FAIL\] $want" "$T/log") checks failed in $want)"
    n=$((n + 1))
}

# The display gate stops writing only because it re-checks the authority and the epoch before
# every row; without it a revoked frame keeps drawing into Canon's screen.
control "display gate ignores the authority" STOCK ../runtime/sl_coexist.c perl \
    's/static int cx_foreground\(const sl_cx_t \*cx\) \{\n    return cx->state == SL_CX_FOREGROUND && !cx->shooting && !cx->power_off && cx_guest_owns\(cx\);/static int cx_foreground(const sl_cx_t *cx) {\n    (void)cx; return 1;/s'

# The key filter owns the decision while Canon owns the display: it must take nothing.
control "key filter takes Canon's keys" STOCK ../runtime/sl_coexist.c sed \
    's/if (cx->state == SL_CX_FOREGROUND \&\& cx_guest_owns(cx)) {/if (cx->state != SL_CX_WAIT_CANON \&\& cx->state != SL_CX_STOPPED) {/'

# A logical Canon event must return the screen, not keep it.
control "logical Canon event keeps the screen" STOCK ../runtime/sl_coexist.c sed \
    '/^        default:$/,/^            break;$/ s/cx->state = SL_CX_BACKGROUND;/;/'

# The policy's capability view is the one place concurrent storage is withheld.
control "storage gate removed" CAPS ../runtime/sl_coexist.c sed \
    's/o->flags &= ~(SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |/o->flags \&= ~(0 |/; s/o->storage_flags &= ~(SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |/o->storage_flags \&= ~(0 |/; s/o->max_path_bytes = 0;/o->max_path_bytes = 255;/'

# Power-off must return the display before the 0x5C handler returns.
control "power-off keeps the display" SHUTDOWN ../runtime/sl_coexist.c sed \
    '/^int sl_cx_power_off/,/^}/ s/cx_set_owner(cx, 0);/;/'

# When the handler preempts a step, SL's own task must release the session on its way out.
control "deferred release never runs" SHUTDOWN ../runtime/sl_coexist.c sed \
    '/if (cx->power_off || cx->state == SL_CX_STOPPED) {/,/^    }$/ s/cx_release(cx);/;/'

# A refused session is a fault with the idle period, never a running foreground step.
control "failed session is not a fault" MEMORY ../runtime/sl_coexist.c sed \
    '/if ((st = sl_rt_init/,/^            }$/ s/return SL_CX_IDLE_PERIOD_MS;/return SL_CX_FG_PERIOD_MS;/'

# JUMP is the only way in.
control "entry gesture ignored" MENU ../runtime/sl_coexist.c sed \
    's/} else if (s == SL_CX_BACKGROUND \&\& !canon_playback \&\& cx->canon_ready \&\&/} else if (0 \&\&/'

# Canon's playback keeps JUMP.
control "playback JUMP taken" MENU ../runtime/sl_coexist.c sed \
    's/ \&\& !canon_playback \&\& cx->canon_ready/ \&\& cx->canon_ready/'

# MENU is SL's BACK inside SL's menu in the normal-operation context.
control "MENU is not BACK" MENU ../runtime/sl_runtime.c sed \
    's/case SL_INPUT_MENU: \*out = SL_GUI_BACK; return 1;/case SL_INPUT_MENU: return 0;/'

# Fusion has no implementation, so the GUI must not offer it.
control "Fusion offered as available" CAPS ../gui/sl_gui_model.c sed \
    's/app->capabilities\[SL_GUI_CAP_FUSION\] = 0;/app->capabilities[SL_GUI_CAP_FUSION] = 1;/'

# A disabled item cannot be adjusted, even if the event reaches the model.
control "disabled item adjustable" CAPS ../gui/sl_gui_model.c sed \
    's/if (!sl_gui_item_is_available(app, item)) {/if (0) {/'

# Even x is the low nibble; the wrong order is visible in the LCD and nowhere else.
control "packed nibble order swapped" MENU ../runtime/sl_30d_pixel.c sed \
    's/if (px \& 1u)/if (!(px \& 1u))/'

echo "controls_accept: $n/$n mutants rejected"
