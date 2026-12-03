# EOS 30D photographic alpha: integration architecture

**Evidence** `[SRC]` `[HOST]` `[EMU]` (and `[RE]` facts cited from earlier records). Offline only.
Nothing here ran on a camera, wrote persistent state, or changed a release gate.
**Branch** `integration/alpha-architecture-e5a7`, from the reviewed R-78 baseline `87a235c`.
**Date** 2026-12-02.

This record decides how the completed offline pieces fit together as one photographic camera
alpha:

| Input | Commit | Disposition here |
|---|---|---|
| Six-page offline GUI | `ac6de7f` (`gui/r78-offline-ui-f427`) | **Merged** (`3892558`). Host component; not linked into R-78 or the ARM alpha. |
| Standalone CF storage policy | `9a35308` (`platform/cf-storage-offline-0bb2`) | **Merged** (`70b460a`). Host component; no camera backend. |
| Portable CR2 slice correction | `3f7c210` (`photo/30d-cr2-slice-proposal-68b4`) | **Reviewed, not merged.** It changes three frozen files. A trial merge on this branch is recorded in §7 with an explicit re-freeze recommendation. |
| R-78 minimal runtime | `87a235c` | **Unchanged independent baseline.** Same BIN/ELF; no integration symbol. |

New here: `runtime/sl_cf_bridge.[ch]`, the runtime's develop-job storage over the CF policy, plus
a one-step commit in the runtime's job teardown (§4).

## 1. Decisions at a glance

| Question | Decision | Evidence | Still gated by |
|---|---|---|---|
| Where does the extended application's code live? | **Not in the startup reserve.** The 8 KiB route-B reserve holds R-78 only. The extended app (UI, runtime, photography, policy, bridge) needs about 121.6 KB of ARM code. It has no camera placement today. | Measured ARM sizes (§2). The reserve has 1,384 B spare. | R-24 (no loader in Canon's application context), R-29 (no normal-context card read), new R-79 |
| Who owns memory? | One owner per block. Each block is released to the allocator that granted it. The policy workspace is time-shared: settings scratch when idle, the runtime's job arenas while an original is open. | Bridge test asserts it (§3). | R-28 (Canon heap occupancy unmeasured), Q5 |
| How do the pieces talk? | Five boundaries (§4). B4, runtime to storage, is implemented and tested. B2 and B3, the UI's window and job wiring, are specified and not built. B5, the Canon FIO backend, has no implementation. | Bridge host test, 7 controls | R-29, R-30, new R-80 |
| How much work per step? | Fixed per-step bounds in every component (§5). Camera time per step is **unmeasured**. | Source constants, host/qemu counts | R-23, R-24, R-28, Q5 |
| What must storage provide? | Eight capabilities, each mapped to a policy callback and a risk (§6). With no backend, the policy refuses init. Then the bridge refuses too, and the runtime sees no card storage. | Bridge gate scenario and control | R-29, R-30, R-35, R-44, R-46, R-47 |
| Photography freeze | **Unchanged** (37/37). Re-freeze **recommended** for exactly the three proposal files, on explicit authorization (§7). | Trial merge results | R-38 |

## 2. Code placement

