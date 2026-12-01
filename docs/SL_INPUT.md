# SL input: 30D button events in the flasher dialog

Goal: Silver Lantern code receives Quick Control Dial, SET and MENU events while Canon's flasher
error dialog is on screen (the SL text environment, `docs/SL_TEXT.md`). They are mapped to the menu
events of `payload/text/sl_menu.h`: dial CCW/CW to `SL_BTN_UP`/`SL_BTN_DOWN`, SET to `SL_BTN_SET`,
and MENU to `SL_BTN_BACK`. Nothing is written to flash, NVRAM or the bootflag. Firmware 1.0.6,
prepared 2026-11-30.

**Status: offline only (`[RE]` `[EMU]` `[HOST]`).** The candidate is built, verified and copied
to the CF card, but not yet run on the camera. No input claim holds on hardware yet. The verified SL text baseline
(`sl-text-verified-1`, FIR `f8f7a27b…fd31`, blob `77debf11…73c3`) is untouched and still rebuilds
byte-identical. `sl_text.c` is compiled unchanged into the new blob.

## 1. How keys reach the flasher (flasher RAM addresses, 1.0.6)

| Fact | Evidence | Tag |
|---|---|---|
| MPU dispatcher `0x8B99B8` routes each MPU message by its class byte `msg[1]`. Classes `0xA0..0xBF` call the key callback `*0x4534` as `cb(code = msg[1], param = msg[2], 0)` (`0x8B9AD4..0x8B9AE8`) | disassembly | `[RE]` |
| `0x8B9CE0` stores the key callback at `0x4534`. On the error path, right after creating the dialog (`0x801314`), Canon registers `0x805D7C` there (`0x801318`). Its literal `0x80156C` is the only word equal to `0x805D7C` in the flasher (checked by `place()` on every build) | disassembly + scan | `[RE]`/`[HOST]` |
| `0x805D7C` allocates `{7, code, param}` and posts it to the message queue `*0x1BDC`. It uses malloc and PostMessageQueue, which reject interrupt context, so the callback runs in a task | disassembly | `[RE]` (inferred) |
| The message task `0x806210`, case 7 (`0x806420`), switches on `code - 0xA0` (`0..0xC`). It relays only three codes to CtrlSrv (`0x870084`): **`0xA9`/`0xAA`**: if `param > 0x7F`, it posts `0x80B` 256−param times, otherwise `0x80D` param times; **`0xA6`**: it posts `0x812` once, whatever the param. Every other code is dropped | disassembly; reproduced by the emulated oracle (§3) | `[RE]`+`[EMU]` |
| `0x80B`/`0x80D` are "previous"/"next": the confirm dialog's handler `0x804898` moves its selection from item 2 to 1 on `0x80B` and from 1 to 2 on `0x80D` | disassembly | `[RE]` |
| `0x812` is a confirm event: the popup widgets (`0x87FD18`, `0x884D48`) handle it together with `0x818`/`0x81D` as close/accept | disassembly | `[RE]` (inferred) |
| The error dialog has no CtrlSrv handler. Window-create `0x88B6B8` takes only a draw callback, and the handler chain `*0x2950` is pushed only by `0x86F854`, which has one caller (`0x870FBC`, in the dialog framework the confirm dialog uses via `0x870E6C`). So Canon's relayed events reach nothing on this path | xref scan | `[RE]` |
| Redraw: `0x88BAB0(win)` sets the window visible and invalidates its rectangle. `0x88F6D0()` is the GUI update that runs pending redraws (and through them our draw callback). Canon calls both from non-GUI tasks: the main task at `0x801C54/58` and the message task at `0x806328` | disassembly | `[RE]` |
| **MENU is not in the flasher.** No code path names it, and Canon's relay ignores every code except the three above. Its MPU code is unknown. It reaches our callback if the MPU sends it in class `0xA0..0xBF` | absence in the disassembly | `[RE]` (negative) |

So the input source is the MPU key callback, one step before Canon's relay. It sees every key
message, including MENU, which Canon drops.

