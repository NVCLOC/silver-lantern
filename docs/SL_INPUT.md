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
SL input code into Canon's message task (tag `sl-input-task-1`, FIR `84d85890…4432`). The
current candidate adds an on-screen measurement of that task's stack (§9). It is FIR
`d4c272eb…5411`. It ran on the 30D on 2026-11-30: the display and SET worked and there was no
freeze, but the rear dial gave no response (§11). Offline, the dial and SET take one path from
Canon's MPU dispatcher to the redraw, and this is now emulated on every build. No SL code
defect was found, so the payload is unchanged. The next run fixes the power switch at the Quick
Control Dial position and records line 0 after each detent (§10). The verified SL text baseline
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
events. Line 2 is the last event, the draw count (which shows that the redraw ran), and `F`
followed by the message task's never-used stack bytes in hex, or `F----` before that task exists
or if a pointer check fails (§9).

## 3. Offline verification (runs on every package)

`tools/sl_input_fir.py` aborts unless all of these pass:

- **Container** (`cfw_fir.selfcheck`): round trip, checksum, ModelID, and the flasher differs
  only in the two words. The emulated FIR check takes the error (dialog) path, and Canon's FIR
  passes it (control).
- **ISR exclusion:** the key-callback literal `0x80156C` must still be `0x805D7C`, and no flasher
  word other than `0x801C60` and `0x806280` may point into the blob. No SL code is reachable
  from the SIO3 interrupt.
- **Interrupt side:** Canon's real MPU dispatcher `0x8B99B8` and the key callback that the
  packaged flasher registers (literal `0x80156C`) run on raw messages `{3, code, param}` for
  every code `0xA0..0xBF` with params `0x01` and `0xFF`. Each must post exactly `{7, code,
  param}` to the message queue `*0x1BDC`, with no assert. Classes `0x9A` and `0xC0` must post
  nothing (control). The operator sequence below starts from these raw messages.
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
- **Stack readout:** a message task is laid out in emulated RAM as `taskSpawn`/`taskInit`
  build it (§9). With 0x2C0, 0x1000 and 0 bytes used, line 2 must end `F0D40`, `F0000` and
  `F1000`. One overwritten byte at limit+0x123 must give `F0123`. `F----` is required when the
  base is not the TCB, the size is not 0x1000, the task object is unaligned or outside RAM, or
  there is no task yet. The scan only reads; confinement still allows writes only to the stack
  and the blob.
- **Font fit:** every glyph exists, and every line shown in these runs fits the box.

`tools/test_sl_input_fir.py` rejects 15 mutated builds: Canon's dispatcher ending the key class
at `0xA9` instead of `0xBF` (`0x8B9ACC`), so that SET works and the rear dial does not (the field
symptom of §11; every other check accepted it), the case-7 word not patched, **the key
callback pointed at the blob (redraw in the ISR)**, Canon's case 7 skipped, the message read
from the wrong frame slot, the show skipped, the flush skipped, the dial direction swapped, SET
at `0xA7`, a dial count of 255−param, MENU guessed as `0xA0`, variables moved into Canon RAM,
and three stack-readout mutants: a scan for `0xEF` instead of the `0xEE` fill, the TCB/base check
removed, and the size check removed.
The verifier also rejects the real hardware-tested key-log FIR `3206788a…1990`, with "key
callback patched: SL code would run in the ISR".

`payload/text/test_menu.sh` (`[HOST]`) runs real `sl_menu.c` + `sl_input_key()` through 20 steps.
Raw dial, SET and MENU messages move and select menu entries. Because the real code is unknown,
this host build uses `0xA0` as a stand-in for MENU. 14 mutants must fail: the 7 earlier ones,
plus BACK ignored, direction swapped, count off by one, param not cut to a byte, SET unmapped,
MENU unmapped, and the second dial ignored. The ARM build check is unchanged.

What this does **not** prove: that the redraw from the message task is free of freezes on the
camera, or how deep Canon's own GUI code goes. The emulation stubs Canon's GUI and kernel, so it
cannot show semaphore behaviour or stack depth (§7, §9, R-16).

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

Residual risk (R-16): the stack is analysed in §9. Key messages wait in the message queue, and
each produces one redraw.

## 8. Candidate: message-task input (offline, superseded by §10)

Kept as the baseline of the fix, tag `sl-input-task-1`. It rebuilds to the same blob from the
tag.

