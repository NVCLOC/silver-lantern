# Native GUI in the EOS 30D volatile diagnostic context

**Status:** `[SRC]` `[HOST]` assessment and offline preview. No camera access, no firmware
change, no deployment, no persistent modification. The canonical GUI implementation in
`gui/` is reused unchanged; the preview drives it through a host model of only the display
surface already evidenced in the 30D flasher context.

**Date:** 2026-12-01
**Related:** `docs/CFW_DISPLAY_POC.md`, `docs/SL_TEXT.md`, `docs/SL_INPUT.md`,
`docs/handover/NATIVE_DISPLAY.md`, `docs/PLATFORM_ADAPTER_30D.md`,
`docs/VOLATILE_COEXISTENCE.md`, `docs/GUI_COEXISTENCE.md`, `RISK_REGISTER.md` R-26–R-29.

## 1. Answer

| Question | Answer |
|---|---|
| Can the canonical native Silver Lantern GUI run in the demonstrated volatile diagnostic context **without changes**? | **No.** Six dependencies are missing or mismatched: a C library formatter/string layer, one libgcc divide helper, a BACK event, a display surface that fits 320×240, an RGB→Canon colour mapping, and a measured stack/geometry. |
| Can its **model and renderer core** be hosted there after bounded adaptation? | **Conditionally yes, offline only.** The model is 2,664 B of state on ARM; the renderer needs no framebuffer and can express every pixel through the one evidenced rectangle fill. A full interactive build is 48,591 B of code, read-only data and state (45,927 B + 2,664 B) plus ~2.4 KB of stack, before a C-library substitute. |
| Can it run alongside Canon's normal shooting application? | **No known path.** That is the separate, blocked concurrent-coexistence problem (R-14, R-20); this preview says nothing about it. |
| Is anything deployed or persisted? | **No.** All work is host-side. The preview writes PPM/PNG files in the repository only. |

The distinction is important: the diagnostic context is a **guest of Canon's firmware-update
session**, not normal camera operation. A diagnostic-context result would not establish
normal-operation coexistence.

## 2. The environment being assessed `[RE]` `[EMU]` `[EXEC]` `[FEAT]`

Facts below are the ones already established in this repository; no new camera fact is
introduced.