| Code | ARM size (GCC 13.2.1) | Placement | Status |
|---|---|---|---|
| R-78 native runtime (`payload/r78`) | 6,808 B load+BSS of the 8,192 B reserve `[0x0017E000, 0x00180000)` | Route-B startup reserve | Unchanged: BIN `e345096c…cec9`, ELF `38f99b1f…bd89`; 0 `sl_cf_`/`ui_`/`sl_rt_` symbols |
| Portable runtime + frozen photography (ARM alpha product closure) | 94,546 B text, 12,740 B static (the alpha's own attribution) | ARM alpha executable (emulated) | Linked into `arm_alpha` as before |
| Offline UI (`gui/offline/ui.c`, `draw.c`, shared catalog/bitmaps) | 13,008 + 5,201 B text at `-Os`, 0 data/BSS | Host library and simulator | Not linked into R-78 or the alpha |
| CF policy (`runtime/sl_cf_policy.c`) | 5,782 B text at `-O2`, 0 data/BSS | Host test | Not linked into R-78 or the alpha |
| CF bridge (`runtime/sl_cf_bridge.c`) | 3,029 B text at `-O2`, 0 data/BSS; object reproducible | Host test | Not linked into R-78 or the alpha |

Consequences:

1. **The startup reserve is not expanded.** The UI alone is 13× the reserve's spare 1,384 B.
   Growing the reserve takes more of Canon's kernel pool before Canon starts. That is unevidenced
   (`docs/MEMORY_ARCHITECTURE.md` §3.3), so R-78 stays the only native code.
2. **The extended application has no placement.** The only evidenced normal-operation
   acquisition is Canon's application-heap allocator `0xFFB17F1C`, which fails closed (`[RE]`,
   `docs/MEMORY_ARCHITECTURE.md` §3.2). Running code from such a block needs a loader in Canon's
   application context, with D-cache clean and I-cache invalidate. It also needs the image read
   from CF in normal context. Neither exists (R-24, R-29). The capability is recorded as
   **unavailable** (R-79). The ARM alpha stays the emulated integration vehicle.
3. **The ARM alpha's link lists are unchanged.** The new components total 27,020 B, and the
   alpha's regression ceiling (196,608 B text) has 612 B left after this branch (195,996 B
   used), and 4 B after the corrected-RAW trial (196,604 B). Linking them would need a ceiling
   decision, which is a release-gate change and out of scope.
4. **Repository placement.** Storage integration lives in `runtime/` beside the policy it
   adapts, outside `PORTABLE`. The UI stays in `gui/offline/` and shares its immutable catalog
   with the reference GUI through `gui/sl_gui_catalog.h`, so the two menus cannot drift.

## 3. Runtime memory ownership

| Block | Owner | Size | Granted by | Lifetime |
|---|---|---|---|---|
| R-78 image + BSS | R-78 | 6,808 B | Route-B reserve (existing) | Power cycle |
| R-78 task stack | `sl_task`, priority 30 | 4,096 B (292 B used in emulation) | Canon `CreateTask` | Power cycle |
| R-78 window record | R-78 `open_panel` | 48 B | Canon heap `0xFFB17F1C`, freed by `0xFFB17F38` | Panel open |
| UI state + scratch row | The UI's host adapter | 64 + 160 B | Static in the extended app | Session |
| Runtime session arena | `sl_runtime` | 9,664 B host / 7,784 B ARM | Base platform `arena_init` | Session |
| **Policy workspace** | **CF policy, for one mount generation** | `max(4,097 B settings, job arenas)` | The integrator, once | Until `stop` + `reap` |
| ↳ lent: job arenas | `sl_runtime` job, through the bridge | Frozen pipeline: 295,832 B host for IMG_8676 at default settings. Corrected pipeline: 290,264 B host / 290,000 B ARM default, 447,680 B ARM spatial. | Bridge, from the workspace | Original open → arena release |
| Framebuffer | Canon | — | Never held by SL. Rows are copied inside a validated draw context. | — |

Rules:

- **One owner, exact release.** Canon's `free` asserts on foreign or double frees, so every
  block returns to the allocator that granted it. The bridge returns lent arenas to the
  workspace by address range and passes every other arena to the base platform.
- **Time-sharing, not double-booking.** The policy refuses settings while an original is open.
  The bridge lends job arenas only while an original is open. The runtime releases its arenas
  before closing the original, and the test's card asserts this at every original close. So
  settings and a job never share the workspace, and the integrator reserves one block, not two.
  The policy's `required_workspace` check becomes a real proof: the stage is created only after
  the encoder's memory is held in the workspace. The `job-memory-from-base` control removes the
  lending, and the test rejects it.
- **Size the workspace for the largest job the UI can request.** Corrected pipeline: 447,680 B
  ARM with halation and bloom. A smaller workspace refuses that job with `SL_ERR_NOMEM` before
  any card write (scenario `no_workspace`).
