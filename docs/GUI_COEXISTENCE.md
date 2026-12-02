# Emulated GUI coexistence: stock Canon menus and Silver Lantern

**Status:** `[SRC]` `[HOST]` (host-only arbitration model; no camera execution claim)
**Date:** 2026-12-01
**Files:** `gui/sl_gui_coexist.h`, `gui/sl_gui_coexist.c`,
`gui/test_gui_coexist.c`, `gui/controls.sh`

## 1. Scope and non-claims

This is an emulation of the *rules* by which a resident Silver Lantern menu could
share the EOS 30D display with Canon's own menu and shooting application. It runs
on a PC, drives the portable C GUI model (`gui/sl_gui_model.c`) and an explicit
stand-in for Canon-side state.

It is **not**:

- evidence that Silver Lantern can run alongside Canon's shooting application.
  Concurrent coexistence needs an MPU session resume that Canon does not define
  (R-14, R-20; `docs/VOLATILE_COEXISTENCE.md` §6), so roadmap U05 stays BLOCKED;
- a clone of Canon's menu, a framebuffer, or a display driver;
- a claim about real key codes, GUI semaphores, task stacks or pixel formats.

The stock menu and shutter are a **mock** in the AGENTS.md sense: they model the
contract an on-camera adapter would have to satisfy, not Canon's implementation.
Every test in this task is `[HOST]`.

## 2. Model

`sl_gui_platform_t` is the emulated Canon side and is the only owner of stock
state:

| Field | Meaning |
|---|---|
| `menu.open` | stock menu currently shown |
| `menu.cursor` | selected stock item (never edited by a guest transition) |
| `menu.item_count` | fixed stock menu layout (no Silver Lantern item: entry is the JUMP key) |
| `menu.input_count`, `menu.last_input` | proof of what the stock handler consumed |
| `shutter` | `IDLE`, `EXPOSING` or `WRITING` |
| `half_pressed`, `mode`, `shots` | shooting state |
| `playback`, `jumps` | Canon's playback screen is up; JUMP presses its image jump acted on |

`sl_gui_coexist_t` holds the portable Silver Lantern GUI application, transition
counters and a status string. Display ownership is not stored in the model: it lives
in one `sl_gui_display_t` (`gui/sl_gui_display.h`), which the model reads and writes.
A standalone instance uses its embedded `own_display`; `sl_gui_coexist_init_with_display`
binds an external authority instead, so the runtime coexistence policy
(`runtime/sl_coexist.h`) and the GUI model share one owner. `sl_gui_coexist_owner`
reports that object, and a repeated grant is a no-op that is not counted as a
transition.

### 2.1 Events

Logical navigation matches the GUI model (`UP`, `DOWN`, `SET`, `BACK`). `MENU`,
`SHUTTER_HALF` and `SHUTTER_FULL` are stock-only physical controls. `UP`/`DOWN`
remain logical events mapped from the Quick Control Dial, not buttons.

| Owner | Event | Result |
|---|---|---|
| Stock | `MENU` | toggles the stock menu (ignored while exposing/writing) |
| Stock | `UP`/`DOWN` | moves the stock cursor while its menu is open |
| Stock | `JUMP` | Canon's JUMP (image jump in playback); entry is the runtime policy's decision (`sl_cx_jump`), applied with `sl_gui_coexist_enter` |
| Stock | `BACK` | closes the stock menu |
| Stock | shutter half/full | update half-press state; full press closes the menu and starts an exposure when idle |
| Silver Lantern | `UP`/`DOWN`/`SET` | routed to the portable GUI model |
| Silver Lantern | `BACK` at Home, `JUMP` | orderly exit; the stock menu stays as it was |
| Silver Lantern | `MENU`, shutter half/full | stock reclaims the display, then consumes the event exactly once |
| either | unknown value | ignored; no state changes |

### 2.2 Invariants

1. Exactly one UI owns the display. After `sl_gui_coexist_init` the owner is
   always `STOCK`, never `NONE`.
2. Stock input, stock state and shooting state change only through the stock
   handler. Entering, exiting or failing Silver Lantern does not edit them.
3. Silver Lantern renders only while it owns the display. The render gate returns
   `0` and touches nothing otherwise.
4. A refused transition leaves the previous owner and both state machines intact.
5. Stock controls always win over the guest UI.

## 3. Transitions

| Call | Preconditions | Success | Refusal |
|---|---|---|---|
| `sl_gui_coexist_enter` | not in playback, shutter idle, guest not active (the stock menu may be open: it is covered, not changed) | owner `SL`; guest starts at Home; `entries++` | `BUSY`, `PLAYBACK` or `ALREADY_ACTIVE`; nothing changes |
| `sl_gui_coexist_exit` | owner `SL` | owner `STOCK`; guest navigation reset; stock menu remembered | `NOT_ACTIVE` |
| `sl_gui_coexist_fail` | owner `SL` | owner `STOCK`; `forced_exits++`; display released; next entry allowed | `NOT_ACTIVE` |
| `sl_gui_coexist_revoke` | owner `SL` | owner `STOCK`; `forced_exits++`; guest navigation reset; next entry allowed | `NOT_ACTIVE` |
| stock `MENU`/half/full while `SL` | owner `SL` | owner `STOCK`; `forced_exits++`; event consumed by stock | — |

