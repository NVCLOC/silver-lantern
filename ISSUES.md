# Silver Lantern — pending issues and platform audit

**Snapshot:** 2026-12-01, master 604b6055118263419277675812170290b59d1c11. All five latest worker results published. Platform consolidation 4b97028; imaging 9fed738; storage b2f22cb; startup 1dffbcf; ARM reconciliation e8c015d; FIR release 3f84941. Refresh heads before assigning work.

**Scope:** cumulative review of repository history, selected source files, branch diffs and worker evidence. Not an exhaustive line-by-line review or independently executed test run. No local checkout, camera access or visibility of unpushed work. Worker test results remain reported results.

**Goal:** normal-operation alpha, stock photography preserved, custom menus, existing photographic features where supported. Freeze feature expansion.

## Assignment rules

P0 = camera readiness blocker or integrity risk; P1 = integration/reliability/verification; P2 = deferred quality. CONFIRMED = direct source/document observation; CANDIDATE = requires reproducer; BLOCKED = missing evidence. One fresh isolated worktree and unique branch per assignment, explicit base SHA and owned paths. Preserve other workers' changes; no shared-checkout edits, reset, stash, clean or force push. Follow AGENTS.md except its obsolete shared-worktree instruction; coordinator should reconcile that instruction first. Verify, commit and push. No worker subagents. Use offline and simulated targets. No deployment, persistent camera modification or hardware experiments as part of this audit. Do not weaken gates or fabricate missing evidence.

## A. Integration and project control

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-001 | P0 CONFIRMED | Master remains 604b605; platform consolidation 4b97028, imaging 9fed738, storage b2f22cb, startup 1dffbcf, ARM reconciliation e8c015d and FIR release 3f84941 remain separate. | Coordinator selects canonical baseline and integrates accepted changes, preserving independent tests and resolving overlapping interfaces. |
| SL-002 | P0 CONFIRMED | AGENTS.md directs platform work to shared master checkout, contrary to current isolation requirements. | Require fresh unique worktrees and branches; reserve master integration for coordinator. |
| SL-003 | P1 CONFIRMED | Competing ownership/lifecycle implementations at c98235c, 743a8a1 and 4b97028. | One shared display authority and session lifecycle; retain unique tests. |
| SL-004 | P1 CONFIRMED | Contract v0.2 and integration queue diverge; queue still references v0.1. | Canonical versioned header/specification, capability and structure-size tests. |
| SL-005 | P1 CONFIRMED | Risk IDs collide across branches. | Unique IDs, separate fact and milestone namespaces, cross-reference map. |
| SL-006 | P1 CONFIRMED | Roadmap and photography freeze manifests lag current code. | Reconcile state, roadmap, verification and hashes with accepted baseline. |
| SL-007 | P1 BLOCKED | No complete independent clean-tree audit by this reviewer. | Inventory tracked files and active diffs; run static checks and regression suites; append newly reproduced issues. |

## B. Startup and recovery evidence

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-008 | P0 BLOCKED | 30D normal-boot loader unestablished; f9cd5f2 and 1dffbcf say required bootloader evidence absent. | Review legitimately available documentation and existing analysis; distinguish sibling-camera evidence from EOS 30D facts; retain unknown status where appropriate. |
| SL-009 | P0 BLOCKED | No verified independent recovery from a nonbooting main image (38ad36c, 341d22a). | Independent evidence review and manufacturer-supported recovery options; retain release blocker if unresolved. |
| SL-010 | P0 BLOCKED | Updater and normal shooting contexts differ; warm transitions failed, MPU-side behavior unobserved. | Distinguish inferred causes from physical observations; do not represent updater menus as concurrent photography. |
| SL-011 | P0 BLOCKED | 1dffbcf executes selected startup code conditional on loader; drivers, scheduler and imaging runtime stubbed. | Document executed versus stubbed coverage; offline integration using defined service contracts. |
| SL-012 | P0 BLOCKED | No verified stock fallback or independent recovery, no per-body backup evidence. | Record missing evidence and approved support options; historical battery-pull recovery is not a general guarantee. |
| SL-013 | P0 BLOCKED | Physical normal-operation service bindings, available memory and timing unverified. | Keep unsupported capabilities disabled; distinguish portable binary requirements from physical resources. |
| SL-014 | P1 CONFIRMED / BLOCKED | FIR pipeline delivered at 3f84941. Reported round-trip, reproducibility and integrity checks; 12 container mutants and 6 gate controls. Loading gate WITHHELD; reference diagnostic is not alpha. | Integrate documentation and non-deployable fixture verification into consolidated baseline; independently verify evidence gate and withheld-release status. Container success is not boot or recovery evidence. |

