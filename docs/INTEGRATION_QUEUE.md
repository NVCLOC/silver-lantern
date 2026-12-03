# Integration Queue — Silver Lantern

Cross-thread coordination for work that crosses module ownership. The queue records open
integration work and the accepted contract; it is not a milestone ledger (that is `ROADMAP.md`)
and not an evidence record (that is `VERIFICATION.md`).

**Status snapshot: 2026-12-01.** Base `6728c57` (embedded alpha architecture); the accepted
platform, imaging, storage, startup, ARM and FIR branches are integrated on
`integration/alpha-architecture-d41c` (`docs/EMBEDDED_ARCHITECTURE.md`). Every assignment runs
in its own worktree and branch (`AGENTS.md`); `master` is the coordinator's integration branch.

## Contract

`runtime/sl_contract.h` (**Platform Contract v0.2**, major 0, minor 2) is the one versioned
header the portable runtime is linked against, and it is normative for names and shapes. Its
design rationale is `docs/handover/PLATFORM_CONTRACT_V2.md`; the header wins where they differ.
The historical `docs/PLATFORM_CONTRACT.md` (v0.1 `platform_*` draft) is superseded, non-normative
and carries a mapping to v0.2.

- Breaking changes bump `SL_CONTRACT_MAJOR`/`SL_CONTRACT_MINOR` and update both the header and
  the specification in the same commit.
- The runtime refuses to start on an unsupported version (`runtime/sl_runtime.c:548`) or a
  capability set without display, input, format or RAM (`:552–563`).
- Capability structure size and unknown-flag handling are covered by
  `runtime/test_30d.c:171,210`; contract-field completeness by
  `tools/arm_alpha_build.py:398`.

## Pending

- [ ] Platform: provide the seven 30D services (`display_begin/end`, `input_pop`,
  `reserve_base/size`, `card_present`, `log`) in a camera body; only `sl_30d_emu.c` exists
  today (R-24, R-39).
- [ ] Platform: a measured RAM/code/stack budget on a camera context; the emulated 64 KB
  reserve is a target, not a measurement (R-24, R-28).
- [ ] Both: file/card interlock with Canon's capture path before storage is re-enabled
  (R-29, R-35).
- [ ] Photography: preview-to-final consistency tests (frozen; do not start without an
  explicit re-freeze, R-38).

## Completed

- [x] Platform contract v0.2 established as the single versioned contract, with version,
  capability, structure-size and contract-field gates (`runtime/sl_contract.h`,
  `docs/handover/PLATFORM_CONTRACT_V2.md`, `runtime/sl_runtime.c`, `runtime/test_30d.c`,
  `tools/arm_alpha_build.py`). No pending v0.2 review remains.
- [x] Platform: `DRAW=0` isolation test and the warm-restart investigation
  (`docs/PHYSICAL_TEST_DRAW0.md`, `docs/RUNTIME_FAILURE_DIAGNOSIS.md`, R-14).
- [x] One authoritative offline ARM alpha executable and acceptance checklist (`arm_alpha/`,
  `docs/ARM_ALPHA.md`, `docs/EMBEDDED_ARCHITECTURE.md`, `tools/arm_alpha_build.py`): 82 checks,
  17/17 controls, photography frozen. Integrated at `6728c57`.
- [x] Both: integrated 30D adapter, coexistence policy and GUI ownership over one
  `sl_gui_display_t`; asynchronous revocation, shutter priority, storage withholding, cleanup
  and repeated sessions on simulated services (`docs/INTEGRATION_30D_COEXIST_GUI.md`). Host only.
- [x] Platform: consolidated the seven platform branches on `integration/platform-consolidate-9f21`
  from `604b605`; one adapter interface, one display authority, storage served below and
  withheld in concurrent mode, synchronous power-off.
- [x] Project control: isolated worker branches required (`AGENTS.md`), risk identifiers
  reconciled with namespaces and a cross-reference map (`RISK_REGISTER.md`), pending issues
  resolved in `audit/pending-issues-20261201` (`ISSUES.md`, SL-002–SL-007).
