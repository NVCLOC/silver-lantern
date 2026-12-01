#!/bin/bash
# Offline test of the SL menu (sl_menu.c). Needs gcc and arm-none-eabi-gcc (WSL is fine):
#   wsl -e bash payload/text/test_menu.sh
#  1. host: navigation and selection with simulated buttons (test_menu.c) must pass;
#  2. negative controls: each mutant of sl_menu.c must FAIL that same test;
#  3. target: sl_menu.c compiles with the blob's ARM flags and needs only sl_text_line and
#     sl_str (no libgcc helpers, no Canon calls of its own).
# Writes nothing outside a temp dir; does not touch the verified blob. GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
run() { gcc -std=c99 -Wall -Wextra -Werror -I. -o "$T/t" "$1" test_menu.c && "$T/t"; }

run sl_menu.c

mutant() {   # name, sed expression applied to sl_menu.c
    sed "$2" sl_menu.c > "$T/m.c"
    if cmp -s sl_menu.c "$T/m.c"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    if run "$T/m.c" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected"
}
mutant "SET ignored"          's/selected = cursor;/;/'
mutant "DOWN moves up"        's/cursor + 1 : 0/cursor - 1 : 0/'
mutant "no wrap at bottom"    's/cursor + 1 : 0/cursor + 1 : cursor/'
mutant "no wrap at top"       's/cursor - 1 : SL_MENU_ENTRIES - 1/cursor - 1 : 0/'
mutant "cursor not drawn"     "s/'>' : ' '/' ' : ' '/"
mutant "selection not drawn"  "s/'\*' : ' '/' ' : ' '/"
mutant "draws wrong line"     's/sl_text_line(i, s)/sl_text_line(SL_MENU_ENTRIES - 1 - i, s)/'

# Same flags as build.sh, so the menu can join a future blob unchanged.
CROSS=${CROSS:-arm-none-eabi-}
${CROSS}gcc -march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall -Wextra \
    -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic -c sl_menu.c -o "$T/sl_menu.o"
undef=$(${CROSS}nm -u "$T/sl_menu.o" | awk '{print $2}' | sort | tr '\n' ' ')
if [ "$undef" != "sl_str sl_text_line " ]; then echo "FAIL ARM: unexpected externals: $undef"; exit 1; fi
if ${CROSS}objdump -d "$T/sl_menu.o" | grep -qwE 'ldrd|strd|mcr|mrc|svc|swi'; then
    echo "FAIL ARM: forbidden instruction"; exit 1; fi
echo "ok   ARM build: externals = $undef"
echo "menu test passed"
