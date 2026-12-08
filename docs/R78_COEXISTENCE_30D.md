# EOS 30D R-78 native-startup coexistence integration

**Evidence** [SRC] [RE] [EMU] [HOST], EOS 30D 1.0.6, offline.
This builds directly on the unified native-startup + R-78 baseline (`f526457`, reconciling `master` `9539dd3`, [the startup reachability review at `4c8408f`](https://github.com/NVCLOC/silver-lantern/blob/4c8408f5dd1dd2dd0dd6829c7416a1ce8a31f060/docs/NATIVE_STARTUP_REVIEW_30D.md#7-normal-context-services-under-the-revised-architecture), and the `d652b86` prototype) and resolves the remaining offline qualification blockers (concurrency, resource ownership, stack headroom, reproducible ELF+BIN builds, word-aligned card packaging, and offline recovery artifacts in `docs/RECOVERY_PAYLOADS_30D.md`).
JUMP opens the panel from Canon's shooting IDLE screen (`GUI_MODE == 0`,
`LCD_DISABLED (0x8E78) == 0`, capture idle). *Since 2026-12-07 (`RESEARCH.md` §4am, R-100,
`[RE]` `[EMU]`):* JUMP calls Canon's GUI-mode request `0xFF825930(2, 0)`, the call Canon's
MENU button makes. The panel opens over Canon's Menu once `[0x1E90] == 2` and the LCD is on.
In that mode the MPU hands the rear dial and SET to the GUI, so JUMP gives the same full
control as MENU → Trash. The resident no longer wakes or sleeps the LCD itself (the Q5
`0xFF8497BC`/`0xFF8497E4` calls were removed). Canon's Menu turns the LCD on. JUMP or MENU
closes the panel and calls `0xFF825930(0, 0)` to return to shooting. If Canon has not entered
its Menu within 2 s, the session ends with nothing drawn.
Canon continues to handle JUMP in playback and owns all other controls.
A Canon command or observed loss of the eligible state dismisses the panel and leaves the
GUI mode to Canon.

`payload/r78/build.sh` compiles deterministic named `.o` objects (`entry.o`, `boot.o`,
`sl_r78_30d.o`, `sl_gui_render.o`) with `-fstack-usage`, `-ffile-prefix-map`, and
`-Wl,--build-id=none`, linking `runtime/sl_r78_30d.c` (`sl_task`) and `gui/sl_gui_render.c`
directly with the reviewed route-B native startup (`payload/autoload/entry.S`,
`payload/runtime/boot.c` with `-DSL_TASK_PRIO=30 -DSL_TASK_STACK=0x1000 -DSL_NATIVE_ENTRY`,
and `payload/autoload/link.ld`) inside the 8 KiB reserve `[0x0017E000, 0x00180000)`.
It pads `r78.bin` to `_image_end` (4-byte ARM-word aligned for `entry.S` relocation and
`tools/autoload_card.py`), enforces zero undefined symbols and a `<= 128 B` static frame
budget on every linked C function, preserves the D1–D5 startup environment fixes, runs
`sl_task` at priority 30 after Canon's `usrRoot` returns, and calls Canon's `msleep` at
`0xFFB21D50`. The existing `payload/autoload`, `payload/startup`, ARM alpha, freestanding,
and FIR release builds retain their existing entry points and withheld release gates.

## Input and display

The 30D 1.0.6 main image starts at `0xFF810000`. Its SHA-256 is
`0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3`.
The command path continues beyond the ROM jump table in the startup review:

| Boundary | EOS 30D evidence and use |
|---|---|
| MainCtrl to CtrlSrv | `0xFF822FCC` sends MPU `0x72` before the stock key map posts event 8 for class `0xA2`. GuiMainTask translates event 8 to `0x810` and calls the CtrlSrv queue send at `0xFF90F0F4`. |
| CtrlSrv observer | The initialization block at `0xFF90FC74`–`0xFF90FC80` writes the factory callback `0xFF90FE94` to RAM `0x13C4C`. The normal worker at `0xFF90F424` calls it with the command in r0 and its third message word in r1. The observer returns the factory value 1 for every command. It uses `0xFF90FB80` to publish the replacement when the slot contains the factory callback. The compare and store run with the IRQ mask saved and restored by `0xFFB219E8` and `0xFFB219F4`. The other slots at `0x13C50` and `0x13C54` serve queue coalescing and overflow. |
| Hold and stock routing | A zero result at `0xFF90F43C` skips the queue checks. A nonzero result reaches the Canon hold byte `0x597C` before stock dispatch via `0xFF90F5A8` → `0xFF90FDC4` → `0xFF90ECA4`. The observer declines to open during a hold. Canon's IDLE controller `0xFF8249E8` falls through for `0x810`. Playback's `0xFF82D6A8` uses it to start its jump dialog. |
| ROM fingerprint | Before installing `observe_command`, `r78_rom_verified()` checks the first ARM instruction word of each of the 18 EOS 30D 1.0.6 ROM entry points that R-78 calls or compares against: `CTRL_PASS` `0xFF90FE94`, `CTRL_SET_PREFILTER` `0xFF90FB80`, `LOCK_IRQ` `0xFFB219E8`, `UNLOCK_IRQ` `0xFFB219F4`, `SLEEP_MS` `0xFFB21D50`, `LOCK_WINDOWS` `0xFF930AE0`, `GIVE_SEMAPHORE` (window unlock) `0xFFB16B44`, `REPAINT_HELPER` `0xFF92F8CC`, `NOOP_DRAW` `0xFF92F1BC`, `GET_TASK_SELF` `0xFFB1794C`, `ACQUIRE_CONTEXT` `0xFF92923C`, `RELEASE_CONTEXT` `0xFF929288`, `PEEK_FLAG` `0xFFB151B8`, `SL_MM_FN_ALLOC` `0xFFB17F1C`, `SL_MM_FN_FREE` `0xFFB17F38`, `DRAW_BACKGROUND` `0xFF825D18`, `REQUEST_LCD_ON` `0xFF8497BC` (`0xE92D4010`), and `REQUEST_LCD_OFF` `0xFF8497E4` (`0xE92D4010`). Any mismatch retires the guest with 0 Canon RAM writes. First-word checks are weak alone; version identity rests on the native startup's usrInit/lamp gate, which rejects 1.0.4 and 1.0.5 (Q9 in `docs/30D_STARTUP_RECOVERY_EVIDENCE.md`). This list is a second layer on top of that gate. |
| Window lifetime & concurrency | The IDLE setup at `0xFF8251F0`–`0xFF825224` creates a background window with callback `0xFF825D18`, publishes the handle at `0x1EA0`, and shows it. Canon's general constructor `0xFF92FD38` allocates via `AllocateMemory` (`0xFFB1E6B0` → fatal `0xFFB1E270` on exhaustion), while `DeleteWindow` (`0xFF92F0DC`) checks only `record->tag == [0x5C50]` and therefore cannot distinguish a guest window from a Canon window that recycled the same 48-byte heap address. Both TOCTOU races are eliminated: **`open_panel()`** acquires `LOCK_WINDOWS` (`0xFF930AE0`) once, allocates 48 bytes via non-fatal `SL_MM_FN_ALLOC` (`0xFFB17F1C`), validates `app_heap_object` (`[0x200000, 0x800000)` and `!= background`), rechecks eligibility, initializes `visible = 1` with a monotonic `user` request token, publishes `window_request`, `window`, `background->prev`, and `GUI_WINDOW_HEAD` atomically under `LOCK_IRQ`/`UNLOCK_IRQ`, and invokes Canon's repaint helper `0xFF92F8CC` before releasing `UNLOCK_WINDOWS` (`0xFFB16B44`) — eliminating the create-to-show window. **`destroy_panel()`** acquires `LOCK_WINDOWS` once, walks the doubly-linked window list verifying `manager_alive()`, `capture_idle()`, and `guest_window_matches()` (`tag`, `deleting == 0`, `draw == draw_panel`, `user == window_request`), and refuses without touching memory (retiring and restoring `CTRL_PASS`) if Canon deleted and recycled the address. When owned, it sets `draw = NOOP_DRAW (0xFF92F1BC)` and `deleting = 1`, calls `REPAINT_HELPER (0xFF92F8CC)` if visible, unlinks + zeroes `tag` + clears `window`/`window_request` atomically under `LOCK_IRQ`/`UNLOCK_IRQ`, releases `UNLOCK_WINDOWS`, and frees via `SL_MM_FN_FREE (0xFFB17F38)`. *Review 2026-12-02 `[RE]`:* the sequence matches Canon's own routines step for step.<br>- Canon's `DeleteWindow` (`0xFF92F0DC`–`0xFF92F1B8`) takes the lock and checks the tag. It installs `0xFF930E18`, which is `mov pc, lr` like `0xFF92F1BC`, sets `deleting = 1` and calls `0xFF92F8CC(window, previous, x, y, w, h)` unconditionally; the guest window is always visible. It then unlinks with the same four pointer updates, gives the lock, zeroes the tag and frees with `0xFFB17F38`.<br>- `ShowWindow` (`0xFF930130`) sets `visible = 1` and calls `0xFF92F8CC` under the same lock.<br>- `CreateWindow` (`0xFF92FD38`) fills the same 12 words and inserts above the first window whose layer is not 1. That is the head here, because the background (layer 0) must be alone. |
| Ownership, framebuffer & stack | The guest requires Canon's IDLE mode word `0x1E90` to be zero, the traced background window (`deleting == 0`, `layer == 0`) to be alone under it, and `0x5C74` (redraw suppression) and `0x5C2C` (geometry flag) clear. *Corrected 2026-12-03 (Q5c, `RESEARCH.md` §4aa): `0x5C2C` is 1 for the whole session on the 1.0.6 camera, so Q5b never installed. Q5c accepts `<= 1`, also requires `0x5C6C` (blit suppression) clear, and uses Canon's 721/720/240 back context; see "Q5c" below.*<br>Draw callbacks are synchronous, *corrected 2026-12-02 `[RE]` `[EMU]`*. `0xFF92F8CC` calls `0xFF9309BC` for each intersecting window in the task that invoked it, which holds the window lock. `0xFF9309BC` publishes `[0x5C58] = window` and `[0x5C5C] = GetTaskSelf()`, calls `window->draw`, then resets both to 7. So `draw_panel` runs in `sl_task` during `open_panel`'s repaint: emulation shows entry from `0xFF930AAC` on `sl_task`'s stack, 156 B deep. It also runs in `GuiMainTask` or in any Canon task that repaints over the panel.<br>The context semaphore is taken and released inside `0xFF928A3C` and `0xFF928AE0`, before and after the callback, not held across it. `draw_panel`'s own `ACQUIRE_CONTEXT` is therefore not nested; Canon's background callback (`0xFF825D18` → `0xFF9303A4`) uses the same `[0x5C58]`/`[0x5C5C]` check. Lock order is always window lock → heap → context, as in Canon's `CreateWindow` and `ShowWindow`.<br>`draw_panel` checks the task, window, geometry and monotonic `user` token, takes `ACQUIRE_CONTEXT`/`RELEASE_CONTEXT`, and validates the framebuffer pointer with `fb_range_valid()` (word-aligned, inside DIGIC II cached SDRAM `[0, 0x08000000)` or uncached alias `[0x10000000, 0x18000000)` per `BL12`, `phys >= 0x2CE70`, clear of `[0x0017E000, 0x00180000)`). The 192-byte row buffer lives in static `.bss` (`panel_row[192]`, accessed solely under `ACQUIRE_CONTEXT`), reducing `draw_panel`'s stack frame from 248 B to **64 B**. |
| LCD policy | *Corrected 2026-12-03 after Q5 physical run `[EXEC]` + ROM re-trace `[RE]` (`RESEARCH.md` §4z):* `0xFF8496F4` (`[DISPPOW] DisableTurnOnDisplay`) calls `0xFFA14C14` (`[0x8E78] = 1`, clears bits 2 and 0, sets bit 1 on `TurnDisplayEventFlag` `[0x1175C]`), blocking the LCD during capture. `0xFF849740` (`[DISPPOW] EnableTurnOnDisplay`) calls `0xFFA14C30` (`[0x8E78] = 0`, sets bit 2), re-enabling the LCD. `0xFFA13FDC`/`0xFFA14200` set/clear `LCD_ON` (`[0x8D68]`) inside `TurnDisplayTask` (`0xFF8498A4`). In EOS 30D IDLE mode (`0xFF824D64`), Canon calls `RequestTurnOffDisplay` (`0xFF8497E4`), leaving `[0x8D68] = 0` and `[0x8E78] = 0` (while `GOT_TOP_OF_CONTROL` `0xFF824BAC` clears `[0x5C74] = 0` and `[0x5C6C] = 0` so `REPAINT_HELPER` blits `[0x5C34]` to `[0x5C30]`). The earlier Q5 build (`e345096c…cec9`) inverted `[0x8E78]` (`== 1`) and required `[0x8D68] == 1` in IDLE, so `eligible_stack()` was permanently false on hardware. **Q5b fix (`runtime/sl_r78_30d.c`):** `eligible_stack()` requires `WORD(0x8E78) == 0`; `sl_task` wakes a dark IDLE LCD via `REQUEST_LCD_ON` (`0xFF8497BC`) with a bounded 15-poll (1.5 s) wait before `open_panel()`; `open_panel()` and `may_draw()` still require `WORD(0x8D68) == 1 && WORD(0x8E78) == 0`; and `sleep_lcd_if_woke()` calls `REQUEST_LCD_OFF` (`0xFF8497E4`) only if `sl_task` woke the LCD and Canon remained in plain IDLE (never after MENU/INFO/PLAY/modal/capture/shutdown). |

The earlier Q5 fixture misread Canon's MPU `0x82` path (`0xFF81DAE0` → `0xFF8496F4` + `0xFF81168C`) as boot-ready when it is actually capture/exposure start (`DisableTurnOnDisplay` + `CaptureEventFlag = 0x10D`). Q5b's fixture (`tools/r78_check.py`) now initializes from `EnableTurnOnDisplay` (`0xFF849740`, `[0x8E78] = 0`), cold-boot `CaptureEventFlag = 0x10C`, and tests both already-on and cold-boot dark IDLE (`0xFF8497E4`, `[0x8D68] = 0`) with modelled `TurnDisplayTask` transitions.

## Capture and shutdown policy

- *Corrected 2026-12-03 (`[RE]`, `RESEARCH.md` §4z):* `0xFF816A08` creates `CaptureEventFlag`
  with bits `0x10C` (bits 3|2 idle, bits 1|0 clear) and publishes the handle at `0x286E0`.
  `SCap_Power` (`0xFF8164B0`) waits on `0x01` (bit 0 = capture start) to power on the sensor
  (`0xFFB0ECEC`), then waits on `0x0E` (bits 3|2|1 = capture finished) to power off the sensor
  (`0xFFB0ED0C`). `0xFF816B70` (called via `0xFF81168C` on MPU `0x82`) clears bit 1 and sets
  bit 0 (`0x10D` = **capture active**). `0xFF816B98` (capture end) clears bit 0 and sets bit 1
  (`0x10E` = **capture idle**). The two capture workers clear bits 2/3 through `0xFF816C08`.
  The kernel getter `0xFFB151B8` validates object type 5 and copies the bits from offset 8
  without waiting or writing. Q5's `(bits & 0x0F) == 0x0D` was therefore inverted (matching only
  active capture). Q5b checks **`(bits & 0x0D) == 0x0C`**, accepting both cold-boot idle (`0x10C`)
  and post-capture idle (`0x10E`) while rejecting active capture (`0x10D`) and any active worker.
  It parks the guest display when the sample changes or fails and frees the window during a later
  idle step. Priority remains with Canon's SCap and storage tasks. This sample does not certify
  exposure or CF recording completion across all shooting modes.
