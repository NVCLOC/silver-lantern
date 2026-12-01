# Simulated camera platform: unified runtime + stock/Silver Lantern coexistence

**Status:** `[SRC]` `[HOST]` (host-only; the Canon side is SIMULATED, no camera claim)
**Date:** 2026-12-01
**Files:** `runtime/sl_camera.h`, `runtime/sl_camera.c`, `runtime/test_camera.c`,
`runtime/camera_demo.c`, `runtime/controls_camera.sh`, plus the shared-GUI entry points
in `runtime/sl_runtime.h`.

## 1. Scope

This is one simulated camera body that runs the real portable runtime (`runtime/sl_runtime.c`)
and the real GUI coexistence model (`gui/sl_gui_coexist.c`) over the SIMULATED Platform
Contract v0.2 services (`runtime/sl_simpf.c`). It demonstrates the lifecycle end to end:
startup, the stock Canon menu, entry into Silver Lantern, custom-menu navigation, stock
shooting transitions, configuration persistence across a power cycle, and orderly shutdown.

It is **not**:

- a camera build, a firmware change, a loader, or evidence that Canon permits display or
  input handover. U05 stays BLOCKED (R-14, R-20, R-25);
- a clone of Canon's menu, LCD driver, key codes or shooting pipeline. The stock menu,
  shutter, LCD and card are labelled stand-ins;
- a claim about real timing, task priorities or memory budgets on the EOS 30D.

Every test and demo result here is `[HOST]`. The simulated Canon services are explicitly
labelled in the log (`[SIMULATED platform]`, `[SIMULATED camera]`) and in every artifact
name (`SIMULATED_*.PPM`, `SIMULATED_SHOT_*.PPM`).

## 2. Composition

| Role | Component | Real or SIMULATED |
|---|---|---|
| Platform services | `sl_simpf.c` (LCD, storage, controls, RAM budget) | SIMULATED, host stdio/malloc |
| Stock Canon state | `sl_gui_platform_t` in `sl_gui_coexist.c` | SIMULATED menu/shutter model |
| Display/input arbitration | `sl_gui_coexist.c` | real portable model |
| Silver Lantern menu | `sl_gui_model.c` + `sl_gui_render.c` | real portable GUI |
| Runtime | `sl_runtime.c` | real portable runtime |
| Camera body | `sl_camera.c` | integration glue, host only |

`sl_camera_t` owns the simulated platform, the stock state, the coexistence model and the
runtime. The runtime is started with `sl_rt_init_gui(..., &coexist.app)`, so **one GUI
application** is shared: the runtime applies the persisted configuration to it, the
coexistence model decides when it may own the LCD and receive navigation, and
`sl_rt_sync_gui` copies changed settings back into the runtime configuration. There is no
second copy of the menu and no duplicated settings state.

### 2.1 Event and display arbitration

The runtime's platform table is the camera's wrapper (`cam.pf`), not the simulator's table:

- `poll_input_event` returns `SL_INPUT_NONE`: the runtime can never consume a Canon control.
  `sl_camera_step` drains the simulated platform's queue and calls `sl_camera_input`.
- `display_present_rect` forwards only while Silver Lantern owns the LCD. A present while
  stock owns it is refused and counted (`refused_presents`), so an integration bug cannot
  paint over the stock screen.
- every other service (arenas, files, log, capabilities) delegates to the simulator.

Routing:

| Owner | Event | Result |
|---|---|---|
| stock | MENU | opens or closes the Canon menu (ignored while exposing/writing) |
| stock | UP/DOWN | moves the Canon cursor |
| stock | SET on the Silver Lantern item | enters the guest; Canon state is remembered |
| stock | shutter half/full | half-press state; full press closes the menu and starts an exposure |
| Silver Lantern | UP/DOWN/SET | navigates the shared GUI; settings sync into the configuration |
| Silver Lantern | MENU, half or full press | stock reclaims the LCD and consumes the event once |
| Silver Lantern | logical BACK at Home | orderly exit; the Canon menu stays open at its old cursor |
| either | INFO, LEFT/RIGHT, no role | ignored |

`UP`/`DOWN` remain logical events from the Quick Control Dial; there is no physical UP/DOWN.
`BACK` has no physical control yet (`docs/SL_INPUT.md`), so the demo and tests supply it
through `sl_camera_guest_back`, labelled as a logical event.

## 3. Lifecycle

1. **Startup.** `sl_camera_start` initialises the SIMULATED body and stock state, the
   coexistence model (stock owns the LCD) and the runtime. The runtime loads `SLCFG.A`/`B`
   through the contract and applies every stored setting to the shared GUI.
2. **Stock menu.** MENU opens Canon's menu, the Quick Control Dial moves the cursor, and
   SET on item 5 enters Silver Lantern.
3. **Guest navigation.** SET opens a tile and then a detail screen; the dial changes the
   option; `sl_rt_sync_gui` marks the configuration dirty and requests a redraw. Each step
   while the guest owns the LCD is `sl_rt_step`, which renders the shared GUI row by row
   through `display_present_rect`.
4. **Return and shooting.** Logical BACK returns to Home and exits; MENU or a shutter press
   would reclaim the LCD. Half press sets focus state; full press closes the Canon menu and
   starts an exposure. The simulated body advances `EXPOSING -> WRITING -> IDLE` in bounded
   steps, records one capture and writes `SIMULATED_SHOT_000N.PPM` from the simulated card,
   then returns the shutter to idle. Entry is refused with `BUSY` during exposure/write, and
   MENU is ignored there.
