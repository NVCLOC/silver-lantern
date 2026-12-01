# SL input: 30D button events in the flasher dialog

Goal: Silver Lantern code receives Quick Control Dial, SET and MENU events while Canon's flasher
error dialog is on screen (the SL text environment, `docs/SL_TEXT.md`). They are mapped to the menu
events of `payload/text/sl_menu.h`: dial CCW/CW to `SL_BTN_UP`/`SL_BTN_DOWN`, SET to `SL_BTN_SET`,
and MENU to `SL_BTN_BACK`. Nothing is written to flash, NVRAM or the bootflag. Firmware 1.0.6,
prepared 2026-11-30.

**Status.** The key-log FIR `3206788a…1990` (tag `sl-input-keylog-1`) ran on the 30D
(2026-11-30, operator report). Rear dial and SET input work on hardware `[EXEC]` `[FEAT]`
(§6), but there were intermittent freezes. The cause is identified `[RE]`: the key callback
runs in the SIO3 interrupt, and our redraw took GUI semaphores there (§7). The fix moves all
SL input code into Canon's message task. It is verified offline only (`[RE]` `[EMU]` `[HOST]`),
as FIR `84d85890…4432`, and has not run on the camera. The verified SL text baseline
(`sl-text-verified-1`, FIR `f8f7a27b…fd31`, blob `77debf11…73c3`) is untouched and still
rebuilds byte-identical. `sl_text.c` is compiled unchanged into the new blob.

## 1. How keys reach the flasher (flasher RAM addresses, 1.0.6)

| Fact | Evidence | Tag |
|---|---|---|
| MPU dispatcher `0x8B99B8` routes each MPU message by its class byte `msg[1]`. Classes `0xA0..0xBF` call the key callback `*0x4534` as `cb(code = msg[1], param = msg[2], 0)` (`0x8B9AD4..0x8B9AE8`) | disassembly | `[RE]` |
| `0x8B9CE0` stores the key callback at `0x4534`. On the error path, right after creating the dialog (`0x801314`), Canon registers `0x805D7C` there (`0x801318`). Its literal `0x80156C` is the only word equal to `0x805D7C` in the flasher (checked by `place()` on every build) | disassembly + scan | `[RE]`/`[HOST]` |
| `0x805D7C` allocates `{7, code, param}` and posts it to the message queue `*0x1BDC`. **The callback runs in the SIO3 interrupt**, not in a task (the earlier inference was wrong; §7). PostMessageQueue `0x8C0C4C` has an interrupt-context branch, so Canon's callback is built for this | disassembly | `[RE]` |
| The message task `0x806210`, case 7 (`0x806420`), switches on `code - 0xA0` (`0..0xC`). It relays only three codes to CtrlSrv (`0x870084`): **`0xA9`/`0xAA`**: if `param > 0x7F`, it posts `0x80B` 256−param times, otherwise `0x80D` param times; **`0xA6`**: it posts `0x812` once, whatever the param. Every other code is dropped | disassembly; reproduced by the emulated oracle (§3) | `[RE]`+`[EMU]` |
| `0x80B`/`0x80D` are "previous"/"next": the confirm dialog's handler `0x804898` moves its selection from item 2 to 1 on `0x80B` and from 1 to 2 on `0x80D` | disassembly | `[RE]` |
| `0x812` is a confirm event: the popup widgets (`0x87FD18`, `0x884D48`) handle it together with `0x818`/`0x81D` as close/accept | disassembly | `[RE]` (inferred) |
| The error dialog has no CtrlSrv handler. Window-create `0x88B6B8` takes only a draw callback, and the handler chain `*0x2950` is pushed only by `0x86F854`, which has one caller (`0x870FBC`, in the dialog framework the confirm dialog uses via `0x870E6C`). So Canon's relayed events reach nothing on this path | xref scan | `[RE]` |
| Redraw: `0x88BAB0(win)` sets the window visible and invalidates its rectangle, under semaphore `*0x2C4C`. `0x88F6D0()` is the GUI update that runs pending redraws (and through them our draw callback), under `*0x9268`, `*0x926C`, `*0x9278`. Canon calls both only from tasks: the main task at `0x801C54/58` and the message task at `0x806328` | disassembly | `[RE]` |
| On the error path, the main task creates the message task `0x806210` (`0x801378`, priority `0x19`, default stack) and then blocks on `*0x1C2C`. The message task's switch on the message type jumps through a table at `0x806264`. Entry 7 (`0x806280` = `0x806420`) is the only reference to case 7 | disassembly + scan | `[RE]` |
| **MENU is not in the flasher.** No code path names it, and Canon's relay ignores every code except the three above. Its MPU code is unknown. It reaches our callback if the MPU sends it in class `0xA0..0xBF` | absence in the disassembly | `[RE]` (negative) |