- MainCtrl's `0x5C` handler writes `0x40` to `0x27160` at `0xFF824390`;
  its continuation `0xFF8243E0` writes `0x4000`. ShootMain's shutdown path
  `0xFF81164C` also publishes a request at `0x2CA20`. The panel retires when it
  observes a shutdown signal. It keeps no file handles, storage work, settings
  writes or driver state that needs a synchronous callback. The volatile observer
  remains passive, and Canon owns GUI teardown and power-off.
- A replacement prefilter stops guest drawing and the guest removes its own
  window when the same manager remains live and capture is idle. A changed
  manager lock or tag retires the guest. In that case the guest leaves old
  window records to Canon and restores the factory observer only if SL still
  occupies the callback slot. A replacement shooting background within the
  same manager dismisses the panel and allows a later JUMP to open it again.
- The task rechecks ownership before showing a window after allocation.
  A capture observed solely inside the draw callback still dismisses the panel.
  A failed ordinary window deletion retains its handle for retry. While capture
  excludes deletion, existing pixels can remain until Canon repaints or the
  task deletes its window after the idle sample returns.

## Reproduction and boundaries

From WSL with ARM GCC 13.2.1, Capstone and Unicorn:

```sh
OUT=/tmp/sl-r78-native bash payload/r78/build.sh
python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/loader_contract_check.py /path/to/30D_F87F0000_64K.bin \
    --main /path/to/item1_MAIN_FIRMWARE.bin \
    --payload /tmp/sl-r78-native/r78.bin \
    --symbols /tmp/sl-r78-native/r78.syms
python3 tools/normal_input_check.py /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/verify_native_gui.py /path/to/item1_MAIN_FIRMWARE.bin
```