| Field | Value |
|---|---|
| Blob | `build/input/sl_input.bin`, 1,080 B, sha256 `1b6c28fd687825e42a2fa889eb042cce7c297fa4af8329a0dd50438c0bb88958` (arm-none-eabi-gcc 13.2.1, WSL) |
| FIR | `30D00107.FIR`, 1,068,600 B, sha256 `84d85890c297155408b3aef431f45d57ccdf8a7f4fc45b8e929221977c694432` (copy in `artifacts/candidates/sl_input_task/`, git-ignored) |
| Flasher changes | `0x801C60` `0x8019F0 → 0x904B38` (`sl_draw`), `0x806280` `0x806420 → 0x904BAC` (`sl_msg7`). `0x80156C` is unchanged (`0x805D7C`) |
| CF card | not deployed. `E:\30D00107.FIR` still holds the key-log FIR `3206788a…1990` |

Its key log is the same as §5. The physical test for the fix is now §10, run with the §10
candidate, which adds the stack readout.

## 9. Message-task stack (`[RE]`, measured on hardware by the §10 candidate)

**Capacity: 4096 B.** The main task creates the message task at `0x801378` with stack size 0
(CreateTask `0x8C1F28`). The size goes through to `0x8CC994`, which substitutes the default
`0x8CC8D0()` = `*0x111A8`. Kernel init (`0x8C1ADC` → `0x8CC898`) sets `*0x111A8 = 0x1000`. The only
other writer, `0x8CC8C0`, is reached only through `0x8C1B7C`, which has no calls, branches or
literal references.

**Layout and fill.** VxWorks `taskSpawn` `0x8E052C` allocates the block and places the TCB at
`block + stackSize` (`0x8E0654`), then calls `taskInit` `0x8E009C` with `pStackBase` = the TCB
and size 0x1000. `taskInit` stores `pStackBase` at TCB+0x78 and `pStackLimit` = base − size at
TCB+0x7C (and +0x80). Unless option `0x100` (`VX_NO_STACK_FILL`) is set, it then fills
`[limit, base)` with `0xEE` (`0x8E0200..0x8E0220`). Canon's wrapper passes options 0
(`0x8CC9F8`). `taskSpawn` returns the TCB (`0x8E06A8`), and Canon's task object, `*0x1BE0`
(stored at `0x801384`), keeps it at +0x5C (`0x8CCA34`).

**Interrupts use no task stack.** The IRQ entry `0x8D6A30` saves registers on the IRQ-mode
stack. On the first nesting level it moves the SVC `sp` to the interrupt stack `*0x12FA0` before
running handlers. A preemption stores the task's registers in its TCB (`0x8D6B74`), not on its
stack.

**What SL adds on this stack.**

| Path | SL frames live | Source |
|---|---|---|
| `sl_msg7` → `sl_msg` → show `0x88BAB0` | 8 B (`sl_msg`) | `-fstack-usage`; `sl_msg7` has no frame |
| `sl_msg` → flush `0x88F6D0` → draw callback | 136 B (`sl_draw` 32 + render 48 + line 56) | `sl_msg` tail-calls flush (`pop {r4, lr}; bx r3`), so its frame is gone; render calls `sl_hex` (8) and the stack scan (inlined, no frame) only outside `sl_text_line` |
| Canon's case 7, after `sl_msg` returns | 0 B | unchanged Canon code |

So the earlier figure of 144 B was 8 B too high: flush runs at the task frame, as it does from
Canon's own case 1 (`0x806328`). The deepest SL path calls Canon's text primitive 136 B below the
task frame (44 B: `0x806214` push 16, `0x80621C` sub 0x1C). Canon's own dialog callback `0x8019F0`
calls the same primitive 112 B down (push 16 + sub 0x60), so our draw path is 24 B deeper than
the stock one at that point.

**What is not bounded offline: Canon's GUI update.** The flush/show tree includes a recursive walk
of the window list (`0x88B0E0` over `win+0x2C`, `0x88B24C` over `win+0x28`; windows are malloc'd
at `0x88B71C`, so there is no pool limit). It also includes the kernel's semaphore code and debug
logging (`0x8CA228` → `0x8F0444`, a 528 B frame), with about 120 indirect calls that depend on
run-time state. An exploratory static walk, which counted those indirect calls as zero and
assumed one window, already reached 888 B below `sl_msg`. That is a lower bound, not a bound, and
the tool was not kept because it cannot give a sound total. So offline evidence gives capacity
(4096 B) and the SL share (136 B), but **not** the headroom.

