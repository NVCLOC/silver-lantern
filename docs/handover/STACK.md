# Stack diagnostic handover (master, unfinished)

> **Resolved offline 2026-12-01 on branch `diag/stack-readout-fix`.** The code changes below are
> committed. Build reproduced (blob `3daa0dbb…c321`, FIR `951ec3d6…02f6`). Input path shown
> unchanged from `605f32a`. Negative controls: 17/17 mutants rejected, plus the unmodified-build
> acceptance check; the "18" counted that check. Candidate archived as `FIR_MANIFEST.md` #13
> (`artifacts/candidates/sl_input_stack_fix/`). Docs updated in `docs/SL_INPUT.md` §9–§11,
> `VERIFICATION.md`, `RISK_REGISTER.md` R-16 and `PROJECT_STATE.md`. Camera stack headroom is
> **unverified**: hardware re-test (task 5 below) remains open. The CRLF-only diffs (task 3) no
> longer exist on `master`. The text below is the original handover.

## Scope

- Reviewed on `master` in `C:/Users/Ari/.t3/projects/silver-lantern` at commit `c438afa` with local uncommitted changes present.
- Reviewed the unfinished stack-diagnostic changes described in the handoff prompt: "Opus reproduced F---- offline, implemented a correction, rejected all 18 negative controls and reproduced the new build."
- Preserved existing changes. I did not modify payload code, did not deploy anything, and did not stage/commit unrelated work. This document is the only file added by this review.

## Working tree state (preserved)

Meaningful (non-CRLF) diffs in tracked files:

| File | Status | Notes |
|---|---|---|
| `payload/text/keytest.c` | modified | Stack readout now accounts for the VxWorks task name at the bottom of the 0x1000-byte stack. |
| `tools/sl_input_fir.py` | modified | Adds `canon_msg_task()` to boot the flasher VxWorks and create Canon's real message task; verifies readout on that layout plus 13 layout cases. |
| `tools/test_sl_input_fir.py` | modified | Updates/adds negative controls for the new stack/name checks, including the 605f32a `limit = base - 0x1000` case. |
| `AGENTS.md` | modified | Adds "Command lifecycle" rules; not a stack-diagnostic payload change. |

CRLF/LF-only diffs (`git diff -w --stat` shows no content change): `HARDWARE_MAP.md`, `PROJECT_STATE.md`, `RESEARCH.md`, `RISK_REGISTER.md`, `docs/RUNTIME_FAILURE_DIAGNOSIS.md`, `docs/SL_TEXT.md`, `firmware/stubs/eos30d_106.eventprocs.txt`, `tools/test_sl_text_fir.py`.

Untracked, preserved, not reviewed as part of this stack fix: `docs/SKEPTIC_REVIEW_ISOLATION.md`, `tools/m3_mpu4.py`.

## What the stack diagnostic change is

The §10 stack readout in `payload/text/keytest.c` reports the message-task stack bytes still holding `0xEE` above `pStackLimit`, as `Fxxxx`/`F----`.

- **Observed problem / reproduction claim:** On Canon's real message-task layout, the old readout returned `F----`. The new verifier reproduces this offline by creating the message task through Canon's own `CreateTask` on the booted flasher kernel (`canon_msg_task` in `tools/sl_input_fir.py`) and by the explicit negative control `stack: limit = base - 0x1000 (605f32a)`.
- **Root cause addressed by the code:** VxWorks `taskInit` copies the task name to the bottom of the stack (`pName` at `TCB+0x34 == base - 0x1000`) and raises `pStackLimit` by `strlen(name)+1` rounded to 4. For Canon's `"tNONAME_TA"` this is 12 bytes, so the real limit is `base - 0x1000 + 12`, not `base - 0x1000`.
- **Correction in `keytest.c`:** validates `name == tcb - 0x1000`, `lim > name`, `lim <= name + 12`, and `RAM_OK(lim)` before scanning. The scan still starts at `lim` and counts contiguous `0xEE` bytes upward to `tcb`.
- **Expected consequence:** `F----` should no longer be caused by the task-name reservation itself; a real full-unused stack is now `F0FF4` (0x1000 minus 12 name bytes), not `F1000`.

## Test evidence reviewed / run

