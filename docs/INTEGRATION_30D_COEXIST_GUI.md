# Integrated 30D adapter, coexistence policy and GUI ownership (host)

**Status:** `[SRC]` `[HOST]`. No camera execution, no firmware change, no deployment.
**Date:** 2026-12-01
**Files:** `runtime/test_integrated.c` (new), `runtime/controls_integrated.sh` (new),
`runtime/sl_coexist.[ch]`, `gui/sl_gui_display.[ch]` (new), `gui/sl_gui_coexist.[ch]`,
`gui/test_gui_coexist.c`, `gui/controls.sh`, `runtime/Makefile`, `gui/Makefile`.

## 1. What was integrated

Three pieces existed and were tested separately:

| Piece | Files | Was tested by |
|---|---|---|
| EOS 30D Platform Contract v0.2 adapter over emulated camera services | `runtime/sl_30d.c`, `runtime/sl_30d_emu.c` | `test_30d` |
| Guest policy next to Canon's shooting tasks | `runtime/sl_coexist.c` | `test_coexist` |
| Stock/Silver Lantern display and input arbitration | `gui/sl_gui_coexist.c` | `test_gui_coexist` |

Each passed on its own. Nothing ran the three together, and two of them kept independent
copies of "who owns the LCD": the policy's `state`/`shooting` and the GUI model's `owner`.
This change binds them to one authority, composes them over the real adapter and a
simulated Canon side, and tests the interactions that only appear in combination:
asynchronous display revocation, shutter priority, resource cleanup and repeated sessions.

No new hardware fact is used. The adapter's display, input, memory and disabled-storage
behaviour are unchanged (`docs/PLATFORM_ADAPTER_30D.md`); the policy's constants are
unchanged (`docs/COEXISTENCE_ARCHITECTURE.md`); the GUI rules are unchanged
(`docs/GUI_COEXISTENCE.md`).

## 2. Duplicated ownership, resolved

Before:

```
sl_cx_t.state == FOREGROUND          sl_gui_coexist_t.owner == SL
sl_cx_t.shooting                     sl_gui_platform_t.shutter
sl_cx_t.power_off
```

`state == FOREGROUND` and `owner == SL` both meant "SL owns the display"; `shooting` and
`shutter != IDLE` both meant "Canon is shooting". They could disagree after an event
arrived in one context and not the other, and a per-row display gate reading a stale copy
could write into a Canon screen.

After:

```
gui/sl_gui_display.h:
    sl_gui_display_t { owner, changes }
        - one stored owner, never NONE after init
        - sl_gui_display_grant() is the only writer
        - granting the current owner is a no-op and is not counted
```

- `sl_gui_coexist_t` holds `own_display` (standalone) and an `authority` pointer.
  `sl_gui_coexist_init_with_display` binds an external authority; every gate and transition
  reads/writes it. `sl_gui_coexist_owner` reports that one object.
- `sl_cx_t` holds `own_display` and a `display` pointer. `sl_cx_init_with_display` binds the
  GUI model's authority. The per-row gate (`cx_present`) and the key dispatch read it;
  `sl_cx_notify` / `sl_cx_filter_key` write it on Canon-side events.
- `state` remains the session lifecycle (who may step the runtime), not a second owner.
  Before every step the policy reconciles: `FOREGROUND` with the authority no longer `SL`
  becomes `BACKGROUND` and the session closes. A step error is a guest fault and does the
  same.
- `sl_gui_platform_t.shutter` remains the Canon-side shutter model (stock state), not an
  ownership flag.

The integrated test proves one write per real transition: 64 enter/exit cycles produce
exactly 128 authority changes, not 256, so the policy's no-op grant is not counted as a
second transition.

### 2.1 Ordering across two Canon contexts

