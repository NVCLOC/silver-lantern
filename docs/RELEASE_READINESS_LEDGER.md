# Release readiness ledger: Silver Lantern camera alpha (EOS 30D, fw 1.0.6)

**Authoritative for release readiness.** Where another document disagrees about what a camera
alpha requires, or which gate is satisfied, this ledger and `release/fir/v0.1.0-alpha/GATE.json`
win. §6 lists the conflicts it settles.

| Field | Value |
|---|---|
| Prepared | 2026-12-01, branch `audit/release-readiness-3f84941`, isolated worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/release-readiness-3f84941` |
| Base | `3f84941` (FIR release pipeline), whose parent is master `604b605` |
| Issues reviewed | SL-008 to SL-014 and SL-034 to SL-040 in `ISSUES.md` on `audit/pending-issues-20261201` (`cb74cdd`) |
| Other heads read | loader research `f9cd5f2`, normal-startup `1dffbcf`, ARM reconciliation `e8c015d`, platform consolidation `4b97028`, recovery `38ad36c`/`341d22a` |
| Method | Offline only: re-ran the pipeline and its controls, wrote new probes against the gate, read the research record. No camera, CF card, flash, NVRAM or MPU access. No deployment, no persistent change, no subagent |

## 1. Verdict

**No genuine camera alpha exists. None can be published from the existing evidence.** Release
`v0.1.0-alpha` stays **WITHHELD**.

- Every container-integrity gate (tier I) passes, and this audit reproduced each one
  independently.
- None of the functional-startup, recovery or normal-operation gates (tiers II to IV) is
  satisfied.
- No experiment that writes nothing can satisfy them all. Two recovery criteria can only be
  observed after a bootflag write, which is an M4 step (§5).

The release gate had three structural bypasses. This audit closed them (§4). The gate itself is
preserved and is now stricter. The FIR records committed at `3f84941` did not reproduce at that
commit. They are regenerated here, at a clean committed tree (§7).

## 2. Evidence vocabulary

This ledger uses the tags in `PROJECT_STATE.md` and the levels in `LOADING_EVIDENCE.json`.

- **`[EXEC]`** means *this* body ran the behaviour.
- **`SIBLING`** and **`COMMUNITY`** mean another body or another generation ran it.
- **`RE`**, **`HOST`** and **`EMU`** are offline evidence.

Only `[EXEC]` satisfies a tier II to IV criterion. Host or emulator success never counts as
camera evidence.

## 3. Minimum acceptance criteria for a genuine camera alpha

An artifact is a **genuine Silver Lantern camera alpha** only when every row in tiers I to V
holds. Tier I proves the *file* is well formed. It says nothing about startup or recovery. A
container that passes tier I and fails tier II is a fixture, not an alpha.

### Tier I: container integrity (offline)

| # | Criterion | Required evidence | Status at `3f84941` |
|---|---|---|---|
| I-1 | The stock 1.0.6 FIR round-trips byte-identically. Canon's own check accepts it and rejects a corrupted copy | `[HOST]`/`[RE]` | **Met.** Reproduced (§7) |
| I-2 | Load base, run base, identity fingerprint and version gate are derived from the image, not assumed | `[RE]` | **Met.** Reproduced: `0x00800000`, `0x00800030`, 4/4 points, `1.0.7 > 1.0.6` |
| I-3 | The container and payload build twice to identical bytes | `[HOST]` | **Met.** Reproduced: 480 B container, 432 B payload |
| I-4 | Artifact integrity: payload byte-exact, checksum, self-re-encryption, no image-absolute literal. The transition audit trips rule `S` only: no `H` (boot handover), `F` (flash store), `M` (intercom) or `C` (cache state) | `[HOST]`/`[EMU]` | **Met.** Reproduced; 12/12 container mutants rejected |
| I-5 | The ARM artifacts build twice to identical bytes, pass the stack and libc gates, and are armv5te soft-float | `[HOST]` | **Met.** Reproduced; hashes equal the committed records |

### Tier II: functional startup (on this body)

| # | Criterion | Gate id | Status |
|---|---|---|---|
| II-1 | The bootloader's behaviour with the marker armed, the flag at `-1`, and a bad main image is known for the 30D | `bootloader_marker_semantics` | `UNKNOWN`. The bootloader is in no image the project holds (B-R1) |
| II-2 | The 30D bootloader's `AUTOEXEC.BIN` check and card markers | `card_marker_check` | `SIBLING`. The offsets come from 400D/450D/ML sources |
| II-3 | The MPU acknowledges a bootloader-started session, or that session is shown never to open | `mpu_ack_in_bootloader_update` | `UNKNOWN` (B-R2) |
| II-4 | **The alpha payload itself**, in its autoload form, starts at normal power-on | `alpha_payload_startup` | `UNKNOWN`. Added by this audit. No alpha payload exists in a loadable form (R-24). `1dffbcf` is `[EMU]` with stubs (SL-011) |

### Tier III: normal operation, with stock photography preserved

| # | Criterion | Gate id | Status |
|---|---|---|---|
| III-1 | Silver Lantern is resident while Canon's shooting application runs | `resident_while_shooting` | `UNKNOWN` for route B. `FAILED` for route D (three runs) |
| III-2 | Canon's capture, CR2/JPEG writing and menus are unchanged with Silver Lantern loaded, and again after the card is removed | `stock_shooting_preserved` | `UNKNOWN`. Added by this audit |
| III-3 | Capabilities with no physical binding are disabled, not stubbed as present (storage, Live View, capture notifications) | runtime capability tests | Met `[HOST]` only (`runtime` controls_30d 12/12). The physical bindings are unverified (SL-013) |

### Tier IV: recovery (on this body, before any persistent step)

| # | Criterion | Gate id | Status |
|---|---|---|---|
| IV-1 | Removing the card with the flag set returns the body to stock shooting | `recovery_card_removal_fallback` | `SIBLING`. Can be observed only after a flag write (M4) |
| IV-2 | `DisableBootDisk` returns a flagged body to an unflagged state | `recovery_disable_bootdisk_observed` | `RE`. The routine is traced; its effect has never run. Needs a flag write (M4) |
| IV-3 | Sector 0, sector 1 and both ROM-manager stores are backed up off-camera, with hashes | `flash_backup_sector0` | `BLOCKED`. Needs the read-only dump FIR, which needs an M1 review |
| IV-4 | Any SL state can return to stock 1.0.6 on `[EXEC]` edges only | `tools/lifecycle_check.py` | Met for route A only. Route B has 10 states with no `[EXEC]` exit |

### Tier V: release engineering

| # | Criterion | Status |
|---|---|---|
| V-1 | Records are built from a clean, committed tree, and that commit is recorded | **Not met at `3f84941`**: the records name `604b605`, which lacks the pipeline. Met by this audit's records (§7), which add `git_tree_clean` |
| V-2 | Test-enabled build. Skips are recorded separately | Met for FIR. **Not met** for the host alpha (SL-035) |
| V-3 | One clean offline run of every suite on the consolidated baseline | **Not met** (SL-040). No consolidated baseline exists (SL-001) |
| V-4 | Every artifact is classified, with provenance and hashes; nothing private or proprietary is committed | Met for FIR (`FIR_MANIFEST.md`, `GATE.json`). Historical diagnostics stay labelled as non-alpha (SL-039) |
| V-5 | M1 review of the artifact and M4 authorization for any persistent step | Not started; nothing is eligible |

**Gate encoding.** `tools/fir_release.py` `ALPHA_CRITERIA` fixes II-1 to II-4, III-1, III-2 and
IV-1 to IV-3 for the normal-operation entry, so the evidence file cannot drop or weaken them.
Tier I is checked by stages 1 to 6. V-1 is recorded in `BUILD_INFO.json`. V-2 to V-5 are
process gates, recorded here.

## 4. Release-gate audit (`tools/fir_release.py`)

### 4.1 Reproduced as claimed

- The full run exits `2` (WITHHELD).
- Container `dfb5dc6f…9dbf`, payload `7d228a38…9533`, `libslruntime.a` `647b5a6d…0270`,
  `runtime_demo.elf` `a3a88940…7b6c` and `sl_30d.o` `90072beb…8c38` all equal the committed
  `SHA256SUMS`.
- `GATE.json` is byte-identical to the committed one.
- `test_fir_release.py`: 12 container mutants rejected, the acceptance check passes, 6 gate
  controls pass.
- `--gate-only` exits `2`.

### 4.2 Findings, all fixed in this branch

| # | Finding | Probe result before the fix | Fix | Control |
|---|---|---|---|---|
| G-1 | The gate counted only prerequisites that the evidence file itself marked `required`. Emptying route B's prerequisite list, or marking all of them `required: false`, made route B pass | `route_supported=True deployable=True` for both | `ALPHA_CRITERIA` floor: each criterion must be listed, is always required, and must be `EXEC` | Gate controls "a dropped alpha criterion is rejected" and "an alpha criterion marked not required is rejected" |
| G-2 | The payload was a label in `RELEASE.json` and was never compared with what the pipeline built. Setting `container_payload` to `runtime-arm` satisfied the payload gate, while the container still held `sl_diag` | `deployable=True` with route B relabelled | `check_request_matches_build`: the only payload is `reference-diag`, the only form is `fir-updater`. It runs in both full and `--gate-only` mode | `test_fir_release.py`: two relabel mutants rejected |
| G-3 | The route-B floor omitted functional startup of the alpha payload and preservation of stock shooting | n/a | Criteria `alpha_payload_startup` and `stock_shooting_preserved` added (II-4, III-2) | Covered by G-1's floor |
| G-4 | `docs/FIR_RELEASE.md` §4 says a deployable run adds `bin/30D00107.FIR`. The code never writes `bin/` | n/a | Doc corrected. A deployable verdict is now unreachable, because the pipeline cannot build the alpha payload (G-2) | n/a |

### 4.3 Residual limit (accepted, process-controlled)

The gate checks evidence *labels* and that the cited file exists. It cannot check that the
cited file actually proves the claim. A probe that set every criterion to `EXEC` and cited
`LICENSE` passed `evaluate_gate`.

Control: no prerequisite moves to `EXEC` without a dated hardware record in `VERIFICATION.md`
and an M2 self-review. That review is the human half of the gate.

## 5. Which gates existing evidence can satisfy

| Gate | Can existing evidence satisfy it? | What is needed, and in what order |
|---|---|---|
| Tier I, container integrity | **Yes, now** | Nothing |
| Tier V, release engineering | **Partly** | V-1 done here. V-2 and V-3 need the consolidated baseline (SL-001), a test-enabled host build and a clean run of all suites |
| II-1, II-2; IV-3 | **No**, but reachable without a persistent write | One read-only dump FIR (bootloader, sector 0/1, ROM-manager stores), after an M1 review |
| II-3 | **No** | No intercom-free experiment is known (R-20). At best II-1 shows a path that stalls safely |
| II-4, III-1, III-2 | **No** | An alpha payload in autoload form with measured code, RAM and stack (R-24), a normal-context adapter, then hardware runs |
| IV-1, IV-2 | **No**, and **not without a persistent write** | Can be observed only after `EnableBootDisk`, which is M4 (R-01, R-18). So the gate can never pass without first authorising one persistent step. That authorization is the user's, under M4, and is not given here |

The publication gate stays closed for unsupported deployment. Route A, the menu-launched FIR, is
not normal operation and cannot become the alpha by relabelling. G-2 now enforces this
mechanically, in addition to the existing entry rule.

## 6. Conflicting conclusions, reconciled

| # | Conflict | Sources | Resolution |
|---|---|---|---|
| C-1 | Route B's non-`EXEC` prerequisites are counted as "five" (R-28), "six of seven" (README, FIR_RELEASE) and 7 (`GATE.json`) | `RISK_REGISTER.md`, `release/fir/v0.1.0-alpha/README.md`, `docs/FIR_RELEASE.md` | `GATE.json` was right: all **7 of 7** lacked `EXEC` (3 UNKNOWN, 2 SIBLING, 1 RE, 1 BLOCKED). With G-3 it is now **9 of 9**. Docs corrected |
| C-2 | Route A is "Supported" in one place and `supported: false` in another | `NORMAL_BOOT_FEASIBILITY.md` §1, `GATE.json` | Two different questions. "Supported" there means a supported **volatile lifecycle**: it recovers on `[EXEC]` edges. The gate asks whether a route is a supported **normal-operation architecture**. Route A is the first and never the second |
| C-3 | "Battery pull restores stock after every volatile run" `[EXEC]`, against "battery pull is not a general guarantee" | `FIRMWARE_RECOVERY_ASSESSMENT.md` §3, ISSUES SL-012 | Both hold within scope. `[EXEC]` covers the recorded route-A runs, where nothing persistent was written. It is no evidence for any state with a flash write, a flag, or an unbootable main image |
| C-4 | The startup lifecycle is "validated in Canon's real code", yet "no normal-operation alpha is supportable" | `1dffbcf` `NORMAL_STARTUP_ALPHA.md` §1 and §5 | The emulation enters through the **FIR layout** `0x00800000+0x30`, with a `usrInit` clone and an 8 KB pool reserve: the warm-restart construction of route D. Loader research H-6 (`f9cd5f2`) says the `AUTOEXEC.BIN` base and entry state are unknown. So the result is `[EMU]` evidence that Canon's `CreateTask` accepts a priority-30 task, conditional on an unevidenced entry. It supports no tier II row |
| C-5 | The 8 KB reserve against a ~105 KB runtime | `1dffbcf` (4,636 B in 8 KB), R-24, ISSUES SL-023 | The 8 KB reserve belongs to the warm-restart payload. The `1dffbcf` image holds only the coexistence policy; the imaging runtime is not linked. No RAM figure for the alpha is measured. 64 KB is a target |
| C-6 | Route D's failure cause carried over to route B | R-14, `f9cd5f2` H-7 | R-14's cause is starting Canon's application inside an open update session. A bootloader-started boot does not open that session (H-7), so R-14 does not apply to route B. That does **not** evidence II-3 or III-1, which stay `UNKNOWN` |
| C-7 | "Committed records reproduce byte-for-byte at the same commit" | `docs/FIR_RELEASE.md` §5, `3f84941` records | False as committed: `BUILD_INFO.json` names `604b605`, which has no pipeline. A rebuild at `3f84941` changes `BUILD_INFO`, `MANIFEST` and `SHA256SUMS`. Artifact bytes and `GATE.json` did reproduce. Fixed by building records from a clean tree at the code commit (§7) |
| C-8 | "Hardware-verified diagnostic `dfb5dc6f`" | `docs/FIR_RELEASE.md`, `FIR_MANIFEST.md` #1 | It ran on this body only in Canon's update session (CF lamp heartbeat, 2026-11-30). That is `[EXEC]` of route A, not evidence of startup or recovery. Matching it shows container fidelity only (tier I) |
| C-9 | R-28 severity 🔴 | `RISK_REGISTER.md` | 🔴 is not in the register's legend. Set to 🟥 (high) |

## 7. Independent verification performed

Run in WSL: Python 3.12.3, `arm-none-eabi-gcc` 13.2.1 20231009, GNU Make 4.3, Unicorn 2.1.4.
The Canon inputs are the operator's files, read in place and never copied into the repository:
FIR `1108426e…3722`, decryption `2f6c14d6…1a5f`.

| Check | Command | Result |
|---|---|---|
| Pipeline at `3f84941` | `tools/fir_release.py --release-dir <scratch copy> --dist <scratch>` | exit 2 WITHHELD. All artifact hashes equal the committed ones. `GATE.json` identical. `BUILD_INFO`/`MANIFEST`/`SHA256SUMS` differ (C-7). `logs/arm-build.log` differs because make logs the absolute checkout path |
| Controls at `3f84941` | `tools/test_fir_release.py` | all pass (12 mutants, 1 acceptance, 6 gate controls) |
| Gate bypass probes | scratch `gate_probe.py` against `evaluate_gate` | 4/4 bypasses passed before the fix. After it, 3/4 are rejected; the 4th is §4.3 |
| Runtime suites, clean checkout | `make -C runtime test controls coexist` | 224 + 188 pass; 11/11 and 12/12 mutants rejected; coexist PASS. `sl_runtime.c` checks out CRLF here, and the controls still apply (SL-037) |
| Controls after the fix | `tools/test_fir_release.py` | 12/12 container mutants and 2/2 relabel mutants rejected, acceptance passes, 8/8 gate controls pass |
| Records after the fix | pipeline at `ecdeb19`, in this worktree and in a second detached checkout | exit 2 WITHHELD. `git_tree_clean: true`. `GATE.json`, every artifact and both logs are identical across checkouts, now that `ecdeb19` strips the checkout path from logs. `BUILD_INFO` differs only in `git_branch`. `--gate-only` exits 2 |

**Record protocol (V-1).** Commit the code, then run the pipeline from that clean tree, then
commit only the regenerated records. The records' `git_commit` is then the code commit, and
`git_tree_clean` is `true`.

## 8. Issue dispositions

| ID | State after this review | Evidence and disposition |
|---|---|---|
| SL-008 | **BLOCKED, confirmed** | The 30D normal-boot loader is not established. Every 30D fact is `[RE]`: flag address and its two writers (L11/L12), sector geometry (R9), cold-start chain (L1–L7). Bootloader behaviour, card markers and load base are `SIBLING`/`COMMUNITY`/unknown (§6 C-4, C-6). Gate rows II-1 and II-2 |
| SL-009 | **BLOCKED, confirmed** | No verified independent recovery from a non-booting main image. Canon re-flash is `[EXEC]` only through a booting main firmware's menu. The bootloader path is inference (B-R1, B-R2, B-R5). Release blocker retained (R-22). Manufacturer service is the only supported option for a body that will not boot; this project has no correspondence or evidence that Canon still services the 30D |
| SL-010 | **BLOCKED, scoped** | Physical observations: the warm restarts froze or left a black LCD (3 runs plus the resident build); route A sessions end by battery pull. Inferred, never observed: the MPU-side session cause (R-14). Updater menus are a sequential guest mode, never concurrent photography (C-2) |
| SL-011 | **BLOCKED; coverage documented** | `1dffbcf` *executed*: payload entry and relocation, a `usrInit` clone, `usrRoot` flow, Canon's `CreateTask` bounds, the `Startup`/`ShootMain`/`MainCtrl` wrappers, and the first `WAIT_CANON` policy step. *Stubbed*: driver and library init, the scheduler body, the `CreateTask` tail and the imaging runtime. Entry is conditional on an unevidenced loader (C-4). Gate row II-4 |
| SL-012 | **BLOCKED, confirmed** | No stock fallback is verified (IV-1 `SIBLING`) and no per-body backup exists (IV-3 `BLOCKED`). Battery pull is scoped as in C-3. Approved options: battery pull for volatile route-A states, and Canon's menu re-flash while the main firmware boots. Nothing else |
| SL-013 | **BLOCKED; host part met** | Runtime capability controls (12/12) keep storage, Live View and RAM claims fail-closed `[HOST]`. Physical service bindings, available RAM and timing are unmeasured (R-24, R-27). The portable binary's requirement (105,390 B text, ~232 KB RAW job peak `[EMU]`) is separate from any physical resource, and no physical resource is known |
| SL-014 | **CONFIRMED and independently verified; gate hardened** | §4 and §7. Container success is tier I only. The withheld status reproduces. G-1 to G-4 fixed. The records are regenerated at a clean commit. Integration into the consolidated baseline is left to the coordinator (SL-001) |
| SL-034 | **CONFIRMED** | `e8c015d` `arm_alpha/Makefile` links `--specs=rdimon.specs` and runs under `qemu-arm` user mode. Its own BUILD_INFO says `deployable_firmware: false`, and it is built on pre-consolidation master. It is a harness, not a camera executable. Its portable core is the same `runtime/` the FIR pipeline cross-compiles (I-5) |
| SL-035 | **CONFIRMED** | `release/host/v0.1.0-alpha/BUILD_INFO.json` names `09d1983`, with `"(tests skipped)"` and `git_branch: HEAD` (a detached tree). Not a release-grade record (V-2). The same class of defect hit the FIR records (C-7). Fixed there only |
| SL-036 | **CONFIRMED** | `docs/BUILD_EVIDENCE_2026-12-01-host-alpha.md` passes the same `IMG_9955.CR2` as both `SL_TEST_CR2` and `SL_TEST_CR2_14BIT`. 14-bit input is **not tested** until a genuine 14-bit fixture is verified |
| SL-037 | **Partly resolved** | At `3f84941`, `runtime/test.sh` is gone, and `make -C runtime controls` passes on a CRLF checkout. `.gitattributes` still has no rule for `*.c`/`*.h`, so working-tree bytes depend on `core.autocrlf`. Open until C sources are normalised in a tracked rule |
| SL-038 | **CANDIDATE, unchanged for runtime; resolved for FIR** | The FIR mutants are behavioural: each builds a real container and asserts the failure reason. The source-string (`sed`) runtime mutants were not independently re-derived in this audit |
| SL-039 | **Classification holds** | `FIR_MANIFEST.md` classifies all 13 historical containers, `GATE.json` marks `dfb5dc6f` as "container-fidelity fixture, not the alpha", and G-2 now blocks relabelling mechanically. The release gate is retained |
| SL-040 | **CONFIRMED, open** | This audit ran the FIR, runtime and coexist suites on `3f84941` only. No consolidated baseline exists, so consolidated correctness is not established (V-3) |

## 9. What would change the verdict, in order

1. **Coordinator:** a consolidated baseline (SL-001), then V-2 and V-3 on it.
2. **M1 review**, then the read-only dump FIR: closes or narrows II-1, II-2 and IV-3. Writes
   nothing.
3. **An alpha payload in autoload form**, with measured code, RAM and stack, and a
   normal-context adapter (R-24, SL-013).
4. **M4 authorization from the user** for the first flag write, with an AC adapter or a full
   battery and the backup from step 2. Only then can IV-1, IV-2, II-4, III-1 and III-2 be
   observed.

Until every tier II to IV row is `[EXEC]`, cited and reviewed, the release stays WITHHELD and no
artifact may be offered for installation.