- **Task context only.** Canon's allocator masks interrupts. Arenas are requested from the SL
  task, never from a key or draw callback.
- Stop the policy only after `sl_rt_shutdown` returns. A `reap` after `stop` hands the
  workspace back while lent arenas would still be live otherwise.

## 4. Interface boundaries

```
 Canon 1.0.6: MainCtrl/CtrlSrv · GuiMainTask window list · SRec_Cf · FIO wrappers · heap
     │ B1 (qualified offline: R-78)                       │ B5 sl_cf_policy_io_t  ── UNAVAILABLE
 R-78 sl_task: observer, panel, eligibility               │
     │ B2 window ticket + row sink   (specified)          │
 offline UI (ui.h, 64 B) ── B3 job request/status (not wired) ──> sl_runtime (Platform Contract v0.2)
                                                                     │ B4 sl_cf_bridge  (implemented)
                                                                     └──> sl_cf_policy
```

| Boundary | Contract | State |
|---|---|---|
| **B1** Canon ↔ R-78 | ROM fingerprint, CtrlSrv observer, window lock order window → heap → context, capture-idle sample | Qualified offline at `87a235c` (`docs/R78_COEXISTENCE_30D.md`). Q1–Q5 physical. |
| **B2** R-78 ↔ UI | A fresh nonzero ticket per grant, and `ui_window(ui, 0)` on loss. `ui_draw` emits packed 4 bpp rows to a sink that rechecks ticket, geometry and capture eligibility inside its own draw context. The UI holds no framebuffer pointer and programs no palette. | Specified by `gui/offline/README.md`. The full 320 × 240 guest window, palette mapping and callback timing are unproven (Q5). Not built for the camera. |
| **B3** UI ↔ runtime | The UI's saved recipe values become the runtime's `sl_config_t`. Develop submits `sl_rt_submit_develop(original, A:/SL/XXXXXXXX.JPG)` and reads `last_job_id`/`last_job_status`. | **Not wired** (R-80). `sl_rt_init` requires `SL_CAP_DISPLAY` and `SL_CAP_INPUT`, so a runtime behind the UI needs a headless mode. The UI's Develop test still uses its 16-sample synthetic strip. |
| **B4** runtime ↔ storage | Implemented by `sl_cf_bridge`, below. | `[SRC]` `[HOST]`, real files, genuine 30D CR2s |
| **B5** policy ↔ Canon FIO | `sl_cf_policy_io_t`: a grant per operation, typed opens, durable no-replace publish | **No implementation.** Every callback is a physical gate (§6). |

**B4 mapping (`runtime/sl_cf_bridge.h`).** The runtime keeps Platform Contract v0.2. Only
typed card names reach the policy:

| Runtime call | Policy operation |
|---|---|
| `file_open(A:/DCIM/###CCCCC/CCCC####.CR2, READ)` | `sl_cf_original_open` (read-only) |
| `file_read`, `file_read_at` | `sl_cf_original_read`, ≤ 4,096 B per grant |
| `file_open(A:/SL/XXXXXXXX.JPG, CREATE_EXCL)` | `sl_cf_develop_begin` (exclusive `.TMP` stage, ceiling, workspace proof) |
| `file_write` | `sl_cf_develop_write` |
| `file_sync`, the runtime's **commit** | `sl_cf_develop_finish`: close the original, sync and close the stage, publish `.JPG` without replacing |
| `file_close` of an uncommitted output | `cancel` + `reap`; the stage stays quarantined |
| `file_remove` of that output | `sl_cf_develop_discard` of its stage; the `.JPG` name was never published |
| Any other card path or mode | `SL_ERR_INVALID_ARG`. The policy has no generic path, write or remove. |
| Names outside `A:/` (profiles, settings), display, input, log, session arena | Base platform, unchanged |

A policy `SL_ERR_BUSY` is either a denied grant or a latched cancel. The bridge tells them apart
with `reap`, which the policy refuses unless a cancel is latched. A denied grant stays BUSY and is
retried. A latched cancel is reaped and reported as `SL_ERR_IO`.

