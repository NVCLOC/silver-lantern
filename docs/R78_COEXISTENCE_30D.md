# EOS 30D R-78 coexistence prototype

**Status:** [SRC] [RE] [EMU], EOS 30D 1.0.6, offline. Base `4c8408f`.
The first menu is a read-only status panel. JUMP toggles it when Canon is in its
shooting screen, the LCD is already on, and the stock guards below allow it.
Canon continues to handle JUMP in playback and owns all other controls.
A Canon command or observed loss of the eligible state dismisses the panel.

`runtime/sl_r78_30d.c` is built by `tools/r78_check.py` as a standalone ARM
fixture. Its sole entry point is a step for a low-priority private task. The
fixture has no camera loader. The existing startup, autoload and FIR build
inputs and release records do not acquire this entry point.

## Input and display

The 30D 1.0.6 main image starts at `0xFF810000`. Its SHA-256 is
`0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3`.
The command path continues beyond the ROM jump table in the startup review:

| Boundary | EOS 30D evidence and use |
|---|---|
| MainCtrl to CtrlSrv | `0xFF822FCC` sends MPU `0x72` before the stock key map posts event 8 for class `0xA2`. GuiMainTask translates event 8 to `0x810` and calls the CtrlSrv queue send at `0xFF90F0F4`. |
| CtrlSrv observer | `0xFF90FC74` initializes RAM `0x13C4C` with the factory callback `0xFF90FE94`, which returns 1. `0xFF90FB80` sets the slot. The normal worker at `0xFF90F424` calls it with the command in r0 and its third message word in r1. The observer uses the factory return value for every command. The other slots `0x13C50` and `0x13C54` are used during queue coalescing and overflow. |
| Hold and stock routing | A zero result at `0xFF90F43C` skips the queue checks. A nonzero result reaches the Canon hold byte `0x597C` before stock dispatch via `0xFF90F5A8` → `0xFF90FDC4` → `0xFF90ECA4`. The observer declines to open during a hold. Canon's IDLE controller `0xFF8249E8` falls through for `0x810`. Playback's `0xFF82D6A8` uses it to start its jump dialog. |
| Window lifetime | The IDLE setup at `0xFF8251F0`–`0xFF825224` creates a background window with callback `0xFF825D18`, publishes the handle at `0x1EA0`, and shows it. Canon's create `0xFF92FD38(x, y, w, h, draw, user)` allocates 48 bytes, then links a hidden window. Show `0xFF930130(win)` makes it visible and enters the compositor. Delete `0xFF92F0DC(win)` redraws the covered area, unlinks, then frees its own handle. The list head/tail are `0x5C48`/`0x5C4C`, generation marker `0x5C50` and lock `0x5C54`. The link at `window+0x2C` leads toward the tail. |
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
- A stock prefilter replacement or changed GUI identity retires the fixture.
  An opening that loses its display check during allocation cannot show the
  guest panel. The draw callback publishes a lost generation so even a capture
  observed solely inside the callback dismisses it. A failed ordinary window
  deletion retains its handle for retry. While capture excludes deletion,
  pixels already shown can remain until Canon repaints or the task deletes
  its window after the idle sample returns.

## Reproduction and boundaries

From WSL with ARM GCC 13.2.1, Capstone and Unicorn:

```sh
python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
```

The real MainCtrl/GuiMainTask translation, CtrlSrv dispatch slice, IDLE/playback
command paths, window create/show/delete, compositor and flag transitions execute
under Unicorn. The test supplies queue, allocator, semaphore, device-output and
stock-pixel boundaries. The ROM mapping is read/execute. Seven scenario groups pass
with eight rejected controls. The fixture builds twice to 3,175 bytes, with a
3,212-byte image span including zeroed state. SHA-256
`85abcb9eae3e78b038cf59af1e28ec96c3dad2913e0b8e2fbbbde59015328e73`.

R-78 remains open for camera use. The stock LCD-off case, transient event-flag
states between observations, stacking during stock modal transitions, the LCD and
palette on the actual camera, allocator pressure, full guest-task latency, and
shooting/shutdown timing need qualification. This fixture introduces no capture or
power hook, and provides no evidence for a future CF storage interlock. Route-B
loading, the photographic runtime, and package gates retain their existing criteria.
