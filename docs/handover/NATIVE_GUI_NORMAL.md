# Normal-operation GUI services — EOS 30D 1.0.6

**Status:** `[RE]` `[SRC]` `[HOST]` `[EMU]` offline only. No firmware change, no candidate
deployment, no camera access.
**Date:** 2026-12-01
**Evidence:** `tools/verify_native_gui.py` (19 checks, 11/11 mutation controls) against
Canon's 1.0.6 `MAIN_FIRMWARE`; `runtime/sl_30d.c`, `runtime/sl_30d_emu.c`,
`runtime/test_30d.c` (234 checks, 15/15 adapter mutants).
**Related:** `docs/handover/NATIVE_DISPLAY.md` (the flasher GUI, same library),
`docs/COEXISTENCE_ARCHITECTURE.md` §3 (R3 GUI ownership), `RESEARCH.md` §4f/§4g,
`docs/PLATFORM_ADAPTER_30D.md`.

## 1. Question and inputs

`NATIVE_DISPLAY.md` answered what the **flasher** (updater/FIR) can draw with. This work
answers the same question for **normal operation**: when Canon's own application is running,
what display context exists, how long it lives, what a 4-bit pixel means, and what a guest
must do to draw without stealing Canon's screen.

| Input | Path (local, git-ignored) | Size | SHA-256 |
|---|---|---:|---|
| 1.0.6 `MAIN_FIRMWARE` (ROM at `0xFF810000`) | `artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin` | 3,499,456 B | `0eb3bf7f…88e3` |

Reproduce (WSL, from the repository root; needs `capstone` 5.x and `unicorn` 2.x, both hard
requirements):

```sh
python3 tools/verify_native_gui.py \
    artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin
```

## 2. The GUI library is the same code, linked into the application

The main firmware contains the same GUI core as the flasher. The low-level functions are
byte-identical up to a link offset; the higher-level window code is the same model with
different literal addresses. The RAM globals are what change:

| Meaning | Flasher `[RE]` | Main firmware `[RE]` |
|---|---:|---:|
| `*GUI_MAGIC` (expected `ctx[0]`) | `0x2C10` | **`0x5C18`** |
| `*GUI_FLAG` (subsample/halving) | `0x2C24` | **`0x5C2C`** |
| `*GUI_CTX_PTR` | `0x2C2C` | **`0x5C34`** |
| `*GUI_WIN` (current window, 7 idle) | `0x2C50` | **`0x5C58`** |
| `*GUI_TASK` (GUI task id, 7 idle) | `0x2C54` | **`0x5C5C`** |
| `*GUI_COLOR_MAGIC` | `0x2C70` | **`0x5C78`** |

Function addresses used below are normal-operation (`MAIN_FIRMWARE`) addresses:

| Function | Address | Role |
|---|---:|---|
| `GCTX_CHECK` | `0xFF92923C` | alignment + `ctx[0]==*0x5C18` + lock `ctx+0x14` |
| `GCTX_RELEASE` | `0xFF929288` | release `ctx+0x14` |
| `clip_set` | `0xFF928A3C` | clamp requested rect to `ctx+8/+0xC`, store `ctx+0x1C..+0x28` |
| `clip_restore` | `0xFF928AE0` | restore the full-context clip |
| `clip_intersect` | `0xFF929654` | intersect a rect with the current clip |
| `low_box_fill` | `0xFF926070` | clip, validate, dispatch a rectangle fill |
| fast fill (nibble) | `0xFF926CB0` | packed 4bpp row writes, palette lookup |
| `box_fill` | `0xFF9303A4` | guarded, window-local rectangle fill |
| `gui_redraw` | `0xFF9309BC` | publish context, clip, callback, restore |
| YUV palette setter | `0xFFA1173C` | `SetYUVPaletteToDisplayDevice` (16 × 4 B) |
| RGB palette setter | `0xFFA119B0` | `SetRGBPaletteToDisplayDevice` (16 × 4 B) |
| palette working copy | `0x1B908` | 16 × 4 B `{flag,Y,U,V}` |
| RGB staging table | `0x1B948` | 16 × 4 B `{flag,R,G,B}` |

## 3. Display context lifetime `[RE]` `[EMU]`

`gui_redraw(win, x, y, w, h)` is the only origin of a draw context:

1. `*0x5C58 = win`; then `*0x5C5C = taskIdSelf()`.
2. It intersects the dirty rectangle with the window, calls `clip_set(ctx, ...)`.
3. It calls `win->draw(win, win->user, x-win.x, y-win.y, w, h)` indirectly through
   `ldr pc, [win, #0x20]`.