Setting values live in the GUI application and survive sessions; only navigation
is reset on entry, so a reopened menu is deterministic (Home, first tile) without
discarding configuration.

## 4. Failure handling

- **Shutter busy.** Entry is refused with `BUSY` while `EXPOSING` or `WRITING`.
  The stock menu, cursor, input counters and shooting state are unchanged, and a
  JUMP passed to the stock side does not bypass the guard.
- **Playback.** Entry during Canon's playback is refused with `PLAYBACK`; JUMP there
  is Canon's image jump. Direct calls cannot invent a display transition.
- **Double entry.** A second entry while active returns `ALREADY_ACTIVE` and
  preserves the guest screen and stock state.
- **Guest fault.** `sl_gui_coexist_fail` returns the display to stock, releases
  the render gate immediately, preserves stock state, and permits a later entry
  (recovery) that starts at Home.
- **Canon revocation.** `sl_gui_coexist_revoke` handles a display takeover that
  has no stock control event (dialog, playback, card door): it returns the display,
  counts one forced exit if the guest held it, resets guest navigation and allows
  a later entry.
- **Stock reclaim.** `MENU` or a shutter press while Silver Lantern owns the
  display returns control to stock first. A half press leaves the stock menu
  open; a full press closes it and starts an exposure only when idle; `MENU` is
  ignored by stock while an exposure or write is in progress.
- **Unknown input** changes nothing and is not counted as stock input.

## 5. Verification

All commands run in WSL (Ubuntu, `cc` 13.3.0), from `gui/`.

| Check | Command | Result |
|---|---|---|
| Portable GUI regression | `make test` → `./test_gui` | **279 passed, 0 failed** |
| Coexistence model | `make test` → `./test_gui_coexist` | **661 passed, 0 failed** |
| Negative controls | `make controls` | **14/14 mutants rejected** |
| ARM cross-compile | `make cross` | **ARM build OK**; max stack in the ownership module 24 B (`sl_gui_coexist_revoke`, `sl_gui_coexist_event`) |
| Screenshot parity | `make screenshots && python3 check_parity.py` | **23 ok, 0 diff, 0 missing** (unchanged renderer) |

Coverage: initial ownership; the shared display authority (duplicate grants are
no-ops, `NONE` is refused, an external authority is read and written by the model,
Canon revocation counts once); stock input preservation across guest input; display
ownership (framebuffer and callback backend); entry and exit; 64 repeated
transitions; setting persistence across sessions; busy entry in both phases;
entry without the stock menu; double entry; guest fault and recovery; stock
priority for `MENU`, half and full press; unknown events; backend gating. The
three-way integration with the 30D adapter and the runtime policy is in
`docs/INTEGRATION_30D_COEXIST_GUI.md`.

### 5.1 Reproduction

```sh
cd gui
make clean && make test && make controls && make cross
make screenshots && python3 check_parity.py
```

Host toolchain: Ubuntu 24.04, `cc` 13.3.0, GNU Make 4.3, `arm-none-eabi-gcc`
for `make cross`. Source SHA-256 at this verification:
`sl_gui_display.c b3167fa1…29b6`, `sl_gui_display.h 93f0d662…caae`,
`sl_gui_coexist.c 012423c0…efcf`, `sl_gui_coexist.h 29e4bdef…1102`,
`test_gui_coexist.c 6f9ce8ca…437e`, `controls.sh 667299c7…23c6`.

### 5.1 Negative controls

`gui/controls.sh` builds each mutant in a temp directory and requires the test
binary to fail.

| Mutant | Failing checks |
|---|---:|
| busy entry allowed | 16 |
| entry without stock menu | 4 |
| guest renders for stock (RGB) | 8 |
| guest backend draws for stock | 2 |
| guest navigation not reset | 250 |
| stock input not counted | 1 |
| `MENU` does not reclaim | 7 |
| fault keeps ownership | 6 |
| exit keeps ownership | 142 |
| entry does not claim display | 242 |
| revoke keeps ownership | 4 |
| reclaim keeps ownership | 6 |
| duplicate authority grant counted | 8 |
| authority accepts `NONE` | 3 |

### 5.2 Self-review

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by evidence | **Pass, scoped.** No hardware assumption is made. The stock side is explicitly a mock. |
| 2 | Firmware identities/addresses traced | **Pass.** None used. |
| 3 | Related-model carry-over labelled | **Pass.** No Canon model is used; U05 stays BLOCKED. |
| 4 | Performance estimates measured or labelled | **Pass.** No timing claim. ARM stack use is measured with `-fstack-usage`. |
| 5 | Reversibility / brick safety | **Pass.** Host binary only; no firmware, flash, bootflag or NVRAM access. |
| 6 | Tests exercise real behaviour, mocks labelled | **Pass with scope.** Real compiled model, renderer and event routing; the Canon-side platform is a labelled mock. Mutant controls demonstrate each guard. |
| 7 | Evidence tags match evidence | **Pass.** `[SRC]` `[HOST]` only. No `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

## 6. Limitations

- No real display buffer, palette, key codes, GUI semaphores or task context.
- No timing, preemption or concurrency; transitions are synchronous.
- The stock menu layout (eight items, Silver Lantern at index 5) is a stand-in.
- The model cannot establish that Canon's firmware permits any of these
  transitions. That remains the hardware/MPU problem recorded in R-14 and R-20.