The policy's notification path and the GUI model's stock entry/reclaim run in Canon task
context (MainCtrl); the SL task only reads the authority and, on reconcile or fault, writes
`STOCK`. The two-context ordering is fail-safe rather than atomic: if a preemption splits a
state+owner update, the authority can be stale for one pass, but the display gate also
requires `state == FOREGROUND && !shooting && !power_off`, and the next policy pass
reconciles to `STOCK`. The failure direction is always Canon ownership, never an SL write
after revocation. This is recorded as R-33.

## 3. How the three are composed

`runtime/test_integrated.c` builds:

```
sl_30d_emu services  ->  sl_30d adapter  ->  composite platform  ->  sl_cx policy  ->  runtime
                                                   ^
                                        in-memory file service (SIMULATED)
                                                   ^
stock/shutter model  ->  sl_gui_coexist  ->  sl_gui_display_t  <--- policy shares it
```

- Display, input, arenas and logging come from the real adapter over the emulated services.
  The adapter is not modified and still reports no storage.
- The adapter's storage is disabled by design (R-23). The composite adds the file capability
  bits and a small in-memory service *below* the policy, exactly to prove the policy strips
  them again: in concurrent mode no Canon file/card interlock exists (R-29), so the runtime may
  not open a file even when a layer below could serve one. The tests therefore assert
  `opens == 0`, `writes == 0` and no `SLCFG.*`, while the adapter's own capability report stays
  honest. Persistence over a real mounted filesystem is covered by `test_cf` in a sequential
  context (`docs/PLATFORM_ADAPTER_CF.md`).
- `sl_gui_platform_t` is the emulated Canon stock menu and shutter. `sl_gui_coexist_t` is
  bound to the same `sl_gui_display_t` as the policy.
- The runtime renders its own GUI through the policy's gated platform, one row at a time,
  into the adapter's packed 4bpp emulated LCD. The GUI coexistence model's own
  `sl_gui_app_t` is not a second SL screen here: in integrated mode the model contributes
  stock state, entry/exit/revocation and the ownership gate; the runtime's GUI is the one
  rendered.