4. It calls `clip_restore`, then writes **7** to both `*0x5C58` and `*0x5C5C`.

The draw callback is the only time the context is valid. Outside it:

- `*GUI_WIN == 7` and `*GUI_TASK == 7`;
- `box_fill` compares `taskIdSelf()` with `*0x5C5C` and the window argument with `*0x5C58`,
  and returns **`0xD`** without drawing on either mismatch;
- `GCTX_CHECK` additionally requires `ctx[0] == *0x5C18` and acquires `ctx+0x14`.

Emulation confirms both halves (`verify_native_gui.py` E1/E2): inside the callback the
callback receives `(10, 10, 50, 15)` for a redraw at `(30,20,50,15)` in a window at `(20,10)`,
the clip is the redraw rectangle, and the published globals are the window/task; after
return the globals are `7`, the clip is full, and the same `box_fill` call returns `0xD` with
no low fill. Restoring the two globals makes the identical call draw again (the paired
control).

Because `GuiMainTask` has a lower priority number than a guest task, the window can be taken
back **inside** a guest frame (`COEXISTENCE_ARCHITECTURE.md` R3.9). A guest must therefore
re-check ownership before each row, not once per frame.

## 4. Palette interpretation `[RE]` `[EMU]`

A 4-bit pixel is **not** a luminance. It is an index into a live 16-entry palette:

- The fast fill computes `idx = colour & 0xF`, reads the 64-byte table at `0x1B908`
  (`ldrb r2, [r4, r3, lsl #2]`), and uses that entry to choose the write path.
- `SetYUVPaletteToDisplayDevice 0xFFA1173C` copies 64 bytes (`mov r2, #0x40`, `memcpy`)
  into `0x1B908` and projects each entry to RGB in `0x1B948`.
- `SetRGBPaletteToDisplayDevice 0xFFA119B0` copies 64 bytes into `0x1B948` and converts each
  entry to YUV in `0x1B908`.
- Entry layout is 4 bytes. For the RGB setter: `{flag, R, G, B}`. For the stored YUV table:
  `{flag, Y, U, V}`. U and V are signed chroma around `0x80`.
- The conversion is real code, not a model. Emulating the RGB setter with
  `{flag,R,G,B}` inputs produces the BT.601 results below; the YUV setter projects them
  back (`verify_native_gui.py` E9/E10):

| Input | Y | U | V | projected R,G,B |
|---|---:|---:|---:|---|
| black `(0,0,0)` | 0 | 128 | 128 | 0,0,0 |
| white `(255,255,255)` | 255 | 128 | 128 | 255,255,255 |
| red `(255,0,0)` | 76 | 85 | 255 | 254,0,0 |
| green `(0,255,0)` | 150 | 44 | 21 | 0,255,1 |
| blue `(0,0,255)` | 29 | 255 | 108 | 0,0,255 |

**What is not established:** the *values* Canon loads at boot. They are runtime data
programmed through those setters, not firmware constants; the two 16-level grey ramps in
the image (`0xFFB0BE48`, `0xFF87AEB8`) are plausible YUV palettes but nothing in the image
binds either to the GUI. The adapter therefore takes the live palette from the service on
every frame and maps RGB888 to the nearest entry. It never invents a palette, and it makes
no claim about on-camera colour until the real table is observed.

## 5. Ownership requirements

The guest owns a **window**, never the screen. The rules below are the ones the adapter
enforces; each is derived from the traces above.

| # | Rule | Evidence |
|---|---|---|
| O1 | Draw only inside a `gui_redraw` callback, for the window that callback names. | `*0x5C58`/`*0x5C5C` are set and cleared around the callback; guarded primitives check both. |
| O2 | Never keep the `GUI_CTX` pointer, framebuffer pointer or palette pointer after returning. | The context is only valid for that callback; `*GUI_CTX_PTR` is Canon-owned. |
| O3 | Clip every rectangle to the window ∩ context ∩ LCD. | `box_fill` translates and `low_box_fill` clips; the raw fast fill does **not** clip and faults past the buffer (E8). |
| O4 | Re-check ownership before each row; stop on loss and report it. | `GuiMainTask` preempts mid-frame (R3.9). |
| O5 | Release the GUI lock on every path, including a refused or lost frame. | `GCTX_CHECK`/`GCTX_RELEASE` pair. |
| O6 | Do not restore Canon's pixels yourself. Canon's next `gui_redraw` repaints the stock window from its own callback. | `gui_redraw` sets the clip and calls the window callback; the stock callback is unchanged. |

O6 is why a partial guest frame is acceptable: the next stock redraw overwrites it, and the
host harness proves both that the pixels are replaced and that nothing else restores them
(the control).