| Property | Demonstrated environment | Evidence |
|---|---|---|
| Session | Canon's 1.0.6 flasher runs the MPU-supervised update session; it loads at `0x800000`, its code starts at `0x800030`. Every write-free SL build keeps the flasher as session owner. | `[RE]` `docs/CFW_DISPLAY_POC.md` §1; `[EXEC]` CFW and SL text |
| Execution | The bootloader copies the whole FIR into RAM through its last byte. Appended guest code at `0x904A00` executed; code above `0x900000` is already reached by Canon (`0x8010E0: bl 0x900178`). Guest variables in the blob are writable. | `[RE]` `docs/SL_TEXT.md` §3; `[EXEC]` SL text |
| Draw context | Canon calls a window's draw callback as `cb(win, user, x, y, w, h)` with window-local coordinates, after setting the current win/task and the clip. Guarded primitives return `0xD` outside that context. | `[RE]` `docs/handover/NATIVE_DISPLAY.md` §3 |
| Display surface | The write-free error dialog is a `0x230 × 0xC8` = **560 × 200** window. Its callback's redraw rectangle was reported on hardware as `000,000 230x0C8` (operator report; the LCD photo is pending). | `[RE]` `docs/CFW_DISPLAY_POC.md`; `[EXEC]` SL text line 3 |
| Fill primitive | `box_fill 0x88BD24(win, x, y, w, h, color)` is a guarded, window-local, clipped rectangle fill. | `[RE]` `[EMU]` `NATIVE_DISPLAY.md` §4.1, §9 |
| Pixel storage | Packed 4bpp, two pixels per byte; even x = low nibble, odd x = high nibble; row pitch `stride>>1`; odd-edge read-modify-write. Buffer base is `GUI_CTX+0x10`, stride `+0x04`, width `+0x08`, height `+0x0C`, lock `+0x14`. | `[RE]` `[EMU]` `NATIVE_DISPLAY.md` §6.1–6.2 |
| Colour | The fill takes a Canon colour object. Only the solid type=2/subtype=1 byte path is characterised; nibble→visible colour is **not** known. | `[RE]` `[EMU]` `NATIVE_DISPLAY.md` §6.3, §10; R-26 |
| Input | MPU key classes `0xA0–0xBF` reach one callback. The Quick Control Dial is `0xAA` (CW `01` → DOWN, CCW `FF` → UP); SET is `0xA6`. MENU and the Main Dial produce no message in this context. | `[RE]` `[EMU]` `docs/SL_INPUT.md` §1, §3; `[EXEC]` `[FEAT]` 2026-11-30 |
| Memory | No allocator is available. The flasher's `.data`/`.bss`/heap/stacks sit below `0x200000`; guest code/data live in the tail of the loaded FIR. The message task has a 4,096 B stack; SL's input path used 136 B, and Canon's share is not bounded offline. | `[RE]` `docs/SL_TEXT.md` §3; `docs/SL_INPUT.md` §9 |
| Storage | The updater context has no filesystem, CF driver or `A:` device. Every file entry point is unsupported. | `[RE]` `docs/PLATFORM_ADAPTER_30D.md` §2; R-23 |
| Timing | The adapter/contract exposes no tick or sleep service. The flasher is a VxWorks kernel and may provide `taskDelay`, but no entry point is traced or claimed for the guest. | `[RE]` `docs/PLATFORM_ADAPTER_30D.md` §4 |
| Exit | The power switch sends MPU `TERMINATE`; Canon's message task sends `COM_CMD_SHUT_DOWN`; the MPU powers off. Stock photography resumes only on the next power-on, without SL in RAM. | `[RE]` `[EMU]` `docs/VOLATILE_COEXISTENCE.md` P6, P9 |

### 2.1 A geometry caveat found by this assessment

The adapter in `runtime/sl_30d.c` hard-codes a 320×240 LCD with stride 320 (38,400 B). That
matches the documented "2.5-inch 230k panel, same as 5D Classic" (`HARDWARE_MAP.md` §1,
`[DOC]`), but the **actual 30D GUI_CTX width/height/stride values have not been measured**,
and the only hardware-reported draw rectangle is 560×200. A 560-wide, 200-high window is not
a 320×240 buffer. Either the flasher's GUI coordinate space is not the panel raster, or the
window is clipped/positioned inside a larger space; both are consistent with the evidence,
and the documentation does not decide between them.

Consequences:

- 320×240 is used in this report as the GUI's own logical size and as a **conservative
  placement model**, not as a proven 30D framebuffer geometry.
- The preview therefore draws the 320×240 GUI 1:1 into the evidenced 560×200 window. It does
  not invent a scale factor; scaling is not an evidenced behaviour.
- Any on-camera adapter must read `GUI_CTX+0x08/+0x0C` and use them, rather than accepting
  the 320×240 constants on faith (new R-28).

## 3. Canonical GUI and its measured footprint

### 3.1 Reused implementation

| File | Role |
|---|---|
| `gui/sl_gui.h` | Public model, event, backend and memory-report API |
| `gui/sl_gui_model.c` | Screens, settings, capability gates, help text, navigation |
| `gui/sl_gui_render.c` | Deterministic 320×240 renderer; optional RGB888 span backend |

The renderer's contract is exactly what a constrained display needs: it clips to the
320×240 logical field and calls `fill_rect` for every solid rectangle; `blit_span` is
optional. If `blit_span` is absent, `be_blit_span` falls back to one `fill_rect` per pixel
(`sl_gui_render.c`). It does not require a full framebuffer. The model has no heap, no
file I/O, no timing and no camera calls.

### 3.2 Measured ARM footprint