**Measurement.** The §10 candidate's line 2 ends with `F` and the number of bytes above
`pStackLimit` that still hold `0xEE`: the message task's never-used stack since creation. This
covers every path the task has run, Canon's code included. The scan is read-only and runs in the
draw callback. It validates every pointer before reading it (4-aligned, in `[0x1000, 0x200000)`,
base = TCB, size = 0x1000) and shows `F----` otherwise. The first draw comes from the main task
before the message task exists, so it shows `F----`.

## 10. Candidate and physical validation: message-task input with stack readout

| Field | Value |
|---|---|
| Blob | `build/input/sl_input.bin`, 1,272 B, sha256 `ac54f16a23af720c7df373179ba7d0c663d36a0fed5d51db53d33e80641f6d54` (arm-none-eabi-gcc 13.2.1, WSL) |
| FIR | `30D00107.FIR`, 1,068,792 B, sha256 `d4c272eb4242d76796cd3609fae59397b515db282ffaa02ac649e64257c85411` (copy in `artifacts/candidates/sl_input_stack/`, git-ignored) |
| Flasher changes | `0x801C60` `0x8019F0 → 0x904B38` (`sl_draw`), `0x806280` `0x806420 → 0x904BAC` (`sl_msg7`). `0x80156C` is unchanged (`0x805D7C`) |
| Writes | none to flash, NVRAM or the bootflag. The blob writes only its own variables and stack |
| CF card | deployed to `E:\30D00107.FIR` 2026-11-30 at `605f32a`, replacing the key-log FIR `3206788a…1990`, after a clean rebuild matched both hashes; card hash verified; the card holds only DCIM (untouched) and this FIR. Ran 2026-11-30 (§11) |

**Preparation.**

1. Charge the battery. Keep Canon's `30d00106.fir` on the computer, not on the card.
2. Copy the FIR to the card root as `30D00107.FIR`, replacing the old one, and check its sha256
   (`d4c272eb…5411`). Leave DCIM untouched and put no other FIR on the card. (It is already on the
   card from the 2026-11-30 run.)
3. **Set the power switch to its upper position, the slanted line `/` (Quick Control Dial on),
   before you start the update.** At `ON` the 30D enables the Quick Control Dial only in some
   contexts (§11). Do not move the switch during the run, and never to `OFF` while the update
   screen is up.