## 2. Interface (`payload/text/sl_input.h`)

```c
void sl_input_key(int code, int param); /* decode one MPU key message; portable                 */
void sl_input_event(int btn);           /* client: one SL_BTN_UP/DOWN/SET/BACK event            */
void sl_key(int code, int param, int zero); /* installed in place of 0x805D7C                   */
extern unsigned sl_input_raw, sl_input_msgs; /* last (code << 8 | param), message count         */
```

| MPU message | Canon relay | SL event |
|---|---|---|
| `0xA9`/`0xAA`, param `0x01..0x7F` | param × `0x80D` (next) | param × `SL_BTN_DOWN` (CW, assumed) |
| `0xA9`/`0xAA`, param `0x80..0xFF` | (256−param) × `0x80B` (previous) | (256−param) × `SL_BTN_UP` (CCW, assumed) |
| `0xA6`, any param | `0x812` | `SL_BTN_SET` |
| `SL_KEY_MENU` | dropped | `SL_BTN_BACK` |
| anything else | dropped | none |

`SL_KEY_MENU` is left unassigned (`-1`, which no MPU code can equal) until the key log shows the
code on hardware. That needs one line changed in `sl_input.h`, and the verifier's "no BACK" check
then moves to that code. Both dials navigate, as they do in Canon's relay, so the Quick Control
Dial works whichever of `0xA9`/`0xAA` it is.

`sl_key` first calls Canon's `0x805D7C` with the same three arguments, so Canon's message flow is
unchanged. It then records the raw message, decodes it, and calls `0x88BAB0(*0x1C20)` and
`0x88F6D0()` so that the box redraws with the new state.

`sl_menu` gains `SL_BTN_BACK`, which clears the selection. The existing UP/DOWN/SET behaviour and
its tests are unchanged.

### Build and package

```
wsl -e bash payload/text/build_input.sh      # -> build/input/sl_input.bin (link_input.ld)
python tools/sl_input_fir.py <30d00106.fir> <30d00106 decrypted> build/input/sl_input.bin <out>/30D00107.FIR
python tools/test_sl_input_fir.py <30d00106.fir> <30d00106 decrypted> build/input/sl_input.bin
wsl -e bash payload/text/test_menu.sh
```

`link_input.ld` starts the blob with two words, `sl_draw` and `sl_key`. The packager writes them
into the two flasher literals: `0x801C60` (draw callback, as in SL text) and `0x80156C` (key
callback). These 8 bytes, 6 of which differ, are the only flasher changes. The client
(`keytest.c`) is a key log:

![preview](evidence/sl_input_preview.png)

Line 0 is the message count and the last raw message. Line 1 counts the decoded UP/DOWN/SET/BACK
events. Line 2 is the last event and the draw count, which shows that the redraw ran.

## 3. Offline verification (runs on every package)

`tools/sl_input_fir.py` aborts unless all of these pass:

- **Container** (`cfw_fir.selfcheck`): round trip, checksum, ModelID, and the flasher differs
  only in the two words. The emulated FIR check takes the error (dialog) path, and Canon's FIR
  passes it (control).
- **Oracle control:** Canon's own case-7 code (`0x806420..0x806544`) runs in Unicorn on built
  messages. Its posts must match the reading of §1 for 11 cases: both dials, both signs, counts 1,
  2, 3 and 128, zero, SET with param 0 and 1, and three ignored codes.
- **Decode == Canon:** 1000 key messages: every param `0x00..0xFF` for `0xA6`/`0xA9`/`0xAA`, plus
  8 edge params for each other code `0xA0..0xBF`. Each one goes through the packaged `sl_key`,
  then a full draw. The UP/DOWN/SET counters shown on the LCD must change exactly as Canon's
  `0x80B`/`0x80D`/`0x812` posts for the same message, and BACK must never fire. The raw line must
  show the message.
- **Call pattern:** every key call makes exactly `0x805D7C(code, param, 0)`, then
  `0x88BAB0(dialog)`, then `0x88F6D0()`. Every draw makes Canon's box, font and text calls at
  Canon's positions.