Toolchain: `arm-none-eabi-gcc 13.2.1`, `-march=armv5t -mfloat-abi=soft -std=c99 -O2`
(the flasher-safe instruction set used by `payload/text/`). Host figures are 64-bit and are
listed only where the distinction matters.

| Item | ARM bytes | Notes |
|---|---:|---|
| Reachable interactive image (model + renderer, `--gc-sections`) | **48,591** | 27,604 `.text` + 18,323 `.rodata` + 2,664 `.bss` |
| — of which static/read-only | 45,927 | includes font (665), icons (576), strings/help |
| Whole-object text+rodata without GC | 47,351 | upper bound before dead-code removal |
| `sl_gui_app_t` state | **2,664** | one instance; host `sizeof` is 4,544 due to 8-byte pointers |
| Worst render stack chain | **2,304** | declared in `sl_gui_memory_report()`; measured chain 2,264 B |
| Event-handling frame | 96 | `sl_gui_handle_event` |
| RGB888 framebuffer | 230,400 | **not required**; host reference only |
| Packed 4bpp 320×240 surface | 38,400 | Canon-owned in this context, not GUI-owned |
| Packed 4bpp 560×200 surface | 56,000 | the evidenced diagnostic window, Canon-owned |

The GUI-owned minimum is therefore **2,664 B state + ~2,400 B peak stack**, with no heap and
no framebuffer. The static image (~48.6 KB) is the dominant cost; at the proven guest-blob
address `0x904A00` it would extend the FIR from about 1.07 MB to about 1.12 MB, which is
inside the FIR sizes already accepted by this bootloader (392 B to 4.7 MB observed).
That is a diagnostic-context statement only: it is **six times** the resident runtime's
8 KB image reserve (R-24) and does not make the resident runtime viable.

### 3.3 Reachable external dependencies

`arm-none-eabi-nm -u` on the interactive ARM link:

| Symbol | Why it is reachable | Status in the diagnostic context |
|---|---|---|
| `snprintf` | Status strings, labels, help wrapping, value formatting | No guest-side stdio and no pinned flasher entry point; a bounded internal formatter is required |
| `strlen`, `strcmp` | Text measurement and item lookup | Not linked or pinned; can be internal (~small) |
| `memcpy`, `memset` | State init and copies | Not linked or pinned; can be internal (~small) |
| `__aeabi_idivmod` | `%` wraps in home/tile navigation and diagram math | No libgcc in the payload link; replace with conditional wrap or link the helper deliberately |
| `malloc`, `free`, `fopen`, `fclose`, `fwrite`, `fprintf` | Only `sl_gui_write_ppm` / `sl_gui_render_ppm`, host-only helpers | Dropped by `--gc-sections`; not reachable from `sl_gui_render` |
| `sqrt` / VFP | The ellipse helper is defined but never called; no float is emitted | Not a dependency of the reachable renderer |

No floating-point or VFP instruction is emitted in the reachable image. No heap allocation
occurs in the model or render path.

## 4. Compatibility by axis

