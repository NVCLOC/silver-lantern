# Normal-operation input: the EOS 30D key interface

**Status:** `[RE]` `[EMU]` `[HOST]`. Firmware 1.0.6. No camera execution and no loader for
this context: nothing here is an `[EXEC]` or `[FEAT]` claim. The updater evidence for the
rear Quick Control Dial and SET (`docs/SL_INPUT.md` §6, §11) stays the only hardware input
result.
**Date:** 2026-12-01
**Files:** `tools/normal_input_check.py`, `runtime/sl_input_30d.h`, `runtime/sl_input_30d.c`,
`runtime/test_input_30d.c`, `runtime/controls_input_30d.sh`, `runtime/Makefile`.

## 1. Question and answer

The updater path (`docs/SL_INPUT.md`) sees only the handful of keys Canon's flasher relay
forwards (`0xA9`/`0xAA`, `0xA6`). Normal operation is a different interface: MainCtrl
dispatches every MPU class through Canon's full GUI key map. This document traces that map
and states which physical controls are evidenced and which remain unknown.

Short answer:

| Control | Class | Evidence |
|---|---|---|
| MENU | `0xA0` | Canon's own map requests **MENU mode** `[RE]` `[EMU]` |
| INFO | `0xA1` | Canon's own map requests **INFO mode** `[RE]` `[EMU]` |
| PLAY | `0xA4` | Canon's own map requests **PLAY mode** `[RE]` `[EMU]` |
| SET | `0xA6` | event 2; class hardware-tested in the updater `[RE]` `[EXEC]` |
| JUMP | `0xA2` | event 8 -> command `0x810` -> Canon's playback opens its jump dialog (`StartPlJumpNApp`); one event per message `[RE]` `[EMU]` |
| Rear Quick Control Dial | `0xAA` | CW `01` = next/DOWN, CCW `FF` = previous/UP; hardware `[EXEC]`, normal map `[RE]` `[EMU]` |
| Second rotary dial | `0xA9` | same next/previous events; **the Main Dial by elimination**, not directly observed in normal operation `[RE]` |
| 10-position selector | `0xA3` | parameter 0..9 -> events `0x30..0x39`; **physical control not established** (10 positions matches the mode dial) `[RE]` |
| Two momentary buttons | `0xA7`, `0xA8` | press/release events `0x20/0x21` and `0x22/0x23`; **labels not established** `[RE]` |
| Other GUI buttons | `0xA5`, `0xB0`, `0xB5`, `0xB8` | guarded single events; **labels not established** `[RE]` |
| Hardware/status classes | `0xAB`, `0xAC`, `0xAE`, `0xAF`, `0xB6`, `0xB7` | handled by MainCtrl **before** the GUI map; likely shutter/AF/lens signals, **not proven** `[RE]` |
| No GUI action | `0xAD`, `0xB1..0xB4`, `0xB9..0xBF` | default/dropped by Canon's map `[RE]` (negative) |

MENU is therefore *known* in normal operation but still *unknown in the updater*: the
flasher never sends it (R-17). The two contexts must not be conflated.

## 2. The path

Traced on the decrypted 1.0.6 `MAIN_FIRMWARE` (`0xFF810000`). Every address is re-derived
from the image by `tools/normal_input_check.py` on each run; a moved word fails the tool.

