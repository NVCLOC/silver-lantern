# Platform State — Silver Lantern (Thread A)

> **Superseded, 2026-12-01.** This is a 2026-11-30 snapshot (baseline `97e3c68`). Its "strategic
> pivot: abandon warm-restart, adopt cache_hack" plan is **withdrawn**: route D failed on hardware
> three times and route E inherits it, so normal-boot integration has a recorded no-go. For current
> platform capability and ownership, use `docs/PLATFORM_CAPABILITY_MATRIX.md`; for the normal-boot
> verdict, `docs/NORMAL_BOOT_FEASIBILITY.md`. Kept as a record of the 11-30 state.

## Status (2026-11-30, baseline 97e3c68)
- `[EXEC]` established **only** for the volatile diagnostic payload (`30D00107.FIR`).
- Warm-restart approach: tested 3 times (A, A2, S-DRAW0); **all failed** (frozen menu / black LCD). DRAW=0 ruled out our band drawing as cause.
- **Strategic pivot**: abandon warm-restart; adopt standard ML cache_hack approach (hook at 0xFF811328 "Startup" task creation). Offline hook point found.
- M3 diagnosis complete + DRAW=0 isolation result recorded.
- Boot-flag address confirmed [RE] (0xF8000004).
- VxWorks pool reconciled: [0x2CE70, 0x180000) ≈ 1.39 MB.
- Physical testing: controlled DRAW=0 test completed (clean recovery); paused pending next approach.

## Active tasks (M4 prep — cache-hook approach)
1. [x] DRAW=0 isolation test completed (freeze not from band drawing).
2. [x] Hook point found: 0xFF811328 (bl CreateTask for "Startup" task).
3. [ ] Design I-cache patch and resident payload layout (offline).
4. [ ] Find cache lock/unlock routines in 30D ROM.
5. [ ] Plan bootflag integration (M4 authorization gate).
6. [ ] Update emulator to model cache-hook path (optional).
7. [ ] Skeptic review of cache-hook design before hardware test.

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