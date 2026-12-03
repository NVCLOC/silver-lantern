#!/usr/bin/env bash
# Compile one changed rule at a time. The real-file test must reject each change.
set -euo pipefail
cd "$(dirname "$0")"
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
unset CF_POLICY_CR2

control() {
    local name=$1 old=$2 replacement=$3 expected=$4
    local scratch="$root/$name"
    mkdir -p "$scratch/card"
    python3 - "$old" "$replacement" "$scratch/sl_cf_policy.c" <<'PY'
import sys
from pathlib import Path

original, changed, output = sys.argv[1:]
source = Path("sl_cf_policy.c").read_text()
if source.count(original) != 1:
    raise SystemExit(f"control no longer selects one site: {original!r}")
Path(output).write_text(source.replace(original, changed))
PY
    "${CC:-cc}" -O2 -std=c99 -I. -I../engine/src -ffunction-sections -fdata-sections \
        -Wl,--gc-sections test_cf_policy.c "$scratch/sl_cf_policy.c" \
        ../engine/src/config.c ../engine/src/film.c -o "$scratch/test"
    if "$scratch/test" "$scratch/card" >"$scratch/log" 2>&1 ||
        ! grep -Fq -- "$expected" "$scratch/log"; then
        cat "$scratch/log"
        printf '%s failed to produce its expected assertion\n' "$name" >&2
        return 1
    fi
    printf '%s rejected\n' "$name"
}

control no-card-grant \
    $'if (st != SL_OK) return st;\n    fd = s->io.open_original' \
    'fd = s->io.open_original' \
    'h->held == 1'
control wrong-stage-extension \
    $'output_path(path, id, ".TMP");\n    st = enter(s);\n    if (st != SL_OK) return st;\n    fd = s->io.create_stage' \
    $'output_path(path, id, ".JPG");\n    st = enter(s);\n    if (st != SL_OK) return st;\n    fd = s->io.create_stage' \
    'strcmp(path + 14, ".TMP") == 0'
control skipped-output-sync \
    'if (st == SL_OK) st = sync_file(s, s->output, &attempted);' \
    '(void)attempted;' \
    'h->synced == 1 && h->live == 1'
control ignored-cancellation \
    '!s->in_service && !s->cancelled && s->settings < 0' \
    '!s->in_service && s->settings < 0' \
    'sl_cf_develop_finish(s) == SL_ERR_BUSY && h->op_count == before'
control lost-close-ownership \
    'if (released == 1) *fd = -1;' \
    'if (released == 1 || st == SL_ERR_IO) *fd = -1;' \
    'sl_cf_policy_reap(s) == SL_OK && h->live == 0'
control replaced-current-settings \
    'open_slot(s, current == 0 ? 1 : 0, SL_FILE_WRITE)' \
    'open_slot(s, current == 1 ? 1 : 0, SL_FILE_WRITE)' \
    'loaded.sequence == 1 && loaded.ev_comp_milli == 500'

printf 'CF policy: 6 mutation controls rejected\n'