| Step | Fact | Evidence |
|---|---|---|
| 1 | MPU dispatcher `0xFFA6684C` calls the registered key callback for classes `0xA0..0xBF` | `[RE]` `[EMU]` |
| 2 | Canon registers `0xFF81DA68` in key slot `0xB9A4` (`0xFF81D9EC`, `0xFF81D9F8`) | `[RE]` |
| 3 | `0xFF81DA68` stores `{2, class, param}` in a 101-slot ring at `0xFA20` and posts the slot index to `MainMessQueue` `*0x2AF20` (depth 100) | `[RE]` `[EMU]` |
| 4 | MainCtrl (`0xFF81B470`, priority 21) receives the index, indexes the ring and dispatches message types 1..5; keys are type 2 | `[RE]` |
| 5 | Type 2 -> `0xFF823010` -> `0xFF822E84`: classes `0xA2..0xB7` index a jump table at `0xFF822EBC`; other classes and the table's default go to `0xFF81B8A4` | `[RE]` `[EMU]` |
| 6 | `0xFF81B8A4` switches on `class - 0xA0` through the table at `0xFF81B904` (`0xA0..0xB8`); `0xB9..0xBF` fall to the default | `[RE]` `[EMU]` |
| 7 | A GUI event is posted by `0xFF82A954(code)` as `{1, code, 0, 0}` to the GUI queue `*0x2A000` | `[RE]` `[EMU]` |
| 8 | GuiMainTask calls `0xFF8252C8(event, param)`, which maps the event through the table at `0xFF825368` to a GUI command and sends it with `0xFF90F0F4` | `[RE]` `[EMU]` |
| 9 | The GUI command handler `0xFF8249E8` handles mode requests through `0xFF825930(mode)` | `[RE]` `[EMU]` |

The callback runs in the MPU/SIO interrupt, exactly as in the updater (`docs/SL_INPUT.md` §7);
MainCtrl and everything from step 4 onward is task context. A resident Silver Lantern must
sit at step 4 (or later), never at the callback (R-16, R4.12 of
`docs/COEXISTENCE_ARCHITECTURE.md`).

### 2.1 Event -> command -> mode

| Class | Event | GUI command | Canon action |
|---|---|---|---|
| `0xA0` | `0x04` | `0x80F` | request MENU mode (`2`), or leave it (`0`) |
| `0xA1` | `0x06` | `0x829` | request INFO mode (`4`) |
| `0xA4` | `0x0A` | `0x10000000` | request PLAY mode (`1`) |
| `0xA6` | `0x02` | `0x812` | confirm/SET in the current screen |
| `0xA2` | `0x08` | `0x810` | in playback: open the jump dialog (`0xFF82D6A8` -> `0xFF854920`) |
| `0xA9`/`0xAA` | `0x01` x N (CW) | `0x82B` | next item |
| `0xA9`/`0xAA` | `0x00` x N (CCW) | `0x82C` | previous item |

The mode strings are Canon's own: `[GUI] request MENU mode` (`0xFF824850`),
`[GUI] request INFO mode` (`0xFF824868`), `[GUI] request PLAY mode` (`0xFF824880`). The
command handler sets `2`, `4` and `1` respectively (emulated, §4).

## 3. Class map

`kind` is the classification in `runtime/sl_input_30d.h`: `NAV` (SL may take it),
`CANON` (recognised Canon UI key, always pass), `HARDWARE` (status/MPU signal, pass),
`UNKNOWN` (not evidenced, pass).

| Class | Handler | Event(s) | Kind | Notes |
|---|---|---|---|---|
| `0xA0` | `0xFF81B9AC` | `0x04` | NAV | MENU |
| `0xA1` | `0xFF81B9B8` | `0x06` | CANON | INFO |
| `0xA2` | `0xFF822FCC` -> `0xFF81B9C4` | `0x08` | JUMP | MPU `0x72`, then event 8 (guard: word `0x1C64`) |
| `0xA3` | `0xFF81BAFC` | `0x30 + param` (0..9) | CANON | 10-position selector |
| `0xA4` | `0xFF81B9DC` | `0x0A` | CANON | PLAY |
| `0xA5` | `0xFF81B9E8` | `0x0C` (guarded) | HARDWARE | also special-cased in MainCtrl |
| `0xA6` | `0xFF81BA44` | `0x02` (or `0x3A` under a shooting-mode guard) | NAV | SET |
| `0xA7` | `0xFF81BA8C` | `0x20` / `0x21` | CANON | momentary button, press/release |
| `0xA8` | `0xFF81BAAC` | `0x22` / `0x23` | CANON | momentary button, press/release |
| `0xA9` | `0xFF81B968` | `0x01` x N / `0x00` x N | NAV | second rotary dial |
| `0xAA` | `0xFF81B968` | `0x01` x N / `0x00` x N | NAV | rear Quick Control Dial |
| `0xAB` | `0xFF822F30` | - | HARDWARE | sets bit 1, sends MPU `0x6D` |
| `0xAC` | `0xFF822FCC` | - | HARDWARE | sets a status bit, sends `0x72` |
| `0xAD` | default | - | UNKNOWN | no GUI action |
| `0xAE` | `0xFF822F54` | - | HARDWARE | sets bit 4, starts a shooting path |
| `0xAF` | `0xFF822F14` | - | HARDWARE | sets bit 2, sends MPU `0x6D` |
| `0xB0`, `0xB5` | `0xFF81BB38` | `0x3F` (guarded) | CANON | conditional button |
| `0xB1..0xB4` | default | - | UNKNOWN | no GUI action |
| `0xB6`, `0xB7` | `0xFF822FA4`, `0xFF822FB4` | - | HARDWARE | send MPU `0xB6`/`0xB7` |
| `0xB8` | `0xFF81BB2C` | `0x3E` | CANON | single button |
| `0xB9..0xBF` | default | - | UNKNOWN | no GUI action |

