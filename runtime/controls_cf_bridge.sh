#!/usr/bin/env bash
# Negative controls for the CF bridge and the runtime's commit. Each control changes one rule
# in sl_cf_bridge.c or sl_runtime.c; the real-file test must then fail at its named assertion.
# Run through `make cf-bridge-controls`, which passes the test's objects minus sl_runtime.o
# in OBJS. GPLv2.
set -euo pipefail
cd "$(dirname "$0")"
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
unset SL_TEST_CR2
objs=${OBJS:?run through make cf-bridge-controls}

control() {
    local name=$1 file=$2 old=$3 replacement=$4 expected=$5
    local scratch="$root/$name"
    mkdir -p "$scratch/run"
    cp sl_cf_bridge.c sl_runtime.c "$scratch/"
    python3 - "$old" "$replacement" "$scratch/$file" <<'PY'
import sys
from pathlib import Path

original, changed, path = sys.argv[1:]
source = Path(path).read_text()
if source.count(original) != 1:
    raise SystemExit(f"control no longer selects one site: {original!r}")
Path(path).write_text(source.replace(original, changed))
PY
    "${CC:-cc}" -O2 -std=c99 -I. -I../engine/src -I../gui -I../payload/text \
        -DPROFILE_DIR="\"$PWD/../engine/profiles\"" test_cf_bridge.c "$scratch/sl_cf_bridge.c" \
        "$scratch/sl_runtime.c" sl_cf_policy.c $objs -o "$scratch/test" -lm
    if "$scratch/test" "$scratch/run" >"$scratch/log" 2>&1 ||
        ! grep -Fq -- "$expected" "$scratch/log"; then
        cat "$scratch/log"
        printf '%s failed to produce its expected assertion\n' "$name" >&2
        return 1
    fi
    printf '%s rejected\n' "$name"
}

control runtime-never-commits sl_runtime.c \
    'if (job->result == SL_OK) {
            st = pf->file_sync(pf->ctx, job->out);' \
    'if (0) {
            st = pf->file_sync(pf->ctx, job->out);' \
    'rig.card.publications == 1'
control commit-busy-fails-job sl_runtime.c \
    'if (st == SL_ERR_BUSY) return st;
            if (st != SL_ERR_UNSUPPORTED) job->result = st;' \
    'if (st != SL_ERR_UNSUPPORTED) job->result = st;' \
    'sl_rt_idle(&rig.rt) && rig.rt.last_job_id == id && rig.rt.last_job_status == SL_OK'
control close-publishes sl_cf_bridge.c \
    '(void)sl_cf_policy_cancel(b->policy);    /* uncommitted: never publish it */
        st = sl_cf_policy_reap(b->policy);' \
    'st = sl_cf_develop_finish(b->policy);
        if (st != SL_OK) { (void)sl_cf_policy_cancel(b->policy); st = sl_cf_policy_reap(b->policy); }' \
    'rig.card.publications == 0'
control job-memory-from-base sl_cf_bridge.c \
    'if (!b->original) return b->base->arena_init(b->base->ctx, a, bytes, cls);' \
    'return b->base->arena_init(b->base->ctx, a, bytes, cls);' \
    'rig.sim.arena_peak == rig.rt.session_bytes'
control stage-left-behind sl_cf_bridge.c \
    'st = sl_cf_develop_discard(b->policy, b->id);' \
    'st = SL_OK;' \
    'rig.card.discards == 1'
control denied-grant-is-final sl_cf_bridge.c \
    'if (st == SL_ERR_INVALID_ARG) return SL_ERR_BUSY;' \
    'if (st == SL_ERR_INVALID_ARG) return SL_ERR_IO;' \
    'sl_rt_idle(&rig.rt) && rig.rt.last_job_id == id && rig.rt.last_job_status == SL_OK'
control no-capability-gate sl_cf_bridge.c \
    '!io->write || !io->sync || !io->space || !io->publish || !io->discard_stage ||' \
    '!io->write || !io->sync || !io->space || !io->publish ||' \
    'sl_cf_bridge_init(&b, &base, &partial, 1) == SL_ERR_UNSUPPORTED'

printf 'CF bridge: 7 mutation controls rejected\n'
