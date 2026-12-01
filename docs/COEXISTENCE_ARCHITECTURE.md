# Coexistence architecture: Silver Lantern as a guest of Canon's 30D tasks

**Status:** `[SRC]` `[RE]` `[HOST]`, plus `[EMU]` for the ARM build under `qemu-arm`. No camera
execution, no firmware change, no deployment.
**Date:** 2026-12-01
**Files:** `runtime/sl_coexist.h`, `runtime/sl_coexist.c`, `runtime/test_coexist.c`,
`tools/coexist_check.py`, `runtime/Makefile` (`coexist`, `coexist-arm-run`).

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
`tools/coexist_check.py` (8 facts, 12 negative controls; `RESULT: PASS`, 2026-12-01). The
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
| P | `runtime/sl_coexist.h` matches K2/K4/K5, and SL's task (30) is below every shooting, GUI and watchdog task and inside `CreateTask`'s range | header vs image |

Other facts used, from the documents named:

- **Display.** `GUI_CTX` carries stride `+0x04`, width `+0x08`, height `+0x0C`, buffer `+0x10`
  and a lock `+0x14`; it is valid only inside a draw callback, under the GUI task and the
  current window. Packed 4bpp, 2 pixels per byte, odd-edge read-modify-write
  (`docs/handover/NATIVE_DISPLAY.md` §6.1, §6.2; `docs/PLATFORM_ADAPTER_30D.md` §2).
- **Input.** The rear Quick Control Dial is `0xAA` (CW `01`, CCW `FF`), SET is `0xA6`; the Main
  Dial and MENU send nothing in this context (`docs/SL_INPUT.md` §6, §11; R-17).
- **Storage.** The updater context has no filesystem (R-23), so any storage SL uses must be
  granted by the context it runs in.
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
   number (K2). Any shared state is word-sized and single-writer.
7. On power-off the task must exit, not linger: no further steps, no allocations, no files.

*Prevents:* SL delaying the watchdog (`WDTResetCounterTask`, K4) or `PowerMgr`, and SL
deadlocking a Canon task that waits on a resource SL holds.

### R3 — GUI ownership

8. Exactly one owner of the LCD at a time. SL draws only while it holds the screen, and it
   holds it only while the user is in SL's menu.
9. Ownership must be re-checked **per row** (or per bounded chunk), not per frame: `GuiMainTask`
   (24) preempts SL (30) mid-frame, so a frame-level check can still overwrite a Canon dialog.
10. Canon always wins: any Canon key, dialog, playback, card-door event or shutter press
    returns the LCD to Canon before Canon draws, and SL stops drawing immediately.
11. The GUI context is used only inside the callback that provides it, its lock is released on
    every path, and every rectangle is validated against width/height/stride before writing.

*Prevents:* SL's text appearing over Canon's menu, or a partially drawn SL frame surviving into
a Canon screen (the "two owners" bug).

### R4 — Input

12. SL must sit in Canon's existing key path — `MainCtrl`'s dispatch (K6), i.e. task context —
    and ask *before* Canon handles the key. It must not add a second MPU callback, a second
    queue, or a poll of the raw ring (K5).
13. SL consumes only navigation (UP/DOWN/SET as logical events; LEFT/RIGHT/MENU only if a
    context ever proves them). Everything else passes through untouched, and Canon's counters
    must show the pass.
14. **Shutter keys always pass**, and they make SL yield before Canon's capture starts.
15. A full SL key ring must lose SL's keys, never Canon's: the ring drops and counts, and
    `MainMessQueue` is never touched by SL.

*Prevents:* a lost shutter press, a full `MainMessQueue` assert (K5), and Canon seeing a key
the user aimed at SL (or the reverse).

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

19. On power-off SL closes its session, saves settings only if Canon is idle, releases every
    arena and file, and stops within a bounded time (300 ms in the model, measured 223 ms).
20. If Canon is recording at power-off, SL must not write to the card; the pending setting
    change is dropped rather than half-written.
21. After `STOPPED`, further events change nothing and the task stays exited.

### R7 — Persistence

