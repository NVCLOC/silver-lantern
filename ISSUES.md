# Silver Lantern — pending issues and platform audit

**Snapshot:** 2026-12-01, branch `audit/pending-issues-20261201` from base
`6728c57b0649114f1fb4862fe30eba120b57c7ec` (embedded alpha architecture). SL-002–SL-007 are
resolved in this branch (documentation only); SL-015–SL-018 are imported already resolved from
`334ce91` (`fix/runtime-lifetime-sl015-018-4b97`, fix `bc12fb5`). Worker branches referenced
below: platform consolidation `4b97028`; imaging `9fed738`; storage `b2f22cb`; startup
`1dffbcf`; ARM reconciliation `e8c015d`; FIR release `3f84941`. Refresh heads before
assigning work; states are per the evidence each row names, not per branch name.

**Scope:** cumulative review of repository history, selected source files, branch diffs and worker evidence. The original review was not a line-by-line review and had no local checkout, camera access or visibility of unpushed work; SL-007 now adds a clean-tree inventory, static checks and a host-suite re-run (appendix D). Worker test results remain reported results except where this audit re-ran the suite.

**Goal:** normal-operation alpha, stock photography preserved, custom menus, existing photographic features where supported. Freeze feature expansion.

**Resolution note (2026-12-01):** SL-026-SL-033 are resolved by 7fa3388 on this branch; evidence in VERIFICATION.md, residuals R-44-R-47 in RISK_REGISTER.md, and concurrent storage remains withheld (SL-026).

**Integration note (2026-12-01, `integration/accepted-baseline-9c41`):** the accepted worker
branches are consolidated on one baseline from `47bde7f`: concurrency `bc12fb5`, dependency
closure `9766c78`, resource accounting `3c73f02`, minimum-alpha acceptance `4fb03a7`, CF
assessment `dcbebb7`, release readiness `adb21b7`/`ecdeb19`/`94d3f5b`. The overlap between
the lifetime owner (`rt_busy`) and the storage interface is resolved, risk IDs are reconciled to
R-01–R-50 (acceptance R-48/R-49, CF R-50, R-41 closed), and the clean-tree suite in
`VERIFICATION.md` ("Consolidated integration baseline") is the evidence for the rows below.
Physical evidence gates SL-008–SL-013 and SL-036 are unchanged.

## Assignment rules

P0 = camera readiness blocker or integrity risk; P1 = integration/reliability/verification; P2 = deferred quality. CONFIRMED = direct source/document observation; CANDIDATE = requires reproducer; BLOCKED = missing evidence. One fresh isolated worktree and unique branch per assignment, explicit base SHA and owned paths. Preserve other workers' changes; no shared-checkout edits, reset, stash, clean or force push. Follow AGENTS.md: every assignment branches from the base SHA it is given, `master` is the coordinator's integration branch only, and a documentation assignment changes documentation only. Verify, commit and push. No worker subagents. Use offline and simulated targets. No deployment, persistent camera modification or hardware experiments as part of this audit. Do not weaken gates or fabricate missing evidence.