**The runtime commit.** The runtime used to create its output at the final name and remove it on
failure, so storage could not tell a finished output from an abandoned one. `job_cleanup` now
calls `file_sync` on a successful output right before closing it. `SL_ERR_BUSY` is retried on a
later step. `SL_ERR_UNSUPPORTED` (no sync service) leaves the job successful. The contract comment
on `file_sync` records the rule. Every existing platform keeps its behaviour: the runtime, CF,
integrated, lifecycle and mutation suites pass unchanged (§8). The placement inside the
output-close block costs 48 B at `-Os`. That keeps the corrected-RAW re-freeze inside the alpha's
text ceiling (§7).

## 5. Processing budgets

All bounds are per call and come from source constants. Counts come from host or emulated runs.
**No camera time per step is measured.** Any time figure is an estimate (R-23, R-24, R-28, Q5).

| Component | Bound per call | Measured volume |
|---|---|---|
| Runtime `sl_rt_step` | ≤ 8 input events, ≤ 16 image rows | IMG_8676 job through the bridge: 148 runtime steps (frozen decoder); 295 on each of the four fixtures (corrected, trial) |
| Corrected CR2 source (proposal) | ≤ 16 source calls per runtime step; one extra left-slice traversal (1.5× decode) | 295 runtime steps and 12,729,840 decoded samples per 30D image (`docs/CR2_30D_PORTABLE_PROPOSAL.md`) |
| CF policy | One backend operation per grant, ≤ 4,096 B. Settings ≤ 16 operations per slot. | IMG_8676 through the bridge: 10,377 grants, 3,504 of them writes (frozen); 13,678 grants, 3,410 writes (corrected, trial). Corrected range over the four fixtures: 8,438–19,465 grants. |
| CF bridge | One policy call per runtime file call, no read-ahead or buffering | — |
| Offline UI | `ui_step` ≤ 4 samples. `ui_draw` emits only damaged row bands. | 200 incremental frames equal full redraws (`ac6de7f`) |
| R-78 | `observe_command` O(1); `draw_panel` 128 B frame | `sl_task` 292 B of 4,096 B stack in emulation |

Stack: largest static frames are 920 B in the runtime, 368 B in the policy, 128 B in the UI and
32 B in the bridge. The static product chain is about 2.2 KB, excluding platform frames, libc
and interrupt nesting. An extended-app task therefore needs its own stack, larger than R-78's
4 KiB task. The freestanding image declares 8 KiB. The real depth above Canon's frames is
unmeasured (Q5).

Implication for scheduling: every card operation needs its own grant, and a stock recording
denies grants. A develop job therefore yields to shooting at ≤ 4 KiB granularity. A job
interrupted mid-stream fails cleanly and leaves no output (scenario `interrupted`). It is not
resumed. A commit denied by a recording waits and publishes once (scenario `commit_waits`).

## 6. Storage capability requirements

The bridge exists only when the policy holds a complete develop backend. Today no camera backend
exists, so on a camera build the chain is: policy init refuses → bridge init refuses
(`SL_ERR_UNSUPPORTED`) → the runtime reports no card storage → `sl_rt_submit_develop` returns
`SL_ERR_UNSUPPORTED`. The `no-capability-gate` control removes one required callback from the
check, and the test rejects it.