`0xA2`, `0xA5`, `0xAC`, `0xAB`, `0xAE`, `0xAF`, `0xB6` and `0xB7` are intercepted by
`0xFF822E84` before `0xFF81B8A4`. `0xA2` still reaches its generic-map handler: its entry
`0xFF822FCC` sends MPU `0x72` and then calls `0xFF81B8A4` (`0xFF822FE8`), which posts event 8
(E1, E5). The tool checks both the jump table and the default.

### 3.1 JUMP: Silver Lantern's open/close key

One JUMP press opens Silver Lantern and the next closes it. It replaces the MENU+SET chord,
which needed a MENU/SET held state the evidenced key path does not carry (R-56) and passed
both keys to Canon first (R-57).

**Identification (2026-12-01).** In Canon's playback command switch (`0xFF82D6A8`), command
`0x810` reaches `0xFF82D7FC`, which in single-image playback calls `0xFF854920(1)`; that
function logs `[GUI] StartPlJumpNApp` (`0xFF854908`, via the literal at `0xFF854A64`) and
starts the playback jump dialog (the strings `Jump 10 images`, `Jump 100 images`,
`Jump shot date` are in the same image). Emulating Canon's event handler for every event
`0x00..0x61` gives `0x810` only for event 8, and emulating the callback and MainCtrl for
every class gives event 8 only for `0xA2` (params 0, 1 and `0xFF` alike). JUMP is therefore
`0xA2`. Canon's handler `0xFF81B9C4` ignores the parameter and posts one event per message,
so Silver Lantern counts JUMP exactly as Canon does: one toggle per `0xA2` message, no held
state, no release tracking.

**Behaviour** (`sl_cx_jump(cx, canon_playback)`, `runtime/sl_coexist.h`):

| State when JUMP arrives | Result | Canon sees JUMP |
|---|---|---|
| SL on screen (effective `FOREGROUND`) | SL closes, the display returns to Canon | no |
| Canon's screen (shooting display, INFO, Canon's menu), Canon up, not shooting | SL opens; Canon's menu, if open, is covered and unchanged | no |
| Canon in playback | nothing | yes: its image jump |
| before `CANON_READY`, during a shot (`YIELD`), after power-off | nothing | yes |
| after a silent revocation (raw `FOREGROUND`, authority `STOCK`) | SL opens on the first press (R-58) | no |

MENU, SET, the dials, INFO, PLAY and the shutter keep their existing routing; MENU+SET
opens nothing. JUMP is not a navigation event inside SL's menu.

**What the caller supplies.** MainCtrl's dispatch passes `0xA2` to `sl_cx_jump` instead of
`sl_cx_filter_key`, and reports whether Canon is in playback; the policy has no playback
source of its own. When SL takes JUMP, Canon's GUI never receives event 8. The hook must
sit at the GUI-map call (`0xFF822FE8`) or later, so that MainCtrl's MPU `0x72` notification
for `0xA2` in `0xFF822FCC` still runs; that notification's meaning is not established
(R-59).

