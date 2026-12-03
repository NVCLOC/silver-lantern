# Native startup runtime vs Canon's stock environment: offline review (30D, fw 1.0.6)

Prepared 2026-12-02 on `review/native-startup-stock-env-6a2f` (worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/native-startup-review-6a2f`), from `f7e872d`.
Offline only. There was no camera execution and no access to a CF card, flash, NVRAM, the
bootflag or the MPU. Nothing persistent was written and nothing was deployed. No release gate was
relaxed, and every gate was rerun (§9). Tags follow `PROJECT_STATE.md`.

## 1. Scope and method

**Subject.** The route-B runtime as reconciled at `f7e872d`:
- `payload/autoload/entry.S`;
- `payload/runtime/boot.c` under `SL_NATIVE_ENTRY`;
- `payload/startup/task.c`.

The image is `ce81516a…3c2e`. The historical `payload/startup` build (`d8d0f7c9…`) shares
`boot.c` and was reviewed with it.

**Question.** From the bootloader's jump to the SL task's first step:
- Where does what Canon's main firmware receives differ from a stock boot with the flag set?
- Does SL use each Canon interface the way Canon's own code does?
- Which normal-context services can the revised architecture reach at all?

**Method.**
- Every instruction SL executes before `usrInit`, and every Canon interface it calls after, was
  compared with Canon's own code for the same job:
  - stage 2's flag-set fallback (mode 1, `0x101CA8`);
  - the cold path `0xFF810000`;
  - `kernelInit`'s root-task creation;
  - `CreateTask`'s return convention and its callers;
  - the CF-lamp routines and their hold word.
- Each finding became an emulated check against Canon's real code, with a negative control. The
  check must fail on the `f7e872d` build.
- Inputs are those of `docs/DFLAGS_REVIEW_30D.md` §8. They stay outside git.

**Independence.** `AGENTS.md` forbids reviewer subagents, so this is a self-review. Here
"independent" means:
- no conclusion of the earlier documents was taken as given;
- each one was re-derived from Canon's code, or else re-run;
- the previous builds were run against every new check.

## 2. Verdict

1. **Five compatibility defects were found and fixed offline (`[SRC]` `[EMU]`).** They are
   D1–D5 in §3.
   - D1 and D2 have been in every committed `boot.c` since `c2257ed` (2026-11-30). On the
     camera, a *successful* task creation would have read as a failure. Through the fallback,
     a second copy of SL's task would then have run inside Canon's root task at priority 0.
   - The emulation hid both, because its `CreateTask` intercept returned 0.
2. **After the fixes, the runtime matches Canon's flag-set handoff at `usrInit` on every
   compared item except the two documented clone words.** This is checked by:
   - LC4 (10 items);
   - LC7 (the 5 CF-interface registers on both paths);
   - LC5 (cache rules).

   It uses `CreateTask` and the CF lamp the way Canon's own callers do, which the startup
   checks show.
3. **What stays different by design:**
   - the 8 KB reserve, which is 0.59 % of Canon's kernel pool;
   - the `SilverLantern` task at priority 30;
   - a root task that lives about 1.4–1.8 s longer, blocked in `msleep`;
   - stage 2's RAM leftovers;
   - one or two lamp blinks.
4. **Recovery limits are unchanged in structure.** The refusal signal is now a steady lamp with
   a blank LCD, which needs no timing calibration. It cannot be told apart from a Canon hang
   that happens during a card access (R-77). The RAM-exec gap and B-R2 remain (§6).
5. **The normal-context services split by how route B can reach them (§7).**
   - Reachable: readiness, storage, task creation and the lamp are calls from the SL task.
   - Behind a Canon RAM object whose installation is untraced: display.
   - Unreachable with the evidenced hook points: the input key filter after MainCtrl's MPU
     `0x72` send, the power-off notification and the capture-start notification. Each sits on
     a ROM call site or a ROM jump table, and route B may not modify the main image.

   This is the decisive open architecture item (new R-78).
6. **Gates.** The autoload gate and the FIR release stay WITHHELD. No physical step is
   authorized. Staged qualification criteria are in §8.

## 3. Defects found and fixed

| ID | Defect at `f7e872d` | Canon's evidence | Consequence on the camera | Fix | Check (fails at `f7e872d`) | Control |
|---|---|---|---|---|---|---|
| D1 | `sl_root` read `CreateTask`'s result as `rc == 0` = created | `CreateTask` `0xFFB171C0` returns the new task object (`0xFFB17380` `mov r0, r5`) on success, and odd codes on failure: 3 (`0xFFB171F8`) or 5 (`0xFFB1725C`, `0xFFB17320`). 7 Canon callers test bit 0 | Every successful creation read as a failure (2 blinks), and D2 followed | `CANON_TASK_CREATED(rc)`: non-zero and bit 0 clear (`rom30d.h`) | `createtask-result` (words, and ≥ 5 bit-0 callers: 7 found), `root-created` (handle `0x3F2A8`: 1 blink) | `createtask-returns-0`: the old intercept's 0 must not read as created |
| D2 | On "failure", `sl_root` ran `sl_task(0)` inside the root task | `kernelInit` creates `tRootTask` at priority 0 (`0xFFB3B22C`: `r2 = 0`, options 6) | Together with D1, two `sl_task` instances ran over one static state, one at priority 0, above every shooting (19/21), GUI (24) and Startup (25) task | No fallback. The root task signals and returns, and ends as on a stock boot | `root-created`, `root-not-created`: `sl_task` not entered in the root task, root returned | (same) |
| D3 | The native refusal blinked from a busy-wait loop | The reconciled entry keeps the loader's write-back caches (R-63), so the loop runs from cache, not uncached as in the historical builds | The blink rate was never calibrated in either context. Cached it is unmeasured and may be a flicker that reads as "lit" or as activity. *Estimate, not measured* | `SL_NATIVE_ENTRY` refusal: lamp held on, `b .`, IRQ/FIQ masked. Historical builds unchanged | LC8: corrupt the `usrInit` literal (`0xFF810C60` → `0xFF810A14`); expect exactly one lamp write `[0xC02200A0] = 0x2`, then `b .` at `0x17E1C8`, IRQ/FIQ masked | `refusal-lamp-dark` (`orr #2` → `bic #2`) |
| D4 | After Canon started, `sl_root` blinked by writing `0xC02200A0` bit 1 directly | Canon's routines `0xFFACD70C` (on) and `0xFFACD6D0` (off) keep a hold word `[0xD254]`. "Off" without a hold leaves the lamp lit while a holder has set it (test at `0xFFACD6F4`). Canon's users reach them through wrappers: `0xFFACD7E8`/`0xFFACD7F8` pass 0; `0xFFAD121C`/`0xFFAD1228` pass the caller's `r0` | SL could darken the lamp during a Canon card access, and its RMW bypassed whatever exclusion Canon's routines provide | Once Canon runs, the lamp goes only through Canon's routines with hold 0, as a non-holder. The integrity gate also checks both routines' first words and hold literals | `root-honours-hold`: with `[0xD254] = 1` and the lamp lit at creation, the lamp is still lit at the end | `rom-lamp-ignores-hold` (the hold test patched to `cmp r0, r0`) |
| D5 | Canon's main firmware started with the CF interface powered | Mode 1 ends at `0x101CA8`: `[0xC0220084] = 0`, `[0xC0220088] = 0x40`, before stage 1 jumps to `0xFF810000`. Mode 6 enters the image after `CF_POWER` `0x101BE0` (`0x46`/`0x48`), with no `0x101CA8` | Canon's CF driver initialised from a state no stock boot hands it | `entry.S` replays `0x101CA8`'s two writes before the cold path's two | LC4 "IO before `usrInit`" (4 writes, in order). LC7: at `usrInit`, both paths hold `[0x84] = 0`, `[0x88] = 0x40`, `[0xA0] = 0x44`, `[0xA4] = 0x44`, `[0xC0400008] = 0x430005` | `no-cf-power-down` (both stores NOP'd); `mode1-io` now also trips LC7 |

**How the `f7e872d` builds fare against the new checks.**

| Build | Result |
|---|---|
| startup `d8d0f7c9…` | FAIL: `root-created`, `root-not-created`, `root-honours-hold` |
| autoload `ce81516a…` | FAIL: LC4 (IO DIVERGES, 2 writes against 4), LC7 (`0x46`/`0x48` against `0`/`0x40`), LC8 (blink loop at `0x17E10C`, not `b .`) |
| autoload `ce81516a…`, other checks | pass LC1–LC3, LC5 and LC6, unchanged |

**A historical note, not a claim.**
- The `rc == 0` test is in every committed `boot.c` since `c2257ed`.
- Runtime test A (2026-11-30, `VERIFICATION.md`) recorded "the 2-blink failure signal".
- If test A's card ran that source, its two blinks fit a *successful* creation followed by
  `sl_task` inside the root task.
- The record does not say which source the card held. D1/D2 is therefore a possible
  uncontrolled difference in the R-14 runs, beside `c1 = 0x78`. It is not a shown cause.

**Where the old checks were blind.**
- `startup_lifecycle_emu.py` intercepted `CreateTask` and returned 0, so it modelled a
  convention Canon does not use.
- No check compared the CF interface on the two flag-set paths, because LC4's reference started
  at `0xFF810000`.
- No check ran the native refusal.
- The new checks emulate Canon's real return words, the real lamp routines with a held lamp,
  mode 1's exit, and the refusal.

## 4. Examined and found compatible

| Item | Finding | Evidence |
|---|---|---|
| CPU state at `usrInit` | c1 `0xC005107D`, c9 DTCM `0x40000006` / ITCM `0x6`, SVC with IRQ/FIQ off, `sp` `0x18F8` against the ROM's `0x1900` (`sl_boot_c`'s 8 B frame) | LC4 MATCH |
| Start type | `0xC0000000`. Its only reader is `0xFF8105A8` (bit 1). With `[0x1000] = 0`, as mode 6 leaves it, the ROM value and SL's value both take DEFAULT | LC4 MATCH |
| `.data` | Canon's DMA routine, `(0xFFB58FD0, 0x1900, 0x357C)`. The target holds no D-cache line when the copy starts | LC4, LC5 |
| `usrInit` clone | 16 branches retargeted to the same ROM targets. Changed words: `0xFF810C0C` (`mov r3, r0` → `sub r3, r0, #0x2000`) and `0xFF810C60` (root = `sl_root`) | LC4 BY DESIGN |
| Code written then run | Image and clone cleaned by line, write buffer drained, I-cache invalidated: 134 lines, 2 invalidates, 14 linked lines executed | LC5 (`[EMU]` rule model, `[DOC]` semantics) |
| Kernel pool | `[0x2CE70, 0x17E000)` instead of `[0x2CE70, 0x180000)`: 8,192 B of 1,388,944 B (0.59 %). Canon's pool occupancy at the shooting screen is unmeasured (R-28) | `kernel-reserve` |
| Canon's task set | `Startup` (25, 8 KB) is created first. `ShootMain` (21) and `MainCtrl` (21, 16 KB) are created by `Startup`'s body, with the same trace against post-payload RAM | `canon-startup-task`, `stock-shooting-tasks`, `stock-after-payload` |
| SL task | `SilverLantern`, priority 30, 4 KB stack, accepted by Canon's real `CreateTask`, which rejects priority 0/33 and entry 0. It runs after every shooting, GUI and Startup task | `sl-task`, `createtask-accepts-sl`, `createtask-rejects-bad`, `sl-below-shooting` |
| First step | `WAIT_CANON`: 0 platform calls, then a 100 ms sleep. A liveness probe shows the counter is live | `sl-wait-canon`, `sl-no-platform-call`, `pf-counter-live`, `sl-idle-delay` |
| Root task | Runs Canon's `usrRoot` unchanged, then sleeps 1 s and blinks once (task created) or twice (not created), at 400 ms per blink. It runs SL code only for the lamp calls, then returns. On a stock boot the root task returns as soon as `usrRoot` does | `root-created`, `root-not-created` |
| Persistent writes | None to ROM or flash. Modes 1 and 6 write no flash | `payload-no-rom-write`, BL7, DF5 |
| Load base | Six bases tolerated, 18 checks each | `autoload_check` |

## 5. Canon's view at `usrInit`: stock against route B

| Item | Stock, flag clear | Stock, flag set, no marked card | Route B with SL (now) | Evidence |
|---|---|---|---|---|
| Stage 2 | not run | mode 1 (card check) | modes 1 and 6 | BL3, LC6 |
| c1 / c9 | `0xC005107D` / stage 1's | same | same | LC1, LC4 |
| CF interface `[0xC0220084]`/`[88]`/`[A0]`/`[A4]` | stage 1's (not emulated here) | `0`/`0x40`/`0x44`/`0x44` | `0`/`0x40`/`0x44`/`0x44` (D5) | LC7 |
| Cold-path MMIO | `[0xC0400008]`, `[0xC0000010]` | same | same, same order | LC2, LC4 |
| Start type | `0xC0000000` | same | same | LC4 |
| Low RAM `0x1000`–`0xFFFFF` | as stage 1 leaves it | as mode 1 leaves it | zeroed by mode 6 | BL11 |
| RAM `0x100000`–`0x141BB0` | — | stage 2 | stage 2 | BL5 |
| RAM `0x800000`+ | — | — | the loaded image (4,008 B) | LC1 |
| `[0x17E000, 0x180000)` | VxWorks pool | VxWorks pool | SL image, outside the pool | `kernel-reserve` |
| `usrInit` | ROM | ROM | RAM clone, 2 words changed | LC4 |
| Tasks after `usrRoot` | Canon's | Canon's | Canon's + `SilverLantern` (30) | startup checks |

The flag-clear column comes from the bootloader trace. Only the flag-set columns are emulated end
to end. All three are `[EMU]` or `[RE]`, not observed on the camera.

## 6. Recovery limitations (updated)

| Situation | Observable | Action | Writes | Evidence |
|---|---|---|---|---|
| No card, or a card without both markers | stock boot | none | 0 | LC6 `[EMU]` |
| Marked card, no `AUTOEXEC.BIN` | blank LCD (UART menu) | remove the card, battery pull | 0 | BL11, DF5 `[EMU]` |
| Image refuses (a checked ROM word differs) | **CF lamp lit steadily, LCD blank**, forever | remove the card, battery pull | 0 | LC8 `[EMU]` |
| Hang before `usrInit` (not a refusal) | lamp dark (mode 6 leaves bit 1 clear: `[0xA0] = 0x44`), LCD blank | remove the card, battery pull | 0 | LC7 `[EMU]` |
| Canon runs, `SilverLantern` created | one blink about 1 s after `usrRoot` returns | none | 0 | `root-created` `[EMU]` |
| Canon runs, task not created | two blinks; Canon continues stock | power off, remove the card | 0 | `root-not-created` `[EMU]` |
| Canon or SL hangs later | frozen LCD or none; lamp as last driven | battery pull, remove the card | 0 | RAM-resident |

**Limits that remain:**
- **The signals are ambiguous.**
  - A steady lamp with a blank LCD is also what a Canon hang during a card access would show,
    with the lamp held by Canon.
  - A dark lamp with a blank LCD covers every hang before `usrInit`, and every hang in Canon
    before its display starts, outside a card access.
  - The lamp therefore separates "refused" from "hung" only where Canon is not using the card
    (R-77).
- **The power switch is not served** while Canon is not running. Every refusal or early hang
  therefore needs a battery pull. Removing the card then restores a stock boot.
- **The RAM-exec tear (R-62)** keeps its only exit: an unbuilt card-boot repair image
  (`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §5.3).
- **Update-mode recovery** still depends on B-R2 (the MPU's acknowledgement).
- **The blink timing** (`msleep(200)`) is Canon's scheduler time, so it needs no calibration. It
  starts only after `usrRoot` returns, and that moment is unmeasured.

## 7. Normal-context services under the revised architecture

Route B may change nothing in the main image, and the main image runs from ROM. A Canon-side
entry point is therefore reachable only in one of three ways:

- **T, task call.** SL's task calls a Canon routine in task context. Nothing of Canon's is
  changed.
- **R, RAM object.** A callback slot, window record or kernel object that Canon reads from RAM.
  SL changes Canon's data, and SL code then runs in Canon's context.
- **X, ROM call site.** A direct `bl` or a ROM jump table. It cannot be intercepted without
  modifying the main image. The one alternative is to run a RAM clone of the containing routine,
  as `usrInit` is cloned, which multiplies the BY DESIGN divergences.

| Service | What SL needs | Canon's mechanism (evidence) | Class | Status | Risk |
|---|---|---|---|---|---|
| Task creation | one task beside Canon's | `CreateTask` `0xFFB171C0`, result per §3 D1 | T | done `[EMU]` | — |
| CF lamp | a startup signal | `0xFFACD70C`/`0xFFACD6D0` with hold 0 | T | done `[EMU]` | R-77 |
| Readiness (`CANON_READY`) | know when Canon's application is up | no source chosen. SL is created after `usrRoot` returns and waits in `WAIT_CANON` | T (poll a Canon state word, untraced) | open (B-6) | R-36 |
| Memory | session arena 9,664 B; RAW job 305,496 B; static 12,640 B | the 8 KB reserve now holds the image (5,788 B footprint, 2,404 B spare) and is taken from Canon's pool at every route-B boot. The arenas can come from Canon's heap at run time (`0xFFB17F1C`, fails closed with `NULL`), or from a larger `memPoolEnd` carve-out in the clone (~22 % of the pool for one RAW job, effect on Canon unmeasured) | T (heap) / boot carve-out | no grant measured | R-24, R-28 |
| Storage | read profiles and CR2s, write output | FIO wrappers (`HARDWARE_MAP.md` "Runtime boot"; `docs/PLATFORM_ADAPTER_CF.md`) from the SL task; the card is the boot card. D5 hands Canon's CF driver the stock interface state | T | adapter `[HOST]`; interlock with `SRec_Cf`, status derivation, root provisioning and exclusive create untraced | R-23, R-29, R-30, R-46 |
| Display | draw while SL owns the screen | context exists only inside a window's draw callback under `gui_redraw` (`*0x5C58`/`*0x5C5C`). SL needs a window whose callback is its own, and the registration and window-lifecycle API is not evidenced | R | adapter `[HOST]`; no caller | R-26, R-78 |
| Input: key filter | consume JUMP (`0xA2`) after MainCtrl's MPU `0x72` send | the key slot `0xB9A4` is RAM. Canon's callback `0xFF81DA68` runs in the MPU/SIO interrupt (R-16) and tail-calls `0xFF81B5E4`, *before* MainCtrl's `0x72` send (`0xFF822FCC`–`0xFF822FE0`). The required point `0xFF822FE8` is `bl 0xFF81B8A4`, whose class dispatch is a ROM jump table (`ldrls pc, [pc, r3, lsl #2]`, `0xFF81B8FC`) | slot R, at the wrong point; required point X | **not reachable as specified** | R-59, R-78 |
| Power switch | clean up before power-off | the `0x5C` handler `0xFF824340` runs to completion in MainCtrl and does not yield (K8/K9). SL at 30 cannot run after it | X | **not reachable** with the evidenced points | R-31, R-78 |
| Capture start | stop SL before exposure | `SCap_Power` / `CaptureEventFlag` (K10). A call inside SCap is X. A second waiter on Canon's event flag is R, and whether that disturbs Canon's flag semantics is untraced | X / R | **not reachable** with the evidenced points | R-32, R-78 |

**Consequence.** The policy's sequential parts are plausible under route B: readiness by polling,
storage while Canon is idle, and display once a window's installation is traced. Its three
Canon-side hooks are not. They are the key filter, the power-off notification and the capture
notification, and the coexistence design (`docs/COEXISTENCE_ARCHITECTURE.md`) assumes all three.

Ways forward, none taken here. Each needs its own trace and M1 review:
- (a) find RAM indirections on those paths: queue handles, event-flag objects, task-table
  pointers;
- (b) clone the containing routines into RAM, with every clone checked like LC4;
- (c) redesign the policy so it needs no hook:
  - an observe-only key wrapper that never withholds a key, which costs JUMP its playback
    action;
  - no SL state that must be cleaned up at power-off;
  - SL yields to capture by priority, together with R-29's interlock.

Follow-up for R-78: `R78_COEXISTENCE_30D.md` traces and exercises the CtrlSrv
observer, window lifecycle and capture flag getter offline. The first panel
removes the synchronous power-off and capture-start interception requirements.
Q5 retains its camera prerequisites.

## 8. Supervised hardware qualification: prerequisites and acceptance criteria

**Nothing here is authorized.** Each stage is a separate operator decision, with its own M1
review recorded in `VERIFICATION.md` before it runs. The criteria are fixed now, before any
result exists. A stage that meets a stop rule ends the session. The next attempt needs a new
review and must not modify the image's integrity gate to pass.

**Common rules for every stage:**
- full battery, or the AC adapter;
- a plain CF card;
- Canon-FIR-only recovery card at hand;
- a video of the lamp and LCD from power-on;
- the firmware version read from Canon's menu (1.0.6) before the session;
- the card's sha256 before and after (outside `DCIM` from Q3 on);
- no FIR launch and no flash write in any stage except Q2.

| Stage | Prerequisites | Observables | Pass | Stop | Measure |
|---|---|---|---|---|---|
| **Q0** M1 package (offline) | this review; images `345a66ff…5a56` (autoload) and `e2310fa8…b56a` (startup), rebuilt from the recorded toolchain; card from `tools/autoload_card.py`; operator sheet; every gate output in §9 | — | M1 GO recorded | any hash mismatch on rebuild, any gate change | — |
| **Q1** D-FLAGS-0 (zero writes) | Q0; a marked FAT16 card *without* `AUTOEXEC.BIN` (`docs/DFLAGS_REVIEW_30D.md` §4) | LCD; card hash | **flag set**: blank LCD with the card, stock boot after a battery pull and card removal, card hash unchanged. **Flag clear or card not accepted**: stock boot with the card (one-sided) | card hash changed; any Canon error screen; no stock boot without the card | power-on to stock screen without the card (5 runs) |
| **Q2** enabler (M4) | only if Q1 shows the flag clear: every item in `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §7 step 3, including the repair image built, emulated for every tear class and M1-reviewed, and explicit user authorization | page `00`–`02` text; video | *2026-12-02:* `docs/Q2_BOOTFLAG_ENABLER_30D.md` §8.4: `BOOTFLAG SET: VERIFIED`, W1 `FFFFFFFF`, card-less stock boot, Q1 re-run gives no UI response | `ALREADY SET`, `REFUSED`, `WRITE FAILED` (→ §8.5 exits), any other screen | second SET to result |
| **Q3** passthrough `[EXEC]` | flag set (Q1 or Q2); a passthrough `AUTOEXEC.BIN` that makes **mode 1's exit writes (`0x101CA8`) and then jumps to `0xFF810000`**, built and checked like LC4/LC7 (it does not exist yet) | LCD, shooting, card | shoots and saves 5 JPEG frames with the card in; menus and playback respond; the power switch powers off; stock boot with the card out; card hash outside `DCIM` unchanged | blank or frozen LCD; any Canon error; any change outside `DCIM` | power-on to first shot with the card (5 runs) against Q1's baseline |
| **Q4** runtime at `WAIT_CANON` `[EXEC]` | Q3 passed; this review's autoload image | lamp, LCD, shooting | **exactly one blink** after Canon's screen comes up; then everything Q3 requires; median power-on to first shot ≤ Q3's median + 0.5 s (a chosen threshold, not a derived one) | steady lamp (refusal: record, stop); two blinks; no blink within 10 s of Canon's screen; any freeze; any behaviour Q3 did not show | power-on to first shot (5 runs); time from Canon's screen to the blink |
| **Q5** normal-context services | Q4 passed; R-78 resolved for each hook used; R-26 (window installation), R-28 (read-only `memShow` occupancy), R-29 (interlock) as each service needs; each service a separate M1 item | per service | per service, fixed in its own review | per service | per service |

*2026-12-02 (`platform/q2-bootflag-fir-c4e1`):* Q2 is built and verified offline, with its
operator sheet, failure exits and recovery cards (`docs/Q2_BOOTFLAG_ENABLER_30D.md`: GO,
conditional on Q1 showing a stock boot). Q3 and Q4 have their M1 reviews and sheets in
`docs/QUALIFICATION_PACKAGE_30D.md` §4–§5, with every card image pinned (GO in sequence).

*2026-12-02 (`review/q1-readiness-e5d2`):* Q1's M1 review and operator sheet are in
`docs/Q1_DFLAGS0_READINESS_30D.md` (verdict GO; the user runs it from the sheet). That review
refines three of Q1's criteria for this body:
- "Blank LCD" is decided by Canon's UI response to MENU.
- "Card hash" is judged per branch by `tools/autoload_card.py check-dflags0-card`. The boot
  region must be exact, and only host- or Canon-made root entries are allowed.
- In the no-response branch the battery is pulled within 15 s. The bootloader then waits in a
  UART menu that writes sector 0 after 3 bytes of the right input (R-79).

**What each stage would establish:**
- Q3 gives the first route-B `[EXEC]`, and with it the loader leg of the R-62 repair path. It
  also gives the stock fallback edge on the camera (P11).
- Q4 gives `[EXEC]` for the runtime's entry, the clone, task creation, and the reconciled
  entry state (R-63).
- Neither stage gives a `[FEAT]` claim, and neither changes either gate.
- The release gate (R-40) and the autoload gate stay WITHHELD until their own criteria have
  `[EXEC]` citations.

## 9. Results and reproduce

| Check | Result |
|---|---|
| Builds (twice) | identical. autoload `345a66ffe36cb06f734d3ee97c01d263471abbfd1df444d18c92f9ec5ca05a56` (4,008 B, footprint 5,788 B); startup `e2310fa8d1f5244721b3629275cb05536f41525b0c97ec6bc81772058c92b56a` (4,116 B, footprint 5,896 B); runtime `b41dc98767ae57cfe0918da05529ff1f7eede3c0861800ea6e11409a12c5c59c` (2,070 B) |
| `loader_contract_check` | LC1–LC8 PASS; 17/17 controls as declared. `f7e872d` image: LC4, LC7 and LC8 FAIL |
| `payload/startup/check.sh` | 18 positive checks, 9/9 controls rejected. `f7e872d` build: 3 FAIL |
| `payload/autoload/check.sh` | 18 checks at each of 6 bases; 8 controls rejected at each; card 32 checks, 14/14 mutations; gate WITHHELD (9 prerequisites missing, `alpha_payload_startup` and `stock_shooting_preserved` among them), 7 gate controls; `RESULT: PASS (artifact deployable: False)` |
| `bootloader_check` | 12/12 checks, 12/12 controls |
| `dflags_check` | DF1–DF6, 6/6 controls |
| `lifecycle_check` | 9/9 controls |
| `test_fir_release` | 25 ok; real record WITHHELD |

The historical `payload/runtime` build has changed (`cf3c9c4d…` → `b41dc987…`), because D1, D2 and
D4 are fixed in the shared `boot.c`. Its refusal is unchanged. Its `task.c:74` sign-compare
warning was already there at `f7e872d`.

```
OUT=<dir> bash payload/autoload/build.sh
python3 -I tools/loader_contract_check.py <30D_F87F0000_64K.bin> --main <item1_MAIN_FIRMWARE.bin> \
    --payload <dir>/sl_autoload.bin --symbols <dir>/sl_autoload.syms
ROM=<main> bash payload/startup/check.sh
ROM=<main> bash payload/autoload/check.sh
python3 -I tools/bootloader_check.py <image> --fir <30d00106.fir> --dec <30d106.dec> --main <main>
python3 -I tools/dflags_check.py <image> --fir <30d00106.fir>
python3 -I tools/lifecycle_check.py
python3 -I tools/test_fir_release.py --official-fir <30d00106.fir> --official-dec <30d106.dec> --keys <dir>
```

Environment: WSL Ubuntu 24.04, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7,
arm-none-eabi-gcc 13.2.1 (13.2.rel1-2).

## 10. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every fact comes from this body's bootloader or the 1.0.6 main image: `CreateTask`'s returns, the root priority, the lamp hold, mode 1's exit, the MainCtrl call site and jump table. Cache semantics are `[DOC]`. The cached blink rate is labelled an estimate |
| 2 | Addresses traced | **Pass.** New addresses are in `RESEARCH.md` §4t. The image's integrity gate and the emulation checks re-read them on every run |
| 3 | Related-model carry-over | **Pass.** None |
| 4 | Performance | **Pass.** No timing claim. Q4's 0.5 s threshold is a chosen acceptance bound, labelled as one |
| 5 | Reversibility and brick safety | **Pass.** Nothing ran on a camera and nothing was written. Q1, Q3 and Q4 write no flash. Q2 is M4 and unchanged |
| 6 | Real behaviour, controls | **Pass, scoped.** The built images run with Canon's real code. Every new check fails on `f7e872d` and has a control. LC5 is a rule model and CF/FAT are stubbed, so the results are `[EMU]` |
| 7 | Tags | **Pass.** `[SRC]` `[EMU]` `[RE]` `[HOST]` `[DOC]`. No new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

## 11. Limits

- Unicorn models no cache, TCM, interrupt, DMA or CF controller. LC7 compares register writes,
  not the controller's state.
- The flag-clear column of §5 is not emulated end to end.
- `CreateTask` runs as Canon's real code only in `createtask-accepts-sl`/`-rejects-bad`. The
  lifecycle run still intercepts it, but now with Canon's real return values.
- Which Canon callers hold the lamp (pass 1) is not traced. `root-honours-hold` models a holder
  with `[0xD254] = 1`.
- §7's reachability classes cover the traced instructions only. A RAM indirection elsewhere on
  those paths is not excluded. Finding one is way (a).
