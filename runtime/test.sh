#!/bin/bash
# Offline test of the Silver Lantern runtime (sl_runtime.c) on simulated platform services
# (sl_psim.c). Needs gcc and arm-none-eabi-gcc (WSL is fine):
#   wsl -e bash runtime/test.sh
#   SL_TEST_CR2=/path/to/30D.CR2 wsl -e bash runtime/test.sh    # adds the end-to-end develop job
#  1. host: lifecycle, init-failure unwinding, input, rendering, configuration and jobs
#     (test_runtime.c) must pass;
#  2. negative controls: each mutant of sl_runtime.c (or film_jpeg.c) must FAIL that same test;
#  3. target: sl_runtime.c compiles for armv5te and calls no C library I/O or allocator.
# Builds and writes only inside a temp dir. [HOST] evidence only. GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
E=../engine/src G=../gui P=../payload/text
INC="-I. -I$E -I$G -I$P"
CFLAGS="-std=c99 -O2 $INC"

# Engine, GUI and the 30D key decoder are built once, unmodified, without -Werror (not ours).
for f in config.c config_file.c film.c color.c grain.c image.c profile_io.c jpeg.c raw_dev.c \
         cr2_meta.c cr2_decode.c lj92.c; do
    gcc $CFLAGS -w -c "$E/$f" -o "$T/e_${f%.c}.o"
done
gcc $CFLAGS -w -c "$G/sl_gui_model.c" -o "$T/g_model.o"
gcc $CFLAGS -w -c "$G/sl_gui_render.c" -o "$T/g_render.o"
gcc $CFLAGS -w -c "$P/sl_input.c" -o "$T/p_input.o"
gcc $CFLAGS -Wall -Wextra -Werror -c sl_psim.c -o "$T/psim.o"
gcc $CFLAGS -Wall -Wextra -Werror -c test_runtime.c -o "$T/test.o"

mkdir "$T/store"
cp ../engine/profiles/*.film "$T/store/"

run() {   # runtime source, film_jpeg source
    gcc $CFLAGS -Wall -Wextra -Werror -o "$T/t" "$1" "$2" "$T"/*.o -lm && timeout 300 "$T/t" "$T/store"
}

run sl_runtime.c "$E/film_jpeg.c"

mutant() {   # name, sed expression, file (sl_runtime.c by default)
    f=${3:-sl_runtime.c}
    tr -d '\r' < "$f" > "$T/o.c"   # CRLF checkouts: the controls match on LF text
    sed "$2" "$T/o.c" > "$T/m.c"
    if cmp -s "$T/o.c" "$T/m.c"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    if [ "$f" = sl_runtime.c ]; then set -- "$1" "$T/m.c" "$E/film_jpeg.c"; else set -- "$1" sl_runtime.c "$T/m.c"; fi
    if run "$2" "$3" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected"
}
mutant "input not closed"            's/pf->input_close(pf->ctx);/;/'
mutant "display not closed"          's/pf->display_close(pf->ctx);/;/'
mutant "GUI memory not released"     's/pf->release(pf->ctx, rt->gui);/;/'
mutant "no unwind on init failure"   's/^fail:$/fail: if (0)/'
mutant "contract version unchecked"  's/pf->contract_minor < SL_CONTRACT_MINOR/0/'
mutant "display/input caps unchecked" 's/if ((pf->caps & (SL_CAP_DISPLAY | SL_CAP_INPUT)) != (SL_CAP_DISPLAY | SL_CAP_INPUT)) {/if (0) {/'
mutant "storage used without caps"   's/if ((rt->pf->caps & need) != need)/if (0)/'
mutant "develop without storage caps" 's/if ((rt->pf->caps & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE)) != (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE)) {/if (0) {/'
mutant "MENU unmapped"               's/case INPUT_MENU: return SL_GUI_BACK;//'
mutant "redraw requests dropped"     's/rt->redraw = 1;/;/'
mutant "settings never saved"        's/rc = save_config(rt);/rc = SL_OK;/'
mutant "GUI edits not marked dirty"  's/rt->config_dirty = 1;/;/'
mutant "saved settings not shown"    's/^    config_to_gui(rt);$/;/'
mutant "events per step unbounded"   's/i < SL_RT_EVENTS_STEP/1/'
mutant "full queue overwritten"      's/rt->job_count == SL_RT_MAX_JOBS/0/'
if [ -n "$SL_TEST_CR2" ]; then
    mutant "job ignores film profile" 's/SL_RT_JPEG_QUALITY, &film)/SL_RT_JPEG_QUALITY, NULL)/'
    mutant "develop writes final path" 's/enc = sl_jpeg_begin(tmp_path,/enc = sl_jpeg_begin(jpeg_path,/' "$E/film_jpeg.c"
    mutant "partial temp JPEG kept"   's/^        remove(tmp_path);/;/' "$E/film_jpeg.c"
else
    echo "skip controls needing SL_TEST_CR2"
fi

# Target: portable, and every resource comes through the adapter.
CROSS=${CROSS:-arm-none-eabi-}
${CROSS}gcc -march=armv5te -marm -mfloat-abi=soft -std=c99 -Os -Wall -Wextra -Werror $INC \
    -fstack-usage -c sl_runtime.c -o "$T/sl_runtime.arm.o"
undef=$(${CROSS}nm -u "$T/sl_runtime.arm.o" | awk '{print $2}' | sort | tr '\n' ' ')
bad=$(echo "$undef" | tr ' ' '\n' | grep -vE '^(sl_|mem(cpy|set)$|strlen$|__aeabi_|$)' || true)
if [ -n "$bad" ]; then echo "FAIL ARM: unexpected externals: $bad"; exit 1; fi
echo "ok   ARM build: externals = $undef"
echo "     stack: $(awk '{printf "%s %s B; ", $1, $2}' "$T/sl_runtime.arm.su" | sed 's/[^ ]*sl_runtime.c:[0-9]*:[0-9]*://g')"
echo "runtime test passed"