So every key message in class `0xA0..0xBF`, including MENU, which Canon's relay drops, reaches
the message task as `{7, code, param}`. That is where SL input reads it, in task context.

## 2. Interface (`payload/text/sl_input.h`)

```c
void sl_input_key(int code, int param); /* decode one MPU key message; portable                 */
void sl_input_event(int btn);           /* client: one SL_BTN_UP/DOWN/SET/BACK event            */
void sl_msg(const int *msg);   /* message task: decode {7, code, param}, then show + flush      */
void sl_msg7(void);            /* case-7 entry: sl_msg(*(fp - 0x10)), then Canon's 0x806420     */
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

Canon's key callback `0x805D7C` stays installed, so the interrupt path is entirely Canon's.
`sl_msg7` is entered from the message task's jump table with Canon's frame. It passes the
message pointer at `fp-0x10` to `sl_msg` and then jumps to Canon's case 7, so Canon's relay
is unchanged. `sl_msg` records the raw message, decodes it, and calls `0x88BAB0(*0x1C20)` and
`0x88F6D0()` so that the box redraws with the new state. The superseded design (`sl_key` in the
key-callback slot, tag `sl-input-keylog-1`) did this inside the interrupt (§7).

`sl_menu` gains `SL_BTN_BACK`, which clears the selection. The existing UP/DOWN/SET behaviour and
its tests are unchanged.

### Build and package

```
wsl -e bash payload/text/build_input.sh      # -> build/input/sl_input.bin (link_input.ld)
python tools/sl_input_fir.py <30d00106.fir> <30d00106 decrypted> build/input/sl_input.bin <out>/30D00107.FIR
python tools/test_sl_input_fir.py <30d00106.fir> <30d00106 decrypted> build/input/sl_input.bin
wsl -e bash payload/text/test_menu.sh
```

`link_input.ld` starts the blob with two words, `sl_draw` and `sl_msg7`. The packager writes them
into two flasher words: `0x801C60` (draw callback, as in SL text) and `0x806280` (message-task
case 7). These 8 bytes, 6 of which differ, are the only flasher changes. The key-callback
literal `0x80156C` is not touched. The client
(`keytest.c`) is a key log:

![preview](evidence/sl_input_preview.png)

Line 0 is the message count and the last raw message. Line 1 counts the decoded UP/DOWN/SET/BACK
events. Line 2 is the last event and the draw count, which shows that the redraw ran.

## 3. Offline verification (runs on every package)

`tools/sl_input_fir.py` aborts unless all of these pass:

- **Container** (`cfw_fir.selfcheck`): round trip, checksum, ModelID, and the flasher differs
  only in the two words. The emulated FIR check takes the error (dialog) path, and Canon's FIR
  passes it (control).
- **ISR exclusion:** the key-callback literal `0x80156C` must still be `0x805D7C`, and no flasher
  word other than `0x801C60` and `0x806280` may point into the blob. No SL code is reachable
  from the SIO3 interrupt.
- **Oracle control:** Canon's own case-7 code (`0x806420..0x806544`) runs in Unicorn on built
  messages. Its posts must match the reading of §1 for 11 cases: both dials, both signs, counts 1,
  2, 3 and 128, zero, SET with param 0 and 1, and three ignored codes.
- **Decode == Canon:** 1000 key messages: every param `0x00..0xFF` for `0xA6`/`0xA9`/`0xAA`, plus
  8 edge params for each other code `0xA0..0xBF`. Each one runs in Canon's message-task frame
  from `sl_msg7` through Canon's real case 7 to its loop at `0x806544`, then a full draw. The
  UP/DOWN/SET counters shown on the LCD must change exactly as Canon's `0x80B`/`0x80D`/`0x812`
  posts for the same message, and BACK must never fire. The raw line must show the message.
- **Call pattern:** every message makes exactly `0x88BAB0(dialog)`, then `0x88F6D0()`, then
  Canon's own posts, which must equal the standalone oracle's for that message. The task frame
  (`fp`, `sp`), `r4–r10` and the message must survive. Every draw makes Canon's box, font and
  text calls at Canon's positions.
- **Registers and confinement:** ARM946 model, `r4–r11` canaries, and stubs that clobber
  `r1–r3`/`ip`/flags. Code may run only in the blob, Canon's case 7 and seven Canon entry
  points, and may write only to its stack and the blob. Executed blob instructions are checked
  for `ldrd`/`strd`/coprocessor/`svc`.
- **Font fit:** every glyph exists, and every line fits the box.

`tools/test_sl_input_fir.py` rejects 11 mutated builds: the case-7 word not patched, **the key
callback pointed at the blob (redraw in the ISR)**, Canon's case 7 skipped, the message read
from the wrong frame slot, the show skipped, the flush skipped, the dial direction swapped, SET
at `0xA7`, a dial count of 255−param, MENU guessed as `0xA0`, and variables moved into Canon RAM.
The verifier also rejects the real hardware-tested key-log FIR `3206788a…1990`, with "key
callback patched: SL code would run in the ISR".

`payload/text/test_menu.sh` (`[HOST]`) runs real `sl_menu.c` + `sl_input_key()` through 20 steps.
Raw dial, SET and MENU messages move and select menu entries. Because the real code is unknown,
this host build uses `0xA0` as a stand-in for MENU. 14 mutants must fail: the 7 earlier ones,
plus BACK ignored, direction swapped, count off by one, param not cut to a byte, SET unmapped,
MENU unmapped, and the second dial ignored. The ARM build check is unchanged.

What this does **not** prove: that the redraw from the message task is free of freezes on the
camera. The emulation stubs Canon's GUI and kernel, so it cannot show semaphore behaviour or
stack depth (§7, R-16).

## 4. Hardware dependencies (open)

| ID | Unknown | How the key log resolves it | Hardware result (2026-11-30) |
|---|---|---|---|
| H1 | Does the MPU send key messages to the flasher's callback in this mode? Canon registers the callback on the error path, which suggests it does, but this is unproven | any change on line 0 | **Yes.** `M` counted 12 messages |
| H2 | Which rotation is positive. CW is assumed to be "next" (DOWN), as in Canon's menus | turn CW one detent, then read `RAW xxyy` and the `LAST` line | **CW = DOWN as assumed.** Rear dial CW `AA01` → DOWN, CCW `AAFF` → UP |
| H3 | Which of `0xA9`/`0xAA` is the Quick Control Dial (both navigate) | `RAW` code while turning the rear dial, then the top dial | **Quick Control Dial = `0xAA`.** The top (Main) Dial gave no visible response, so it sends no message in this class in this mode |
| H4 | MENU's code, and whether it is sent in this mode | press MENU and read `RAW`. B stays `00` (unassigned) | **Not sent.** MENU gave no visible response. It stays unassigned (R-17) |
| H5 | Whether a press sends one or two messages (press, release). Canon counts each `0xA6` as a SET | S goes up by 1 or by 2 per press | Open. `A600` decodes to SET, and S reached 3 over 3 SET messages, but the number of presses was not recorded |
| H6 | **Redraw from the key callback's task.** Its identity and stack size are unknown, and so is how the GUI's semaphores (`0x2C4C`, `0x9278`) behave when entered from it. on this path Canon redraws only from the main and message tasks | the `N` count goes up after a key press. A hang points here (R-16) | **Redraw ran but freezes followed.** `N0D` = 1 + 12, one redraw per message, with intermittent freezes. Cause: interrupt context (§7) |

The ambiguity: if nothing changes on screen, either no key messages arrive (H1) or the redraw did
not run (H6). This log cannot tell the two apart.

## 5. Candidate (on the CF card, not yet run)

This is the key-log candidate that ran on the camera (tag `sl-input-keylog-1`). It is superseded
by the message-task candidate (§8) and kept as a baseline.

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

## 6. Hardware result: key log (2026-11-30, operator report)

FIR `3206788a…1990` (tag `sl-input-keylog-1`) on the 30D, firmware 1.0.6, through Canon's
update menu as in `docs/CFW_DISPLAY_POC.md` §4.

| Action | Line 0 `RAW` | Decoded |
|---|---|---|
| Rear (Quick Control) Dial, one detent CW | `AA01` | DOWN |
| Rear dial, one detent CCW | `AAFF` | UP |
| SET | `A600` | SET |
| Top (Main) Dial | no visible response | none |
| MENU | no visible response | none |

Extended testing reached `KEYS M0C`, `U03 D06 S03 B00`, `N0D`: 12 messages, each decoded to one
event (3 + 6 + 3 = 12), and 13 draws (the first draw plus one per message). There were
**intermittent freezes** that needed recovery (battery pull). Afterwards, stock firmware 1.0.6 and
normal photography work.

Claims supported: `[EXEC]` `[FEAT]` for Quick Control Dial (both directions) and SET input in the
flasher dialog. Not supported: a stable input loop (it froze), the Main Dial, and MENU.

## 7. Freeze diagnosis: the redraw ran in an interrupt (`[RE]`)

Traced on the decrypted 1.0.6 flasher:

1. `0x8BBC9C` registers `0x8BBD98` as interrupt `0x36`, named `SIO3_ISR`, through
   `0x8C0100`. `0x8BBD98` reads the SIO3 receive register (`0xC082031C`) and calls the byte
   handler `*(obj+0x14)` = `0x8BA0DC`.
2. When a message is complete, `0x8BA0DC` calls `*(obj+4)` = the MPU dispatcher `0x8B99B8`
   (`0x8BA220`), which calls the key callback `*0x4534`. All of this is inside the interrupt.
3. The kernel's interrupt entry (`0x8DD130..0x8DD168`) increments `*0x5050` around the handler.
   `0x8CC618` returns `*0x5050` (the interrupt nesting count).
4. TakeSemaphore `0x8C16AC` checks `0x8CC618` and, in an interrupt, reports
   "TakeSemaphore : call from interrupt handler" through `0x8CC7A8` (error path
   `0x8F8540` → `0x8F57A4`). Then it continues to the take. If the semaphore is held, the take
   path tries to block, which an interrupt cannot do. GetSelfTaskHandle `0x8C26B4`, which
   `0x88C460` calls, has the same check.
5. `sl_key` called `0x88BAB0` (takes `*0x2C4C`, and calls GetSelfTaskHandle) and `0x88F6D0`
   (takes `*0x9268`, `*0x926C`, `*0x9278`), and so through it the whole box and text draw, on
   the interrupt stack.

So every key press broke the kernel's contract several times. Whether it froze depended on the
interrupted task. If that task held a GUI semaphore, for example while drawing, the interrupt
blocked or corrupted the scheduler state. This matches the symptom: a working redraw (`N`
counted) with intermittent freezes. Exactly which semaphore holder or stack overflow caused each
freeze cannot be read from the photo. That part is inferred, but the contract violation is not.

The earlier claim that the callback runs in a task (§1) came from a wrong inference: Canon's
callback uses PostMessageQueue, which has an interrupt-context branch (`0x8C0C6C`).

**Fix:** keep Canon's interrupt path unchanged and do all SL work in the task that already
receives each key message. Canon's `0x805D7C` posts `{7, code, param}` to the message task
`0x806210`, which on this path waits on its queue and otherwise does nothing. Its case-7
jump-table word `0x806280` now points at `sl_msg7`, which decodes, shows and flushes, and then
runs Canon's case 7. Canon itself calls `0x88F6D0` from this task (`0x806328`). `0x88C460`
refuses `show` only to a task that is already inside a draw callback (`*0x2C54` is set around
the callback call at `0x88C428` and reset to 7 after it), which the message task is not at that
point.

Residual risk (R-16, now low): the message task's default stack size is not known. Canon uses the
same task for its own GUI update. SL frames on the redraw path total 144 B (`sl_msg` 8, then
inside Canon's update `sl_draw` 32, render 48, line 56; `-fstack-usage`), plus Canon's GUI
frames. That is 8 B less than the key log, which ran its redraws on the interrupt stack. Key
messages wait in the message queue, and each produces one redraw.

## 8. Candidate: message-task input (offline, not on the card)

| Field | Value |
|---|---|
| Blob | `build/input/sl_input.bin`, 1,080 B, sha256 `1b6c28fd687825e42a2fa889eb042cce7c297fa4af8329a0dd50438c0bb88958` (arm-none-eabi-gcc 13.2.1, WSL) |
| FIR | `30D00107.FIR`, 1,068,600 B, sha256 `84d85890c297155408b3aef431f45d57ccdf8a7f4fc45b8e929221977c694432` (copy in `artifacts/candidates/sl_input_task/`, git-ignored) |
| Flasher changes | `0x801C60` `0x8019F0 → 0x904B38` (`sl_draw`), `0x806280` `0x806420 → 0x904BAC` (`sl_msg7`). `0x80156C` is unchanged (`0x805D7C`) |
| CF card | not deployed. `E:\30D00107.FIR` still holds the key-log FIR `3206788a…1990` |

The client is the same key log, so the first screen and the per-action readings are as in §5. A
physical test should repeat §6, then add a soak: about 100 dial detents and SET presses at
varying speed, including fast spins. Record whether any freeze occurs and the final `M`/`N`
values (`N` should equal `M` + 1).
