#!/usr/bin/env bash
# Proposal-only check for the fixed.h signed-shift correction. GPLv2.
#
# Does not edit the frozen engine. Builds the unmodified header and a temporary
# patched copy side by side, then requires:
#   1. the unmodified strict-UBSan policy test to fail at fixed.h:19 (control),
#   2. the patched strict-UBSan policy test to pass with the genuine CR2,
#   3. baseline and patched equivalence harnesses to print the same digest,
#   4. the patched harness to pass under strict UBSan.
#
# Usage: CF_POLICY_CR2=/absolute/path/30D.CR2 ./check.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
cr2=${CF_POLICY_CR2:-${SL_TEST_CR2:-}}
if [ -z "$cr2" ] || [ ! -f "$cr2" ]; then
    echo "usage: CF_POLICY_CR2=/absolute/path/to/30D.CR2 $0" >&2
    exit 2
fi
cr2=$(cd "$(dirname "$cr2")" && pwd)/$(basename "$cr2")
before=$(sha256sum "$root/engine/src/fixed.h" | cut -d' ' -f1)
fixture_before=$(sha256sum "$cr2" | cut -d' ' -f1)

t=$(mktemp -d)
trap 'rm -rf -- "$t"' EXIT
mkdir -p "$t/base/engine" "$t/patched/engine"
cp -a "$root/engine/src" "$t/base/engine/src"
cp -a "$root/engine/src" "$t/patched/engine/src"
patch -s -p1 -d "$t/patched" < "$here/fixed-shift.patch"
if cmp -s "$t/base/engine/src/fixed.h" "$t/patched/engine/src/fixed.h"; then
    echo "FAIL: patch did not change fixed.h" >&2
    exit 1
fi

WARN="-O1 -g -std=c99 -Wall -Wextra -Werror -Wno-unused-parameter"
UB="$WARN -fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"

build_policy() { # <engine-src> <output>
    cc $UB -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$1" -I"$root/runtime" -o "$2" \
        "$root/runtime/test_cf_policy.c" "$root/runtime/sl_cf_policy.c" \
        "$1/config.c" "$1/film.c" -lm
}

run_case() { # <label> <engine-src> <expect: fail|pass>
    local label=$1 eng=$2 expect=$3 bin="$t/test-$1" log="$t/$1.log" scratch="$t/card-$1"
    mkdir -p "$scratch"
    build_policy "$eng" "$bin"
    if CF_POLICY_CR2="$cr2" SL_TEST_CR2="$cr2" UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
        timeout 300 "$bin" "$scratch" >"$log" 2>&1; then
        status=pass
    else
        status=fail
    fi
    if [ "$status" != "$expect" ]; then
        cat "$log"
        echo "FAIL: $label was expected to $expect" >&2
        exit 1
    fi
    if [ "$expect" = fail ] && ! grep -Fq 'fixed.h:19' "$log"; then
        cat "$log"
        echo "FAIL: $label did not report fixed.h:19" >&2
        exit 1
    fi
    if [ "$expect" = pass ] && ! grep -Eq '^CF policy: [0-9]+ assertions, zero failures \(genuine fixture original\)$' "$log"; then
        cat "$log"
        echo "FAIL: $label did not complete its assertions" >&2
        exit 1
    fi
    if [ "$expect" = pass ]; then
        tail -1 "$log" | sed "s/^/  $label: /"
    else
        grep -m1 'runtime error' "$log" | sed "s/^/  $label: /"
    fi
}

echo "1. unmodified strict-UBSan control (must fail)"
run_case baseline "$t/base/engine/src" fail

echo "2. patched strict-UBSan policy test (must pass)"
run_case patched "$t/patched/engine/src" pass

echo "3. equivalence harness (baseline and patched must agree)"
cc $WARN -I"$t/base/engine/src" -o "$t/ref-base" "$here/test_fixed_shift.c"
cc $WARN -I"$t/patched/engine/src" -o "$t/ref-patched" "$here/test_fixed_shift.c"
"$t/ref-base" >"$t/ref-base.out"
"$t/ref-patched" >"$t/ref-patched.out"
cmp "$t/ref-base.out" "$t/ref-patched.out"
cat "$t/ref-patched.out" | sed 's/^/  /'

echo "4. patched equivalence harness under strict UBSan (must pass)"
cc $UB -I"$t/patched/engine/src" -o "$t/ref-san" "$here/test_fixed_shift.c"
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 "$t/ref-san" | sed 's/^/  /'

after=$(sha256sum "$root/engine/src/fixed.h" | cut -d' ' -f1)
fixture_after=$(sha256sum "$cr2" | cut -d' ' -f1)
[ "$before" = "$after" ] || { echo "FAIL: engine/src/fixed.h changed" >&2; exit 1; }
[ "$fixture_before" = "$fixture_after" ] || { echo "FAIL: fixture changed" >&2; exit 1; }
echo "OK: proposal verified; frozen engine unchanged ($before)"
