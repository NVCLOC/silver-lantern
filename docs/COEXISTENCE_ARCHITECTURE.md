# Coexistence architecture: Silver Lantern as a guest of Canon's 30D tasks

**Status:** `[SRC]` `[RE]` `[HOST]`, plus `[EMU]` for the ARM build under `qemu-arm`. No camera
execution, no firmware change, no deployment.
**Date:** 2026-12-01 (audited 2026-12-01 against the 1.0.6 image; K8–K10 added).
**Files:** `runtime/sl_coexist.h`, `runtime/sl_coexist.c`, `runtime/test_coexist.c`,
`runtime/controls_coexist.sh`, `tools/coexist_check.py`, `runtime/Makefile` (`coexist`,
`coexist-controls`, `coexist-arm-run`).

For the R-78 normal-operation alpha, the current design and results are in
[`R78_COEXISTENCE_30D.md`](R78_COEXISTENCE_30D.md). That task uses a read-only
JUMP panel and leaves capture, storage and shutdown with Canon. The design below
records the broader portable runtime and its host coexistence model.

## 1. Question, and what this document is

The task was to work out what Silver Lantern needs in order to run *while the EOS 30D keeps
behaving like an EOS 30D*: start-up order, task lifecycle, who owns the LCD and the rear
controls, and photography that is never delayed or lost. This document states those
requirements, traces each one to evidence, gives the integration architecture that satisfies
them, and records the emulated lifecycle validation of the policy.

It is **not** a claim that the 30D permits this today. Concurrent coexistence needs an MPU
session resume that Canon's code does not define (R-14, R-20,
`docs/VOLATILE_COEXISTENCE.md` §6), so roadmap item U05 stays BLOCKED and this work is
`[SRC]`/`[HOST]`/`[EMU]` only. What it does give is the requirement set and a policy that is
executable, testable and cheap to review once a loader context exists.

Two contexts are in play and they must not be confused:

| Context | Who owns the session | SL may run? |
|---|---|---|
| **Sequential** (allowed today): user picks *Firmware update*, Canon's flasher runs | Canon's flasher, supervised by the MPU | Yes, as a guest in the flasher's task contexts (`docs/VOLATILE_COEXISTENCE.md` §5) |
| **Concurrent** (blocked): SL resident while Canon's shooting application runs | Canon's application | Not until the MPU can leave the update session without a power cut (R-14, R-20) |

The policy below is written for the concurrent context — that is where the LCD, the keys and
photography are all in Canon's hands at once — and its rules also hold in the sequential one.

## 2. Evidence base

Every constant the policy uses is re-derived from Canon's 1.0.6 `MAIN_FIRMWARE` on each run by
`tools/coexist_check.py` (11 facts, 19 negative controls; `RESULT: PASS`, 2026-12-01). The
header is checked against the image, so a stale constant fails the tool.