| Axis | Result | Evidence and consequence |
|---|---|---|
| Code load / execution | **Compatible in principle** | Appended guest blob at `0x904A00` ran `[EXEC]`; 48.6 KB is larger than any blob exercised, but the loader copies the whole file `[RE]`. Needs a new link address and an M1 review. |
| Static memory | **Conditional** | 48.6 KB fits a diagnostic FIR (~1.12 MB), not the 8 KB resident reserve. No allocation is required. |
| Dynamic memory | **Compatible** | One `sl_gui_app_t` (2,664 B) plus caller-owned stack; no heap. |
| Stack | **Unproven / risky** | Render chain 2,304 B on a 4,096 B message-task stack whose Canon baseline is not bounded (R-16); SL text used only 136 B. A 2.3 KB addition is material. |
| Display call shape | **Compatible** | `fill_rect` maps to `box_fill(win,x,y,w,h,color)`; the renderer's per-pixel fallback removes the need for an RGB span primitive. |
| Display geometry | **Not compatible 1:1** | The GUI is 320×240; the evidenced window is 560×200. Rendering 1:1 clips rows 200–239 (the whole footer, 2–3 px of the third home row, the bottom of detail help) and leaves columns 320–559 unwritten. A 320×240 window or a layout variant is required. |
| Display colour | **Unproven** | Only a solid Canon colour object is characterised; RGB→object mapping and nibble→visible colour are not. The preview uses the adapter's luma convention; it cannot prove on-camera colour (R-26). |
| Input events | **Partial: 3 of 4** | UP, DOWN and SET are hardware-evidenced. BACK (MENU) is absent (R-17). The canonical state machine cannot leave a tile or detail screen without BACK; this is demonstrated by the preview check. |
| Storage | **Unsupported** | No filesystem. Profile/config persistence and develop/action items cannot work; the model already marks them host-only. |
| Timing | **Not exposed** | No tick/msleep in the existing contract; the VxWorks flasher may offer `taskDelay`, but it is untraced. The GUI is static per input event; no animation, repeat or debounce. |
| Live View / RAW / exposure | **Unsupported** | Capability-gated in the model; not connected. |
| Normal coexistence | **Blocked** | Requires an MPU session resume Canon does not define (R-14, R-20), a functional resident runtime, display arbitration and storage. |
| Performance | **Unmeasured on camera** | A home redraw makes 3,183 guarded fill calls (tile 2,795; detail 3,267) through Canon's lock/clip/colour path. Plausible for a menu redraw, but no camera timing exists. |

### 4.1 Display fit

The preview shows the consequence directly:

- The GUI's footer (y 210–239) is outside the 200-row window and is never drawn.
- The right 240 columns of the window are never written by a 320-wide render.
- The third home tile row ends at y≈202 and loses its bottom 2–3 px.
- Detail help is cut at row 200.

A 320×240 guest window would avoid the clip. `window_create 0x88B6B8` is `[RE]` (origin,
size and callback fields are proven), but creating a *new* window in the flasher session has
not been exercised on hardware. It is a candidate experiment, not an evidenced capability.
Changing the GUI layout to 320×200 is also possible but changes the canonical layout and
must be a deliberate variant.

### 4.2 Input fit

The model's navigation is a closed loop only with BACK:

```
Home --SET--> Tile --SET--> Detail
Home <--BACK-- Tile <--BACK-- Detail
```

With UP/DOWN/SET only, SET moves forward and never back. `diag_preview --check` runs 64
mixed UP/DOWN/SET events from both a tile and a detail screen and confirms the model never
returns to Home; the control shows that one BACK does return. This is a **functional
blocker for a menu**, not merely a cosmetic gap. Any solution (a second control, a
long-press, SET-on-Home, or a dedicated exit item) is a design change and needs its own
evidence; none is assumed here.

### 4.3 Unsupported services

| Service | Status in this context |
|---|---|
| File open/read/write/seek/read-at/sync/exists/remove | Unsupported: no filesystem, CF driver or `A:` device (`[RE]`, R-23). |
| Profile/config persistence | Unsupported: no file store; GUI state is volatile only. |
| Develop / action items | Cannot run: they need storage, camera frames or the engine pipeline. |
| Live View, frame acquisition, full-field preview | Unsupported: capability-gated off. |
| Still RAW capture, exposure information | Unsupported: capability-gated off. |
| MENU/BACK | Not delivered by the flasher key path (R-17). |
| Main Dial, shutter, PLAY/DELETE | Not delivered or not decoded in this context. |
| Tick, msleep, animation timing | Not exposed by the existing contract; untraced beyond that. |
| Heap allocation | Unsupported: no allocator; the GUI needs none. |
| C library / compiler runtime | No guest-side `snprintf`/string/`memcpy`; `__aeabi_idivmod` unresolved. |
| Display palette, RGB colour object creation | Unproven; only a solid Canon colour object is characterised. |
| Display ownership outside the draw callback | Not permitted; guarded primitives return `0xD`. |
| Stock menu / shooting coexistence | No known path; concurrent mode BLOCKED (R-14, R-20). |

