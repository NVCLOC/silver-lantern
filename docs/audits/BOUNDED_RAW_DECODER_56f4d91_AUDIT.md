# Bounded RAW decoder audit — commit `56f4d91`

**Branch audited:** `photo/bounded-compressed-raw-input` (commit `56f4d91620ff90e33db3d091136309645b70bb37`)  
**Audit worktree:** `C:/Users/Ari/.t3/worktrees/silver-lantern/audit-bounded-raw-56f4d91` (isolated)  
**Auditor:** independent audit session (this agent)  
**Date:** 2026-12-01  
**Production decoder code modified:** none. Audit artifacts only.

## Scope

Audit the bounded compressed RAW input change in `56f4d91` for:

1. Multi-slice CR2 compatibility regression.
2. Decoder correctness across input buffer boundaries.
3. Comparison of genuine RAW samples against the previous decoder.
4. Targeted regression cases and documentation of findings.

Files changed by the audited commit: `docs/handover/PHOTO_MEMORY.md`, `engine/src/cr2_decode.c`, `engine/src/cr2_decode.h`, `engine/src/lj92.c`, `engine/src/lj92.h`, `engine/src/raw_dev.c`, `engine/tests/run.c`.

## Method

- **Static code review** of `56f4d91` diff and resulting source (`cr2_decode.c/h`, `lj92.c/h`, `raw_dev.c`, `cr2_meta.c/h`, tests).
- **Baseline host tests** in isolated audit worktree: `make test` (engine). `[HOST]`
- **Synthetic LJ92 boundary harness** (`docs/audits/audit_lj92_bounds.c`, audit artifact, not production code) compiled against audit tree objects; compares memory decode vs file-backed decode across buffer sizes 4..65536. `[HOST]`
- **Genuine RAW comparison**: attempted. No CR2 fixtures were present in the audit environment (no `SL_TEST_CR2`/`SL_TEST_CR2_14BIT`, no files under worktree assets, no `/mnt/c/DATA/CannonRAW`, no `C:\Users\Ari\**\*.CR2` within targeted search depth). Genuine-sample comparison could not be executed in this environment; see Limitations.

## Baseline verification `[HOST]`

Command (WSL): `cd /mnt/c/Users/Ari/.t3/worktrees/silver-lantern/audit-bounded-raw-56f4d91/engine && make -j4 test`

Observed:

- `tests/run`: **119 passed, 0 failed**. CR2-fixture-dependent tests skipped (`SL_TEST_CR2 not set`).
- `tests/test_jpeg_stream`: **587 passed, 0 failed**.
- Total host tests executed in this environment: **706 passed, 0 failed**.

Note: commit message reports 149 passed in `tests/run` with `SL_TEST_CR2` and `SL_TEST_CR2_14BIT` fixtures set. The 30-test delta is consistent with fixture-gated tests being skipped here; this is an environment limitation, not a contradiction.

## Findings

### 1) Multi-slice CR2 compatibility

**Status: behavior change; clean rejection, not silent corruption. Potential compatibility regression for previously-decodable multi-slice inputs.**

- **Before 56f4d91** (`56f4d91^:engine/src/cr2_decode.c`): raw decode read `m.raw_offset/raw_length` as a single contiguous buffer and called `sl_lj92_decoder_init` on the whole segment. No check of `m.slices[0]`.
- **After 56f4d91** (`cr2_decode.c:sl_cr2_validate_meta`): rejects when `!m->raw_offset || !m->raw_length || m->slices[0] > 1` with comment "Multi-slice CR2 reconstruction not implemented; reject to avoid silent corruption."
- **Metadata parsing** (`cr2_meta.c`): reads `0xC640` (3 SHORTs) into `slices[0..2]`. No slice-aware decoding/reassembly exists anywhere in the engine.
- **Assessment**: For Canon CR2, `slices[0] > 1` indicates multiple horizontal slices; correct decode requires slice-aware reconstruction. The old single-stream decode would not correctly reconstruct multi-slice images; it would likely fail or produce corrupted output. Therefore rejecting is safer than silent corruption. However, any workflow that previously accepted a multi-slice file (even incorrectly) will now get an explicit failure. This is an intentional compatibility narrowing and should be treated as a regression risk until multi-slice support is implemented and verified with real fixtures.
- **Evidence gap**: No multi-slice CR2 fixture was available in this environment. The regression determination is based on static analysis `[SRC]`, not fixture execution `[HOST]`.