5. **Power off.** `sl_camera_shutdown` releases the guest if active, stops the runtime (which
   saves the changed configuration and removes partial jobs) and releases all arenas and
   files.

The stock screen is drawn as labelled blocks (no font): an ownership lamp, Canon's eight-item
menu with the selected row, the Silver Lantern entry marker, and a shutter-phase bar
(green idle, amber exposing, blue writing). The guest screen is the real GUI renderer, so a
screenshot can be compared byte-for-byte with `sl_gui_render_rgb`.

## 4. Demonstration

```
cd runtime
make camera
```

The demo writes into `build/camera_storage/`:

| Artifact | Moment |
|---|---|
| `SIMULATED_01_STARTUP.PPM` | power-on, stock shooting screen |
| `SIMULATED_02_STOCK_MENU.PPM` | Canon menu, cursor on the Silver Lantern item |
| `SIMULATED_03_SL_HOME.PPM` | guest owns the LCD, Home screen |
| `SIMULATED_04_SL_PROFILE.PPM` | Emulsion > Profile shows Portra 400 |
| `SIMULATED_05_STOCK_RETURN.PPM` | orderly exit, Canon menu preserved |
| `SIMULATED_06_AFTER_SHOT.PPM` | after the simulated exposure and card write |
| `SIMULATED_07_RESTART.PPM` | power-on with the persisted profile |
| `SIMULATED_08_SESSION2_SL.PPM` | second session, guest owns the LCD |
| `SIMULATED_SHOT_0001.PPM` | the simulated Canon capture |
| `SLCFG.A` | the persisted configuration slot |

Session 1 ends with `Portra 400` selected in the guest; session 2 loads it from storage and
shows it in the GUI before powering off from inside the guest. `CAMERA DEMO OK` is printed only
if every check passes.

## 5. Verification

All commands run under WSL (Ubuntu 24.04), from `runtime/`.

| Check | Command | Result |
|---|---|---|
| Runtime regression | `make test` -> `test_runtime` | **224 passed, 0 failed** |
| 30D adapter regression | `make test` -> `test_30d` | **188 passed, 0 failed** |
| Camera integration | `make test` -> `test_camera` | **161 passed, 0 failed** |
| Negative controls | `make controls` | **11/11 runtime + 12/12 adapter + 8/8 camera mutants rejected** |
| Demonstration | `make camera` | **CAMERA DEMO OK**, 8 screenshots + 1 capture |
| ARM portability | `make arm` | stack <= 1024 B, libc gate OK |
| ARM demo parity | `make arm-run` | host and qemu-arm JPEGs identical |
| GUI coexistence regression | `cd gui && make test` | **279 + 636 passed** |

### 5.1 Camera negative controls

`runtime/controls_camera.sh` builds each mutant in a temp directory and requires
`test_camera` to fail.

| Mutant | Failing checks |
|---|---:|
| guest settings not synced to configuration | 8 |
| guest may draw while stock owns the LCD | 4 |
| runtime polls Canon controls directly | 2 |
| stock screen not redrawn | 2 |
| shutter phases never advance | 5 |
| guest BACK ignored | 11 |
| power off leaves the runtime running | 7 |
| caller-owned GUI ignored | 13 |

The runtime's caller-owned GUI entry points are also covered in `test_camera`:
`sl_rt_init_gui` allocates no GUI (the session arena is measurably smaller), applies the
loaded configuration to the caller's app, `sl_rt_sync_gui` persists a caller-driven change,
and a NULL platform fails without starting.

### 5.2 Reproduction and hashes

```sh
cd runtime
make clean && make test && make controls && make camera && make arm && make arm-run
cd ../gui && make test
```

Recorded toolchain: `cc` 13.3.0, GNU Make 4.3, `arm-none-eabi-gcc` 13.2.1, `qemu-arm`
8.2.2. Source SHA-256 at this verification: `sl_camera.c`, `test_camera.c`,
`camera_demo.c`, `controls_camera.sh`, `sl_runtime.c` (values in `VERIFICATION.md`).

## 6. Self-review

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by evidence | **Pass, scoped.** No hardware assumption. The Canon side is explicitly a mock; the key mapping stays the simulator's labelled proposal. |
| 2 | Firmware identities/addresses traced | **Pass.** None used. |
| 3 | Related-model carry-over labelled | **Pass.** No Canon model is used. U05 stays BLOCKED. |
| 4 | Performance estimates measured or labelled | **Pass.** Step counts and arena bytes are measured; timing is simulated steps, not camera timing. |
| 5 | Reversibility / brick safety | **Pass.** Host binaries only; no firmware, flash, bootflag or NVRAM access. |
| 6 | Tests exercise real behaviour; mocks labelled | **Pass, scoped.** The runtime, GUI renderer and arbitration are the real compiled components; the Canon platform is a labelled simulation. Eight mutants show each integration guard is load-bearing. |
| 7 | Evidence tags match evidence | **Pass.** `[SRC]` `[HOST]` only. |

## 7. Limitations

- No real key codes, LCD format, palette, task priorities or preemption. Transitions are
  synchronous and the stock shutter takes simulated steps, not milliseconds.
- The Canon menu layout (eight items, Silver Lantern at index 5) is a stand-in.
- `BACK` has no physical control on the 30D yet; it is delivered as a logical event.
- The model cannot establish that Canon permits the handover; that remains the MPU problem
  recorded in R-14, R-20 and R-25.
