#!/bin/bash
# Negative controls for the CF file adapter (sl_fio.c) and the 30D adapter's storage path
# (sl_30d.c with a mounted filesystem). Each mutant removes one behaviour the adapter must
# have; test_cf must then FAIL. Run via `make controls` (WSL/Linux, after the host objects
# exist). Builds in a temp dir. GPLv2. Part of Silver Lantern.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CPP="-I. -I../engine/src -I../gui -I../payload/text"
PROF="-DPROFILE_DIR=\"$(cd ../engine/profiles && pwd)\""
# test_cf links the real objects except sl_simpf.o (never linked: test_cf provides
# sl_input_event through sl_30d.o) and the one file each mutant replaces.
OBJS=$(ls build/host/*.o | grep -v -E '/sl_simpf\.o$')
n=0

mutant() {   # name, file, sed expression
    base=$(basename "$2" .c)
    objs=$(echo "$OBJS" | grep -v "/$base\.o$")
    tr -d '\r' < "$2" > "$T/orig.c"   # CRLF checkouts: the expressions match LF text
    sed "$3" "$T/orig.c" > "$T/$2"
    if cmp -s "$T/orig.c" "$T/$2"; then echo "FAIL control '$1': sed did not apply"; exit 1; fi
    gcc -O2 -std=c99 -w $CPP $PROF -o "$T/t" test_cf.c "$T/$2" $objs -lm
    if timeout 300 "$T/t" > "$T/log" 2>&1; then echo "FAIL control '$1': mutant accepted"; exit 1; fi
    echo "ok   control '$1' rejected ($(grep -c '^FAIL' "$T/log") failing checks)"
    n=$((n + 1))
}

F=sl_fio.c
mutant "SL prefix dropped: names reach the card root" $F 's/r = strlen(f->root);/r = 0;/'
mutant "leading-dot name accepted (traversal)"        $F "s/if (!n || !n\[0\] || n\[0\] == '.') return 0;/if (!n || !n[0]) return 0;/"
mutant "read_at leaves the sequential position moved" $F "s/rstr = f->svc.seek(f->svc.ctx, s->sfd, (int32_t)pos, SL_FIO_SEEK_SET, \&dummy);/rstr = SL_OK;/"
mutant "read_at ignores its offset"                   $F "s/(int32_t)offset, SL_FIO_SEEK_SET/(int32_t)0, SL_FIO_SEEK_SET/"
mutant "close does not release the handle"            $F 's/    s->live = 0;/    ;/'
mutant "per-call read/write bound dropped"            $F 's/if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;/if (0) len = SL_FIO_MAX_IO;/'
mutant "write-only handle readable"                   $F 's/if (s->wronly) { f->rejects++; return SL_ERR_INVALID_ARG; }/if (0) { f->rejects++; return SL_ERR_INVALID_ARG; }/'
mutant "read-only handle writable"                    $F 's/if (!s->wronly) { f->rejects++; return SL_ERR_INVALID_ARG; }/if (0) { f->rejects++; return SL_ERR_INVALID_ARG; }/'
mutant "exists reports every name present"            $F 's/if (st != SL_OK) return service_status(st);/if (st != SL_OK) return SL_OK;/'
mutant "failed write hides the bytes that landed"     $F 's/\*out_written = put;/if (st == SL_OK) *out_written = put;/'
mutant "unsupported modes accepted"                   $F 's/if (mode == SL_FILE_APPEND || mode == SL_FILE_RDWR)/if (0)/'
mutant "exclusive create falls back to truncate"      $F 's/else if (mode == SL_FILE_CREATE_EXCL) st = f->svc.create_excl(f->svc.ctx, path, \&sfd);/else if (mode == SL_FILE_CREATE_EXCL) st = f->svc.create(f->svc.ctx, path, \&sfd);/'
mutant "failed close consumes the handle"             $F 's/if (!close_status_spent(st)) {/if (0) {/'
mutant "shutdown ignores live handles"                $F 's/if (f->files_live > 0) return SL_ERR_BUSY;/if (0) return SL_ERR_BUSY;/'
mutant "service errors reported as success"           $F 's/return (st <= SL_ERR_UNSUPPORTED \&\& st >= SL_ERR_EXISTS) ? st : SL_ERR_IO;/return SL_OK;/'

A=sl_30d.c
mutant "filesystem claimed without a mounted card"    $A 's/if (a->has_fs) {/if (fio_present(\&a->svc.fio)) {/'
mutant "updater context reported with a filesystem"   $A 's@out->storage_flags = SL_STORAGE_UPDATER_CONTEXT;   /\* no filesystem in this context \*/@out->storage_flags = SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE;@'
mutant "sync advertised without a sync call"          $A 's/out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK | SL_CAP_FILE_READ_AT;/out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK | SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC;/'
mutant "shutdown bypasses the storage arbiter"        $A 's@sl_status_t fsst = sl_store_shutdown(\&a->store);@sl_status_t fsst = SL_OK;@'
mutant "filesystem mounted with no card"              $A 's/if (fio_present(\&svc->fio) \&\& a->has_cf)/if (fio_present(\&svc->fio))/'
mutant "capture signal ignored by the adapter"        $A 's@    return sl_store_set_capture(\&a->store, active); /\* O(1): a word store, no card call \*/@    (void)active; return 0;@'

# Storage arbitration (sl_store.c): the rules that keep Canon's card out of SL's hands.
S=sl_store.c
mutant "deferred write ignores the handle direction"   $S 's@if (!handle_write_ok(s, fd)) {@if (!handle_live(s, fd)) {@'
mutant "queue overflow reported as accepted"           $S 's@if (!queue_write(s, fd, buf, len)) {@if (queue_write(s, fd, buf, len), 0) {@'
mutant "deferred write drops the per-call bound"       $S 's@        if (len > SL_FIO_MAX_IO) len = SL_FIO_MAX_IO;    /\* the adapter.s per-call bound \*/@        if (0) len = len;@'
mutant "queued bytes skipped by the next call"         $S 's@if (s->pending_bytes > 0) return sl_store_drain(s);@if (0) return sl_store_drain(s);@'
mutant "capture handshake ignored"                     $S 's@if (active \&\& s->in_call) {@if (0) {@'
mutant "raced output reported clean"                   $S 's@if (suspect) return SL_ERR_UNTRUSTED;@if (0) return SL_ERR_UNTRUSTED;@'
mutant "failed close consumes the caller's handle"     $S 's@    if (st != SL_OK \&\& st != SL_ERR_NOT_FOUND \&\& st != SL_ERR_INVALID_ARG) {@    if (0) {@'
mutant "drain writes while Canon records"              $S 's@if ((st = card_begin(s, c->fd)) != SL_OK) return st;   /\* a shot started between calls \*/@if (0) return st;@'
mutant "shutdown ignores buffered bytes"               $S 's@if (s->pending_bytes > 0) return st != SL_OK ? st : SL_ERR_BUSY;@if (0) return st != SL_OK ? st : SL_ERR_BUSY;@'
mutant "shutdown while Canon records"                  $S 's@if (s->capture) return SL_ERR_BUSY;             /\* do not touch the card Canon is writing \*/@if (0) return SL_ERR_BUSY;@'

# Teardown ownership (sl_runtime.c): an interrupted job is never forgotten.
R=sl_runtime.c
mutant "interrupted job forgotten"                     $R 's@    job->cleanup = 1;@    job->cleanup = 0;@'
mutant "retained close forgotten"                      $R 's@        if (!close_done(st)) return st;          /\* retained: retry, never forget the handle \*/@        if (0) return st;@'
mutant "config save abandons a retained slot handle"   $R 's@    if (!close_done(cst)) {                   /\* retained: retry the close before anything new \*/@    if (0) { @'

echo "controls_cf: $n/$n mutants rejected"