- **Registers and confinement:** ARM946 model, `r4–r11` canaries, and stubs that clobber
  `r1–r3`/`ip`/flags. Code may run only in the blob and the six Canon entry points, and may write
  only to its stack and the blob. Executed instructions are checked for
  `ldrd`/`strd`/coprocessor/`svc`.
- **Font fit:** every glyph exists, and every line fits the box.

`tools/test_sl_input_fir.py` rejects 8 mutated builds: the key word not patched, Canon's callback
not forwarded, the flush skipped, the dial direction swapped, SET at `0xA7`, a dial count of
255−param, MENU guessed as `0xA0`, and variables moved into Canon RAM.

`payload/text/test_menu.sh` (`[HOST]`) runs real `sl_menu.c` + `sl_input_key()` through 20 steps.
Raw dial, SET and MENU messages move and select menu entries. Because the real code is unknown,
this host build uses `0xA0` as a stand-in for MENU. 14 mutants must fail: the 7 earlier ones,
plus BACK ignored, direction swapped, count off by one, param not cut to a byte, SET unmapped,
MENU unmapped, and the second dial ignored. The ARM build check is unchanged.

What this does **not** prove: that the MPU sends key messages at all while the flasher runs;
which physical direction gives which sign; the MENU code; that the redraw from the key callback's
task works (§4).

## 4. Hardware dependencies (open)

| ID | Unknown | How the key log resolves it |
|---|---|---|
| H1 | Does the MPU send key messages to the flasher's callback in this mode? Canon registers the callback on the error path, which suggests it does, but this is unproven | any change on line 0 |
| H2 | Which rotation is positive. CW is assumed to be "next" (DOWN), as in Canon's menus | turn CW one detent, then read `RAW xxyy` and the `LAST` line |
| H3 | Which of `0xA9`/`0xAA` is the Quick Control Dial (both navigate) | `RAW` code while turning the rear dial, then the top dial |
| H4 | MENU's code, and whether it is sent in this mode | press MENU and read `RAW`. B stays `00` (unassigned) |
| H5 | Whether a press sends one or two messages (press, release). Canon counts each `0xA6` as a SET | S goes up by 1 or by 2 per press |
| H6 | **Redraw from the key callback's task.** Its identity and stack size are unknown, and so is how the GUI's semaphores (`0x2C4C`, `0x9278`) behave when entered from it. on this path Canon redraws only from the main and message tasks | the `N` count goes up after a key press. A hang points here (R-16) |

The ambiguity: if nothing changes on screen, either no key messages arrive (H1) or the redraw did
not run (H6). This log cannot tell the two apart.

## 5. Candidate (on the CF card, not yet run)

| Field | Value |
|---|---|
| Blob | `build/input/sl_input.bin`, 1,088 B, sha256 `74905eefac8345c178d570cc85dbcf14105793417c218b19bc6b7f63709db4cc` (arm-none-eabi-gcc 13.2.1, WSL) |
| FIR | `30D00107.FIR`, 1,068,608 B, sha256 `3206788aabe806c0e7971a358e36c17fb6a807696221cce4e53f47590b851990` (copy in `artifacts/candidates/sl_input/`, git-ignored) |
| Flasher changes | `0x801C60` `0x8019F0 → 0x904B38` (`sl_draw`), `0x80156C` `0x805D7C → 0x904C00` (`sl_key`) |
| CF card | deployed to `E:\30D00107.FIR` 2026-11-30 after a clean rebuild matched both hashes; card hash verified; the card held only DCIM, which is untouched |

A physical test follows `docs/CFW_DISPLAY_POC.md` §4, including recovery. The box should first
show `KEYS M00 RAW 0000` / `U00 D00 S00 B00` / `LAST - N01`. Then, one action at a time: turn the
rear dial one detent CW, then CCW; turn the top dial; press SET; press MENU. After each action,
record line 0 and line 2. A hang after the first key points to H6: pull the battery. Flash writes
stay unreachable, because the error path is unchanged and our code calls only the six listed
entry points.