One Unicorn session executes the built native image from `0x00800000` through relocation
into `[0x0017E000, 0x00180000)`, `usrInit` cloning, `kernelInit` reserve verification,
Canon's `usrRoot` / `Startup` (`ShootMain`, `MainCtrl`) and `SilverLantern` priority-30
task creation (including `CreateTask` failure return values `0`, `3`, `5`), then runs
`sl_task`, the real MainCtrl/GuiMainTask physical JUMP packet translation, CtrlSrv
dispatch slice, IDLE/playback command paths, window show/delete, compositor, flag
transitions, IRQ mask routines, and millisecond-to-tick conversion. Canon's real
application heap (`0xFFB17E84`/`0xFFB17F1C`/`0xFFB17F38`) runs in `native_session` and
`delete_recycled_window_race`. The other scenarios substitute a fixture allocator for
`0xFFB17F1C`/`0xFFB17F38`/`0xFFB1E6B0`. The test supplies queue, scheduler, semaphore,
device-output and stock-pixel boundaries. The ROM mapping is read/execute.

Emulation boundaries that the results depend on (review 2026-12-02):
- Semaphore take/give never block. The fixture asserts that no lock is taken twice and that
  none leaks, and it can refuse the window lock. Contention, lock-order deadlock and priority
  inversion are argued from Canon's own call order (above), not emulated.