| Capability (policy callback) | Needed for | Offline evidence | Camera gate |
|---|---|---|---|
| Card grant: mount generation + exclusion of `SRec_Cf` and shutdown for one operation (`enter`/`leave`) | Every card operation | Modelled grant, real files | **Unavailable.** R-29, R-32, R-44, Q5 |
| Read-only DCF original, stable handle across grants (`open_original`, `read_at`) | Develop input | Genuine 30D CR2 bytes unchanged, read through the policy | **Unavailable.** R-30 |
| Exclusive private stage in `A:/SL/` (`create_stage`) | Develop output | `O_EXCL` | **Unavailable.** R-46 |
| Bounded writes, honest short writes (`write`) | Develop output | Ceiling scenario | **Unavailable.** R-30 |
| Durable file and directory sync (`sync`) | Commit, settings | `fsync` + directory `fsync` | **Unavailable.** R-47 |
| Capacity snapshot (`space`) | Stage creation, settings save | Modelled | **Unavailable.** R-35 |
| Atomic no-replace publish (`publish`) | Commit | `renameat2(RENAME_NOREPLACE)`; existing name kept | **Unavailable.** R-30, R-47 |
| Explicit stage discard (`discard_stage`) | Failure cleanup | Scenarios `over_ceiling`, `interrupted`, `aborted`, `no_replace` | **Unavailable.** R-30 |
| Settings A/B slots (`open_settings`) | Recipe persistence | Policy test (S03) | **Unavailable.** Not wired to the runtime (R-80) |
| Film profile files | Develop recipe | Base platform only | **Gap.** The policy has no private read path. Profiles must be embedded or given a read-only policy path (R-80). |

## 7. Photography freeze and the corrected RAW pipeline

**Finding (from `3f7c210`, `[SRC]` `[HOST]` `[EMU]`).** The frozen decoder (`runtime/sl_cr2src.c`,
`engine/src/cr2_meta.c`) reads EOS 30D two-slice CR2 as a plain raster. On IMG_8676,
8,452,029 of 8,486,560 samples differ from dcraw and LibRaw. The proposal agrees with both at
every sample on all four genuine 30D fixtures. Its developed RGB matches the validated desktop
correction byte for byte.

**Trial merge on this branch** (throwaway worktree on `a9fb2d6`, nothing committed):

| Check | Result |
|---|---|
| `git merge --no-commit 3f7c210` | Conflicts only in `HANDOFF.md` (documentation). No code conflict with the GUI, policy or bridge. |
| `make -C runtime test` with `SL_TEST_CR2` + `SL_TEST_CR2_RGB` (IMG_8676 desktop oracle) | Pass |
| `make -C runtime controls` | Pass, including the bridge's 7 controls |
| Bridge on all four genuine fixtures | Every JPEG byte-identical to the flat platform: IMG_8676 3,491,573 B, IMG_9013 1,840,809 B, IMG_9955 348,305 B, IMG_9963 2,812,941 B. Job arenas 290,264 B lent from the workspace on each. 28,311–61,392 checks per fixture, 0 failures. |
| R-78 | BIN `e345096c…cec9`, ELF `38f99b1f…bd89`, unchanged |
| `tools/arm_alpha_build.py` | Text 196,604 B ≤ 196,608 B. Fails **only** on freeze drift in `engine/src/cr2_meta.c`, `runtime/sl_cr2src.c`, `runtime/sl_cr2src.h` (expected: the trial does not re-freeze). |
| `tools/freestanding_check.py --gate-only` | OK |
| `tools/check_30d_cr2_slice.py --arm`, four fixtures | Pass, exit 0, run inside the git trial worktree. On every fixture: 0 samples differ from dcraw and from LibRaw (the frozen decoder differs at 301,637 to 8,452,029), and the developed RGB differs from the desktop correction by 0. ARM (qemu) IMG_8676: 2,360 RAW rows, 25,800 B arena. 9 malformed inputs and 3 decoder mutants rejected. (A first run from a tar export failed only because the checker needs `git show e25c033`.) |
| Fixture hashes before and after | Unchanged (IMG_8676 `69fbd7cb…c205`, IMG_9013 `a5ff1495…c57e`, IMG_9955 `faf0a01b…9609`, IMG_9963 `9bd8da31…20f9`) |

Before `a9fb2d6` the trial overflowed the ceiling by 20 B (196,628 B). Moving the commit into the
output-close block (§4) is what brought it under.

**Recommendation: re-freeze, YES. It is not performed here.** Authorize under R-38 a re-freeze
that merges `3f7c210` onto this branch and re-records exactly three hashes:
`engine/src/cr2_meta.c`, `runtime/sl_cr2src.c` and `runtime/sl_cr2src.h`. Conditions:

1. Explicit coordinator authorization. The freeze manifest, `--refreeze-photography` and
   release records are untouched on this branch.
2. On the merged commit, `tools/arm_alpha_build.py --refreeze-photography` reports drift in
   those three files only. A normal run then passes 37/37, and the alpha text stays ≤ 196,608 B
   (196,604 B in the trial).
3. `tools/check_30d_cr2_slice.py --arm` passes on all four fixtures on the merged tree.
   `make -C runtime test` with `SL_TEST_CR2` and `SL_TEST_CR2_RGB` and `make -C runtime controls`
   also pass.
4. The new record goes in `docs/PHOTOGRAPHY_STATE.md` and `VERIFICATION.md`, followed by the
   standard release gates. Both release gates stay `WITHHELD` until physical qualification.

Why re-freeze now: the frozen pipeline produces structurally wrong images from every genuine 30D
RAW. The correction is bounded: 25,800 B ARM arena, no full-frame buffer, 5,568 B less job
memory on host than the frozen path. It composes with this branch's storage path without code
conflicts. Keeping the freeze would freeze a known-wrong decoder.

## 8. Verification

Run on a clean `git archive` export of `a9fb2d6` in WSL Ubuntu 24.04: host gcc 13.3.0,
arm-none-eabi-gcc 13.2.1, Python 3.12.3. Full record and self-review in `VERIFICATION.md`.

| Check | Result |
|---|---|
| R-78 build | BIN `e345096c…cec9`, ELF `38f99b1f…bd89`, identical to `87a235c`. 0 integration symbols in `r78.syms`. |
| `make -C gui test controls` | Pass, 16/16 mutants rejected |
| `make -BC gui/offline all test controls` | Pass, 9/9 mutants rejected |
| `make -C runtime -j8 test` with `SL_TEST_CR2=IMG_8676` | test_runtime 483, test_30d 502, test_cf 567, test_integrated 1,508, test_lifecycle 204: all pass. CF policy 1,584 assertions, CF bridge 33,834 checks: 0 failures. |
| `make -C runtime controls` | All rejected: 18/18, 15/15, 34/34, 7/7, 13/13, 6/6, 12/12, CF policy 6, CF bridge 7 |
| Bridge, IMG_8676 (frozen decoder) | 3,587,630 B JPEG, byte-identical to the flat platform; 295,832 B arenas lent; 148 steps; 10,377 grants |
| `tools/arm_alpha_build.py --no-release-copy` | Two byte-identical builds, ELF `52a5aa67…0523`. Text 195,996 B ≤ 196,608 B. Freeze 37/37. 83 checks on ARM and on host, 0 failures. |
| `tools/freestanding_check.py --gate-only` | OK, 50 checks, host = ARM |
| `tools/fir_release.py --gate-only` | Exit 2, `WITHHELD`; the committed release record matches the gate (unchanged) |
| Private fixture | IMG_8676 `69fbd7cb…c205` before and after; nothing written to it |

## 9. Reproduction

From WSL in the worktree (`git.exe` for remote operations):

```sh
fx=/path/to/private/canonraw          # IMG_8676.CR2 etc.; never committed
make -C runtime -j8 test              # includes storage-policy and cf-bridge
SL_TEST_CR2=$fx/IMG_8676.CR2 make -C runtime cf-bridge
make -C runtime controls              # includes cf-bridge-controls (7) and storage-policy-controls (6)
make -C gui test controls && make -BC gui/offline all test controls
OUT=/tmp/r78 bash payload/r78/build.sh && sha256sum /tmp/r78/r78.{bin,elf}
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct) python3 tools/arm_alpha_build.py --no-release-copy
python3 tools/freestanding_check.py --gate-only
python3 tools/fir_release.py --gate-only     # exit 2: WITHHELD, as recorded
```

Trial merge for §7: `git worktree add --detach <tmp> HEAD`, then
`git merge --no-commit 3f7c210` (resolve only `HANDOFF.md`), and run the same commands plus
`tools/check_30d_cr2_slice.py --arm`. Remove the worktree afterwards. Do not commit it.