**Recommendation:** Keep the clean rejection. Add a targeted regression test with a synthetic/mocked metadata case where `slices[0]==2` and confirm all raw decode entry points return failure. Add real multi-slice fixture coverage before claiming compatibility.

### 2) Buffer-boundary correctness

**Status: synthetic boundary tests pass; code review identifies restart-marker refill edge case requiring targeted test/confirmation.**

#### 2.1 Synthetic boundary harness `[HOST]`

`docs/audits/audit_lj92_bounds.c` builds minimal valid lossless JPEG streams (SOF3/DHT/SOS, predictor 1, constant samples) and compares memory decode (`sl_lj92_decoder_init` + `sl_lj92_decode_all`) against file-backed decode (`sl_lj92_decoder_init_file` + `sl_lj92_decode_all`) at buffer sizes 4,16,64,256,1024,4096,65536.

Cases: 2x2x1 8-bit, 1x1x1 12-bit, 64x64x1 12-bit, 8x8x2 12-bit, 3596x1x1 12-bit, 16x16x1 14-bit.

Result: **42 pass, 0 fail**.

This supports byte-identical decode across buffer boundaries for the exercised simple streams (no restarts, no byte-stuffing stress, no corrupted markers).

#### 2.2 Code review findings `[SRC]`

- **Refill keeps 2 bytes** (`bs_file_fill`): preserves last 2 bytes for restart backtrack. Reasonable, but only safe if restart scan never needs more than 2 bytes of lookbehind across a refill.
- **Restart skip scans across refills** (`sl_lj92_bitstream_skip_restart`): backs up 2, then scans forward byte-by-byte using `bs_ensure_byte`, which may refill. Refill discards bytes before `pos-2`, so the scan can make forward progress, but restart-marker detection at exact refill boundaries is a high-risk area. No restart-marker boundary test exists in the added regression tests.
- **FF stuffing across boundary**: `bs_fill` handles `0xFF 0x00` by looking ahead one byte via `bs_ensure_byte`; if lookahead triggers refill, correctness depends on refill preserving the FF/00 pair. The 2-byte keep may be sufficient because FF is consumed and 00 lookahead is next; needs targeted test.
- **File-backed bitstream owns buffer but shares fp**: `sl_lj92_decoder_init_file` owns `fp` and allocates `dec->input_buf`; `sl_lj92_decode_stream` sets up a bitstream that borrows `dec->fp` and `dec->input_buf` (`bs.fp_owned` remains 0 in the stream path, so `sl_lj92_bitstream_close` would not close/free - and stream does not call close). This is intentional reuse; `sl_lj92_decoder_close` owns cleanup. Correct as long as no code path closes the borrowed bitstream. `[SRC]`
- **`sl_lj92_bitstream_init_fp` primes buffer and sets `bs->fp_owned=0`**; `init_file` sets `fp_owned=1`. Correct.
- **Error handling on short read**: `bs_file_fill` returns -1 on `ferror` or seek failure and sets `bs->error`. `read_file_chunk` returns -1 on `fread==0`. Good.
- **`sl_lj92_parse_file` bounded read**: reads initial 64K/length then retries up to 1MB if parse fails. This bounds memory but means a pathological header larger than 1MB without SOS/DHT parseable would fail. Acceptable documented tradeoff; no such case observed.

**Recommendation:** Add targeted regression tests for (a) restart marker `FF Dx` straddling a file-buffer refill boundary, (b) `FF 00` byte stuffing straddling refill boundary, (c) `FF Dx` restart marker immediately after refill. These are the highest-risk boundary cases.

### 3) Genuine RAW sample comparison vs previous decoder

**Status: not executed in this environment.**