## 5. Offline preview

### 5.1 Method

`gui/diag_preview.c` links the **canonical** `sl_gui_model.o` and `sl_gui_render.o` and
supplies one backend that models only the evidenced surface:

- 560×200 window, window-local coordinates, clipped to the window;
- packed 4bpp, even/low and odd/high nibbles, row pitch 280 B;
- `fill_rect` only; `blit_span = NULL`, so the renderer uses its per-pixel fallback;
- nibble = `(77R + 150G + 29B + 128) >> 8 >> 4` (the adapter's documented luma convention);
- untouched window bytes are `0x8`, so unused area is visibly grey.

The preview is a **host model**, not Canon emulation. It does not call `box_fill`; it calls a
C function with the same geometric contract. What it establishes is that the canonical GUI
can be expressed through that contract, and what the 320×240 surface does inside the
evidenced window.

The program renders three deterministic screens: Home, Emulsion settings, and Film Grain
help. It also checks:

| Check | Result |
|---|---|
| Even x writes the low nibble; odd x writes the high nibble | pass |
| Row pitch is `stride>>1` | pass |
| Row 200 and column 560 are rejected with no primitive call (negative controls) | pass |
| Last in-window pixel is accepted | pass |
| Render uses the per-pixel fill fallback (>1000 calls) | pass (3,183 for Home) |
| Columns 320–559 are never written | pass |
| Diagnostic surface equals the canonical RGB render, luma-quantised | pass |
| Render is deterministic across two runs | pass |
| UP/DOWN/SET alone cannot leave a tile or detail screen | pass |
| BACK returns from a tile (control) | pass |

`make diagnostic` runs 16 checks, 0 failed, then writes the images.

### 5.2 Images

![Home](evidence/gui_diag/00_home_diag.png)

![Emulsion](evidence/gui_diag/01_emulsion_tile_diag.png)

![Film Grain help](evidence/gui_diag/02_emulsion_grain_detail_diag.png)

Grey is the part of the 560×200 window the 320-wide GUI never writes. The visible bottom
cut is the 200-row window boundary. Colour is grey-scaled nibble value; the real palette is
unknown.

### 5.3 Reproduce

```
cd gui
make diagnostic          # 16 checks + PPM + PNG
make test                # canonical GUI: 279 + 636 checks
make cross               # ARM armv5te build
```

Preview hashes (SHA-256):

| File | SHA-256 |
|---|---|
| `gui/diag_preview.c` | `7f32e070aaada7872a06a2e037e14b9a074b57c976ca58d464d078a320d6c4fa` |
| `00_home_diag.ppm` | `8a2ac7ebcdf5a6b6d2437e47251081e20e00a3e073e36ce0f5339051313d7493` |
| `01_emulsion_tile_diag.ppm` | `58cdf579b2b677052ac81ab4af7c97e4c7bde7d58b2f0171face3b5ae01c19f6` |
| `02_emulsion_grain_detail_diag.ppm` | `5865e58ca43b7abe82fc4c73e1c2f5cb4aaeff89eb72ae2be3f5c22f59bbe4b8` |

### 5.4 What the preview does not prove

- It is not a camera render, does not execute Canon code, and cannot confirm geometry,
  palette, timing or stack behaviour.
- It assumes 1:1 placement in the window. A real adapter must read `GUI_CTX` bounds; scaling
  is not modelled.
- It quantises RGB to a 4-bit luma nibble. The real colour object mapping is unproven.
- It runs on the host with libc; it is not a freestanding build.

## 6. Diagnostic context versus normal-operation coexistence

| | Volatile diagnostic context | Normal operation |
|---|---|---|
| Firmware state | Canon's flasher runs the MPU update session; SL is a guest in RAM | Canon's main firmware and shooting application |
| Display | Canon's error-dialog window; one owner; no stock menu | Canon's shooting UI; display arbitration needed (host model only) |
| Input | Quick Control Dial and SET; no MENU/Main Dial/shutter | Full Canon controls, if the MPU resumes normal operation |
| Storage | None | CF/FAT expected for profiles, RAW, JPEG |
| Timing | None | Needed for preview, autofocus, exposure |
| Exit | Power-off through Canon's own MPU sequence; SL is gone | Would require an MPU session resume that Canon does not define |
| Evidence | `[EXEC]`/`[FEAT]` for text/input; `[RE]`/`[EMU]` for display | `[SRC]`/`[HOST]` models only; concurrent mode BLOCKED |

A successful diagnostic GUI would demonstrate the GUI **inside Canon's updater dialog**. It
would not demonstrate a resident menu, a shooting overlay, or coexistence with Canon's
photographic application. The repository's U05 remains BLOCKED.

## 7. Verdict and required work

**Verdict:** the canonical GUI is a viable *renderer/model core* for the evidenced diagnostic
surface, but it is **not operable as-is**. The blocking items, in order, are:

1. **Display fit.** 320×240 does not fit the 560×200 window; decide between a new 320×240
   window (`window_create` `[RE]`, unexercised) and a 320×200 layout variant.
2. **BACK.** Supply an evidenced way to return from tile/detail, or change the navigation so
   every screen is reachable with UP/DOWN/SET only.
3. **Freestanding support.** Replace `snprintf`/`strlen`/`strcmp`/`memcpy`/`memset` with
   bounded internal helpers, and remove the `%` libgcc dependency or link it deliberately.
4. **Stack.** Measure Canon's GUI/message-task stack baseline and prove the 2.3 KB render
   chain fits; the current 4,096 B budget is not enough evidence.
5. **Colour and geometry.** Measure `GUI_CTX` bounds/stride and the colour-object mapping in
   a write-free draw-callback probe; do not infer the 30D palette from the adapter.
6. **Timing.** Measure a full redraw (3,183 fill calls) before claiming an interactive menu.

None of these is attempted here. The next hardware step, if authorised, is a **write-free**
draw-callback probe that reports `GUI_CTX` bounds and one known colour, not a GUI
deployment. It needs the normal M1 review and the write-free FIR discipline.

## 8. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Display window, fill primitive and pixel packing are 30D 1.0.6 flasher facts; input is 30D hardware. The 320×240 panel size is `[DOC]`/related-model and is explicitly not used as proof of the GUI_CTX geometry (new R-28). |
| 2 | Firmware identities/addresses traced | **Pass.** No new address is used. The report cites existing traces (`0x88BD24`, `GUI_CTX` offsets, `0x904A00`, `0xAA`/`0xA6`). |
| 3 | Related-model compatibility labelled | **Pass.** The 5D panel note is labelled `[DOC]`; no 5D-only behaviour is carried to the 30D. |
| 4 | Performance estimates measured or labelled | **Pass.** Fill-call counts and code/stack sizes are measured; camera timing is explicitly unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Host-only; no firmware, CF, flash, NVRAM or bootflag access; no candidate built or deployed. |
| 6 | Tests exercise real behaviour | **Pass with scope.** The real canonical model and renderer run; the Canon surface is a labelled host model, not Canon code. Negative clip checks and the BACK dead-end check have controls. |
| 7 | Evidence tags match evidence | **Pass.** New claims are `[SRC]` `[HOST]`; no new `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

## 9. Files

- `gui/diag_preview.c` — preview and checks, reuses canonical GUI.
- `gui/Makefile` — `make diagnostic`.
- `tools/ppm_to_png.py` — standard-library PPM→PNG.
- `docs/evidence/gui_diag/` — three PPM/PNG previews.
- `RISK_REGISTER.md` R-28, R-29.
- `PROJECT_STATE.md`, `VERIFICATION.md` — status and evidence.