## A. Integration and project control

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-001 | P0 RESOLVED (this baseline) | Master remains 604b605; platform consolidation 4b97028, imaging 9fed738, storage b2f22cb, startup 1dffbcf, ARM reconciliation e8c015d and FIR release 3f84941 remain separate. | Coordinator selects canonical baseline and integrates accepted changes, preserving independent tests and resolving overlapping interfaces. |
| SL-002 | P0 RESOLVED (this branch) | AGENTS.md directed platform work to the shared master checkout, contrary to the isolation requirement. | **Fixed:** AGENTS.md now requires a fresh unique worktree and a unique branch per assignment, with an explicit base SHA and owned paths, and reserves `master` for the coordinator's integration. The obsolete shared-checkout instruction is removed. |
| SL-003 | P1 RESOLVED (evidence recorded) | Competing ownership/lifecycle implementations at c98235c, 743a8a1 and 4b97028. | **Reconciled in the integrated product:** one display authority (`gui/sl_gui_display.c`, the shared `sl_gui_display_t`) and one lifecycle owner (`runtime/sl_coexist.c`); c98235c/743a8a1 are superseded by 4b97028's design, and the disposition is recorded in `docs/EMBEDDED_ARCHITECTURE.md` §6. Unique tests are retained: `runtime/test_integrated.c` 1342 checks, GUI 279+661, `make coexist` 37 checks. No code changed in this documentation branch. |
| SL-004 | P1 RESOLVED (this branch) | Contract v0.2 and the integration queue diverged; the queue still cited v0.1. | **Fixed:** `runtime/sl_contract.h` (major 0, minor 2) is the one versioned contract and the normative interface; `docs/handover/PLATFORM_CONTRACT_V2.md` is its design rationale (the header wins on names), and the v0.1 `docs/PLATFORM_CONTRACT.md` is marked superseded and non-normative with a v0.1→v0.2 mapping. `docs/INTEGRATION_QUEUE.md` no longer asks for a v0.2 review or lists v0.1 as current. Gates that hold it: version check `runtime/sl_runtime.c:548`, capability/format check `:552–563`, capability structure-size checks `runtime/test_30d.c:171,210`, contract-field completeness `tools/arm_alpha_build.py:398`. |
| SL-005 | P1 RESOLVED (this branch) | Risk IDs collided across branches. | **Reconciled:** one unique `R-nn` sequence through R-43, identifier namespaces separated (risk `R-nn` vs milestone `Rn`, recovery `B-Rn`, coexistence facts `Kn`, audit `SL-nnn`), and a cross-reference map covering every branch renumbering, including 334ce91's R-41/R-42 → R-42/R-43 (`RISK_REGISTER.md`). |
| SL-006 | P1 RESOLVED (this branch) | Roadmap and photography freeze manifests lagged current code. | **Reconciled with base 6728c57:** 82 checks and 17/17 controls (not 66/10) in `ROADMAP.md`, `PROJECT_STATE.md` and `docs/CAPABILITIES.md`; `docs/PHOTOGRAPHY_STATE.md` now records the 37-file freeze surface and contract v0.2 (was 35 files and v0.1); the duplicated PROJECT_STATE block is removed; `docs/PHOTOGRAPHY_FREEZE.sha256` verifies with 0 drift (37/37); `release/arm/v0.1.0-alpha` records hash to their own `SHA256SUMS` (BUDGETS/BUILD_INFO/MANIFEST plus LICENSE, THIRD_PARTY_LICENSES.md, VERSION). |
| SL-007 | P1 RESOLVED (this branch; scope in appendix D) | No complete independent clean-tree audit by the reviewer. | **Done:** 454 tracked files inventoried by area, clean worktree at the base commit, static checks (Python `compileall`, `bash -n` on every script, conflict-marker scan, release-record hash check) and the host regression suites plus controls re-run, including the `arm_alpha` gates from a `git archive` of the base (appendix D). No new issue was reproduced. The FIR-release and firmware RE gates were not re-run here (external inputs) and are recorded as not run. |

## B. Startup and recovery evidence

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-008 | P0 BLOCKED | 30D normal-boot loader unestablished; f9cd5f2 and 1dffbcf say required bootloader evidence absent. | Review legitimately available documentation and existing analysis; distinguish sibling-camera evidence from EOS 30D facts; retain unknown status where appropriate. |
| SL-009 | P0 BLOCKED | No verified independent recovery from a nonbooting main image (38ad36c, 341d22a). | Independent evidence review and manufacturer-supported recovery options; retain release blocker if unresolved. |
| SL-010 | P0 BLOCKED | Updater and normal shooting contexts differ; warm transitions failed, MPU-side behavior unobserved. | Distinguish inferred causes from physical observations; do not represent updater menus as concurrent photography. |
| SL-011 | P0 BLOCKED | 1dffbcf executes selected startup code conditional on loader; drivers, scheduler and imaging runtime stubbed. | Document executed versus stubbed coverage; offline integration using defined service contracts. |
| SL-012 | P0 BLOCKED | No verified stock fallback or independent recovery, no per-body backup evidence. | Record missing evidence and approved support options; historical battery-pull recovery is not a general guarantee. |
| SL-013 | P0 BLOCKED | Physical normal-operation service bindings, available memory and timing unverified. | Keep unsupported capabilities disabled; distinguish portable binary requirements from physical resources. |
| SL-014 | P1 RESOLVED for the audit scope (this baseline); loading gate WITHHELD | FIR pipeline delivered at 3f84941. Reported round-trip, reproducibility and integrity checks; 12 container mutants and 6 gate controls. Loading gate WITHHELD; reference diagnostic is not alpha. | Integrate documentation and non-deployable fixture verification into consolidated baseline; independently verify evidence gate and withheld-release status. Container success is not boot or recovery evidence. |

