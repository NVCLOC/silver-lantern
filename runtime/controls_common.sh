#!/bin/bash
# Shared negative-control mutant runner for runtime/controls_*.sh.
# Usage: source "$(dirname "$0")/controls_common.sh"
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
n=0

# mutant_exec <test_c> <name> <file> <sed_expr> <objs> [extra_cflags] [run_args] [timeout_sec]
mutant_exec() {
    local test_c="$1" name="$2" file="$3" expr="$4" objs="$5"
    local cflags="${6:-}" run_args="${7:-}" tsec="${8:-300}"
    local src="$file" base filtered_objs
    [ -f "$src" ] || src="../gui/$file"
    base=$(basename "$file" .c)
    filtered_objs=$(echo "$objs" | grep -v "/${base}\.o$" || true)
    tr -d '\r' < "$src" > "$T/orig_${base}.c"
    sed "$expr" "$T/orig_${base}.c" > "$T/${base}.c"
    if cmp -s "$T/orig_${base}.c" "$T/${base}.c"; then
        echo "FAIL control '$name': sed did not apply"
        exit 1
    fi
    gcc -O2 -std=c99 -w $CPP $cflags -o "$T/t" "$test_c" "$T/${base}.c" $filtered_objs -lm
    local rc=0
    # shellcheck disable=SC2086
    timeout "$tsec" "$T/t" $run_args > "$T/log" 2>&1 || rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "FAIL control '$name': mutant accepted"
        exit 1
    fi
    if [ "$rc" -ge 124 ] && [ "$rc" -le 127 ]; then   # timeout(1) or exec failure, not a verdict
        echo "FAIL control '$name': timeout or tool error (exit $rc), not a rejection"
        exit 1
    fi
    echo "ok   control '$name' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}