| # | Fact | Evidence |
|---|---|---|
| K1 | `usrRoot` → `0xFF8104B0` → `0xFF8112E4` sets the heap `[0x200000, 0x800000)` and calls `CreateTask("Startup", 25, 0x2000, 0xFF810F9C)`; `Startup` returns | static decode + `[EMU]` |
| K2 | 12 task sites: `SCap_Power`/`SCap_1stCapture`/`SCap_2ndCapture` 19, `ShootMain`/`MainCtrl` 21, `SDev_Develop` 23, `tGraphics`/`GuiMainTask` 24, `Startup`/`SRec_Cf`/`WDTResetCounterTask` 25, `PowerMgr` 32 | static decode of each `CreateTask` site |
| K3 | `CreateTask` accepts priority 1..32 and a non-zero entry, else returns 3 without creating | `[EMU]` on Canon's `CreateTask` |
| K4 | `WDTResetCounterTask` writes `0xAA55` to `0xC0410004`, then `SleepTask(1000)`, forever | `[EMU]` |
| K5 | All 32 MPU key classes `0xA0..0xBF` reach one callback (`0xFF81DA68`); it stores `{2, class, param}` in a 101-slot ring and posts to `MainMessQueue` (100 messages, `*0x2AF20`); a failed post asserts | `[EMU]` |
| K6 | `MainCtrl` (21, 0x4000) receives from `*0x2AF20` and dispatches types 1..5 (keys are 2) through `0xFF823010` | `[EMU]` |
| K7 | `GuiMainTask`'s entry `0xFF8245D8` receives from `*0x2A000` | static decode |
| K8 | `MainCtrl` type 1 dispatches MPU classes `0x50..0x62` through `0xFF822920` and `0xFF823F74` to table `0xFF823E98`; class `0x5C` (the flasher's `TERMINATE`/power-switch command) maps to `0xFF824340`, a normal function that returns | static decode |
| K9 | `0xFF824340`'s direct body makes no `SleepTask`/`msgQReceive` call and returns at `0xFF8243D4`; it runs to completion inside `MainCtrl` (21) | static decode of the body |
| K10 | Capture is an event flag, not a key: `SCap_Power` waits on `CaptureEventFlag` (`0x286E0`) bits 1/`0xE`; the capture-trigger poll reads `0xC0220098`, `SleepTask(10)`, then sets that flag (`0xFF816B98`). No `0xA0..0xBF` key does this. The poll is the only capture trigger found; that it is the shutter switch is inferred from function, not from a wiring trace | static decode |
| P | `runtime/sl_coexist.h` matches K2/K4/K5, and SL's task (30) is below every shooting, GUI and watchdog task and inside `CreateTask`'s range | header vs image |

Other facts used, from the documents named:

- **Display.** `GUI_CTX` carries stride `+0x04`, width `+0x08`, height `+0x0C`, buffer `+0x10`
  and a lock `+0x14`; it is valid only inside a draw callback, under the GUI task and the
  current window. Packed 4bpp, 2 pixels per byte, odd-edge read-modify-write
  (`docs/handover/NATIVE_DISPLAY.md` §6.1, §6.2; `docs/PLATFORM_ADAPTER_30D.md` §2).
- **Input.** The rear Quick Control Dial is `0xAA` (CW `01`, CCW `FF`), SET is `0xA6`; the Main
  Dial and MENU send nothing *in the updater* (`docs/SL_INPUT.md` §6, §11; R-17). Normal
  operation has its own map: MENU `0xA0`, INFO `0xA1`, PLAY `0xA4`, SET `0xA6`, dials
  `0xA9`/`0xAA` (`docs/NORMAL_INPUT_30D.md`, `[RE]`/`[EMU]`). The coexist policy passes MENU to
  Canon whenever Canon owns the screen, so Canon's menu is unchanged.
- **Capture.** The only capture trigger found is a poll of `0xC0220098`; the capture tasks wait
  on `CaptureEventFlag` (`0x286E0`) and message queues (`0x2C100`/`0x2C104`), not on MPU key
  classes `0xA0..0xBF` (K10). The poll is functionally the shutter switch; the wiring trace is
  not in the image. The earlier "shutter key" path in the policy was unsupported.
- **Power.** The power switch (or card door) reaches `MainCtrl` as MPU class `0x5C` — the
  flasher's `TERMINATE` — and is handled by `0xFF824340` in task context (K8), not by a polled
  `PowerMgr` task. The handler's direct body does not yield (K9; its nested calls are
  unmeasured, R-31), so the policy cannot depend on `SL` at 30 running between the switch and
  the cut.
- **Storage.** The updater context has no filesystem (R-23), and concurrent Canon shares no
  file-level lock with SL. Storage is therefore withheld in the policy (R-29), not granted
  speculatively. The offline file adapter and its capture arbiter (`runtime/sl_fio.c`,
  `runtime/sl_store.c`, `docs/PLATFORM_ADAPTER_CF.md`) are the shape such a claim would need;
  they are not evidence that Canon would honour it (R8).
- **Preemption.** DIGIC II runs one core with priority preemption (VxWorks-style, lower number
  runs first — K2/K3). There is no second core to hide behind.

## 3. Requirements

Each requirement names the evidence it comes from and the failure it prevents.

### R1 — Start-up order

1. SL must touch **no platform service** before Canon's start-up has created the task set and
   the GUI and message queues (K1, K5, K7). Anything earlier races Canon's `.data` copy and
   heap setup.
2. SL's task must be created by whatever loads SL, after `Startup` has run, with a priority
   inside `CreateTask`'s 1..32 range (K3) and **below** every shooting, GUI and watchdog task
   (K2). Priority 30 satisfies both.
3. A failed `CreateTask` must be a clean no-op for Canon: SL is simply absent.

*Prevents:* SL drawing into a GUI context that does not exist yet, or running before Canon's
queues are up and eating a key Canon was about to receive.

### R2 — Task lifecycle

4. SL runs **one** task and one bounded step per wake-up, then sleeps (20 ms while it owns the
   screen, 100 ms otherwise). No blocking call, no wait on a Canon object, no busy loop.
5. SL must never run in interrupt context: the key path is an interrupt, and the policy
   entry points are `O(1)` field updates only (R-16).
6. SL must be able to be preempted at any instruction by any Canon task with a lower priority
   number (K2). Every shared field has exactly one writing context (§4.2); Canon's side bumps a
   revocation epoch that SL re-reads before every row. Word size and a single core are not
   enough on their own: SL may not read, get preempted, and write back a decision Canon has
   since changed, and the runtime may not be released by Canon while SL is suspended in it.