## C. Platform concurrency and ownership

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-015 | P0 RESOLVED `[HOST]` (fix/runtime-lifetime-sl015-018-4b97 @ bc12fb5; imported from 334ce91) | **Reproduced** at 4b97028 (`runtime/repro_4b97028.sh`): a power-off injected while SL was suspended in `sl_rt_step`/`sl_rt_init` gave use-after-release in 173/188 replays (ASan, poisoned arenas), plus leaked or double-released arenas and SL calls into Canon after power-off. **Fixed:** one lifetime owner: `rt_busy` brackets every runtime use; `sl_cx_power_off` releases only when SL is outside the runtime, otherwise SL releases on its way out of the same iterate and exits; after power-off the gated platform refuses everything but `arena_release`. | `runtime/test_cx_interleave.c`: 0 violations in 2570 replays (every Canon event at 257 points covering all 49 phase/site classes). Residual: R-43 (RAM still granted at a power cut if SL was mid-step; nothing persistent). |
| SL-016 | P0 RESOLVED `[HOST]` (fix/runtime-lifetime-sl015-018-4b97 @ bc12fb5; imported from 334ce91) | **Reproduced** at 4b97028: direct `sl_cx_power_off` without the notification left the authority naming SL (directed test code 18; OWNER/FROZEN in 13 replays). **Fixed:** `sl_cx_power_off` writes STOCK before it returns. | Direct foreground power-off, re-entry (-1), later toggle/notify, gated present (no adapter or service call) and key pass-through all checked; mutant "direct power-off keeps the display" rejected. |
| SL-017 | P0 RESOLVED `[HOST]` (fix/runtime-lifetime-sl015-018-4b97 @ bc12fb5; imported from 334ce91) | **Reproduced** at 4b97028: a revocation between the per-row check and the base call wrote a row over Canon's redrawn screen (STALE in 86/188 replays for each revoking event). **Fixed, fail closed:** the 30D adapter re-checks the shared authority after `display_begin` and before every row inside Canon's GUI lock (`sl_30d_bind_display`); the integrated test binds it. | 0 stale rows in all replays; mutant "adapter ignores the authority" rejected. residual R-46: the lock's exclusion of Canon's redraw is modelled, and a lockless base keeps a one-row window. |
| SL-018 | P0 RESOLVED `[HOST]` (fix/runtime-lifetime-sl015-018-4b97 @ bc12fb5; imported from 334ce91) | **Reproduced** at 4b97028: SL's close path overwrote a Canon toggle that reopened SL (DECISION, lost toggle). The key ring's slots and tail were not volatile. **Fixed:** field writer inventory in `sl_coexist.h` and `docs/COEXISTENCE_ARCHITECTURE.md` §4.2; SL writes `state` only as STOPPED after power-off, and the authority only to STOCK after its own fault if no Canon event intervened; ring fields volatile; compiler barrier around the `rt_busy` hand-over. | Compile-time volatile checks; ring wrap, overflow and preempted-consumer tests; replays clean at -O0/-O1/-O2/-O3/-Os; armv5te -O2 order inspected; ring/state/yield mutants rejected. residual R-47 (fail closed). |

**Landed 2026-12-01 in `integration/accepted-baseline-9c41`:** `bc12fb5` is now part of the
baseline, with the adapter-side authority re-check, the single-writer field inventory and the
2570-replay interleaving test; `test_integrated`, the alpha and the acceptance suite were
retargeted to `rt_busy`. The residual rows are R-42/R-43 (see `RISK_REGISTER.md`).

**Merge status of the imported rows (historical).** `bc12fb5` was written on `4b97028`; this baseline
(`6728c57`) already carries an equivalent single-lifetime-owner fix for SL-015/SL-016 at
`5f2d170` (the `in_step` hand-over, the revocation epoch, and the direct-power-off and
suspended-step reproducers with controls), but it does not contain `bc12fb5`'s adapter-side
re-check of the shared authority inside Canon's GUI lock (`sl_30d_bind_display`), its
single-writer field inventory (`runtime/sl_coexist.h`,
`docs/COEXISTENCE_ARCHITECTURE.md` §4.2) or its 2570-replay interleaving test. Integrating
that branch is a code change and is out of scope for this documentation-only branch; until it
lands, the residual row window on this baseline is R-33 plus R-42.