- The audited commit message claims byte-identical decoded samples on IMG_0001.CR2, IMG_0002.CR2, IMG_9678.CR2 (Canon EOS 30D, 12-bit, 1 slice) and SAMPLE.CR2 (Canon EOS M, 14-bit, 1 slice), across buffer sizes. `[DOC - commit message claim, not independently reproduced here]`
- No CR2 fixtures were available locally during this audit. Targeted searches checked: audit/worktree assets, `C:\Users\Ari\AppData\Local\Temp\opencode` for `*.cr2`, `C:\Users\Ari` maxdepth 3 for `*.CR2`, and WSL `/mnt/c/DATA/CannonRAW`. None found.
- I did not modify production decoder code and did not fetch external fixtures.

**Recommendation:** Re-run the commit's claimed comparison in an environment with the named fixtures, capturing SHA-256 of decoded sample buffers for old and new decoders and recording results in VERIFICATION with `[HOST]` evidence tag. Include at least one multi-slice CR2 if available to confirm the rejection behavior is intentional.

### 4) Test coverage gaps (regression targets)

Existing `test_bounded_raw_input` covers: null args, buf size clamp/reset, malformed/truncated/invalid-offset/corrupted-segment failure, and fixture-gated byte-identical decode across buffer sizes. Gaps:

| Gap | Risk | Suggested regression |
|---|---|---|
| `slices[0] > 1` rejection | Multi-slice regression/intent check | Synthetic CR2 metadata with slices[0]=2 passed through all decode entry points; expect -1. |
| Restart marker at buffer boundary | Silent decode corruption/failure | Build LJ92 with restart interval and buffer size chosen so `FF Dx` lands at refill edge. |
| `FF 00` stuffing at buffer boundary | Bitstream desync | Crafted entropy with stuffed byte pair at `fbuf_cap` boundary. |
| `sl_lj92_decoder_init_file` with length=0 on non-seekable/edge cases | Error handling | Already partially covered by parser path; add explicit test for length==0 normal file. |
| `sl_cr2_set_input_buf_size` thread/global state | Concurrency/global mutation | Document as global; add note/test if multi-threaded decode ever expected. |
| File-backed decode where header > initial 64K | Header parse fallback | Synthetic JPEG with large APP segment before SOS. |
| `sl_lj92_decoder_close` idempotency/double-close | Undefined behavior | Call close twice; expect no crash/leak under sanitizers where possible. |
| Partial fread/ferror during entropy refill | Truncated input safety | Use a pipe or custom FILE wrapper; at minimum, truncate file mid-entropy (already partly done) with small buf sizes. |

## Audit artifacts

- `docs/audits/BOUNDED_RAW_DECODER_56f4d91_AUDIT.md` (this report)
- `docs/audits/audit_lj92_bounds.c` (synthetic boundary harness; not production code)

## Commands run

```sh
# baseline (WSL)
cd /mnt/c/Users/Ari/.t3/worktrees/silver-lantern/audit-bounded-raw-56f4d91/engine
make -j4 test

# synthetic boundary harness (WSL)
gcc -O2 -std=c99 -Wall -Wextra -Iengine/src -o /tmp/audit_lj92_bounds docs/audits/audit_lj92_bounds.c engine/src/lj92.o -lm
/tmp/audit_lj92_bounds
```

## Verdict

- **Multi-slice CR2 compatibility:** changed intentionally from "attempt single-stream decode" to "clean reject when `slices[0]>1`". This avoids silent corruption but is a compatibility regression for any multi-slice input; no multi-slice fixture was available to confirm old behavior or validate new rejection on real files. `[SRC]`
- **Buffer-boundary correctness:** synthetic memory-vs-file decode matched across 7 buffer sizes and 6 cases (42/42 pass). `[HOST]` Code review flags restart-marker and byte-stuffing refill-boundary cases as untested risk areas. `[SRC]`
- **Genuine RAW comparison:** not independently reproduced here due missing fixtures; commit message claims identical output on 4 fixtures. `[DOC only in this audit]`
- **Production decoder code:** not modified by this audit.

## Evidence tags

- `[SRC]` — static code inspection/reasoning.
- `[HOST]` — executed on host in this environment.
- `[DOC]` — claim from existing commit/docs, not independently reproduced.