7. On power-off the task must exit, not linger: no further steps, no allocations, no files.
   **SL must not rely on being scheduled after the power switch** (K8/K9): the cleanup is a
   synchronous entry point called from Canon's `0x5C` handler before it returns.

*Prevents:* SL delaying the watchdog (`WDTResetCounterTask`, K4) or `PowerMgr`, SL
deadlocking a Canon task that waits on a resource SL holds, and a power cut with SL's arena
still live.

### R3 — GUI ownership

8. Exactly one owner of the LCD at a time. SL draws only while it holds the screen, and it
   holds it only while the user is in SL's menu.
9. Ownership must be re-checked **per row** (or per bounded chunk), not per frame: `GuiMainTask`
   (24) preempts SL (30) mid-frame, so a frame-level check can still overwrite a Canon dialog.
   A multi-row rect is split by the policy, and the revocation epoch is re-read before each
   row. Because SL can be preempted between that check and the base call, the layer that
   writes the pixels re-checks the same authority inside Canon's GUI lock
   (`sl_30d_bind_display`, §4.2): a revocation that lands in the window is refused there, and
   a row already inside the lock finishes before Canon's redraw, which needs the lock. On a
   base without such a lock (the host simulator) the one-row window remains (R-41).
10. Canon always wins: any Canon key, dialog, playback, card-door event or capture start
    returns the LCD to Canon before Canon draws, and SL stops drawing immediately.
11. The GUI context is used only inside the callback that provides it, its lock is released on
    every path, and every rectangle is validated against width/height/stride before writing.

*Prevents:* SL's text appearing over Canon's menu, or a partially drawn SL frame surviving into
a Canon screen (the "two owners" bug).

### R4 — Input, and capture

12. SL must sit in Canon's existing key path — `MainCtrl`'s dispatch (K6), i.e. task context —
    and ask *before* Canon handles the key. It must not add a second MPU callback, a second
    queue, or a poll of the raw ring (K5).
13. SL consumes only navigation (UP/DOWN/SET as logical events; LEFT/RIGHT/MENU only if a
    context ever proves them). Everything else passes through untouched, and Canon's counters
    must show the pass.
14. **Capture begins in Canon's capture task, not in a key** (K10). The integration calls
    `sl_cx_notify(SL_CX_EV_SHOOT_BEGIN)` when `SCap_Power` consumes `CaptureEventFlag`, and
    `SL_CX_EV_SHOOT_END` when the develop/record chain drains. A shutter key, if a context
    ever delivers one, always passes and only returns the screen to Canon; it never fabricates
    a capture, so a half press released without a shot cannot wedge SL in `YIELD`.
15. A full SL key ring must lose SL's keys, never Canon's: the ring drops and counts, and
    `MainMessQueue` is never touched by SL.
15a. **Readiness is latched, never inferred.** Only `SL_CX_EV_CANON_READY` shows that Canon's
    start-up finished. A capture that starts and ends before that signal returns the policy to
    `WAIT_CANON`, so a shot cannot promote SL into `BACKGROUND` and let a later toggle make
    platform calls before start-up is known complete. A shot that is running when readiness
    arrives stays in `YIELD` and lands in `BACKGROUND` when it ends.
15b. **An event inside `sl_rt_init` is honoured before the first step.** Canon can preempt the
    arena grant or the config read. If the notification yielded the screen, started a capture
    or stopped SL, the resumed pass returns without `sl_rt_step`, draws nothing, and releases
    the session on the following pass (SL-015). SL never steps a runtime Canon now outranks.

*Prevents:* a lost shutter press, a full `MainMessQueue` assert (K5), Canon seeing a key the
user aimed at SL (or the reverse), and SL staying blind while Canon exposes.

### R5 — Uninterrupted photography

16. While Canon is exposing, developing or writing, SL must make **no** platform call at all:
    no display write, no file open/read/write, no runtime step. The task may wake and return
    immediately.
17. Shot start-to-finish timing must equal the no-SL baseline, and the watchdog and `PowerMgr`
    gaps must not grow beyond the baseline plus one SL step.
18. SL must survive being starved for the whole burst: no timeouts, no retries, no state that
    depends on being scheduled.

*Prevents:* a delayed or lost photograph, a corrupted card write, and a watchdog reset during a
burst.

### R6 — Shutdown

19. On power-off SL stops **inside Canon's `0x5C` handler**, before the handler returns and
    before power is cut (K8/K9). It releases the session arena; with concurrent storage
    withheld (R7) it closes no file and writes no card. `sl_cx_notify(POWER_OFF)` alone is
    informational: a deferred SL task cannot run while `MainCtrl` (21) holds the CPU.
