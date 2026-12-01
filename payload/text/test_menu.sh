#!/bin/bash
# Offline test of the SL menu (sl_menu.c) and the key mapping (sl_input.c). Needs gcc and
# arm-none-eabi-gcc (WSL is fine):
#   wsl -e bash payload/text/test_menu.sh
#  1. host: navigation and selection with simulated buttons and simulated 30D key messages
#     (test_menu.c) must pass;
#  2. negative controls: each mutant of sl_menu.c or sl_input.c must FAIL that same test;
#  3. target: sl_menu.c compiles with the blob's ARM flags and needs only sl_text_line and
#     sl_str (no libgcc helpers, no Canon calls of its own).
# Writes nothing outside a temp dir; does not touch the verified blob. GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
# 0xA0 stands in for the unknown MENU code; sl_key's Canon addresses are only cast, never called.
run() { gcc -std=c99 -Wall -Wextra -Werror -Wno-int-to-pointer-cast -DSL_KEY_MENU=0xA0 -I.         -o "$T/t" "$1" "$2" test_menu.c && "$T/t"; }

run sl_menu.c sl_input.c

mutant() {   # name, sed expression, file (sl_menu.c by default)
    f=${3:-sl_menu.c}
    sed "$2" "$f" > "$T/m.c"
    if cmp -s "$f" "$T/m.c"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    if [ "$f" = sl_menu.c ]; then set -- "$1" "$T/m.c" sl_input.c; else set -- "$1" sl_menu.c "$T/m.c"; fi
    if run "$2" "$3" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected"
}
mutant "SET ignored"          's/selected = cursor;/;/'
mutant "DOWN moves up"        's/cursor + 1 : 0/cursor - 1 : 0/'
mutant "no wrap at bottom"    's/cursor + 1 : 0/cursor + 1 : cursor/'
mutant "no wrap at top"       's/cursor - 1 : SL_MENU_ENTRIES - 1/cursor - 1 : 0/'
mutant "cursor not drawn"     "s/'>' : ' '/' ' : ' '/"
mutant "selection not drawn"  "s/'\*' : ' '/' ' : ' '/"
mutant "draws wrong line"     's/sl_text_line(i, s)/sl_text_line(SL_MENU_ENTRIES - 1 - i, s)/'
mutant "BACK ignored"         's/^        selected = -1;/;/'
mutant "dial direction swapped" 's/SL_BTN_UP : SL_BTN_DOWN/SL_BTN_DOWN : SL_BTN_UP/' sl_input.c
mutant "dial count off by one" 's/0x100 - param/0xFF - param/' sl_input.c
mutant "param not cut to a byte" 's/param \&= 0xFF;/;/' sl_input.c
mutant "SET key unmapped"     's/code == SL_KEY_SET/code == SL_KEY_SET + 1/' sl_input.c
mutant "MENU key unmapped"    's/code == SL_KEY_MENU/code == SL_KEY_MENU + 1/' sl_input.c
mutant "second dial ignored"  's/ || code == SL_KEY_DIAL2//' sl_input.c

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