- `GetTaskSelf` returns one constant for every task, so the `[0x5C5C]` task check cannot tell
  tasks apart in emulation.
- Preemption is injected at chosen points (for example, at `LOCK_WINDOWS` entry in
  `delete_recycled_window_race`). It is not an exhaustive interleaving search. The single-CPU
  argument rests on the IRQ-masked sections and the window lock.
- Background pixels come from the stubbed `0xFF926070` fill. Live palette, framebuffer address
  and geometry are fixture values (Q5).

Sixteen scenario groups pass with twenty-four rejected controls (`tools/r78_check.py`), including:
- real Canon heap partition exhaustion returning NULL via `0xFFB18640` without entering
  `AllocateMemory` (`0xFFB1E6B0`) or Canon's fatal handler (`0xFFB1E270`), leaving the
  stock background intact and recovering on subsequent JUMPs;
- atomic `open_panel()` publication under `LOCK_WINDOWS` + `LOCK_IRQ`/`UNLOCK_IRQ` with
  a write-watch verifying IRQ masking and `window`/`window_request` published ahead of
  `GUI_WINDOW_HEAD` (eliminating the create-to-show gap);
- atomic `destroy_panel()` under `LOCK_WINDOWS` surviving a real preemption race where
  Canon deletes the guest window and recycles its exact 48-byte heap address before
  `destroy_panel()` acquires the lock (`delete_recycled_window_race` + control
  `delete_recycled_race`), leaving Canon's new window untouched;
- framebuffer range validation rejecting 10 invalid pointers (`0`, `7`, unaligned, `.data`,
  SL reserve cached/uncached, DTCM, MMIO, NOR flash, ROM) while accepting DIGIC II
  cached and uncached (`0x11000000`) SDRAM, plus 18-entry ROM fingerprint refusal before
  observer installation (`framebuffer_and_rom_guards` + controls `fb_guard_bypass`,
  `rom_fingerprint_bypass`);
- cold-boot dark IDLE JUMP entry through Canon's Menu (`jump_menu_entry` + controls
  `q5_capture_polarity_inverted`, `q5_lcd_disabled_inverted`, `jump_menu_not_requested`,
  `jump_opens_without_canon_menu`, `jump_close_stays_in_canon_menu`,
  `jump_close_ignores_dismissal`, `jump_play_requests_idle`, `jump_internal_cmd_cancels`).
  The observer installs while `[0x8D68] == 0`, `[0x8E78] == 0` and
  `CaptureEventFlag == 0x10C`. JUMP makes one `0xFF825930(2, 0)` request. The panel opens over
  Canon's Menu with DIAL, SET and INFO routed to it. JUMP and MENU closes request
  `(0, 0)`. Half-shutter, PLAY and Trash sessions make no request. A Canon command during
  entry does not cancel the session. A refused request opens nothing in 21 polls. The guest
  never calls the LCD functions. (This replaces the 2026-12-03 `idle_lcd_wake_and_sleep`
  scenario and its `missing_lcd_wake`/`spurious_lcd_off_after_capture` controls.)
- eight repeated open/close cycles (alternating JUMP dismissal and capture dismissal across
  `0x10D` capture-active / `0x10E` post-capture-idle) returning the real Canon heap to its
  exact starting free-byte count while rejecting stale callbacks targeting a recycled window
  address via monotonic request tokens;
- `CreateTask` failure handling (`0`, `3`, `5`) producing 2 non-holding blinks without
  scheduling `sl_task` or running guest code in `tRootTask`;