## C. Platform concurrency and ownership

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-015 | P0 CANDIDATE | Preempted runtime lifetime race: 4b97028 runtime/sl_coexist.c:167-175 calls sl_rt_shutdown while sl_rt_step may be suspended (248); runtime/sl_runtime.c:590-601 releases arena and clears GUI pointers. | Host interleaving/fault-injection reproducer; one lifetime owner and cancellation semantics; no access after release. |
| SL-016 | P0 CANDIDATE | Direct sl_cx_power_off stops without explicitly returning shared display owner; iterate fallback does. | Test direct foreground shutdown, re-entry and subsequent draw; guarantee stock ownership and no guest calls. |
| SL-017 | P0 CANDIDATE | Per-row ownership check-to-call window in sl_coexist.c:66-81; potential revocation between check and delegate. | Deterministic interleaving tests, fail closed on revocation. |
| SL-018 | P0 CANDIDATE | Cross-task state, key queue, epoch and shutdown fields need synchronization; single-core/word-size alone insufficient. | Field reader/writer inventory, queue overflow/wrap and interleaving tests, compiler optimization checks. |
| SL-019 | P0 BLOCKED | Canon readiness, recording, capture and display notifications remain integration contracts, not demonstrated physical bindings. | Explicit unavailable services; recorded/synthetic traces with provenance; shutter press distinct from capture. |
| SL-020 | P1 CANDIDATE | Scheduler costs are placeholders; bounded rows do not establish wall-clock or blocking bounds. | Offline worst-case profiling, realistic asynchronous scheduling, physical timing explicitly unknown. |
| SL-021 | P1 BLOCKED | 920 B maximum individual frame is not a call-chain/interrupt stack bound; previous physical watermark invalid. | Static chain accounting and stress tests; physical headroom remains unknown. |
| SL-022 | P1 CONFIRMED | ecb33d7 fixed overlapping arena grants; verify fix survives consolidation. | Fragmentation, alignment, overflow, double/foreign release and failure-unwind tests. |
| SL-023 | P1 CONFIRMED | 8 KiB reserve refers to old warm-restart experiment, 64 KiB unmeasured. ARM reconciliation retains older framing. | Separate code, static data, simulator bytes, job peaks and stack; do not assume heap capacity is available. |
| SL-024 | P1 BLOCKED | 86d3465 palette-aware GUI and 1da0848 input mapping improve evidence, but actual normal-context display lifetime and controls unverified. | Independent expected-palette/event tests; distinguish normal vs updater. |
| SL-025 | P1 CANDIDATE | GUI may expose operations platform refuses. | Single capability authority, clear disabled state, no invented physical controls. |

## D. Storage and image preservation

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-026 | P0 CONFIRMED | 4b97028 runtime/sl_coexist.c:22-26 clears file capabilities; b2f22cb arbitration models signal, not shared Canon lock. | Preserve fail-closed path; simulated arbitration only until coordination evidence exists. |
| SL-027 | P0 CANDIDATE | b2f22cb runtime/sl_store.c:61-62,216-218 capture check before calls leaves potential check-to-call/in-flight race. | Simulated asynchronous boundary and in-flight tests; explicit ownership handshake and unavailable coordination. |
| SL-028 | P0 CONFIRMED | runtime/sl_runtime.c:339-355 discards handle identity despite failed close/remove; sl_store.c:157-172 returns BUSY without closing during capture. Integration can orphan handles and partial outputs. | Simulated deferred cleanup preserves ownership, tracks queued bytes, proves no leaked handles or stale outputs. |
| SL-029 | P0 CANDIDATE | Existence check then create/truncate not atomic (runtime/sl_runtime.c:432-437 on platform branch, 464-469 on imaging). | Concurrent creator test, exclusive-create contract or explicit refusal; preserve existing images. |
| SL-030 | P1 CONFIRMED | WRITE_SAFE combines namespace protection with modeled capture signal despite absent real interlock; sync/atomic rename unavailable. | Distinguish namespace, concurrency and durability capabilities. |
| SL-031 | P1 CANDIDATE | Failed close consumes local handle; real service may retain it; real error mapping untraced. | Define retained/spent semantics and fault tests; uncertain physical mappings disabled. |
| SL-032 | P1 CONFIRMED | Dual-slot CRC and sequence checks do not prove media durability; pending RAM writes lost on power cut. | Fault injection across write/close/removal/torn saves; retain last valid config under modeled conditions; report limits. |
| SL-033 | P1 CANDIDATE | Short I/O, read-at restoration, card changes, offsets and path ownership require cross-module checks. | Verify actual return counts, position, stale handles, removal and root confinement. |

## E. Embedded build and verification

| ID | Priority / state | Finding | Acceptance |
|---|---|---|---|
| SL-034 | P0 CONFIRMED | e8c015d uses newlib rdimon semihosting and two emulated stations; not a camera executable; based on pre-consolidation master. | Canonical offline build from accepted baseline; separate harness from portable core and enumerate dependencies. |
| SL-035 | P1 CONFIRMED | Host alpha BUILD_INFO references 09d1983 with tests skipped. | Clean rebuild, test-enabled manifest and hashes; record skips separately. |
| SL-036 | P1 CONFIRMED | Prior verification passed 12-bit 30D fixture as 14-bit input (docs/BUILD_EVIDENCE_2026-12-01-host-alpha.md). | Genuine verified 14-bit fixture or explicitly not tested. |
| SL-037 | P1 CONFIRMED | Prior runtime verification used temporary CRLF workaround. | Clean-checkout reproducibility with tracked normalization. |
| SL-038 | P1 CANDIDATE | Separate test counts cannot be summed into coverage; source-string mutants need independent behavior checks. | Verify mutants compile and reach intended failure, independent oracle where feasible. |
| SL-039 | P1 BLOCKED | Historical diagnostic releases may be confused with current alpha; 3f84941 explicitly withholds publication. | Artifact classification, provenance, hashes, non-deployable labels; exclude private/proprietary artifacts. Retain release gate. |
| SL-040 | P1 CONFIRMED | Separate green branches do not establish consolidated correctness. | Clean final offline run of engine/config/GUI/runtime/adapter/coexistence/storage/ARM suites, negative controls and fixture regression. |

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

Fix AGENTS.md, integrate accepted branches, then split SL-015–018, SL-026–033 and SL-034–040 among isolated workers with owned-file boundaries. Review SL-008–014 independently using existing lawful evidence. Hold P2 work. DeepSeek implementation, Claude coordination when available. Do not claim physical startup or release readiness while P0 evidence gates remain open.

**46 issues/requirements, not 46 confirmed bugs.** Revalidate candidates against consolidated source; record exact resolving commits and test evidence rather than deleting history.
