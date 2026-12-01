# LJ92 fixture work notes (audit 939efc8 follow-up)

Worktree: audit/lj92-fixtures-939efc8 (from photography/integration-raw-jpeg @ 6d1199f)

## Audit read (939efc8)
- Read: docs/audits/BOUNDED_RAW_DECODER_56f4d91_AUDIT.md (from audit/bounded-raw-56f4d91 @ 939efc8). Summary: multi-slice CR2 rejected; synthetic memory-vs-file boundary harness passed 42/42 for simple cases; risks noted for restart-marker and FF00 stuffing at refill boundaries; genuine RAW comparison not reproduced due missing fixtures.

## 4096-byte minimum buffer (important for test matrix)
- sl_cr2_set_input_buf_size clamps to SL_LJ92_MIN_INPUT_BUF (4096). Requests < 4096 are not distinct from 4096.
- File-backed LJ92 decoder enforces >=4096 minimum buffer in practice. Do not count clamped requests (< 4096) as distinct configurations. Focus refill-boundary tests on >= 4096 and on the 2-byte-keep refill behavior.

## Fixtures to build (independently expected)
1. Restart markers (RST0-RST7) with DRI set; reset predictors and skip markers at boundaries; test near refill boundaries.
2. FF00 byte stuffing (0xFF -> 0xFF 0x00) placed to straddle refill boundaries.
3. Refill boundaries via file-backed decode with buffer sizes >= 4096.

Expected outputs must be computed independently.

## Genuine fixtures from "Darmok" - documented procedures and outcome
- Searched for "Darmok", "genuine fixture", "documented procedures" retrieval steps in repo/worktrees: none found.
- Result: No documented procedure and no discoverable "Darmok" location in workspace. Could not retrieve genuine fixtures. No production code modified.


## Genuine fixtures retrieved from Darmok (this follow-up)
- Source: ri@darmok:/DATA/CannonRAW/ (accessed via native Windows ssh.exe/scp.exe, not WSL SSH).
- Retrieved into private temp dir (outside Git): C:\Users\Ari\AppData\Local\Temp\opencode\darmok_fixtures_939efc8\
  - IMG_0001.CR2 (7944133 bytes)
  - IMG_0002.CR2 (7884018 bytes)
  - IMG_9678.CR2 (6984870 bytes)
- Not found on Darmok: SAMPLE.CR2 (EOS M 14-bit sample referenced in audit claim) — documented absence.

## Regression check with genuine CR2 (host)
- In worktree lj92-fixtures-939efc8, engine tests:
  - SL_TEST_CR2=/mnt/c/Users/Ari/AppData/Local/Temp/opencode/darmok_fixtures_939efc8/IMG_0001.CR2 make test (WSL)
  - Result: 	ests/run **147 passed, 0 failed** (includes CR2-dependent bounded raw input checks); 	ests/test_jpeg_stream **610 passed, 0 failed**. [HOST]