20. If Canon is recording at power-off, SL must not write to the card; the pending setting
    change is dropped rather than half-written. Storage is not granted in this mode, so this
    is structural, not a special case.
21. After `STOPPED`, further events change nothing and the task stays exited.

### R7 — Persistence

22. Settings are written only when SL closes its session with Canon idle, to the slot that does
    not hold the live configuration, with a sequence number, so an interrupted save leaves the
    previous configuration readable (`sl_runtime.c` `config_save`). This is the runtime's
    contract over a storage-capable platform; it is **not** claimed for concurrent 30D
    coexistence until a file/card interlock with `SRec_Cf` exists (R-29).
23. In a context without storage (the updater, R-23) SL must run without saving rather than
    fake a file. Concurrent mode is such a context: the policy clears every file capability
    and refuses every file entry point without calling the base platform.
23a. **Capture-side services are withheld too.** Live View, full-field preview, frame acquire,
    RAW capture and exposure info are unproven on the 30D (Phase 1/4). The guest gate clears
    `SL_CAP_FRAME_ACQUIRE`, `SL_CAP_RAW_CAPTURE` and `SL_CAP_EXPOSURE_INFO`, zeroes the live
    view/preview/fps and RAW dimensions, and leaves the platform display-only. A base adapter
    that claims them cannot cause SL to use them.

### R8 — The file adapter is not an interlock

24. The normal-operation file adapter (`runtime/sl_fio.c`) and its arbiter (`runtime/sl_store.c`)
    are what a storage-capable context would need: one Canon fd per SL handle, SL names under
    an SL-only root, 4 KB-bounded I/O, and a capture signal that stops every card call while
    Canon records, queues SL's writes whole (4 KB) and drains them in order. None of that is a
    lock Canon honours. `SRec_Cf` (25) can preempt SL at any instruction, including inside one
    `FIO_WriteFile`, and the capture signal itself is an untraced integration point (R-32).
24a. The boundary is explicit rather than assumed (SL-027). Each card call is bracketed; a capture
    signal delivered inside the bracket cannot recall the call, so the arbiter reports it
    (`sl_store_set_capture` returns 1), counts it (`exclusion_lost`) and marks that write handle
    suspect. Its close is still attempted, then reports `SL_ERR_UNTRUSTED`: the bytes may have
    interleaved with Canon's, so the runtime fails the job and removes the output. A signal
    between calls is exact: the next entry point refuses before touching the card. The
    unavoidable window is the few instructions around the bracket, and a camera claim would
    still need the interlock in 26.
24b. Ownership is retained across a refused teardown (SL-028/SL-031). A job's input and output
    handles and its output name stay owned until the platform confirms each close and (for a
    failed or untrusted job) the removal; `sl_rt_idle()` is false meanwhile and no new job
    starts. A failed close keeps the handle unless the adapter reports it already gone
    (`SL_ERR_NOT_FOUND`/`SL_ERR_INVALID_ARG`), so a service whose fd outlives an error can be
    retried instead of leaked; a permanently refused close keeps the adapter shut down. The
    configuration save uses the same rule: a retained slot handle keeps the runtime running
    until the close succeeds, while a save with no handle is abandoned at shutdown (its record
    is invalid, so the previous slot stays live).
24c. Outputs are created with create-if-absent (`SL_FILE_CREATE_EXCL`), never by checking then
    truncating (SL-029). The mode needs the service's atomic `create_excl`; without it the
    platform clears `SL_CAP_FILE_CREATE_EXCL` and the runtime refuses the job. The evidenced
    FIO shape has no such wrapper, so a camera platform must keep the bit clear until one is
    traced — the runtime then creates no output rather than risk replacing a winner's file.
24d. Storage capabilities are one property per bit (SL-030): namespace confinement
    (`SL_STORAGE_NAMESPACE_SAFE`), the modelled capture quiesce
    (`SL_STORAGE_CAPTURE_ARBITRATED`), atomic create (`SL_STORAGE_EXCLUSIVE_CREATE`) and
    durability (`SL_STORAGE_DURABLE_SYNC`, never claimed without a sync call). The old
    `SL_STORAGE_WRITE_SAFE` remains only as the conjunction of the first two, so no reader can
    mistake arbitration for durability.
25. Therefore the policy does not use the adapter: it clears every file capability and refuses
    every file entry point, so a caller that ignores the capability set still cannot reach
    Canon's card. Storage is granted only if a card-level interlock is proven and the policy's
    storage gate is changed together with a test that fails without it (R-29).
26. Re-enabling storage in the policy needs evidence this document does not have: an interlock
    Canon obeys, a capture hook that does not delay Canon, and a shutdown budget that fits the
    `0x5C` handler. Until then the runtime's persistence and develop jobs stay offline claims
    (`test_cf` over the emulated card).