| SL-019 | P0 BLOCKED | Canon readiness, recording, capture and display notifications remain integration contracts, not demonstrated physical bindings. | Explicit unavailable services; recorded/synthetic traces with provenance; shutter press distinct from capture. |
| SL-020 | P1 RESOLVED (offline portion) | Scheduler costs are placeholders; bounded rows do not establish wall-clock or blocking bounds. | Offline worst-case profiling, realistic asynchronous scheduling, physical timing explicitly unknown. |
| SL-021 | P1 RESOLVED (static bound); physical headroom unknown | 920 B maximum individual frame is not a call-chain/interrupt stack bound; previous physical watermark invalid. | Static chain accounting and stress tests; physical headroom remains unknown. |
| SL-022 | P1 RESOLVED (this baseline) | ecb33d7 fixed overlapping arena grants; verify fix survives consolidation. | Fragmentation, alignment, overflow, double/foreign release and failure-unwind tests. |
| SL-023 | P1 RESOLVED (offline accounting) | 8 KiB reserve refers to old warm-restart experiment, 64 KiB unmeasured. ARM reconciliation retains older framing. | Separate code, static data, simulator bytes, job peaks and stack; do not assume heap capacity is available. |
| SL-024 | P1 RESOLVED offline (acceptance); physical controls unverified | 86d3465 palette-aware GUI and 1da0848 input mapping improve evidence, but actual normal-context display lifetime and controls unverified. | Independent expected-palette/event tests; distinguish normal vs updater. |
| SL-025 | P1 RESOLVED offline (acceptance) | GUI may expose operations platform refuses. | Single capability authority, clear disabled state, no invented physical controls. |

## D. Storage and image preservation

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-026 | P0 **RESOLVED** `[SRC]` `[HOST]` (7fa3388) | The fail-closed path is preserved and widened: `sl_coexist.c` clears `SL_CAP_FILE_CREATE_EXCL` and every storage property, keeps `max_path_bytes = 0`, and every file entry point still refuses without a platform call. Arbitration remains simulated (R-42), never presented as a Canon lock. | `test_integrated` asserts the cleared set; `make coexist` V9/V10 keep `storage_refused == 0 && file_calls == 0`. |
| SL-027 | P0 **RESOLVED for detection** `[SRC]` `[HOST]` (7fa3388); residual R-44 | Reproduced: a signal inside a write left no record. Fixed: every card call is bracketed; a signal inside the bracket is reported (`set_capture` returns 1), counted (`exclusion_lost`) and marks the write handle suspect; its close releases and returns `SL_ERR_UNTRUSTED`, so the runtime fails and removes the output. A between-call signal still blocks before the card. | In-call and between-call handshake tests; controls "capture handshake ignored", "raced output reported clean" rejected. The call cannot be recalled: R-42. |
| SL-028 | P0 **RESOLVED** `[SRC]` `[HOST]` (7fa3388) | Reproduced: `idle=1 live=2` with the partial output and Canon's card still owned, shutdown "clean". Fixed: teardown is resumable; handles and the output name stay owned until close/removal confirm; `sl_rt_idle` stays 0, no new job starts, and shutdown keeps the runtime alive. | `test_repro_interrupted_job`: 2 handles retained while Canon records, then 0 handles, 0 pending bytes, no output; controls "interrupted job forgotten", "retained close forgotten" rejected. |
| SL-029 | P0 **RESOLVED** `[SRC]` `[HOST]` (7fa3388); residual R-46 | Reproduced: a competitor's file was truncated. Fixed: `SL_FILE_CREATE_EXCL`, optional `create_excl` service and `SL_CAP_FILE_CREATE_EXCL`; the runtime opens outputs exclusively, never emulates exists+create, and refuses the job without the capability. | Concurrent creator test -> `SL_ERR_EXISTS`, sentinel intact; control "exclusive create falls back to truncate" rejected. The FIO shape has no evidenced wrapper: R-44. |
| SL-030 | P1 **RESOLVED** `[SRC]` `[HOST]` (7fa3388) | Storage flags are one property per bit: namespace, capture arbitration, exclusive create, durable sync. `SL_STORAGE_WRITE_SAFE` is only the legacy conjunction of namespace + arbitration and is no longer set by a producer; sync/rename stay clear. | Exact capability assertions in `test_cf`; control "sync advertised without a sync call" rejected. |
| SL-031 | P1 **RESOLVED** `[SRC]` `[HOST]` (7fa3388); residual R-45 | Retained/spent is defined and implemented at both layers: `SL_OK`/`NOT_FOUND`/`INVALID_ARG` spend a handle; any other close failure retains it (and the config slot) for a retry, keeping shutdown refused. | Transient close failure keeps the service fd, retry closes it; control "failed close consumes the caller's handle" rejected. R-43 bounds the leak. |
| SL-032 | P1 **RESOLVED for modelled faults** `[SRC]` `[HOST]` (7fa3388); residual R-47 | Saves resume: a retained slot handle keeps the runtime alive until it closes; a handle-free blocked/torn save is abandoned so the previous valid slot stays; the pending sequence is retained. No durability claim: the adapter has no sync. | Capture-blocked save writes nothing, torn write falls back to the live slot, close failure commits on retry, every loaded record CRC-validated. R-45 records the limit. |
| SL-033 | P1 **RESOLVED for covered paths** `[SRC]` `[HOST]` (7fa3388) | Card removal after output creation closes the handles, retains the failed removal and completes it when the card returns; no leaked handle or stale output. Short I/O, read_at position/offset, stale-handle and root-confinement tests still pass. | `test_card_removal_cleanup`; existing `test_fio_*` and their controls. |