- static `.su` stack gate (`<= 128 B`, worst linked frame **64 B** `draw_panel`, `sl_task`
  32 B, `observe_command` 16 B, `sl_gui_render_r78_panel_row` 36 B) and dynamic Unicorn
  `0xEE` stack watermarking (`stack_headroom_audit`):
  - `sl_task`: **284 B / 4,084 B** usable (3,800 B / **93.0% headroom** above VxWorks 12 B task-name slot), including Canon's repaint frames and `draw_panel` during `open_panel`
  - `observe_command` (on Canon's 16,384 B `CtrlSrv` stack): **72 B** (0.44%)
  - `draw_panel`: **128 B** from its own entry. On the camera it runs above Canon's repaint frames in whichever task repaints, where Canon's background callback also runs; the combined depth in Canon tasks is unmeasured (Q5b).
- `tools/loader_contract_check.py` passing LC1–LC8 with 17/17 controls rejected on the
  exact built `r78.bin`;
- `tools/autoload_card.py self-test --payload r78.bin` passing 33/33 card checks (including
  strict FAT16 `>= 4,085` clusters via `vbr-fat16-clusters`) with 15/15 mutation controls rejected.

The Q5b native image builds byte-identically across independent output directories to
**6,872 bytes** (word-aligned to `_image_end`, load + BSS **7,360 B / 8,192 B** reserve,
832 B spare):
- BIN SHA-256: `25ffc1460e9352267c668d860c29850dfed0e1805fdeeedb28e544d429dc6e8b`
- ELF SHA-256: `0c949bd5d48564a89c956b87edd43d14a777a49f994292aa517aaa52dc714e9d` (13,740 B)
(Supersedes initial Q5 hardware-tested build `e345096c…cec9` / 6,316 B, which booted cleanly
on EOS 30D 1.0.6 without crashes while leaving the panel closed due to the three ROM-proven
guards above.)

## Q5c: Canon display geometry and the live diagnostic (2026-12-03) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Q5b also booted stock on the camera with no panel. The 1.0.6 ROM shows why
(`RESEARCH.md` §4aa): GUI init sets `[0x5C2C] = 1` once and for good, Canon's window space
is 720×480 over a 720×240 4bpp back context (`+4/+8/+0xC = 721/720/240`, 360-byte rows,
uncached alias buffer), and the palette flag byte is an opacity level (`<= 0x3F`
transparent). Q5b refused `[0x5C2C] != 0`, required a 320/320/240 context and could pick a
transparent ink, so on the camera it never installed its observer.

Q5c (`runtime/sl_r78_30d.c`):
- installs the passive observer as soon as Canon's window manager and the traced IDLE
  background (720×`240 << [0x5C2C]`) exist, and evaluates every JUMP against a guard mask
  (13 named bits) that it records;
- opens the panel at window (72, 192, 576, 44), buffer rows 96–117, and paints whole
  360-byte rows of a framed "SILVER LANTERN" title from a compact 5×7 font (the separate
  `gui/sl_gui_render.c` row renderer is no longer linked);
- takes the darkest and lightest top-level opaque palette entries;
- draws three lines of hexadecimal state into the last 27 rows of the scan-out buffer
  `[0x1B900]` whenever the rear LCD is lit, capture is idle and the front surface matches
  Canon's (720/720/240, buffer equal to `[0x1B900]`). Field meanings and the operator
  procedure are in `docs/Q5C_LIVE_DIAGNOSTIC_30D.md`;
- extends the LCD wake wait to 30 polls (3 s) and the ROM fingerprint to 20 words
  (`0xFF8250B4`, `0xFFA11CC8`);
- no longer drives the CF lamp. The loader's single task-created blink is unchanged.

`tools/r78_check.py` now builds its GUI state by running Canon's own half-height setter and
GUI init (`0xFF92921C(1)`, `0xFF92EDD4`), so contexts, buffers and the scan-out pointer come
from Canon code; only allocators, semaphores and display-register helpers are stubbed. New
groups `canon_gui_geometry` and `diag_overlay` decode the panel title and the diagnostic
strip back from pixels. New controls restore each Q5b assumption alone (half-height guard,
320 context, full-height rows, flag-0 palette rule, lower-level ink) and remove each overlay
gate; every one is rejected.

The Q5c image: **7,740 bytes**, load + BSS **8,132 B / 8,192 B**:
- BIN SHA-256: `1445ac9d38f601d5d514d7e3e6182ad93827e921ae051a2c6fab82378444a4aa`
- ELF SHA-256: `e130827dd177808650494465d945ba36e1c2e0884ac2e0f87c8e25a2de6d8bd3` (14,944 B)

## Q6: Interactive 4-tab menu, neutral-chroma palette, and modal CtrlSrv controller (2026-12-03) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Following Q5c's physical `[EXEC]` `[FEAT]` pass (`IMG_6061`–`IMG_6063`), Q6 upgrades `runtime/sl_r78_30d.c` from the single-banner diagnostic to an interactive 4-tab menu inside the same 8 KiB reserve `[0x0017E000, 0x00180000)`:
- **Removes Q5c's lock-free scan-out strip (`R-83` closed):** Canon's front scan-out buffer `[0x1B900]` is no longer written directly; all UI renders exclusively through Canon's native window compositor (`REPAINT_HELPER` `0xFF92F8CC`) inside window `(64, 48, 592, 384)` (back-buffer rows `24..215`).
- **Fixes INFO-mode neon-green palette (`R-26`, `RESEARCH.md` §4ab):** `visible_inks()` filters `[0x1B908]` entries using Canon `0xFFA114AC`'s offset-128 chroma encoding (`|U - 0x80| + |V - 0x80| <= 24`), selecting neutral dark charcoal and white regardless of whether Canon MENU or INFO loaded the palette.
- **Modal `CtrlSrv` controller stack (`[0x5958]` under `[0x5950]`):** while open, `ctrl_stack_op(1)` links `S.ctrl` (`menu_controller`) ahead of Canon's `IDLEHandler` (`0xFF8249E8`) under recursive semaphore `[0x5950]` (`0xFFB162E0`/`0xFFB16408`). Returning `0` consumes `DIAL` (`0x82B`/`0x82C`), `SET` (`0x812`/`0x10000034`), `INFO.` (`0x829` = switch tab), `MENU` (`0x80F` = close cleanly), and `JUMP` (`0x810` = close cleanly) without leaking to Canon; any other command (such as `PLAY` `0x10000000`) dismisses the menu and returns `1` so Canon receives it. `ctrl_stack_op(0)` always unlinks `S.ctrl` on close or retirement.
- **Four interactive tabs:** `FILM` (`STOCK`, `GRAIN`, `HILIGHT`, `CONTR`, locked `KEEP CR2`), `EXP` (`HDR`, `MULTI-EXP`, `NR`, `ISO`), `SYS` (read-only live Canon app-heap free RAM `[0xDFA8]+0x20` for `R-28`, buffers `B:`/`V:`, mode/LCD/capture/command counters), and `PAL` (all 16 live `[0x1B908]` color swatches + `AAYYUUVV` hex).
- **ARMv5TE ROM-boundary enforcement (`payload/r78/build.sh`):** pure-C UI/validation helpers compile as Thumb (`-mthumb-interwork -Wl,--use-blx`) while every Canon entry point and ROM-calling wrapper stays ARM with `no-optimize-sibling-calls` (checked by an automated build-time disassembly gate + control `arm_rom_boundary_gate`). ROM fingerprint expanded to 23 words (adding `DISPATCH_CTRL`, `TAKE_RECURSIVE`, `GIVE_RECURSIVE`).

The Q6 image builds byte-identically to **7,556 bytes**, load + BSS **7,968 B / 8,192 B** (224 B spare), worst static frame **56 B** (`paint_panel_row`), dynamic peaks `sl_task` **388 B / 4,084 B**, `ctrl_observer` **80 B**, `gui_draw` **160 B**:
- BIN SHA-256: `23896a15b6c98d862e3bba166964f54ae9f2a1750ba266d6872dcd7cd9d2a137`
- ELF SHA-256: `51a5ca039144f560d98fbb1bf31b28f88e1f865689deae807ef5fe8080eccf79` (15,960 B)
- Verified offline: `tools/r78_check.py` **19/19 groups, 34/34 controls**; `tools/loader_contract_check.py` **LC1–LC8, 17/17 controls**; `tools/autoload_card.py self-test` **33/33 checks, 15/15 controls**.

### Q6b update: `MENU`+`DELETE` full-control entry & half-shutter (`0x286C0`) dismissal `[SRC]` `[RE]` `[EMU]` `[HOST]`
Q6 ran on physical EOS 30D 1.0.6 (`[EXEC]` `[FEAT]`): the 4-tab menu, `INFO.` tab switching, `MENU` clean close, and `PLAY` handoff all worked, while wheel/dial and `SET` were silent in shooting IDLE (`GUI_MODE == 0`) and half-shutter did not dismiss. ROM tracing (`RESEARCH.md` §4ab.5) proved Canon's MPU retains dials in `GUI_MODE == 0` (`0xFF81CB20`) and `0xFF81BA44` gates `SET` on `[0x1C7C] == 2`, whereas Canon `MENU` (`GUI_MODE == 2`) natively unlocks both dials + `SET` + `DELETE` (`0x10000001`, a pure no-op at `0xFF85123C`) with zero MPU messages from Silver Lantern (`R-20` clean), and half-shutter sets `WORD(0x286C0) & 7`. Q6b adds **`MENU` → `DELETE`** entry on top of Canon's Menu window (preserving `JUMP` in IDLE, `JUMP` in Canon Menu, and `DELETE` in Playback) plus the `(WORD(0x286C0) & 7u) == 0` half-shutter guard:
- BIN SHA-256: `776f9cd324581a776494ee4ec91c77bc9ddebbe5c8fa26ec42aa9e234419bde1` (**7,732 B**, load + BSS **8,136 B / 8,192 B**, 56 B spare)
- ELF SHA-256: `a0a88f1868f2583a8b7f4b17cf1a9b71049b97e9812208e92b8fb6663efc7046` (**16,140 B**)
- Verified offline: `tools/r78_check.py` **20/20 groups, 36/36 controls** (adds `menu_mode_and_half_shutter` + `q6b_half_shutter_ignored` + `q6b_jump_opens_in_menu`); `tools/loader_contract_check.py` **LC1–LC8, 17/17 controls**; `tools/autoload_card.py self-test` **33/33 checks, 15/15 controls**.

## Q7: staged photography engine and CR2 → JPEG develop on the card (2026-12-03) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Q6b passed on the camera (`IMG_6066.jpg`, 2,160,404 B free in Canon's app heap with `MENU` open).
Q7 keeps route B and keeps the resident inside the same 8 KiB reserve. It moves everything that
does not have to stay resident into a second file on the card, `A:/SL/ENGINE.BIN`.

The design is RAM-only: no flash, bootflag, NVRAM or MPU writes. Card writes are limited to
Silver Lantern's own `A:/SL/Snnnn_kk.JPG` outputs. Original CR2s are only opened read-only, and
`KEEP CR2` cannot be switched off. Details are in `payload/q7/README.md` and `RESEARCH.md` §4ac.

- **Two files, one pair.** `AUTOEXEC.BIN` (`runtime/sl_r78_30d.c`) keeps:
  - boot and coexistence;
  - the CtrlSrv observer and controller;
  - the window and LCD power;
  - the card session;
  - loading and freeing the module.

  `ENGINE.BIN` holds the menu logic, the rendering, DCF discovery and the frozen engine:
  - raw decode (`lj92`, `raw_dev`, `sl_cr2src`);
  - 13 film stocks plus `STD`, with grain, highlight and contrast;
  - 3-frame HDR (1 EV / 2 EV);
  - 2X–4X multi-exposure (ADD/AVG/LIGHTEN/DARKEN);
  - streaming NR;
  - baseline JPEG.

  The resident accepts only the module whose SHA-256 it was built with (`pair.inc`).
- **Canon's heap, bounded and released.**
  - **Allocation:** every byte comes from Canon's app-heap allocator `0xFFB17F1C` and goes back
    through `0xFFB17F38`. A request is refused unless `[0xDFA8]+0x20` stays at or above
    `Q7_CANON_RESERVE` = 512 KiB afterwards.
  - **Lifetime:** the module image is loaded when the menu opens and freed when it closes. The job
    arena is allocated only for one develop and freed before the menu closes, so shooting runs with
    0 B of Silver Lantern in Canon's heap.
  - **Size:** the worst-case arena over all 1,008 option combinations is 655,192 B (`CineStill 800T`
    + `4X` + `NR HIGH`). The peak measured under qemu-arm was 647,000 B, about 30 % of the 2.06 MiB
    measured free.
- **Card interlock (R-29).**
  - **Lock:** `card_lock` takes Canon's own CF permit (`CfProtectOn`, bit 0 of `RecordCfEventFlag`
    `[0x280E0]`). It does so only after proving, with IRQs locked, that `SRec_Cf` is parked in its
    receive queue or at the flag gate.
  - **During the job:** every card call and every developed row goes through `check()`, which
    returns `GO`, `CANCEL` or `LOST`.
  - **Unlock:** the permit is released only while Canon's protect generation `[0x1BEC]` is
    unchanged.
  - **Interruptions:** a shot (half-shutter or capture), MENU/JUMP/DELETE/PLAY or the menu closing
    cancels the job and removes the partial output. A card door or power-off makes no further card
    call.
