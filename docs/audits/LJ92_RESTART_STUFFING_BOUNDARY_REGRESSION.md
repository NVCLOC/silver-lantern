# LJ92 restart-marker and FF00-stuffing buffer-boundary regression tests

**Date:** 2026-12-01  
**Worktree:** `C:/Users/Ari/.t3/worktrees/silver-lantern/lj92-restart-stuffing-regression`  
**Branch:** `test/lj92-restart-stuffing-boundary`  
**Base:** `photography/integration-raw-jpeg` @ `6d1199f` (completed photography consolidation branch)  
**Audit read:** `939efc8` (`docs/audits/BOUNDED_RAW_DECODER_56F4D91_AUDIT.md`) — flagged restart-marker and FF00 byte-stuffing refill-boundary cases as untested risk areas.  
**Production code modified:** none.

## Scope

Add targeted LJ92 regression tests for:

1. Restart markers (`FF Dx`) crossing file-backed input-buffer refill boundaries.
2. `FF 00` byte stuffing crossing file-backed input-buffer refill boundaries.

Tests use independently known expected samples derived from the lossless JPEG (SOF3, predictor 1) spec, not decoder-to-decoder comparisons.

## Implementation

Added `test_lj92_restart_and_stuffing_boundaries()` in `engine/tests/run.c` and registered it from `main()`. Helpers added in test code only: `lj92_put_u16()` and `lj92_build_stream()` (minimal valid LJ92 stream builder with optional DRI/restart interval and caller-supplied entropy bytes).

Each case asserts:

- Memory decode (`sl_lj92_decoder_init` + `sl_lj92_decode_all`) matches the independently known expected sample. This validates stream construction against known values.
- File-backed decode (`sl_lj92_decoder_init_file` + `sl_lj92_decode_all`) matches the same independently known expected sample across buffer sizes `4,5,6,7,8,9,10,11,12,16,32,64,256`.

## Cases

### Case 1 — Restart marker crossing refill boundary

- Image: 1x2, 1 component, 8-bit, predictor 1, restart interval 1 MCU.
- DHT: symbol 0 = 1-bit code `0`, symbol 1 = 1-bit code `1`.
- Expected derivation:
  - `vpred` starts at `1<<(8-1)=128`.
  - Row 0, col 0: `diff=0`, sym 0 (`0`), sample `128+0=128`.
  - Restart before row 1: `vpred` reset to 128; RST0 (`FF D0`) skipped.
  - Row 1, col 0: `diff=+1`, sym 1 (`1`) + extra bit `1`, sample `128+1=129`.
- Independently known expected output: `[128, 129]`.
- Entropy bytes (hand-constructed): `7F FF D0 C0` (`0x7F` = `0` + seven padding 1s; `FF D0` = RST0; `0xC0` = `11` + six padding 0s, padding unread by decoder).

### Case 2 — FF00 byte stuffing crossing refill boundary

- Image: 1x4, 1 component, 8-bit, predictor 1, no restart.
- DHT: same 2-symbol table.
- Expected derivation:
  - `vpred` starts at 128.
  - col 0: `diff=+1`, sym 1 (`1`) + extra `1`, sample 129, `vpred=129`.
  - col 1: `pred=129`, `diff=+1`, sample 130.
  - col 2: `pred=130`, `diff=+1`, sample 131.
  - col 3: `pred=131`, `diff=+1`, sample 132.
- Independently known expected output: `[129, 130, 131, 132]`.
- Entropy bits: `11 11 11 11` = `11111111` = `0xFF` data byte; JPEG byte stuffing encodes as `FF 00`.

## Verification `[HOST]`

Environment: WSL Linux, `cc -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter`, worktree at `C:/Users/Ari/.t3/worktrees/silver-lantern/lj92-restart-stuffing-regression/engine`.

Commands:

```sh
cd /mnt/c/Users/Ari/.t3/worktrees/silver-lantern/lj92-restart-stuffing-regression/engine
make -j4 tests/run
./tests/run
make -j4 test
```

Observed:

- `tests/run`: **159 passed, 0 failed** (includes `lj92 restart/stuffing buffer boundaries`).
- `tests/test_jpeg_stream`: **610 passed, 0 failed** (from `make test`).
- Total: **769 passed, 0 failed**.
- CR2-fixture-gated tests skipped as expected (`SL_TEST_CR2`/`SL_TEST_CR2_14BIT` not set).

## Failures / findings (no production code changed)

### F1 — FF00 stuffed byte in `sl_lj92_bitstream_skip_restart` scan-back region can loop (code-review finding, not fixed)

While constructing a combined restart+stuffing case, code review identified a potential infinite loop in `sl_lj92_bitstream_skip_restart` (`engine/src/lj92.c`). When the function scans forward and encounters `FF 00` (a byte-stuffed data byte, not a restart marker), it takes the non-restart-marker path and executes `bs->pos--`, stepping back to the `FF` position. The next iteration re-reads the same `FF 00` pair and repeats, making no forward progress.

This is reachable when a stuffed `FF 00` data byte appears in the region scanned by skip_restart (e.g., padding/stuffed bytes before a restart marker that fall within the 2-byte backtrack window). It was **not** exercised as an automated test because it would hang the test process. No production code was changed per task instructions. Recommended follow-up: handle `FF 00` in skip_restart by advancing past the stuffed pair (or by not stepping back), then add the combined restart+stuffing regression case.

### F2 — Initial test stream construction was undersized for parser (test bug, fixed in test code)

The initial hand-crafted streams were < 64 bytes; `sl_lj92_parse_buffer` rejects buffers with `n < 64`. The test builder was fixed to pad to 64 bytes after EOI. No production code changed.

## Evidence tags

- `[HOST]` — tests compiled and executed in WSL on this host.
- `[SRC]` — F1 identified by source inspection during test construction; not runtime-exercised.