## 6. Adapter mapping (`runtime/sl_30d.c`)

The display service now reports one draw callback, not a bare framebuffer:

```c
typedef struct {
    uint8_t *fb; int stride; int width, height;
    int x, y, w, h;                       /* current window */
    uint8_t palette[16 * 3];              /* live index -> RGB888 */
    uint32_t generation;
} sl_30d_view_t;
```

`display_begin` returns `SL_ERR_BUSY` outside a callback or for a non-current window;
`display_owned` is called before every row; `display_end` always releases. The adapter:

- validates the context (`320x240`, stride 320) and the requested frame;
- rejects a rect outside the context/LCD before taking the context;
- clips the rect to the window (a rect fully outside is `SL_OK` and draws nothing);
- maps each pixel to the nearest palette entry with `2R+5G+1B`, ties to the lower index;
- stops and returns `SL_ERR_BUSY` if `display_owned` says the window is gone, leaving the
  partial frame to Canon's stock redraw;
- keeps no pointer or pixel between frames.

The **callback-side** half for the canonical GUI is `runtime/sl_gui_d30.c`
(`docs/GUI_DISPLAY_30D.md`): it is called from the window's draw callback, renders the
portable GUI through the same packed-4bpp mapping, refuses while Canon captures, gates on the
single display authority and per-row ownership, and on close leaves the repaint to Canon.
Installing that callback and creating a window are not in the evidence and are fail-closed.

## 7. Verification

`python3 tools/verify_native_gui.py <image>` — **PASS, 19/19 checks, 11/11 controls
rejected**:

- Structural: GCTX magic/lock; `gui_redraw` publish/clear/clip/callback; `box_fill` guard and
  origin translation; fast-fill packed addressing and `colour&0xF` palette index;
  `clip_set`/`clip_restore` fields; `low_box_fill` flag/clip; both palette setters and their
  strings; GCTX is not a guarded primitive; no forbidden instructions.
- Emulated: callback dispatch and context lifetime; context loss; window translation and
  wrong task/window refusal; clip intersection (inside/partial/outside); packed geometry and
  stride mutation; odd-edge RMW; palette-index selection; out-of-bounds guard-page fault;
  RGB→YUV and YUV→RGB conversion.
- Controls: one-word mutations of each structural fact; guard removal; uniform palette;
  forced U=0x80. Each is rejected, i.e. the corresponding check fails.

Adapter regression (`runtime/`):

```
make test       test_runtime 224 + test_30d 234, 0 failed
make controls   11/11 runtime and 15/15 adapter mutants rejected
make arm        armv5te; stack gate OK (<= 1024 B), libc gate OK
make arm-run    ARM JPEGs identical to host
make coexist    26/26, and the armv5te build under qemu-arm
```

The adapter's new tests cover: window clipping including a fully clipped frame and a
right/bottom edge; palette-driven indices with a grey-ramp control; ownership loss after two
rows with no further writes; refusal after Canon takes the display; and stock restoration
compared byte-for-byte with the pristine screen, with a negative control in which nothing
restores it.

## 8. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every address and global is in the 30D 1.0.6 main image; the palette conversion and pixel path are real code under Unicorn. |
| 2 | Identities, addresses, register meanings traced | **Pass.** Re-derived on each run; a moved word fails the check or its control. |
| 3 | Related-model carry-over labelled | **Pass.** None used. The flasher comparison is the same 30D image family, and only as corroboration; every used address is from the normal firmware. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** The adapter does 16-entry nearest-colour per pixel; no frame-rate claim is made and no measurement exists. |
| 5 | Reversibility / brick safety | **Pass.** Host/RAM emulation only; no camera, flash, card or NVRAM write. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real main-firmware code under Unicorn and the real adapter/runtime; the *emulated body* (window, palette, stock screen) is labelled, so no tag above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[SRC]`/`[HOST]`/`[EMU]`; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

## 9. Open questions

- The real default palette (and whether it is grey) is Canon runtime data; it must be read
  on hardware before any colour claim.
- No callback in `GuiMainTask` has been executed by SL on a camera. Window sizes, dirty
  rectangles, task/stack headroom and the cost of a full-window nearest-colour blit are
  unmeasured (R-24, R-26).
- `GuiMainTask`'s exact preemption behaviour and how often a guest window is redrawn are
  modelled, not observed (R-27).
- `*0x5C2C` (`GUI_FLAG`) halving is proven for the flasher's low fill; the normal firmware
  path is structurally identical but not exercised with the flag set.
- Other colour-object types and the semantics of per-entry flag/alpha are not decoded.