- **Scheduling.** The develop runs on `sl_task` (30), below CtrlSrv, GUI, `SRec_Cf` and the capture
  tasks, so their input, repaints and recording preempt it. It sleeps one tick every 8 rows so that
  `PowerMgr` (32) keeps running.
- **DEV tab.** It has `> DEVELOP LATEST` and live state, code, row and output name. While the job
  runs it shows progress every 64 rows; MENU and half-shutter remain live. On an error the panel
  stays up and shows the code (`0x101`–`0x10B`, `payload/q7/q7.h`).

Build hashes (`arm-none-eabi-gcc 13.2.1 20231009`, two independent output directories,
byte-identical):
- `AUTOEXEC.BIN` SHA-256 `64976dc0c48df5902a8b59197c52d568071a89032a662e70b5a31d2cd2695c20` (**7,680 B**, load + BSS **8,104 B / 8,192 B**)
- `r78.elf` SHA-256 `62203c609464d7da6cfefa124a7eb6f02519d9d1dc10021d6c3a8e8566235c3d` (**16,040 B**)
- `SL/ENGINE.BIN` SHA-256 `9584084b5a3748ad6861b21c9a98e93f9c3fa0ff36b1bbc947af0f58697ed392` (**48,636 B**)

Verified offline:
- `tools/r78_check.py`: **21 groups, 42 controls**, including `develop_session`.
- `tools/q7_rom_check.py`: 6 scenarios plus `recorder_gate`, 6/6 mutants.
- `tools/q7_photo_check.py`: 15 modes and 11 controls on two real CR2s.
- `tools/loader_contract_check.py`: LC1–LC8, 17/17.
- `tools/autoload_card.py self-test`: 33/33, 15/15.
- `tools/q7_card.py self-test`: 35 checks, 5/5.