22. Settings are written only when SL closes its session with Canon idle, to the slot that does
    not hold the live configuration, with a sequence number, so an interrupted save leaves the
    previous configuration readable (`sl_runtime.c` `config_save`).
23. In a context without storage (the updater, R-23) SL must run without saving rather than
    fake a file.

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
      └──────────── POWER_OFF ───────────────────────► YIELD ──► STOPPED
```

| State | SL's task does | LCD | Keys |
|---|---|---|---|
| `WAIT_CANON` | returns 100 ms, touches nothing | Canon | Canon |
| `BACKGROUND` | closes the session (saves), then idles | Canon | Canon |
| `FOREGROUND` | opens the session if needed, one runtime step | **SL** | SL takes UP/DOWN/SET; any other key returns the screen to Canon |
| `YIELD` | returns 100 ms, touches nothing | Canon | Canon (shutter always here) |
| `STOPPED` | returns −1 | Canon | Canon |

Three entry points, one per Canon context (`runtime/sl_coexist.h`):

| Entry | Called from | Cost |
|---|---|---|
| `sl_cx_notify` | Canon task context, on a Canon-side event | O(1), no platform call |
| `sl_cx_filter_key` | `MainCtrl`'s dispatch, before Canon handles the key | O(1), no platform call |
| `sl_cx_iterate` | SL's own task at priority 30 | one bounded runtime step |

The runtime sees a *gated* platform (`sl_coexist.c`): `display_present_rect` refuses unless SL
is `FOREGROUND`, not shooting and the display authority says SL owns the LCD (per-row check,
R3.9), and `poll_input_event` returns only the keys `MainCtrl` handed over (R4.12). Everything
else — arenas, files, log — passes through to the context's platform, so the same policy runs
over the 30D adapter (`docs/PLATFORM_ADAPTER_30D.md`) or over the host simulator.

### 4.1 One display authority

`state == FOREGROUND` and the GUI coexistence model's owner both used to describe display
ownership. They now share one `sl_gui_display_t` (`gui/sl_gui_display.h`):
`sl_cx_init_with_display` binds the model's authority, the policy writes it on Canon-side
events, and the per-row gate and key dispatch read it. The policy's `state` is the session
lifecycle only; before each step it reconciles to the authority (`FOREGROUND` without the
LCD becomes `BACKGROUND`) and a step error is a guest fault that releases the display. A
Canon-side revocation therefore stops SL within one row even if the notification arrives
while `sl_rt_step` is drawing.

`runtime/test_integrated.c` runs the 30D adapter, this policy and the GUI ownership model
together over simulated services and checks asynchronous revocation, shutter priority,
resource cleanup and 64 repeated sessions; `docs/INTEGRATION_30D_COEXIST_GUI.md` has the
results and the negative controls. Everything there is `[SRC]`/`[HOST]`; the camera claims
in §6 are unchanged.

Invariants, each with a test:

1. No platform call before `CANON_READY` (V1).
2. No display, file or runtime step while Canon shoots (V2).
3. No Canon draw while SL owns the LCD, and no SL draw after Canon took it back (V3).
4. Every shutter key reaches Canon; `MainMessQueue` never overflows (V4).
5. Shot completion times equal the baseline (V5).
6. Watchdog and `PowerMgr` gaps are not extended beyond one SL step (V6).
7. Shutdown leaves no arena, no open file and no card write during recording (V7).
8. The lifecycle visits the states in order and settings survive a session (V8).

## 5. Lifecycle validation (emulation)

`runtime/test_coexist.c` runs a 1 ms priority-preemptive scheduler with Canon's real priorities
and queue depth (K2, K5) next to SL's task, which runs the real policy (`sl_coexist.c`) and the
real runtime (`sl_runtime.c`) over the simulated platform (`sl_simpf.c`). MPU key interrupts
post to `MainCtrl`'s queue; `MainCtrl` asks the policy before Canon handles a key; a shutter
key starts Canon's capture → develop → record chain with modelled costs.

The same scenario runs three times: **baseline** without SL, **guest** with SL at priority 30,
and a **control** with SL at priority 20 (above `MainCtrl`) that must change Canon's timing.

Scenario: a key before Canon is up, an SL gesture before start-up (ignored), Canon's start-up
completing, SL opened and five keys entered, a Canon key taking the screen back, a burst of
three full presses, SL reopened and changed, a fourth full press, then the power switch while
Canon is still recording.

Result (host and `qemu-arm`, identical):

```
SL at priority 30: 3 sessions, 11 keys to SL, 8 to Canon, 0 refused rows, stopped 223 ms after power-off
watchdog max gap 1216 ms (baseline 1216), PowerMgr max gap 1336 ms (baseline 1347)
lifecycle: WAIT_CANON@0 BACKGROUND@800 FOREGROUND@1500 BACKGROUND@2200 FOREGROUND@2600
           YIELD@3000 BACKGROUND@4379 FOREGROUND@4500 YIELD@5000 STOPPED@5273