## E. Embedded build and verification

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-034 | P0 RESOLVED offline (this baseline) | e8c015d uses newlib rdimon semihosting and two emulated stations; not a camera executable; based on pre-consolidation master. | Canonical offline build from accepted baseline; separate harness from portable core and enumerate dependencies. |
| SL-035 | P1 CONFIRMED | Host alpha BUILD_INFO references 09d1983 with tests skipped. | Clean rebuild, test-enabled manifest and hashes; record skips separately. |
| SL-036 | P1 CONFIRMED | Prior verification passed 12-bit 30D fixture as 14-bit input (docs/BUILD_EVIDENCE_2026-12-01-host-alpha.md). | Genuine verified 14-bit fixture or explicitly not tested. |
| SL-037 | P1 RESOLVED (LF checkout) | Prior runtime verification used temporary CRLF workaround. | Clean-checkout reproducibility with tracked normalization. |
| SL-038 | P1 PARTIALLY RESOLVED (independent acceptance oracle) | Separate test counts cannot be summed into coverage; source-string mutants need independent behavior checks. | Verify mutants compile and reach intended failure, independent oracle where feasible. |
| SL-039 | P1 RESOLVED for the FIR record (withheld) | Historical diagnostic releases may be confused with current alpha; 3f84941 explicitly withholds publication. | Artifact classification, provenance, hashes, non-deployable labels; exclude private/proprietary artifacts. Retain release gate. |
| SL-040 | P1 RESOLVED (this baseline) | Separate green branches do not establish consolidated correctness. | Clean final offline run of engine/config/GUI/runtime/adapter/coexistence/storage/ARM suites, negative controls and fixture regression. |

## F. Existing photography reliability (no new features)

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-041 | P1 CONFIRMED | 9fed738 combined effects not on master; overlaps encoder, profile settings and runtime. | Preserve accepted encoder, NR/spatial pipeline, output and test parity. |
| SL-042 | P1 CONFIRMED | Combined full-resolution effects peak near 465 KB ARM simulated memory, not physical allocation. | Measure exact arena peaks; reject insufficient memory cleanly; capability-gate optional stages. |
| SL-043 | P1 CANDIDATE | Historical LJ92 restart/stuffing concern, potential FF00 scan-back nontermination and refill-boundary coverage gap; current runtime refuses unsupported variants. | Recheck current decoder, malformed-input timeout, actual refill boundaries and explicit unsupported behavior. |
| SL-044 | P1 CANDIDATE | Historical JPEG temporary-name ownership and concurrent creation concerns. | Exclusive ownership, existing-file sentinel preservation, cleanup only owned paths. |
| SL-045 | P2 CONFIRMED | Sensor crop/CFA/black level/color calibration and RGB8 intermediate precision debt. | Reference comparison and quality evaluation; defer absent correctness regression. |
| SL-046 | P2 BLOCKED | Live View, sensor capture, Fusion and advanced multi-frame operation unproven in camera context. | Defer; unavailable features explicitly gated. |

