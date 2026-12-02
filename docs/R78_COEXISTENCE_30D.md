# EOS 30D R-78 coexistence prototype

**Evidence** [SRC] [RE] [EMU], EOS 30D 1.0.6, offline.
This continues [the startup reachability review at `4c8408f`](https://github.com/NVCLOC/silver-lantern/blob/4c8408f5dd1dd2dd0dd6829c7416a1ce8a31f060/docs/NATIVE_STARTUP_REVIEW_30D.md#7-normal-context-services-under-the-revised-architecture) and incorporates the local `d652b86` prototype.
The first menu is a read-only status panel. JUMP toggles it when Canon is in its
shooting screen, the LCD is already on, and the stock guards below allow it.
Canon continues to handle JUMP in playback and owns all other controls.
A Canon command or observed loss of the eligible state dismisses the panel.

`runtime/sl_r78_30d.c` provides a private task entry and is built only by
`tools/r78_check.py` as a standalone ARM fixture. It uses the priority-30
startup contract from `4c8408f` and calls Canon's `msleep` at `0xFFB21D50`.
The checker enters the task directly and resumes it at simulated scheduling
boundaries. The startup, autoload and FIR builds retain their existing entry points.

## Input and display

The 30D 1.0.6 main image starts at `0xFF810000`. Its SHA-256 is
`0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3`.
The command path continues beyond the ROM jump table in the startup review:

| Boundary | EOS 30D evidence and use |
|---|---|
| MainCtrl to CtrlSrv | `0xFF822FCC` sends MPU `0x72` before the stock key map posts event 8 for class `0xA2`. GuiMainTask translates event 8 to `0x810` and calls the CtrlSrv queue send at `0xFF90F0F4`. |
| CtrlSrv observer | The initialization block at `0xFF90FC74`–`0xFF90FC80` writes the factory callback `0xFF90FE94` to RAM `0x13C4C`. The normal worker at `0xFF90F424` calls it with the command in r0 and its third message word in r1. The observer returns the factory value 1 for every command. It uses `0xFF90FB80` to publish the replacement when the slot contains the factory callback. The compare and store run with the IRQ mask saved and restored by `0xFFB219E8` and `0xFFB219F4`. The other slots at `0x13C50` and `0x13C54` serve queue coalescing and overflow. |
| Hold and stock routing | A zero result at `0xFF90F43C` skips the queue checks. A nonzero result reaches the Canon hold byte `0x597C` before stock dispatch via `0xFF90F5A8` → `0xFF90FDC4` → `0xFF90ECA4`. The observer declines to open during a hold. Canon's IDLE controller `0xFF8249E8` falls through for `0x810`. Playback's `0xFF82D6A8` uses it to start its jump dialog. |
| Window lifetime | The IDLE setup at `0xFF8251F0`–`0xFF825224` creates a background window with callback `0xFF825D18`, publishes the handle at `0x1EA0`, and shows it. Canon's create `0xFF92FD38(x, y, w, h, draw, user)` allocates 48 bytes, then links a hidden window. Show `0xFF930130(win)` makes it visible and enters the compositor. Delete `0xFF92F0DC(win)` redraws the covered area, unlinks, then frees the supplied handle. The head and tail are `0x5C48` and `0x5C4C`, the window type tag is `0x5C50`, and the lock is `0x5C54`. The link at `window+0x2C` leads toward the tail. Canon's IDLE teardown deletes its own background at `0xFF825894`. |
| Ownership and pixels | The guest requires Canon's IDLE mode word `0x1E90` to be zero, the traced background window to be alone under it, and `0x5C74` (redraw suppression) and `0x5C2C` (geometry flag) clear. It draws only in its own `gui_redraw` callback with the published task/window and matching geometry. It acquires/releases the context using `0xFF92923C`/`0xFF929288`. The 192×48 panel uses the live palette, draws no more than one dirty row between guard checks, and lets Canon recompose on close. |
| LCD policy | `0xFF8496F4` and `0xFF849740` request the stock display paths. `0xFFA14C14`/`0xFFA14C30` publish the request at `0x8E78`; `0xFFA13FDC`/`0xFFA14200` manage `0x8D68` during device transitions. Both words must be 1. These are software states. The guest leaves LCD wake, sleep, the power task, and palette programming to Canon. |

The stock MPU `0x82` path calls the display request at `0xFF81DAE4` and
the capture reset at `0xFF81DAE8` next. The checks use both stock calls
and supply the logical on state that the display worker publishes. This
supports the combined eligibility guards offline, with physical timing
still unmeasured.

## Capture and shutdown policy

- `0xFF816A08` creates `CaptureEventFlag` with bits `0x10C` and publishes the handle
  at `0x286E0`. Canon's `0xFF816B70` clears bit 2 and sets bit 1. Its trigger at
  `0xFF816B98` clears bit 1 and sets bit 2. The two capture workers clear their
  completion bits through `0xFF816C08`. The kernel getter `0xFFB151B8` validates
  object type 5, copies its bits from offset 8 under the kernel critical section,
  and returns. It does not wait on or write the flag. The prototype admits the
  conservative low nibble `0xD`. It parks the guest display when the sample changes
  or fails and frees the window during a later idle step. Priority remains with
  Canon's SCap and storage tasks. This sample does not certify exposure or CF
  recording completion across all shooting modes.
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
python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/normal_input_check.py /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/verify_native_gui.py /path/to/item1_MAIN_FIRMWARE.bin
```

The real MainCtrl/GuiMainTask translation, CtrlSrv dispatch slice, IDLE/playback
command paths, window create/show/delete, compositor and flag transitions execute
under Unicorn, along with the real IRQ mask routines and millisecond-to-tick
conversion. The test supplies queue, scheduler, allocator, semaphore,
device-output and stock-pixel boundaries. The ROM mapping is read/execute.
Ten scenario groups pass with eleven rejected controls. The fixture builds
twice to 3,359 bytes, with a 3,392-byte image span including zeroed state.
SHA-256 `879ad713ea070ac8565a25c46edcd554329929ca64913c7f803bda145e8c987a`.

R-78 remains open for camera use. Qualification needs a physical stock shooting
state in which the rear LCD is already on, the actual LCD geometry and palette,
and timing and stack headroom through stock captures, CF recording and shutdown.
Flag transitions between samples and window-manager reuse of the same lock and
tag fall outside these checks. Canon's window creation path calls
`AllocateMemory` at `0xFFB1E6B0`. Allocation failure reaches Canon's fatal
handler at `0xFFB1E270`, and the caller starts writing the record at
`0xFF92FDB0` without checking for NULL. The checker supplies a successful
application-heap allocation and exercises the window-lock failure path.
Heap headroom or a safe allocation-failure path remains a prerequisite for
camera use. The panel keeps no CF work or shutdown cleanup. Route B and the
release gates still require their existing evidence.
