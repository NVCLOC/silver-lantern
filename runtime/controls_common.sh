#!/bin/bash
# Shared negative-control mutant runner for runtime/controls_*.sh.
# Usage: source controls_common.sh
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
n=0

# mutant_exec <test_c> <name> <file> <sed_expr> <objs> [extra_cflags] [cc]
mutant_exec() {
    local test_c="$1" name="$2" file="$3" expr="$4" objs="$5" cflags="${6:-}" cc="${7:-gcc}"
    local base filtered_objs
    base=$(basename "$file" .c)
    filtered_objs=$(echo "$objs" | grep -v "/${base}\.o$" || true)
    tr -d '\r' < "$file" > "$T/orig_${base}.c"
    sed "$expr" "$T/orig_${base}.c" > "$T/$file"
    if cmp -s "$T/orig_${base}.c" "$T/$file"; then
        echo "FAIL control '$name': sed did not apply"
        exit 1
    fi
    $cc -O2 -std=c99 -w $CPP $cflags -o "$T/t" "$test_c" "$T/$file" $filtered_objs -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then
        echo "FAIL control '$name': mutant accepted"
        exit 1
    fi
    echo "ok   control '$name' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}