Answerable only on the camera (Q7 physical test, M1 first):
1. The develop time per frame, and `PowerMgr`/WDT behaviour while a develop runs (R-85).
2. Canon's handling of a shot taken while the permit is held. The design cancels the job on SW1
   before Canon records, but the deferral is unmeasured (R-32).
3. The real stack depth of `sl_task` with the module and a nested repaint. The estimate is about
   2.4 KiB of 4,084 B.
4. Canon's app heap with `MENU` open and the module loaded, read on the `SYS` tab.

### Q7 first physical run and Q7b (2026-12-03) `[SRC]` `[RE]` `[EMU]` `[HOST]`

**What happened.** The operator ran `MENU` → Trash, then `DEV` → `DEVELOP LATEST`, on the Q7 card
with two CR2s in `DCIM/101CANON`. The progress reached `ROW:0080`, and then the menu closed with no
key pressed. Reopening the menu showed `ERR 0107` (`Q7_E_CANCEL`), and a repeat run stopped at the
same row. The card read back intact: no JPEG and no partial file in `SL/`, both CR2s unchanged. The
camera did not crash and cleanup was clean. This is a failed develop: there is no `[EXEC]`, `[FEAT]`
or `[PHOTO]` claim for develop.

**Analysis** (`RESEARCH.md` §4ad, `RISK_REGISTER.md` R-86):
- **Status:** `0107` means `check()` returned `CANCEL` while the card session was still held.
- **When:** the display is hex, so the cancel came between rows 128 and 192, or at the row-192
  repaint.
- **Ruled out offline:** Silver Lantern's I/O is uniform across that window, and starvation is
  excluded.
- **Still open:** which of the four conditions failed. The candidates are Canon-driven: an internal
  CtrlSrv command, a refused repaint, a GUI-state change, an auto-power-off step, or capture.

**Q7b.**
- **Diagnostic.** `q7_check_body` returns the failed conditions as `Q7_WHY_*` bits. Cancel
  behaviour, the R-29 interlock and coexistence are unchanged. `ENGINE.BIN` records the first
  non-`GO` check, with Canon's LCD, GUI, capture and window state, the last command and the times
  from Canon's millisecond clock. The record is shown on `DEV`/`SYS`, and the next job saves it to
  `A:/SL/Q7DIAGkk.TXT`.
- **Preview.** A successful develop also writes `A:/SL/Snnnn_kk.THM`, a 288×170 luma preview.
  `DEV` → `VIEW LAST` shows it dithered in the panel.
- **What VIEW touches.** VIEW reads only inside the card session and writes nothing to the card
  except the pending diagnostic log. No file goes into `DCIM` (`RESEARCH.md` §4ad.6).

Q7b build hashes (two independent output directories, byte-identical):
- `AUTOEXEC.BIN` SHA-256 `db97a35c15a733d7e6f2a95b580eb7a0c21f089e1ca137ce509e8fe04e966f15` (**7,716 B**, load + BSS **8,168 B / 8,192 B**)
- `r78.elf` SHA-256 `2f37d8e1d95b042396bb9887d50fb4f1795806cfa0db22b5b712aa6a66c2cd37` (**16,076 B**)
- `SL/ENGINE.BIN` SHA-256 `336aca60a5b6b43268bd30bb5d15412a6064b0be29c48248b3ea5c16384e7690` (**54,060 B**, 111,016 B storage)
- Card `Q7b_staged_fat16.img` SHA-256 `3e3ba992c0dc0a6d5464cf8f8028dfc93e717c3d78a43da2da18e8383fb96fd5` (staged, not flashed)

Verified offline (`VERIFICATION.md` Q7b entry):
- `tools/r78_check.py`: 22 scenario groups, 48 controls rejected (6 new Q7b controls).
- `tools/q7_photo_check.py`: 15 modes and 11 controls, plus 13 Q7b runs (7 positive, 6 refusals) and
  16 previews checked against their JPEGs.
- `tools/q7_rom_check.py`: 6 scenarios, 6/6 mutants.
- LC1–LC8: 17/17.
- Card: 33/33 + 15/15.
- `tools/q7_card.py`: 35 checks + 5/5, and verify 35/35.

### Q7b hardware diagnostic and Q7c `0x10000006` clock-tick fix (2026-12-03) `[SRC]` `[RE]` `[EMU]` `[HOST]`

**Q7b hardware result (`RESEARCH.md` §4ae, R-86).** Two runs on the EOS 30D 1.0.6 produced exact
card record `A:/SL/Q7DIAG00.TXT` (`HEAD=0x10010107`, `T=49.19 s`, `R=0xAD`, `P=32.52 s`, `Q=4, V=3`,
`K=0x10000006`, LCD/GUI/window/capture/CF healthy) and Run 1 (`T=32.39 s`, `R=3`, `Q=A, V=9`).
ROM disassembly proved `0x10000006` is Canon's 1 s Menu/Info RTC minute-rollover clock-text refresh
(`0xFF82EF54` → `0xFF82AFEC` → `0xFF825C98` → `0xFF851E70`/`0xFF850700`), with zero effect on
capture, power, shutdown, or CF state; `0x00000006` is never posted to `CtrlSrv`.