## 4. Architecture

```
   Canon start-up (K1)                user gesture
           │                              │
           ▼                              ▼
  WAIT_CANON ──CANON_READY──► BACKGROUND ◄──TOGGLE──► FOREGROUND
      │                        │   ▲                   │    │
      │                        │   └──SHOOT_END────────┼────┤ (from YIELD)
      │                        │                       │    │
      │                        └─────── Canon key ─────┘    │
      │                                                    ▼
      │        SCap captures (K10) ──SHOOT_BEGIN──► YIELD ──► BACKGROUND
      │                                                    │
      └── MPU 0x5C (MainCtrl, K8) ──sl_cx_power_off──► STOPPED (before the cut)
```

| State | SL's task does | LCD | Keys |
|---|---|---|---|
| `WAIT_CANON` | returns 100 ms, touches nothing | Canon | Canon |
| `BACKGROUND` | closes the session (arena only), then idles | Canon | Canon |
| `FOREGROUND` | opens the session if needed, one runtime step | **SL** | SL takes UP/DOWN/SET; any other key returns the screen to Canon |
| `YIELD` | returns 100 ms, touches nothing | Canon | Canon (capture start is a notification, K10) |
| `STOPPED` | returns −1 | Canon | Canon |

Entry points, one per Canon context (`runtime/sl_coexist.h`):

| Entry | Called from | Cost |
|---|---|---|
| `sl_cx_notify` | Canon task context, on a Canon-side event | O(1), no platform call |
| `sl_cx_filter_key` | `MainCtrl`'s dispatch, before Canon handles the key | O(1), no platform call |
| `sl_cx_power_off` | `MainCtrl`'s MPU `0x5C` handler, before it saves/powers off (K8) | bounded platform calls, no wait |
| `sl_cx_iterate` | SL's own task at priority 30 | one bounded runtime step |

The runtime sees a *gated* platform (`sl_coexist.c`): `display_present_rect` refuses unless SL
is `FOREGROUND`, not shooting, not powering off and the shared display authority says SL owns
the LCD (per-row check, R3.9), and `poll_input_event` returns only the keys `MainCtrl` handed
over (R4.12). Everything else — arenas, log, and files only where a context grants them — passes
through to the context's platform, so the same policy runs over the 30D adapter
(`docs/PLATFORM_ADAPTER_30D.md`) or over the host simulator.

### 4.1 One display authority

`state == FOREGROUND` and the GUI coexistence model's owner both used to describe display
ownership. They now share one `sl_gui_display_t` (`gui/sl_gui_display.h`):
`sl_cx_init_with_display` binds the model's authority, the policy writes it on Canon-side
events (including a shutter key and power-off), and the per-row gate and key dispatch read it.
The policy's `state` is the session lifecycle only, written by Canon's entry points; SL reads
the effective state (`sl_cx_state`: `FOREGROUND` without the LCD is `BACKGROUND`) and closes
the session on its next step without writing `state` itself. A step error is a guest fault
that gives the display back unless a Canon event has decided ownership since the step began. A
Canon-side revocation therefore stops SL within one row even if the notification arrives while
`sl_rt_step` is drawing.

### 4.2 Preemption inside a step (SL-015..SL-018)

Canon outranks SL, so a Canon entry point runs to completion relative to SL, but SL can be
suspended at any instruction, including inside `sl_rt_step`. Four defects followed from the
earlier code assuming otherwise; `runtime/test_cx_interleave.c` reproduces each one against
the 4b97028 sources (`make interleave-repro`) and shows it gone (`make interleave`).

| Issue | Defect at 4b97028 | Correction |
|---|---|---|
| SL-015 | `sl_cx_power_off` (Canon) called `sl_rt_shutdown` while SL could be suspended in `sl_rt_step`/`sl_rt_init`: the session arena was released and `gui`/`disp_row` cleared under SL, which resumed into released memory or a NULL row; a power-off during init leaked the new arena; a power-off during SL's own close released it twice | One lifetime owner. `sl_cx_iterate` brackets every use of `cx->rt` with `rt_busy`. Power-off releases the session only when `rt_busy` is clear; otherwise it leaves the release to SL, which takes it on its way out of the same iterate and returns -1. After power-off the gated platform refuses every service except `arena_release` (version, capabilities, arena grant, display, log), so a suspended runtime unwinds on refusals and never reaches Canon again |
| SL-016 | A direct `sl_cx_power_off` without the `POWER_OFF` notification left the authority naming SL: Canon's UI stayed suppressed after power-off | `sl_cx_power_off` writes STOCK itself, before it returns |
| SL-017 | Revocation between the policy's per-row check and the base call let SL write a row over a Canon screen Canon had already redrawn | The 30D adapter re-checks the bound authority after `display_begin` and before every row, inside Canon's GUI lock (§R3.9) |
| SL-018 | SL wrote `state` and the authority from read-then-write decisions that a Canon event could make stale: closing a session overwrote a Canon toggle that reopened SL (lost toggle); a step error after a Canon re-grant did the same. The key ring's slots and tail were not volatile, so only the head's order was guaranteed by the language | One writer per field (`sl_coexist.h`). SL never writes `state` (except `STOPPED` after power-off) and writes the authority only to STOCK, only after its own fault, only if no Canon event intervened. Ring slots, head and tail are volatile; `rt_busy` hand-over is fenced with a compiler barrier |