```

- V1–V8 pass. 4 shots complete at the baseline times; SL makes zero platform calls while
  Canon shoots; Canon never draws over SL and SL never draws after losing the screen; the
  watchdog is untouched; `PowerMgr` is 11 ms *ahead* of baseline because SL sleeps.
- The last press happens while Canon records: SL is starved by priority until the chain drains
  and then stops, 223 ms after the power switch, with no card write.
- Settings: the changed value is in `SLCFG.A`, `SLCFG.B` is untouched, i.e. the save wrote one
  slot and kept the live one.
- Control: SL at priority 20 changes Canon's timing, so the baseline comparison is not vacuous.
- A second control, in the policy unit tests, drives a full SL key ring (16 keys taken, 4
  dropped) and a power-off while shooting: the state stays `YIELD` and the task exits.

## 6. What is not proven

| Open | Consequence |
|---|---|
| **The MPU offers no session resume** (R-14, R-20) | Concurrent coexistence cannot start on a camera today; the sequential guest mode is the only reachable one |
| **No loader** for SL in Canon's application context | Task creation, code placement and RAM budget are unmeasured (R-24) |
| **Task CPU costs are placeholders** | The timing results are a model, not a measurement; only the priorities and the queue depth are `[RE]` |
| **SL's stack is not checked against a known Canon task stack** | The 1 KB/frame gate is a target, not a fact |
| **The GUI context's callable lifetime on hardware** | Drawing is proven for the flasher's callback, not for `GuiMainTask` (R-25) |
| **MENU has no code in this context** (R-17) | SL cannot be opened from a physical MENU press; the entry gesture is still a design question |

No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim follows from any of this.

## 7. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Priorities, queue depth, watchdog, key path and start-up order are re-derived from the 1.0.6 image by `tools/coexist_check.py`; display and key codes come from the 30D traces named in §2. |
| 2 | Identities and addresses traced | **Pass.** K1–K7 are call sites, queue literals and emulated code paths in Canon's image; the tool fails if a word moves. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used. "VxWorks-style" describes the scheduler semantics Canon's own `CreateTask`/`SleepTask` exports show, and the priority order is taken from the 30D image, not from a family assumption. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** §5's timings are model costs, declared as placeholders in `test_coexist.c`; the only measured numbers are the emulation's own. |
| 5 | Reversibility / brick safety | **Pass.** Host and `qemu-arm` only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real policy, real runtime, real GUI model, real key decoder; the Canon side is a labelled model and the platform is the labelled simulator, so no tag above `[HOST]`/`[EMU]`. The priority-20 run is the control that proves the comparison can fail. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[RE]` `[HOST]` `[EMU]` only. |

## 8. Reproduce

```sh
cd runtime
make coexist                  # host lifecycle emulation, 26 checks
make coexist-arm-run          # the same test built armv5te, under qemu-arm
make test && make controls    # runtime + adapter regression and mutants
cd .. && python3 tools/coexist_check.py \
    artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin runtime/sl_coexist.h
```

Host: `cc` 13.3.0 (Ubuntu 24.04), `arm-none-eabi-gcc` 13.2.1, `qemu-arm`. Firmware facts need
`unicorn` 2.x and `capstone` 5.x. The firmware image is a git-ignored local artifact.