Environment (WSL): `python3` with `unicorn 2.1.4`, `arm-none-eabi-gcc 13.2.1`. Canon inputs used by the verifier scripts: `artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir`, `artifacts/recovered_scratchpad/fw_dl/30d106.dec`.

### 1) Rebuild (reproduced)

Command:

```bash
bash payload/text/build_input.sh
```

Result: build completed; `sl_input.bin` reproduced as:

- `build/input/sl_input.bin` — 1316 B, sha256 `3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321`

Stack usage reported by the build: `sl_input_event 0`, `sl_text_render 48`, `sl_input_key 16`, `sl_msg 8`, `sl_text_line 56`, `sl_hex 8`, `sl_draw 32` (static, from `-fstack-usage`).

### 2) Input FIR negative controls (passed)

Command:

```bash
python3 tools/test_sl_input_fir.py \
  artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
  artifacts/recovered_scratchpad/fw_dl/30d106.dec \
  build/input/sl_input.bin
```

Observed result: `unmodified build accepted`, 17 `rejects(...)` cases rejected, final line `all negative controls rejected`.

The 17 explicit negative-control cases in `tools/test_sl_input_fir.py` are:

1. dial not routed to the key callback
2. case-7 hook not patched
3. redraw in the ISR (key callback -> blob)
4. Canon's case 7 skipped
5. message read from wrong frame slot
6. no invalidate (show skipped)
7. no redraw (flush skipped)
8. dial direction swapped
9. SET code 0xA7 instead of 0xA6
10. dial count 255-param
11. MENU guessed as 0xA0
12. variables moved into Canon RAM
13. stack scan for 0xEF, not the 0xEE fill
14. stack: TCB/base check removed
15. stack: name/size check removed
16. stack: name bound 16 B, not 12
17. stack: limit = base - 0x1000 (605f32a)

Important detail: the handoff prompt states "rejected all 18 negative controls". I can confirm 17 explicit `rejects(...)` cases plus the unmodified-build acceptance check all passed in this run; I cannot confirm an 18th explicit negative control in `tools/test_sl_input_fir.py`.

### 3) Input FIR verifier / emulation (passed)

Command:

```bash
python3 tools/sl_input_fir.py \
  artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
  artifacts/recovered_scratchpad/fw_dl/30d106.dec \
  build/input/sl_input.bin \
  /mnt/c/Users/Ari/AppData/Local/Temp/opencode/sl_input_test.FIR
```

Observed result:

- `blob 1316 B sha256 3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321`
- wrote test FIR `1068836 B sha256 951ec3d69e4f9db8a2987276d780925b74c83369af10de31a8b15a28a3ba02f6`
- `self-check OK: 6 flasher bytes changed (words 0x801C60, 0x806280 only); FIR check -> error dialog path`
- `emulation OK: Canon relay oracle matches the RE; key callback (ISR) stays Canon's; every key code 0xA0-0xBF reaches the message task through Canon's dispatcher; decode == Canon relay for 1000 key messages; case 7 = show + flush + Canon's relay; stack readout on Canon's real message task + 13 layout cases; confined; glyphs fit`
- Display lines included `LAST SET N01 F----` for the pre-message-task first draw, confirming `F----` is still the expected "no task / invalid readout" sentinel before the message task exists.

The verifier's stack-readout coverage (from code) includes Canon's real CreateTask-produced message task and 13 layout cases: `0x2C0 used`, `all used`, `none used`, `1-char name`, `no name (limit = base - 0x1000)`, `name over 12 B`, `name not at the bottom`, `base != TCB`, `size != 0x1000`, `object unaligned`, `object not in RAM`, `no task yet`, and the deep-byte case.

## Discrepancies / risks