## Research contribution and evidence request

Useful inputs for independent review:
- Tracked source inventory, branch SHAs, exact clean-tree diffs and test logs.
- Existing sanitized platform analysis reports, cited public documentation, firmware identity/hash metadata, emulator transcripts and executed/stubbed coverage.
- Existing non-sensitive service interface descriptions and lifecycle observations, including provenance and uncertainty.
- Project-owned executable build/link maps, symbol inventory and memory attribution.
- Existing non-sensitive camera behavior observations and official support correspondence if available.

Keep proprietary Canon firmware/decrypted images, private dumps, device identifiers, per-body data, personal photos and credentials out of Git. No new hardware experiment or acquisition of restricted data is requested. Research can independently evaluate existing lawful evidence, public documentation and offline test coverage. General OS and filesystem documentation can guide resource ownership, synchronization and durability but is not proof of a Canon-specific interface.

## Coordinator handoff

AGENTS.md now requires a fresh unique worktree and branch per assignment and reserves `master`
for the coordinator. The accepted platform, imaging, storage, startup, ARM and FIR work is
integrated at `6728c57`; SL-002–SL-007 are closed by this branch (documentation only). Next:
integrate `fix/runtime-lifetime-sl015-018-4b97` (SL-017/SL-018 hardening — code, not docs), then
split SL-026–SL-033 and SL-034–SL-040 among isolated workers with owned-file boundaries. Review
SL-008–SL-014 independently using existing lawful evidence. Hold P2 work. Do not claim physical
startup or release readiness while P0 evidence gates remain open.

## Appendix D — clean-tree audit (SL-007, 2026-12-01)

Branch `audit/pending-issues-20261201`, base `6728c57`, its own worktree. `git status --porcelain`
was empty at the start of the audit, and this documentation commit changes no tracked source,
test or build input.

**Tracked inventory — 454 files.** `docs/` 129, `engine/` 100, `tools/` 74, `runtime/` 38,
`payload/` 36, `assets/` 21, `release/` 14, repository root 14, `gui/` 13, `simulator/` 8,
`arm_alpha/` 4, `host_alpha/` 2, `firmware/` 1 (stubs only; no Canon image).

**Static checks.** `python3 -m compileall -q tools` OK; `bash -n` OK on every `*.sh`; no conflict
markers in `*.md`/`*.c`/`*.h`/`*.py`/`*.sh`; the `release/arm/v0.1.0-alpha` record files hash to
their committed `SHA256SUMS` (6/6: BUDGETS, BUILD_INFO, MANIFEST, LICENSE, THIRD_PARTY_LICENSES,
VERSION).

**Regression suites re-run (WSL Ubuntu 24.04, gcc 13.3.0, clean tree).** runtime `make test`
452 + 502 + 396 + 1342 checks, `test_input_30d` PASS, 0 failed; `make controls` 18/18, 15/15,
26/26, 15/15 mutants rejected; `make coexist` PASS and `make coexist-controls` 5/5;
`make normal-input` PASS. GUI `make test` 279 + 661 passed, `make controls` 14/14. Engine
`make test` 158 + 654 + 392 + 16 passed, 0 failed. `arm_alpha` `make check` 82 checks, 0
failures, `make controls` 17/17 rejected, ARM == host for both artifacts; these two gates ran
from a `git archive` of `6728c57` in a scratch directory, so they exercise exactly the base
commit (the artifacts hash to the release record: `bc7a4af2…`, `ae54b828…`).

**Not run.** The offline FIR release pipeline and the firmware RE checks (they need the
operator's 1.0.6 files or git-ignored firmware dumps). Their `6728c57` records stand; nothing is
re-claimed here.

**Newly reproduced issues: none.** Candidates above remain candidates until a reproducer exists;
no row was promoted or deleted.

**46 issues/requirements, not 46 confirmed bugs.** 10 are resolved: SL-002–SL-007 in this branch
and SL-015–SL-018 at `bc12fb5`/`334ce91`. Revalidate candidates against the consolidated source;
record exact resolving commits and test evidence rather than deleting history.
