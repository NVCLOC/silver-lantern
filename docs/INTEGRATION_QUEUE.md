# Integration Queue — Silver Lantern

Cross-workstream coordination. Changes to the shared contract require review by both
workstreams. This file is not an instruction to edit a shared checkout: every assignment
runs in its own worktree and branch (`AGENTS.md`), and only the coordinator integrates
verified commits into `master`.

## Pending
- [ ] Coordinator: integrate verified worker branches into `master` (SL-001), starting with
      `fix/runtime-lifetime-sl015-018-4b97` (SL-017/SL-018).
- [ ] Platform: measure `platform_free_ram()` / Canon heap occupancy on hardware (R-28,
      SL-013). No free-memory figure is claimed until then.
- [ ] Platform: implement the seven 30D services (`display_begin/end`, `input_pop`,
      `reserve_base/size`, `card_present`, `log`) in a camera body; only `sl_30d_emu.c`
      exists today (R-39, SL-019). Needs a loader/RAM/stack context and M4 review.
- [ ] Both: keep the contract at v0.2 (`docs/handover/PLATFORM_CONTRACT_V2.md`, one
      versioned header `runtime/sl_contract.h`); bump the version on any breaking change.
- [ ] Photography (frozen): preview-to-final consistency tests remain deferred until the
      freeze is lifted with a recorded rationale (R-38).

## Completed (2026-12-01 pending-issue audit, SL-002–SL-007)
- [x] AGENTS.md now requires a fresh unique worktree and branch per assignment and reserves
      `master` integration for the coordinator (SL-002).
- [x] One display authority (`sl_gui_display_t`) and one session lifetime (`rt_busy`); the
      copies at `c98235c` and `743a8a1` are superseded (SL-003).
- [x] Contract v0.2 is the single specification; the v0.1 draft is marked historical.
      Capability and structure-size checks are alpha A1 and A0 (SL-004).
- [x] Risk-ID namespaces and the cross-reference map are stated in `RISK_REGISTER.md` (SL-005).
- [x] `PROJECT_STATE.md`, `ROADMAP.md` and the photography freeze manifest are reconciled to
      the audit base, including verified hashes (SL-006).
- [x] Clean-tree audit: inventory, static checks and host suites recorded in `VERIFICATION.md`
      (SL-007).

## Superseded / historical
- Warm-restart completion is **not** pursued: the MPU update-session cause is recorded
  (R-14, `docs/VOLATILE_COEXISTENCE.md` §3) and no warm restart or other handover is to be
  re-run. The old "prove warm restart" and `DRAW=0` isolation items are closed as a no-go,
  not pending.
- Frame acquisition / `platform_frame_available()` from the v0.1 draft was dropped in v0.2;
  full-field sensor readout remains unproven.

## Completed (M3)
- [x] Platform: one authoritative offline ARM alpha executable + acceptance checklist
      (`arm_alpha/`, `docs/ARM_ALPHA.md`, `docs/EMBEDDED_ARCHITECTURE.md`,
      `tools/arm_alpha_build.py`); the two earlier alpha builds reconciled; photography frozen.
- [x] Runtime failure diagnosis: `docs/RUNTIME_FAILURE_DIAGNOSIS.md`.
- [x] Evidence matrix (8+1 candidate causes ranked).
- [x] Memory reconciliation: VxWorks pool ≈1.39 MB.
- [x] Boot-flag address confirmed [RE]: 0xF8000004.
- [x] Emulator [EMU] reproduced end-to-end.
- [x] Skeptic M3 review: `docs/SKEPTIC_REVIEW_M3.md` (conditional).
- [x] m3_checks.py + SL_DRAW_BANDS + R-15 + instrumentation.

## Completed
- [x] Platform contract v0.1 drafted; superseded 2026-11-30 by v0.2 (canonical specification
      and one versioned header).
- [x] Engine tests 38 passed, 0 failed (historical count; see `docs/PHOTOGRAPHY_STATE.md` for
      the current suites).
- [x] Both: integrated 30D adapter, coexistence policy and GUI ownership over one
      `sl_gui_display_t`; asynchronous revocation, shutter priority, storage withholding,
      cleanup and 64 repeated sessions on simulated services, 1317 checks, 12/12 integrated
      controls (`docs/INTEGRATION_30D_COEXIST_GUI.md`). Host-only.
- [x] Platform: consolidated the seven platform branches (loader research, memory map and
      allocator fix, display ownership/palette, CF adapter, coexistence audit, integration,
      normal-input map) on `integration/platform-consolidate-9f21` from `604b605`; one adapter
      interface, one display authority, storage served below and withheld in concurrent mode,
      synchronous power-off, and all four host suites green.
