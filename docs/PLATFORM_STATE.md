# Platform State — Silver Lantern (Thread A)

## Status (2026-11-30, baseline bd432e2)
- `[EXEC]` established **only** for the volatile diagnostic payload (`30D00107.FIR`).
- Resident runtime (warm restart) exercised twice; **did not complete startup** (frozen menu / black LCD). Not functional.
- M3 diagnosis complete: `docs/RUNTIME_FAILURE_DIAGNOSIS.md` (evidence matrix, memory reconciliation, emulator limits).
- Boot-flag address confirmed [RE] (0xF8000004) via EnableBootDisk/DisableBootDisk disassembly.
- VxWorks pool reconciled: [0x2CE70, 0x180000) ≈ 1.39 MB (kernelInit args).
- Physical testing **paused**.

## Active tasks (M3 — complete; M4 pending Skeptic sign-off)
1. [x] Reproduce offline verification (engine tests, ARM cross, build, emulator).
2. [x] Reconcile memory map / pool estimates.
3. [x] Review emulator fidelity and limitations.
4. [x] Evidence matrix for each possible cause of failed startup.
5. [x] Strengthen compatibility validation and automated memory-bound tests.
6. [x] Offline regression tests for identified defects (`tools/m3_checks.py`).
7. [~] Retroactive Skeptic review of the diagnosis (in progress).

## Outstanding defects (from VERIFICATION / Skeptic M2)
- D-01: Status contradictions across control docs (partially fixed).
- D-02: `bl_match` tests sibling-body (5D/400D) constants on 30D hardware.
- D-03: No image-size guard (fixed in build.sh).
- D-04: Integrity gate shallow (3 usrInit words).
- D-05: `emu_boot.py` not committed (fixed).
- D-06: M1/M2 Skeptic passes waived; unanswered findings.
- D-07: No RISK_REGISTER entries for probe crash / non-functional restart (fixed R-13/R-14).
- D-08: Uncommitted task.c edit / crash incident not formally logged (logged in VERIFICATION M2).
- D-09: Pool size unverified ("~1.3 MB" vs ~6 MB heap).
- D-10: Boot-flag / bootloader entry addresses unverified on 30D.

## Dependencies on photography thread
- Platform contract v0.1 published; photography may begin host-side against test doubles.
- Frame acquisition on 30D remains unproven; photography must treat `has_live_view=0`.

## Test results
- Engine: 38 passed, 0 failed (host). ARM cross: OK.

## Remaining uncertainties
- Cause of frozen startup (pool vs. sub-MCU vs. transcription) — unmeasured.
- Whether warm-restart approach is viable at all.
- Display buffer address unknown.
- Boot-flag location verified (0xF8000004); bootloader entry constants (0xFFFF8AE0/0xFFFF89F0) unverified.
- `create_task_cmd_shell` offset unpinned.
- Fingerprint does not distinguish 1.0.4/1.0.5 (no older firmware available).

## Emulator coverage note
CP15 ops (cache/MPU/TCM) are skipped by `tools/emu_boot.py` by advancing PC. This is a
deliberate modeling choice: the emulator models the warm-reset state with caches OFF, which
matches the runtime's assumption that caches are off. It does not validate the CP15
transcription itself. A CP15 error would not be caught. Documented limitation, not a bug.

## Resource budget
See `docs/PLATFORM_RESOURCE_BUDGET.md`. Extension image <= 8 KB (enforced by build.sh).