1. **Candidate docs are stale relative to the current build.** `docs/SL_INPUT.md` §10 documents blob `1,272 B ac54f16a...` and FIR `1,068,792 B d4c272eb...` (the deployed `sl_input_stack` candidate). The current rebuilt blob/FIR are `1,316 B 3daa0dbb...` and `1,068,836 B 951ec3d6...` (temp test output). `docs/SL_INPUT.md` has no content diff in this worktree (`git diff -w` clean) so it has not been updated.
2. **Artifact mismatch.** `artifacts/candidates/sl_input_stack/30D00107.FIR` remains the old deployed candidate (`d4c272eb4242d76796cd3609fae59397b515db282ffaa02ac649e64257c85411`). There is no new candidate artifact for this corrected build.
3. **"18 negative controls" count is not fully auditable from the test file.** I can confirm 17 explicit rejects in `tools/test_sl_input_fir.py` plus the unmodified-build acceptance check. The prompt's "18 negative controls" should be reconciled against the intended counting rule.
4. **No physical evidence for this corrected build.** The old §10 candidate was reported run on hardware, but `M/N/F` were not recorded and §11 reported no freeze; that evidence does not apply to the new 3daa0dbb/951ec3d6 build. The fix is `[EMU]/[HOST]` evidence only until re-run.
5. **CRLF-only noise in the worktree.** Several tracked files show full-file CRLF/LF diffs; committing them as-is would obscure the real change. They should be normalized or left out of the stack-diagnostic commit intentionally.
6. **Unrelated untracked files present.** `docs/SKEPTIC_REVIEW_ISOLATION.md` and `tools/m3_mpu4.py` are untracked and untouched; do not accidentally sweep them into a stack-diagnostic commit.

## Remaining verification

- [ ] **Decide the negative-control count claim.** Either add/identify the missing 18th negative control or update the claim to "17 negative controls + unmodified-build acceptance check" (or the project-preferred wording).
- [ ] **Update `docs/SL_INPUT.md` for the new candidate.** Record the new blob/FIR hashes, sizes, build date/toolchain, and the name-reservation fix; keep the old 605f32a/d4c272eb candidate as historical evidence, not the current candidate.
- [ ] **Regenerate candidate artifact.** Produce a clean `artifacts/candidates/sl_input_stack_fix/` (or agreed name) with `30D00107.FIR`, `sl_input.bin`, sha256s, and a short manifest. Do not overwrite the historical deployed artifact without recording provenance.
- [ ] **Run the self-review checklist from `AGENTS.md`** for the stack-diagnostic milestone claim (addresses traced, negative controls demonstrated, reproducible build hash recorded, no hardware-compatibility overclaim).
- [ ] **Host/emu negative-control audit.** Confirm `tools/test_sl_text_fir.py` still passes after the CRLF normalization decision; I did not run it because this review focused on stack diagnostic changes and it is CRLF-only in git diff but should be sanity-checked before any commit touching it.
- [ ] **Physical validation (requires explicit operator action; not done here).** Re-run SL_INPUT §10 procedure with the corrected FIR on a charged 30D 1.0.6, through Canon's menu, write-free. Record photos of all three lines after steps 1/2/3/7, `F` after steps 2 and 6, final `M/N`, and any freeze. Pass criteria remain: no freeze, `N == M+1`, final `F >= 0x0400`.

## Exact unfinished tasks

1. **Reconcile docs with the corrected build** — update `docs/SL_INPUT.md` §9/§10/§11 as needed so the documented candidate/hash matches the code that actually fixes the `F----` name-reservation bug.
2. **Reconcile verification records** — add a `VERIFICATION.md` entry for the stack-readout correction with `[HOST]/[EMU]` evidence, command lines, hashes, and the negative-control count; do not add `[EXEC]/[FEAT]` without a new hardware run.
3. **Resolve CRLF-only diffs** — decide whether to normalize `HARDWARE_MAP.md`, `PROJECT_STATE.md`, `RESEARCH.md`, `RISK_REGISTER.md`, `docs/RUNTIME_FAILURE_DIAGNOSIS.md`, `docs/SL_TEXT.md`, `firmware/stubs/eos30d_106.eventprocs.txt`, `tools/test_sl_text_fir.py` in a separate hygiene commit, or restore them to avoid mixing formatting churn with the stack fix.
4. **Package the corrected candidate** — generate the new FIR/blob artifact and manifest from the reproduced build; keep old deployed artifacts intact.
5. **Hardware re-test of the corrected candidate** — operator-only, write-free CF/FIR menu path; capture the `F` readout that was missing from the 2026-11-30 report. Until then, R-16 stack headroom remains open and the corrected build has no `[EXEC]` evidence.
6. **Decide commit boundary** — stack-diagnostic code changes (`payload/text/keytest.c`, `tools/sl_input_fir.py`, `tools/test_sl_input_fir.py`) are not documentation; per this task they were not committed. A follow-up task should commit them with the verification/docs updates after review.
