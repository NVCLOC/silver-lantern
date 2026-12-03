#!/bin/bash
# Negative controls for the portable runtime: each mutant removes one behaviour from
# sl_runtime.c or sl_cr2src.c, and test_runtime must then FAIL. Run via `make controls`
# (WSL/Linux; needs the host objects from `make test`). With SL_TEST_CR2 set to a genuine
# 30D CR2, the RAW-path mutants run too. Builds only inside a temp dir. GPLv2.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
# The adapter objects define sl_input_event too; test_runtime links the simulator's client.
OBJS=$(ls build/host/*.o | grep -v -E '/sl_30d(_emu)?\.o$')
n=0

mutant() {   # name, file, sed expression, optional raw-fixture flag
    tr -d '\r' < "$2" > "$T/orig.c"   # CRLF checkouts: the expressions match LF text
    sed "$3" "$T/orig.c" > "$T/$2"
    if cmp -s "$T/orig.c" "$T/$2"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    gcc -O2 -std=c99 -w $CPP -DPROFILE_DIR="\"$PWD/../engine/profiles\"" -o "$T/t" \
        test_runtime.c "$T/$2" $(echo "$OBJS" | grep -v "/${2%.c}\.o$") -lm
    if SL_TEST_CR2="${4:+$SL_TEST_CR2}" timeout 600 "$T/t" "$T/store" > "$T/log" 2>&1; then
        echo "FAIL control '$1': mutant accepted"; exit 1
    fi
    if ! grep -q '^FAIL' "$T/log"; then
        echo "FAIL control '$1': test did not report an assertion failure"; exit 1
    fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

R=sl_runtime.c
mutant "input events per step unbounded" $R 's/i < SL_RT_EVENTS_PER_STEP/1/'
mutant "job rows per step unbounded"     $R 's/k < SL_RT_ROWS_PER_STEP \&\& //'
mutant "job arena not released"          $R 's/if (rt->job_mem.base) pf->arena_release(pf->ctx, &rt->job_mem);/;/'
mutant "stream arena not released"       $R 's/if (rt->job_aux.base) pf->arena_release(pf->ctx, &rt->job_aux);/;/'
mutant "partial JPEG kept"               $R 's/if (job->out_opened \&\& job->result != SL_OK) {/if (0) {/'
mutant "existing output overwritten"     $R 's/SL_FILE_CREATE_EXCL/SL_FILE_WRITE/'
mutant "live config slot overwritten"    $R 's/slot = rt->cfg_slot == 0 ? 1 : 0;/slot = 0;/'
mutant "storage touched without caps"    $R 's/if (!storage_ok(rt, 0)) {/if (0) {/'
mutant "saved settings not shown"        $R 's/it->value_index = setting_index(s, setting_options(it, s), \*setting_field(&rt->cfg, s));/;/'
mutant "GUI settings not saved"          $R 's/\*f = setting_value(s, it->value_index);/;/'
mutant "develop settings ignored"        $R 's/sl_config_build_effective_profile(&rt->cfg, &base, rt->job.profile);/*rt->job.profile = base;/'
mutant "grain not rendered"              $R 's/sl_film_compile(rt->job.film, rt->job.profile);/rt->job.profile->grain_intensity = 0; sl_film_compile(rt->job.film, rt->job.profile);/'
mutant "halation/bloom not rendered"     $R 's/sl_film_compile(rt->job.film, rt->job.profile);/rt->job.profile->halation_intensity = 0; rt->job.profile->bloom = 0; sl_film_compile(rt->job.film, rt->job.profile);/'
mutant "streaming NR not rendered"       $R 's/job->dn = sl_denoise_stream_init(/job->dn = NULL; if (0) sl_denoise_stream_init(/'
mutant "hot-pixel toggle ignored"        $R 's/int nr_hp = rt->cfg.hot_pixel;/int nr_hp = 1;/'
mutant "chroma NR not applied"           $R 's/fx_t nr_ch = sl_config_chroma_nr(&rt->cfg);/fx_t nr_ch = 0;/'
D=sl_denoise_stream.c
mutant "streaming hot-pixel threshold ignored" $D 's/#define DN_HP_THRESH 48/#define DN_HP_THRESH 0/'
mutant "streaming luma edge not gated"   $D 's/#define DN_LUMA_EDGE 24/#define DN_LUMA_EDGE 255/'
if [ -n "$SL_TEST_CR2" ]; then
    C=sl_cr2src.c
    mutant "RAW read without read_at cap" $R 's/if (!(rt->caps.flags \& SL_CAP_FILE_READ_AT)) return SL_ERR_UNSUPPORTED;/;/' raw
    mutant "CR2 input window not refilled" $C 's/if (keep >= REFILL_AT || c->next_off >= s->end_off) return SL_OK;/return SL_OK;/' raw
    mutant "CR2 demosaic loses row below"  $C 's/s->ring\[next % 3\]/s->ring[y % 3]/' raw
    mutant "CR2 maker-note WB ignored"     $C 's/sl_raw_dev_defaults(&s->opts, &s->meta);/sl_raw_dev_defaults(\&s->opts, NULL);/' raw
else
    echo "skip RAW-path controls: SL_TEST_CR2 not set"
fi
echo "controls: $n/$n mutants rejected"