Field inventory (writers; every field is read by both sides):

| Field | Written by | Notes |
|---|---|---|
| `state` | Canon (`notify`, `filter_key`, `power_off`); SL only `STOPPED`, only with `power_off` set | sticky `power_off` makes SL's one write idempotent |
| `shooting`, `power_off`, `revoke_epoch` | Canon | `power_off` sticky |
| `keyq_head`, `keyq[]` | Canon (`filter_key`) | slot written before the head that publishes it |
| `keyq_tail` | SL (`cx_poll`, session start flush) | slot read before the tail that frees it |
| `rt_busy` | SL | Canon reads it before touching `rt` |
| `rt` | SL while `rt_busy`; Canon only in `power_off` with `rt_busy` clear | exactly one release per session |
| `consumed`, `passed`, `dropped`, `deferred_releases` | Canon | counters |
| `refused_presents`, `storage_refused`, `sessions`, `faults`, `last` | SL | counters |
| authority (`sl_gui_display_t.owner`) | Canon (SL or STOCK), GUI model; SL only STOCK | grant is a read-compare-write; SL's STOCK write can at worst drop a newer re-grant (fail closed, R-42) |

The cross-task fields are `volatile`, which the test checks at compile time
(`__builtin_types_compatible_p`), so their accesses keep program order at every optimization
level; the plain runtime fields are ordered around the `rt_busy` hand-over by a GCC compiler
barrier (`CX_BARRIER`, the whole fence on one core). The armv5te `-O2` object was inspected:
`cx_poll` loads the slot before it stores the tail, and `sl_cx_iterate` stores `rt_busy`
before it reads `power_off`.

`test_cx_interleave` stacks the real policy, the real 30D adapter and the emulated services,
records every preemption point of a scripted session (each platform and display-service call
SL makes, plus seven policy seams compiled in with `-DSL_CX_TEST_SEAMS`) and replays the
session with one Canon event run to completion at a chosen point: power-off with and without
the notification, Canon GUI, capture start, shutter key, Canon key, toggle, toggle twice, a
GUI-model revocation and a key burst. Each replay is a forked child built with
AddressSanitizer, and released arenas are poisoned. It does not use `test_coexist.c`'s
scheduler model, which runs a whole iterate atomically.

`runtime/test_integrated.c` runs the 30D adapter, this policy and the GUI ownership model
together over simulated services and checks asynchronous revocation, shutter priority, storage
withholding, resource cleanup and 64 repeated sessions;
`docs/INTEGRATION_30D_COEXIST_GUI.md` has the results and the negative controls. Everything
there is `[SRC]`/`[HOST]`; the camera claims in §6 are unchanged.

Invariants, each with a test and a negative control:

1. No platform call before `CANON_READY`/the SL task (V1).
2. No display, file or runtime step while Canon shoots (V2).
3. No Canon draw while SL owns the LCD, and no SL draw after Canon took it back (V3).
4. Every shutter press reaches Canon; `MainMessQueue` never overflows (V4).
5. Shot completion times equal the baseline (V5).
6. Watchdog and `PowerMgr` gaps are not extended beyond one SL step (V6).
7. Shutdown runs inside Canon's `0x5C` handler, leaves no arena or open file, and makes no
   card write during recording (V7).
8. The lifecycle visits the states in order (V8).
9. Concurrent storage is withheld: no config or job file is created (V9).
10. Every file entry point refuses without reaching the base platform (V10).

## 5. Lifecycle validation (emulation)

`runtime/test_coexist.c` runs a 1 ms priority-preemptive scheduler with Canon's real priorities
and queue depth (K2, K5) next to SL's task, which runs the real policy (`sl_coexist.c`) and the
real runtime (`sl_runtime.c`) over the simulated platform (`sl_simpf.c`). MPU key interrupts
post to `MainCtrl`'s queue; `MainCtrl` asks the policy before Canon handles a key; a shutter
key starts Canon's capture → develop → record chain with modelled costs.