## 4. Validation

`tools/normal_input_check.py` re-derives the path and runs Canon's real code under Unicorn:

- **F1** the callback, ring, MainCtrl type-2 dispatch, class switch and default;
- **F2** the GUI key table, the `0xA3` 10-entry table, the named event constants and the
  dial sign decode;
- **F3** the event table and the `0x80F`/`0x829`/`0x10000000`/`0x812` command constants;
- **F4** the command handler's mode matchers and Canon's mode strings;
- **E1** 64 class/parameter cases through the real callback and type-2 dispatch;
- **E2** the guarded `0xA5`/`0xB0` branches, tested on the handler with the state the
  guard reads;
- **E3** 16 event -> command cases through `0xFF8252C8`;
- **E4** 6 command -> mode cases through `0xFF8249E8`;
- **F5** JUMP's chain: `0xFF822FCC` (MPU `0x72`, then the GUI map), the `0xA2` handler and
  its event 8, the playback switch's `0x810` case calling `0xFF854920(1)`, and the
  `StartPlJumpNApp` string;
- **E5** `0xA2` with params 0/1/`0xFF` posts exactly `[8]`; event 8 sends `0x810`; no other
  event `0x00..0x61` sends `0x810`; no other class posts event 8.

Nine one-word controls must make the corresponding check fail: MENU mapped to INFO's
handler, SET mapped to event 3, the dial sign reversed, event 4 mapped to `0x80E`, the
`0x80F` matcher changed to `0x80E`, PLAY mapped to MENU's handler, `0xA3` position 0
mapped to event `0x31`, JUMP's event 8 changed to 9, and the playback `0x810` matcher
changed to `0x820`. Result (2026-12-01):

```
F1..F5 ok; E1..E5 ok; 9/9 controls rejected
RESULT: PASS (10 facts/emulation groups, 9/9 controls rejected)
```

`runtime/test_input_30d.c` (`make normal-input`) drives the real coexist policy
(`sl_coexist.c`) and the real portable GUI model with raw classes:

- the class-map checks cover every class `0xA0..0xBF` and the dial edge parameters
  (`0x00`, `0x01`, `0x7F`, `0x80`, `0xFF`, multi-detent counts);
- in `FOREGROUND`, `0xAA` produces three DOWN events, `0xAA/0xFE` two UP events, `0xA6` one
  SET and `0xA0` one MENU, in order;
- in `BACKGROUND`, MENU, both dials, INFO, PLAY and an unknown class are passed, and
  `sl_cx_filter_key` never consumes them;
- the shutter always passes and moves the policy to `YIELD`;
- the GUI opens tile 2, moves to item 1, enters the detail page, and backs out to TILE then
  HOME using only decoded `0xAA`/`0xA6`/`0xA0` events; INFO, PLAY and the 10-position
  selector do not move it;
- JUMP (raw `0xA2`, any parameter) is the only class of kind `JUMP`; it opens SL, the
  dial/SET/MENU then navigate in order, the next JUMP closes SL and every key is Canon's
  again, and 64 presses alternate exactly; MENU+SET in either order opens nothing;
- in playback eight JUMPs all pass and SL stays closed; leaving playback, JUMP opens and INFO
  closes;
- shutter priority: a half press closes SL, JUMP reopens it; during a shot (`YIELD`) JUMP is
  Canon's; after the shot JUMP opens again and a full press closes it; after power-off JUMP
  is Canon's;
- R-58: after a bare authority grant to Canon the first JUMP opens SL, the next closes it; in
  playback a revoked SL is not reopened.

Result: `PASS: 0 failing checks`. `make controls` rejects every mutant set
(18 + 15 + 34 + 7 + 15); `make coexist` and `make coexist-arm-run` pass; `make arm`
cross-compiles the new functions with 0-byte frames (stack budget unchanged).