**Q7c fix (`platform/q7b-develop-cancel-fix`).**
- `runtime/sl_r78_30d.c` (`observe_body`): ignores exact `CMD_CLOCK_TICK (0x10000006)` for
  `S.ui.request` while forwarding it to Canon when Silver Lantern is closed or unlinked.
- `payload/q7/ui.c` (`q7_menu_cmd`): consumes `0x10000006` (`return 0`, no dirty repaint) while
  Silver Lantern's panel covers Canon's Menu.
- `payload/q7/main.c`: pins `0xFF825C98`, `0xFF82EF7C`, and `0xFF850C54` in `MODULE_ROM_WORDS` (26 words).
- All stock capture, half-shutter, shutdown, CF-protect, and non-`0x10000006` cancel guards stay intact.

Q7c build hashes (two independent output directories, byte-identical):
- `AUTOEXEC.BIN` SHA-256 `804215b53b0a752e9a34f0d89758a89a5c464d8bcd638f79aad38fd543368229` (**7,724 B**, load + BSS **8,168 B / 8,192 B**)
- `r78.elf` SHA-256 `1733420b8296ea58799d121720acab798a643b10a1520ae55d6dbc15b17e2ab0` (**16,084 B**)
- `SL/ENGINE.BIN` SHA-256 `82c491c4157440c7e59f43f18a42f32421ff7ef5d25ce36ed210d20b8e5a5d4e` (**54,100 B**, 111,056 B storage)
- Card `Q7c_staged_fat16.img` SHA-256 `8303e180c11093aac7ad920b1a8c8a3f6a1ad34c5327942006532bc255cc2e99` (staged, not flashed)

Verified offline (`VERIFICATION.md` Q7c entry): `r78_check` 23 groups / 51 controls (adds
`clock_tick_coexistence` + 3 mutants); `q7_photo_check` 15 modes + 11 Q7 controls + 13 Q7b runs;
`q7_rom_check` 6 scenarios + 6/6 mutants; LC1–LC8 17/17; card 33/33 + 15/15; `q7_card` 35/35 + 5/5.

## Independent qualification review (2026-12-02, `review/r78-offline-qual-11aa`)

The review rebuilt and re-ran everything from a clean export of `96176b6`. It reproduced:
- `tools/r78_check.py`: 15/15 groups and 20/20 controls, the same BIN `e345096c…cec9` and ELF `38f99b1f…bd89`, and the same static and dynamic stack figures;
- `tools/loader_contract_check.py` on `r78.bin`: LC1–LC8 and 17/17 controls.

It then traced the window-manager routines that `open_panel`/`destroy_panel` replace (table above). Neither the concurrency model, the memory ownership, nor the firmware interfaces of `runtime/sl_r78_30d.c` showed an offline-verifiable defect, so the source and its hashes are unchanged.

Three documentation corrections were made: the fingerprint list, the draw-callback execution context, and which scenarios use Canon's real heap. The emulation boundaries those results rest on are listed under *Reproduction*.

Answerable only on the camera (Q5, under the existing M1 review):
1. The live framebuffer pointer and geometry (`[0x5C34]+0x10`, 320×240 packed) and palette entries in the shooting screen. *(2026-12-03: the 1.0.6 ROM gives 721/720/240 with `[0x5C2C] = 1`, §4aa; Q5c's strip reports the live values.)*
2. Application-heap occupancy and the 48-byte allocation result.
3. Real stack depth of `draw_panel` above Canon's repaint frames in each Canon task that repaints over the panel.
4. The latency `GuiMainTask` (priority 24) sees when `sl_task` (priority 30) holds the window lock during `open_panel`'s repaint, and whether the window lock has priority inheritance.
5. The `CaptureEventFlag` low nibble `0xD` as the idle sample across drive modes, CF write-back and power-off timing.
6. The LCD-state words `0x8D68`/`0x8E78` on a real camera.

## Definitive offline readiness verdict and physical qualification boundary

**Offline qualification verdict: COMPLETE (`[SRC]` `[RE]` `[EMU]` `[HOST]`).**
All offline-verifiable qualification blockers on the integrated native R-78 runtime —
concurrency races, window/heap/framebuffer/ROM ownership, static + dynamic stack headroom,
cross-path reproducible ELF + BIN builds, word-aligned card packaging, Q1 D-FLAGS-0 card
tooling, Q3 passthrough `AUTOEXEC.BIN`, and M4 RAM-exec repair / erase-free clear images —
are implemented and verified with paired negative controls.

**Physical deployment / release verdict: NOT READY / WITHHELD.**
R-78 remains open at the physical qualification boundary (`[EXEC]` / `[FEAT]` = none for
route B and R-78). Both release gates (`release/fir/v0.1.0-alpha/GATE.json` and
`release/autoload/v0.1.0-alpha/GATE.json`) remain `WITHHELD`. Proceeding beyond offline
verification requires explicit operator authorization and the staged hardware sequence in
`docs/NATIVE_STARTUP_REVIEW_30D.md` §8 and `docs/RECOVERY_PAYLOADS_30D.md`:
1. **Q1 (zero-write):** D-FLAGS-0 card check (`tools/autoload_card.py build-dflags0`) to test whether bootflag is already set.
2. **Q2 (M4, only if bootflag clear):** explicit user authorization + AC power / verified full battery + prepared recovery cards (Canon `30D00106.FIR` and M4 `repair_ramexec` / `clear_bootflag` cards) before any sector-0 write. After a repair, the camera stays flagged until a card-less power-on has reached Canon; only then is `clear_bootflag` run (`docs/RECOVERY_PAYLOADS_30D.md` §5, §8).
3. **Q3 (zero-write, M1 review first):** route-B passthrough `AUTOEXEC.BIN` `[EXEC]` measuring cold-boot parity and card-removal stock fallback.
4. **Q4 (zero-write, M1 review first):** `WAIT_CANON` runtime `[EXEC]` measuring startup, lamp hold, and stock shooting.
5. **Q5 (zero-write, M1 review first):** live R-78 qualification on camera measuring an already-on stock LCD shooting state, live palette and geometry, actual application-heap occupancy, real combined task-stack headroom, and stock capture / CF recording / shutdown timing.
6. **B-R2:** MPU acknowledgement of `{0x61, 2}` in bootloader-entered update mode remains untraced off-camera.