**Procedure** (through Canon's menu, as in `docs/CFW_DISPLAY_POC.md` §4). Write down all three
lines after each step, or photograph them.

| Step | Action | Expected |
|---|---|---|
| 1 | Start the firmware update | `KEYS M00 RAW 0000` / `U00 D00 S00 B00` / `LAST - N01 F----` |
| 2 | Rear dial one detent CW | `M01 RAW AA01`, `D01`, `LAST DOWN N02 Fxxxx`, a hex value replacing `----` |
| 3 | Rear dial one detent CCW | `M02 RAW AAFF`, `U01`, `LAST UP N03` |
| 4 | Press SET once, slowly, and note whether S rose by 1 or 2 (answers H5) | `RAW A600`, `LAST SET` |
| 5 | Soak: about 100 rear-dial detents in both directions, including fast spins, and about 20 SET presses, some in quick succession | the screen keeps updating, no freeze |
| 6 | Wait 10 s without input, then one CW detent | the screen updates |
| 7 | Record the final lines, then turn the camera off and remove the battery for recovery, as in the PoC | |

**Readings to report:** the power switch position; a photo of all three lines after step 1,
after each of steps 2 and 3, and at step 7; the `F` value after step 2 and after step 6; the final
`M` and `N` (`N` = `M` + 1 when every message redrew); and any freeze (at which step, and the last
screen). If you remember the switch position during the key-log run, report that too.

**Rear dial, steps 2 and 3** (decides §11):

| Line 0 after a rear-dial detent | Meaning |
|---|---|
| `M` up, `RAW AA01` / `AAFF`, and `D` / `U` up | The dial works in this build. If the switch was at `ON` in the failed run, that was the cause |
| `M` up, `RAW` shows another code | The MPU reports the dial with another code in this state. Record it; decoding it is a one-line change |
| No change on any line | The MPU sent no key message for the dial even with the switch at `/`. The cause is upstream of SL and of Canon's relay; continue with SET and the soak for the stability result |

**Pass / fail.**

| Result | Meaning |
|---|---|
| No freeze, `N` = `M` + 1, final `F` ≥ `0400` (≥ 1 KB never used) | **Pass.** The fix holds and the stack has at least 25 % headroom on the paths exercised. R-16 closes for this context |
| No freeze, final `F` between `0200` and `03FF` | Marginal. Fixed, but headroom is thin for paths not exercised (logging, error paths). Move the draw to a task with a known larger stack before building on it |
| Final `F` below `0200`, or `F` falls during the soak without settling | Fail on stack, even without a freeze |
| Any freeze | Fail. Report the step and the last screen. A freeze with a high `F` points away from the stack, to the GUI path itself |
| `F----` after a key press | The readout's pointer checks failed on hardware, so the layout differs from §9. No stack conclusion; the input result still stands |

**Recovery** (as before): battery out, battery in. The camera starts the unchanged 1.0.6
firmware, since nothing persistent is written. Then remove `30D00107.FIR` from the card.

## 11. Hardware result: message-task candidate, and the rear-dial diagnosis

**Report (2026-11-30, operator).** FIR `d4c272eb…5411` on the 30D, firmware 1.0.6, through
Canon's update menu. The box was displayed, SET worked, and no freeze was reported. The rear
Quick Control Dial gave no response in either direction; it had worked with the key-log FIR
(§6). The final `M`, `N` and `F` values and the power switch position were not recorded, in
this run or in the key-log run.

Claims supported: `[EXEC]` for the message-task build; SET input from task context `[FEAT]`.
Not supported: the dial in this build, stack headroom (no `F` value), and freedom from freezes
under the §10 soak (not reported).

**Diagnosis (offline).**

1. **Dial and SET share one path into SL** `[RE]` `[EMU]`. The dispatcher `0x8B99B8` passes
   every class `0xA0..0xBF` message to `*0x4534` as `cb(msg[1], msg[2], 0)`
   (`0x8B9ACC..0x8B9AE8`), with no branch on the code. Canon's callback `0x805D7C` allocates
   12 B and posts `{7, code, param}` for any code (`0x805D98..0x805DF8`). The message task
   branches on the type only (`0x806258`), so every key message enters `sl_msg7`. `sl_msg`
   counts `M`, records `RAW` and redraws before Canon's relay runs. The verifier now runs
   Canon's real dispatcher and callback on raw messages for all 32 key codes (§3). A mutant
   that routes `0xAA` away at the dispatcher reproduces the field symptom and is rejected; the
   earlier checks, which started at `sl_msg7`, accepted it.
2. **Canon's relay of the dial is inert and runs after the redraw** `[RE]`. CtrlSrv runs in the
   flasher (created at boot: `0x801234` → `0x8708C8`, task `0x870258`, priority `0x19`). Its
   pre-dispatch hook `*0x6A0C` = `0x870E24` returns 1. Events `0x80B`, `0x80D` and `0x812` all
   take the default case (the special cases are `0x81F..0x82C`, `0x8704A0`) into the chain walk
   `0x86FC34`, which returns at once while `*0x2950` is empty (§1). No CtrlSrv path sends to the
   MPU: a branch scan of the flasher finds the MPU send routines (`0x8B9B84..0x8B9C64`, all
   via `0x8B9EB8`) called only from `0x8013B8`, `0x803320..0x8038B8` and
   `0x805F3C..0x806410` (main task, update code, MPU class callbacks, message task), none in
   CtrlSrv or the GUI.
3. **So a dial message that reaches the flasher changes line 0, whatever its code.** "No
   response" means the MPU sent no class `0xA0..0xBF` message for the dial in that session.
   SL does not decide that. The two patched words are not on any MPU path, so the MPU commands
   the flasher sends are the same in both builds.
4. **Leading hypothesis, unverified: the power switch position** `[DOC]`. The 30D's power
   switch is the "Power/Quick Control Dial switch" (Canon *EOS 30D Instruction Manual*, p.15).
   At `ON` "the camera operates"; at the upper position "the camera and <5> operate" (p.30).
   At `ON` the dial works only in some contexts: after a button press, and in menus (p.32,
   p.33). In the flasher the MPU already filters keys by mode, since the Main Dial and MENU send
   nothing (§6). Whether it suppresses the dial at `ON` in this mode is not known.
5. **Not excluded:** the dial sending another code in this state. Line 0 would then show it
   (`M` up, `RAW` not `A9xx`/`AAxx`), and the decode would need one more code.

**Fix.** No SL defect was found, and the payload is not changed without evidence. The candidate
stays blob `ac54f16a…f6d54` and FIR `d4c272eb…5411`; a clean rebuild is byte-identical. The
changes are the interrupt-side check and its mutant (§3), and a §10 procedure that fixes the
switch at `/`, photographs line 0 after each detent, and maps each outcome to a cause.