`runtime/controls_input_30d.sh` (`make normal-input-controls`) rejects seven JUMP mutants:
JUMP classified as a hardware class, JUMP read from another class, playback's JUMP taken by
SL, the raw state deciding the direction (R-58), a used JUMP also passed to Canon, a close
that keeps the screen, and an open that does not take it. Result: `7/7 mutants rejected`.

The test also exposed a real defect in `sl_coexist.c`: the gated `poll_input_event`
dereferenced its timestamp pointer unconditionally, unlike `sl_30d.c` and `sl_simpf.c`.
It now guards the pointer. That is the only behavioural change to existing code.

## 5. What is not proven

| Open | Consequence |
|---|---|
| No normal-operation hardware key log | The class -> physical-control names for MENU/INFO/PLAY rest on Canon's own code, not on a recorded press. They are `[RE]`, not `[EXEC]`. |
| `0xA9` is a dial; that it is the Main Dial is inferred | A resident SL that takes `0xA9` as navigation in `FOREGROUND` mirrors Canon's own next/previous map, but the physical identity is not observed. |
| `0xA3`'s ten positions are not identified | The 10 positions match the mode dial, but no string or hardware record names it. The repeat timer on events `0x32..0x39` is also consistent with a held navigation control. |
| `0xA7`/`0xA8` and the guarded buttons are unlabelled | Their event numbers are evidenced; their names are not. |
| JUMP on hardware | `0xA2` = JUMP rests on Canon's own code (event 8 -> `0x810` -> playback's jump dialog), not on a recorded press. One message per physical press is implied by Canon's own handler (it ignores the parameter and would jump twice otherwise) but not logged (R-59). |
| Canon's playback state | `sl_cx_jump` needs the caller to report playback. No adapter supplies it yet; the word Canon's command handler reads as its current GUI mode (`0x1E90`, set to 1 by the PLAY request) is a candidate source, not a verified one (R-59). |
| MPU `0x72` for `0xA2` | MainCtrl notifies the MPU before the GUI map; its purpose is unknown, so SL must not withhold it (hook at `0xFF822FE8` or later, R-59). |
| `0xAE`/`0xAF` look like shutter/status signals but are not proven | The decoder leaves them `HARDWARE` and never maps them to `SL_INPUT_SHUTTER_*`; shutter handling in the host model is fed a logical event, as before. |
| Emulation stubs Canon's kernel/GUI | Timing, semaphore and stack behaviour are not measured here (R-16, R-24). |
| No loader for the concurrent context | This map is a required input to that work, not a runtime that can run on the camera (R-14, R-20). |

## 6. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass with scope.** All addresses are from the 30D 1.0.6 image; the Quick Control Dial and SET hardware results are the updater runs in `docs/SL_INPUT.md`; every normal-operation name is labelled `[RE]`. No family assumption is used. JUMP is identified from the 30D image's own playback jump path; no held state is assumed. |
| 2 | Identities, addresses and register meanings traced | **Pass.** `tools/normal_input_check.py` re-derives each table, handler, event, command and mode string from the image on every run. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used. |
| 4 | Performance estimates measured or labelled | **Pass.** No performance claim; `sl_cx_jump` is O(1) with no platform call. |
| 5 | Reversibility / brick safety | **Pass.** Host and Unicorn only; nothing is written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real Canon code under Unicorn, real policy and GUI model; the Canon side of the host test is the labelled model. No tag above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags | **Pass.** `[RE]` `[EMU]` `[HOST]` only; no `[EXEC]`/`[FEAT]` for this context. |

## 7. Reproduce

```sh
python3 tools/normal_input_check.py <item1_MAIN_FIRMWARE.bin>
cd runtime && make normal-input normal-input-controls
cd runtime && make test controls coexist coexist-arm-run arm
```

`item1_MAIN_FIRMWARE.bin` is the git-ignored extracted 1.0.6 main firmware (SHA-256 of the
full FIR is in `docs/CF_READONLY_ACCESS.md`). Host: `cc` 13.3.0, `arm-none-eabi-gcc` 13.2.1,
`qemu-arm`, Python 3, capstone 5.0.7, unicorn 2.1.4.