Event routing mirrors the real integration: MainCtrl asks `sl_cx_filter_key` first; the
stock handler consumes the event if the policy passes it. JUMP (`0xA2`) goes to `sl_cx_jump`,
which opens and closes SL itself; a JUMP it passes (Canon's playback) is the stock handler's.

## 4. Behaviour under test

### 4.1 Asynchronous display revocation (W2)

A Canon task can preempt SL between two display rows. The composite display service fires
the revocation after row *N* of a live frame:

- Canon GUI revocation: `sl_gui_coexist_revoke` (authority to stock) then
  `SL_CX_EV_CANON_GUI`.
- Shutter interrupt: `sl_cx_filter_key(SHUTTER_FULL)` (policy returns the screen) then the
  stock handler consumes the key.

At N = 20 (GUI) and N = 10 (shutter) the checks are:

- the adapter received exactly N present calls; no write follows the revocation;
- the emulated GUI lock depth is 0, begin/end calls pair, no lock error;
- the policy state becomes `BACKGROUND` and the authority is `STOCK` in both cases;
- the runtime step returns `SL_ERR_BUSY` and the policy records one fault;
- the next pass closes the session, releasing the arena;
- the GUI model's own render gate refuses (returns 0) and touches nothing.

A separate check (W3) revokes only the authority, without notifying the policy. The policy
still says `FOREGROUND`; a direct `display_present_rect` must return `SL_ERR_BUSY` and the
adapter must not be called. This isolates the owner gate from the state check. The next
policy pass reconciles without a step error.

### 4.2 Shutter priority (W4)

- A policy-only `SHOOT_BEGIN` (Canon's capture path) releases the authority to `STOCK` with no
  stock handler involved and moves the policy to `YIELD`.
- A routed full press passes to Canon (`sl_cx_filter_key` returns 0) and returns the screen to
  `STOCK`, but does **not** fabricate a capture: capture is a `SHOOT_BEGIN` notification from
  Canon's SCap path (K10), and a key alone never sets `shooting` or `YIELD`. The stock handler
  starts its own exposure and closes the menu.
- The next SL pass closes the session; adapter present calls do not change.
- Navigation is passed to Canon once the screen is back; guest entry is refused `BUSY`.
- `SHOOT_END` does **not** take the display back; Canon keeps the LCD.
- A half press also returns the screen, leaves `shooting == 0`, and leaves the stock menu open.
- A shutter interrupt mid-frame is the combined W2/W4 case above.

### 4.3 Resource and storage cleanup (W5)

`clean()` requires: no live adapter grant, `used == 0`, runtime not running, no open file,
GUI lock depth 0, no lock error, and `display_begin_calls == display_end_calls`. It holds
after:

- orderly exit and after asynchronous revocation;
- a display fault (draw context gone) with a forced redraw;
- power-off while idle: the display is released, the session's arena is released, and the
  dirty configuration is dropped without a card write (storage is withheld, R-29);
- power-off while a `SHOOT_BEGIN` is active: the pending setting is dropped, the write count is
  unchanged, and memory is still released;
- a second `POWER_OFF` or a JUMP after `STOPPED` changes nothing.
- in every path the policy's capability set carries no file flag, no file entry point reaches
  the grafted service, and `max_path_bytes == 0`.

### 4.4 Repeated sessions (W6)

64 enter/step/change/exit cycles:

- `sessions == 64`, `entries == 64`, `forced_exits == 0`, `faults == 0`;
- the session arena size and adapter `high_water` are constant after the first session;
- exactly 128 authority changes for 128 real transitions;
- the CF presence service is called once, at adapter init, for the whole run;
- no file is opened or written, and no configuration slot appears;
- a second session starts from defaults, because nothing was persisted (storage withheld).

## 5. Results

All commands run in WSL (Ubuntu 24.04), from the worktree.

| Check | Command | Result |
|---|---|---|
| Integrated suite | `runtime: make test` → `test_integrated` | **1317 passed, 0 failed** (consolidated tree) |
| Adapter regression | `test_30d` | **502 passed, 0 failed** |
| Runtime regression | `test_runtime` | **234 passed, 0 failed** |
| CF adapter | `test_cf` | **272 passed, 0 failed** |
| Lifecycle emulation | `make coexist` | **PASS, 0 failing checks** |
| Lifecycle on ARM | `make coexist-arm-run` | **PASS**, under `qemu-arm -cpu arm926` |
| Integrated negative controls | `controls_integrated.sh` | **12/12 mutants rejected** |
| Adapter negative controls | `controls_30d.sh` | **15/15 rejected** |
| CF negative controls | `controls_cf.sh` | **18/18 rejected** |
| Runtime negative controls | `controls.sh` | **11/11 rejected** |
| Policy negative controls | `coexist-controls` | **5/5 rejected** |
| GUI coexistence | `gui: make test` → `test_gui_coexist` | **661 passed, 0 failed** |
| GUI negative controls | `gui: make controls` | **14/14 rejected** |
| Screenshot parity | `make screenshots && python3 check_parity.py` | **23 ok, 0 diff, 0 missing** |
| ARM runtime gates | `runtime: make arm` | stack OK (≤ 1024 B/frame), libc gate OK |
| GUI ARM cross-compile | `gui: make cross` | **ARM build OK** |

Integrated mutants rejected (each makes `test_integrated` fail):

| Mutant | Failing checks |
|---|---:|
| display gate ignores the authority | 2 |
| key dispatch ignores the authority | 2 |
| shutter key fabricates a capture | 3 |
| shutter key keeps the display | 1 |
| shutter begin keeps the display | 1 |
| power-off keeps the display | 1 |
| no reconcile before the step | 3 |
| session survives a revoked display | 4 |
| GUI render ignores the authority | 2 |
| GUI entry does not claim the display | 77 |
| duplicate authority grant counted | 7 |
| authority accepts NONE | 4 |

## 6. Not proven

- **Not camera evidence.** The adapter runs over emulated services; the Canon side is a
  model; the storage service is a labelled test graft whose capabilities the policy strips;
  every new tag is `[SRC]`/`[HOST]` only.
- **Concurrent coexistence is still blocked** by the missing MPU session resume (R-14,
  R-20). This work does not change that.
- **The real 30D display callback lifetime** and the nibble-to-colour map remain unverified
  (R-26). The adapter's luma4 packing is its documented convention.
- **The integration test is not built for ARM.** The portable library it uses passes the
  ARM stack and libc gates, but the test itself uses stdio and host storage.
- **Back-navigation is not a 30D control here.** The test delivers `SL_INPUT_MENU`, the
  runtime's existing MENU -> BACK mapping, to leave SL screens. The adapter never emits
  MENU (R-17), so this proves routing and cleanup, not a physical 30D gesture.
- **Two-context atomicity** is fail-safe, not atomic (R-33).
- **Storage in concurrent mode** is withheld, not solved: no file/card interlock with
  `SRec_Cf` exists (R-29).

## 7. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new assumption. Display/input/memory facts stay those of `PLATFORM_ADAPTER_30D.md`; the body is emulated and labelled. |
| 2 | Firmware identities/addresses traced | **Pass.** None added; the policy constants are the existing `[RE]` facts. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used. |
| 4 | Performance estimates measured or labelled | **Pass.** No timing claim; the scheduler costs remain the existing placeholders. |
| 5 | Reversibility / brick safety | **Pass.** Host only; no camera, flash, bootflag, NVRAM or card write. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real adapter, policy, GUI model, runtime and authority; the 30D body and Canon side are labelled models, and the storage graft is labelled. Mutants demonstrate every guard. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only for the new work; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

## 8. Reproduce

```sh
cd runtime
make clean && make test          # runtime + 30D adapter + CF adapter + integrated checks
make controls                    # all mutant sets rejected
make coexist && make coexist-arm-run && make coexist-controls
make arm                         # stack and libc gates, library hash
cd ../gui
make clean && make test          # 279 + 661
make controls                    # 14/14
make cross && make screenshots && python3 check_parity.py
```

Toolchain: `cc` 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1), `arm-none-eabi-gcc` 13.2.1
20231009, GNU Make 4.3, `qemu-arm`.

Source SHA-256 at this verification:

| File | SHA-256 |
|---|---|
| `gui/sl_gui_display.c` | `b3167fa1…29b6` |
| `gui/sl_gui_display.h` | `93f0d662…caae` |
| `gui/sl_gui_coexist.c` | `012423c0…efcf` |
| `gui/sl_gui_coexist.h` | `29e4bdef…1102` |
| `gui/test_gui_coexist.c` | `6f9ce8ca…437e` |
| `gui/controls.sh` | `667299c7…23c6` |
| `runtime/sl_coexist.c` | `2220acdb…33d6` |
| `runtime/sl_coexist.h` | `ae411dfe…bfb6` |
| `runtime/test_integrated.c` | `060b68de…ad21` |
| `runtime/controls_integrated.sh` | `2c6fae06…dad5` |
| `runtime/Makefile` | `de5e123a…103e` |
| `gui/Makefile` | `c2e49770…0dc2` |

Binaries: `build/host/test_integrated` `d2a5b2b5…5c9a`, `build/host/test_30d`
`44d5c05f…8135`, `build/host/test_runtime` `3b680c16…56e9`,
`build/arm/libslruntime.a` `cc93cfe2…5b39`, `build/arm/test_coexist.elf`
`8ea98c75…14d3`, `gui/test_gui_coexist` `f5f4b1e0…c1a2`.

## 9. Open items

- Run the integration suite over a camera-side service implementation when a loader context
  with storage, RAM and a draw callback exists (M4).
- Extend the same authority to a real Canon GUI event source; today the revocation is
  injected by the emulated display service at a row boundary.
- Re-derive the policy constants on each run with `tools/coexist_check.py` as before; this
  change does not alter them.