The same scenario runs four times: **baseline** without SL, **guest** with SL at priority 30,
a **control** with SL at priority 20 (above `MainCtrl`) that must change Canon's timing, and a
**deferred-power control** that notifies but does not call `sl_cx_power_off` synchronously and
must fail the shutdown check.

Scenario: a key before Canon is up, an SL gesture before start-up (ignored), Canon's start-up
completing (and only then is SL's task created), SL opened and five keys entered, a Canon key
taking the screen back, a burst of three full presses, SL reopened and changed, a develop-job
request, a fourth full press, then the power switch while Canon is still recording. The 0x5C
handler is modelled as a 250 ms priority-21 body that does not yield; the power is cut at its
end.

Result (host and `qemu-arm`, identical):

```
SL at priority 30: 3 sessions, 11 keys to SL, 8 to Canon, 0 refused rows, 0 storage refusals
power-off: stopped synchronously at +0 ms, cut at +250 ms
watchdog max gap 1195 ms (baseline 1195), PowerMgr max gap 1195 ms (baseline 1198)
lifecycle: WAIT_CANON@0 BACKGROUND@800 FOREGROUND@1500 BACKGROUND@2200 FOREGROUND@2600
           BACKGROUND@3000 YIELD@3040 BACKGROUND@4129 FOREGROUND@4500 BACKGROUND@5000
           YIELD@5040 STOPPED@5050
```

- V1–V8 pass. Three shots complete at the baseline times; the fourth is in Canon's chain when
  the switch is handled, and the cut stops it in both baseline and guest runs. SL makes zero
  platform calls while Canon shoots; Canon never draws over SL and SL never draws after losing
  the screen; the watchdog is untouched; `PowerMgr` is 3 ms *ahead* of baseline because SL
  sleeps.
- The shutter key at 3000 returns the screen (BACKGROUND) and Canon's SCap task starts the shot
  at 3040; only then does SL enter YIELD. No key fabricates a capture. A half press alone is a
  unit check: SL returns to BACKGROUND and `shooting` stays 0, so a release cannot wedge it.
- Power-off is synchronous: `sl_cx_power_off` stops SL inside the 0x5C handler at +0 ms, before
  the 250 ms handler completes and the power is cut. The arena is released; the task then exits.
- Storage is withheld: the job request returns `SL_ERR_UNSUPPORTED`, no `SLCFG.*` or job file is
  created, and the sim platform records zero file calls. A unit check calls the gated
  `file_open` directly and confirms the base platform is never reached.
- Display revocation is tested inside a multi-row present: Canon's GUI event after row 2 makes
  the policy refuse row 3 (`SL_ERR_BUSY`, two base calls, state BACKGROUND). This is the
  per-row/epoch guard, not a frame-level check.
- Control: SL at priority 20 changes Canon's timing, so the baseline comparison is not vacuous.
- Control: a deferred power cleanup (notify only, no synchronous entry) leaves `stopped_at`
  unset when the power is cut; the test rejects it. That is the assumption the previous
  emulation made.
- `make coexist-controls` rejects five policy mutants: display gate removed, capture gate
  removed, storage gate removed, power cleanup removed, shutter key eaten.
- In this model SL is never preempted inside a step, so the power-off releases the arena
  synchronously. When SL is suspended inside the runtime at power-off, the release is SL's,
  after the handler returns (§4.2); if the power is cut first, the arena is RAM that the cut
  discards and no file is open (storage withheld). `test_cx_interleave` covers that case.

### 5.1 Lifecycle conformance over the normal-operation adapter

`runtime/test_lifecycle.c` (`make lifecycle`) runs the same policy and runtime over the
normal-operation 30D adapter (`sl_30d.c`; emulated LCD, keys, reserve and a mounted CF volume
below it) instead of the 1 ms Canon-task model. It checks the lifecycle boundary directly:
84 checks, 0 failing; `make lifecycle-controls` rejects 6/6 mutants.

| Gate | Check |
|---|---|
| L1 | The guest capability set clears every file bit, every storage property, capture/frame acquire/exposure flags, live view, preview fps and RAW dimensions. A base platform that claims all of them is stripped; direct file calls return `SL_ERR_UNSUPPORTED` and the emulated card records no call. |
| L2 | Readiness is latched: a shot before `CANON_READY` returns `WAIT_CANON`, a toggle is refused, a step makes no platform call; readiness during a shot stays `YIELD`; duplicate `READY`/`SHOOT_END` and a hidden shutter key change nothing. |
| L3 | Hidden is inert: 50 `BACKGROUND` steps make zero base calls, hold no arena, draw nothing and cause no ownership transition (the authority's transition counter is unchanged). |
| L4 | 32 open/step/exit cycles keep one session arena (constant session size and high-water mark), release it on every exit, and count exactly two display transitions per visit. Storage stays withheld with a mounted card: a develop job is refused with zero card calls. |
| L5 | A `SHOOT_BEGIN`, `CANON_GUI` or synchronous `POWER_OFF` delivered inside the session arena grant stops the resumed pass before `sl_rt_step`; the display returns to Canon at once and the session is released on the next pass (SL-015/SL-016). |
| L6 | Foreground, recording and hidden power-off all stop SL synchronously, release the arena and return the display; power-off is idempotent, the task exits, and no later event, key, draw or file call reaches Canon. |
| L7 | No concurrent path (open, job request, shoot, exit) makes a card call. |

Controls: readiness latch removed, post-init re-check removed, capture services not withheld,
session held while hidden, power-off keeps the display, hidden shutter opens a session. Each
is rejected by `test_lifecycle`.

## 6. What is not proven

| Open | Consequence |
|---|---|
| **The MPU offers no session resume** (R-14, R-20) | Concurrent coexistence cannot start on a camera today; the sequential guest mode is the only reachable one |
| **No loader** for SL in Canon's application context | Task creation, code placement and RAM budget are unmeasured (R-24) |
| **Task CPU costs are placeholders** | The timing results are a model, not a measurement; only the priorities and the queue depth are `[RE]` |
| **SL's stack is not checked against a known Canon task stack** | The 1 KB/frame gate is a target, not a fact |
| **The GUI context's callable lifetime on hardware** | Drawing is proven for the flasher's callback, not for `GuiMainTask` (R-25) |
| **MENU has no code in this context** (R-17) | SL cannot be opened from a physical MENU press; the entry gesture is still a design question |
| **The 0x5C handler's duration and nested calls** (R-31) | K9 covers its direct body only; the synchronous cleanup must fit whatever budget the whole handler has, which is unmeasured |
| **No file-level interlock with `SRec_Cf`** (R-29) | Concurrent storage is withheld; settings and develop jobs wait for a proven lock/queue |
| **The capture notification hook is an integration point** (R-32) | K10 proves where capture starts, not that a loader can call SL from `SCap_Power` before exposure |
| **MENU has no code in the updater** (R-17) | SL cannot be opened from a physical MENU press in the updater; the entry gesture is still a design question. Normal operation names MENU `0xA0` `[RE]` (`docs/NORMAL_INPUT_30D.md`), but the concurrent context itself stays blocked. |

No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim follows from any of this.

## 7. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Priorities, queue depth, watchdog, key path, start-up order, the 0x5C power dispatch, capture event flag and shutter poll are re-derived from the 1.0.6 image by `tools/coexist_check.py` (K1–K10); display and key codes come from the 30D traces named in §2. |
| 2 | Identities and addresses traced | **Pass.** K1–K10 are call sites, queue literals, table entries and emulated code paths in Canon's image; the tool fails if a word moves. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used. "VxWorks-style" describes the scheduler semantics Canon's own `CreateTask`/`SleepTask` exports show, and the priority order is taken from the 30D image, not from a family assumption. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** §5's timings are model costs, declared as placeholders in `test_coexist.c`; the only measured numbers are the emulation's own. The 250 ms power handler is a model, not a measurement. |
| 5 | Reversibility / brick safety | **Pass.** Host and `qemu-arm` only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real policy, real runtime, real GUI model, real key decoder; the Canon side is a labelled model and the platform is the labelled simulator, so no tag above `[HOST]`/`[EMU]`. Controls: priority 20, deferred power, five policy mutants, 19 firmware-fact mutants. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[RE]` `[HOST]` `[EMU]` only. |

## 8. Reproduce

```sh
cd runtime
make coexist                  # host lifecycle emulation
make coexist-controls         # five policy mutants must fail it
make interleave               # preemption inside a step (SL-015..018), ASan
make interleave-repro         # the same test must fail against the 4b97028 sources
make interleave-controls      # eleven correction mutants must fail it
make interleave-opt           # the same at -O0/-O2/-O3/-Os
make coexist-arm-run          # the same test built armv5te, under qemu-arm
make lifecycle                # normal-operation lifecycle: ordering, ownership, shutdown
make lifecycle-controls       # six lifecycle mutants must fail it
make test && make controls    # runtime + adapter + integration regression and mutants
cd .. && python3 tools/coexist_check.py \
    artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin runtime/sl_coexist.h
```

Host: `cc` 13.3.0 (Ubuntu 24.04), `arm-none-eabi-gcc` 13.2.1, `qemu-arm`. Firmware facts need
`unicorn` 2.x and `capstone` 5.x. The firmware image is a git-ignored local artifact.
