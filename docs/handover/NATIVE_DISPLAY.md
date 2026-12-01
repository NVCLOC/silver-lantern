# Native Display Interface Investigation — EOS 30D 1.0.6

**Status:** `[RE]` + `[HOST]`/`[EMU]` offline verification only. No firmware modifications, no candidate deployment, no camera access.  
**Date:** 2026-12-01  
**Branch/worktree:** `research/native-display` / `C:/Users/Ari/.t3/worktrees/silver-lantern/research-native-display`  
**Scope:** Canon EOS 30D firmware 1.0.6 flasher GUI (updater/FIR context), using existing local firmware images and offline disassembly.

## 1. Inputs and reproducibility

| Input | Path (local) | Size | SHA-256 | Role |
|---|---|---:|---|---|
| Decrypted 1.0.6 FIR / flasher image | `artifacts/recovered_scratchpad/fw_dl/30d106.dec` | 4,737,149 B | `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f` | Primary RE image. File offset 0 maps to flasher RAM `0x800000` (`LOAD`). |
| Encrypted 1.0.6 FIR | `artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir` | 4,737,149 B | (not re-hashed here) | Container reference; decryption/keystream handled by existing tools. |

Reproducible offline verification (WSL/Linux, from worktree root):

```bash
python3 tools/verify_native_display.py /mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106.dec
```

The script performs structural disassembly checks and Unicorn emulation with positive and mutation-based negative controls. Missing `capstone`/`unicorn` dependencies are hard failures (no silent skip). It does **not** modify firmware, deploy candidates, or require camera access.

## 2. Executive summary

The 1.0.6 flasher GUI exposes guarded high-level drawing entry points that are callable only from the GUI task while the target window is the current draw window. Beyond text (`0x88BDB0`), the flasher contains a guarded box/fill primitive (`0x88BD24`) and additional guarded primitives including bitmap dispatch (`0x88BFCC -> 0x889C14/0x889D70`) and other shape/draw entry points (`0x88BE84`, `0x88BF20`, `0x88C208`) whose exact pixel semantics are only partially characterized here.

**Bounded rectangle rendering is feasible in principle** in the same flasher GUI draw-callback context already used by `sl_text`: `0x88BD24` is a bounded, window-local rectangle fill that translates coordinates by the window origin, clips through the GUI clip/context path, and reaches the low-level fill engine. This is `[RE]`/`[EMU]` evidence only; no camera `[EXEC]` claim is made.

## 3. GUI execution model and restrictions

### 3.1 Window/draw callback model (proven `[RE]`)

| Fact | Evidence | Status |
|---|---|---|
| `window_create` `0x88B6B8` allocates/stores window object; stores origin at `win+0x10/+0x14`, size at `win+0x18/+0x1C`, draw callback at `win+0x20`, user word at `win+0x24`. | Disassembly: stores at `0x88B730..0x88B754` include `[r4,#0x10]..[r4,#0x24]`. | Proven `[RE]` |
| `gui_redraw` `0x88C33C` sets `*0x2C50 = win` and `*0x2C54 = taskIdSelf()` before drawing; computes redraw rect clipped to window bounds; sets clip; calls callback indirectly as `ldr pc,[r7,#0x20]` with `(win, win->user, x-win_x, y-win_y, w, h)`; restores clip; clears globals to 7. | Disassembly: `0x88C344..0x88C374`, clip_set call `0x88C3FC -> 0x8899CC`, callback `0x88C424/0x88C428`, clip_restore `0x88C430 -> 0x889A70`, globals cleared `0x88C434..0x88C444`. | Proven `[RE]` |
| Callback return value is ignored by redraw path. | `0x88C428` indirect call followed by `ldr r0,[r5]`/`bl 0x889A70`; r0 not tested. | Proven `[RE]` |

### 3.2 GUI task/current-window guard (proven `[RE]`, `[EMU]`)

Guarded primitives call `taskIdSelf()` (`0x8C26B4`) and require:

- `taskIdSelf() == *GUI_TASK` (`*0x00002C54`)
- `*GUI_WIN == win` (`*0x00002C50`)

On guard failure, most observed primitives return `0xD` (`mov r0,#0xd; bne epilogue`). Exception observed: `0x88C208` has the same task/window checks but returns early without explicitly setting `0xD`. **Hypothesis/observation:** callers should treat guard failure as "not drawn / not in draw context", not depend on 0xD for all guarded entries.

Emulation (`verify_native_display.py`) confirms for `box_fill 0x88BD24`:

- positive: matching task+win reaches low fill (`0x887000`) — pass.
- negative: wrong task returns `0xD`, no low fill — pass.
- negative: wrong win returns `0xD`, no low fill — pass.

## 4. Available graphical drawing primitives beyond text

### 4.1 Guarded high-level primitives (flasher, 1.0.6)

| Address | Name (descriptive) | Guard | Observed low-level target | Args/evidence | Confidence |
|---:|---|---:|---|---|---|
| `0x88BD24` | `box_fill` | task+win, returns `0xD` | `0x887000` | 6 args: `(win, x, y, w, h, color/user)`. Adds window origin; passes `*GUI_CTX`. | Proven `[RE]` |
| `0x88BDB0` | `text_draw` | task+win, returns `0xD` | `0x887164` | 8 args: `(win, ctx/textctx, x, y, str, font, a7, a8)`. Known from `sl_text`. | Proven `[RE]` |
| `0x88BE84` | `prim_be84` | task+win, returns `0xD` | `0x889700` | 8+ stack args observed; window-origin translated; passes `*GUI_CTX`. Exact visual primitive not fully named. | Proven guard/target `[RE]`; semantics partial |
| `0x88BF20` | `prim_bf20` | task+win, returns `0xD` | `0x889868` | 10+ stack args observed. Exact visual primitive not fully named. | Proven guard/target `[RE]`; semantics partial |
| `0x88BFCC` | `bitmap_dispatch` | task+win, returns `0xD` | `0x889C14` or `0x889D70` | Dispatches on stack arg `r8` (sp+0x40): `r8==0 -> 0x889C14`, `r8==1 -> 0x889D70`; passes bitmap/color args. | Proven `[RE]` |
| `0x88C208` | `prim_c208` | task+win, early return (no `0xD`) | `0x889700` | Similar shape to prim_be84 but different stack layout and no explicit 0xD return. | Proven guard/target `[RE]`; semantics partial |

### 4.2 Low-level engine primitives (selected, not direct public GUI API)

| Address | Role | Evidence | Confidence |
|---:|---|---|---|
| `0x887000` | Low box/fill path | Reads `*0x2C24` flag; checks ctx via `0x88A1CC`; validates dims via `0x88A228`; clips via `0x88A5E4`; uses ctx+0x10 buffer; calls `0x8D9A00` and other helpers. | Proven `[RE]` |
| `0x887164` | Low text draw | Called by `0x88BDB0`. | Proven `[RE]` |
| `0x889700` | Low draw path used by prim_be84/c208 | Called by `0x88BE84`, `0x88C208`. | Proven call target `[RE]`; semantics partial |
| `0x889868` | Low draw path used by prim_bf20 | Called by `0x88BF20`. | Proven call target `[RE]`; semantics partial |
| `0x889C14` | Bitmap path 0 | Called by `0x88BFCC` when type==0; calls `0x88CCE4`, `0x888AE0/0x888460`. | Proven `[RE]` |
| `0x889D70` | Bitmap path 1 | Called by `0x88BFCC` when type==1; allocates/copies/dispatches to `0x887494/0x887698`. | Proven `[RE]` |
| `0x887C40` | Fast solid fill (nibble-packed) | Uses ctx+4 stride, ctx+0x10 buffer, `half_stride=ctx[4]>>1`, row addr `base + x/2 + y*half_stride`; nibble writes. | Proven `[RE]` |
| `0x887F38`, `0x888254` | Fill/blit paths | Nibble-aware copies/fills; `0x888254` has memcpy fast path when strides match. | Proven `[RE]` |
| `0x8899CC` | Clip set | Stores clip rect at ctx+0x1C..0x28, clipped to ctx+8/0xC. | Proven `[RE]` |
| `0x889A70` | Clip restore | Restores clip to `0,0,ctx+8,ctx+0xC`. | Proven `[RE]` |
| `0x88A5E4` | Clip intersect | Intersects input rect with ctx clip. | Proven `[RE]` |
| `0x88A1CC` | GUI_CTX check/lock | Checks ctx alignment, magic `ctx[0]==*0x2C10`, acquires lock via `0x8C16AC(ctx+0x14)`. | Proven `[RE]` |
| `0x88A218` | GUI_CTX release | Releases lock via `0x8C18AC(ctx+0x14)`. | Proven `[RE]` |

## 5. Native coordinate system and clipping behavior

### 5.1 Coordinate system (proven `[RE]`)

- **Window-local coordinates** are passed to guarded high-level primitives. `box_fill 0x88BD24` adds `win+0x10` and `win+0x14` to x/y before calling `0x887000`.
- **Window origin/size** are stored in the window object: `+0x10=x`, `+0x14=y`, `+0x18=w`, `+0x1C=h` (set by `window_create 0x88B6B8`).
- **Redraw callback coordinates** are window-local: `gui_redraw` computes a redraw rect intersected with window bounds, then passes `(x-win_x, y-win_y, w, h)` to the callback at `0x88C410..0x88C428`.
- **Screen/absolute coordinate space** is the low-level GUI_CTX space; low-level functions operate in that space after translation. The exact global screen origin is not separately established here (hypothesis: top-left origin in GUI_CTX pixel space).

### 5.2 Clipping (proven `[RE]`)

- `gui_redraw` clips the redraw rectangle to the window bounds before calling the draw callback.
- `gui_redraw` calls `clip_set 0x8899CC` before callback and `clip_restore 0x889A70` after callback.
- `clip_set` clamps the requested clip to GUI_CTX bounds (`ctx+8=width`, `ctx+0xC=height`) and stores at `ctx+0x1C=x`, `+0x20=y`, `+0x24=w`, `+0x28=h`.
- `clip_restore` resets clip to full context bounds.
- `clip_intersect 0x88A5E4` intersects an input rectangle with the current ctx clip and returns non-zero/early when fully clipped (observed pattern).
- `0x887000` (low box fill) calls `clip_intersect 0x88A5E4` and contains additional bounds handling.

**Practical implication:** bounded rectangle rendering should pass window-local coordinates and rely on GUI clipping; do not write outside ctx bounds.

## 6. Pixel format, stride, and buffer ownership

### 6.1 GUI_CTX fields (demonstrable `[RE]`)

Observed from `0x88A1CC`, `0x8899CC`, `0x889A70`, `0x887000`, `0x887C40`:

| Offset | Meaning | Evidence | Confidence |
|---:|---|---|---|
| `+0x00` | magic/type | compared against `*0x00002C10` in `0x88A1CC` | Proven |
| `+0x04` | stride field | `half_stride = ctx[4] >> 1` in `0x887C40`; row byte offset = `y * (stride>>1)` | Proven |
| `+0x08` | width | clip clamp/restore | Proven |
| `+0x0C` | height | clip clamp/restore | Proven |
| `+0x10` | buffer base pointer | used as base in fill paths | Proven |
| `+0x14` | lock/semaphore handle | `0x8C16AC` acquire, `0x8C18AC` release | Proven |
| `+0x18` | post-draw flag/state | checked in `0x887000` after fill | Partial |
| `+0x1C..0x28` | clip rect x,y,w,h | clip_set/restore | Proven |

### 6.2 Pixel format / stride (demonstrable, `[RE]` + `[EMU]`)

- `0x887C40` computes row address as `ctx->buf(+0x10) + (x >> 1) + y * (ctx->stride(+4) >> 1)`. Emulation confirms row pitch is `stride>>1` bytes (not `stride` bytes, not pixel width).
- It performs nibble-level read/modify/write of bytes (masks with `0x0F`/`0xF0`), indicating **packed 4bpp, 2 pixels per byte** storage in this path.
- Odd-x edges perform nibble RMW: for odd `x`, it writes the color high nibble into the target byte high nibble while preserving the low nibble (`(byte & 0x0F) | (color & 0xF0)`), and vice versa for the trailing odd edge. Confirmed by emulation.
- `0x888254` has a memcpy fast path for matching stride/byte-aligned copy, consistent with byte-addressed packed rows.

**Proven:** packed 4bpp nibble addressing, 2 pixels/byte, row pitch `stride>>1`, buffer base at `ctx+0x10`, odd-edge nibble RMW.

### 6.3 Color encoding (resolved where evidence permits, `[RE]` + `[EMU]`)

- `0x88CCE4` resolves a color object. It checks `*color == *0x00002C70` (color-object magic global, distinct from GUI_CTX magic `*0x2C10`). On success it writes resolved fields: `out[0]=color[0x10]`, `out[4]=color[0x14]`, `out[8]=&color[0x18]`. It calls `0x88C1F8` and `0x88C200` (both return 0 in the observed image).
- `0x887000` passes the resolved struct through a stack layout consumed by `0x88A274`: `resolved[8] == 2` and `resolved[0xc] == 1` selects the fast solid fill path, and `resolved[0x10]` is a pointer to a color byte.
- `0x887C40` takes that color byte as `color` arg: it uses `color & 0xF0` for high-nibble writes and `color & 0x0F` / full byte `color & 0xFF` for packed writes. For the solid path exercised here, the same byte is used for both pixel nibbles (`0xCC` fills whole bytes as `0xCC`).
- Emulation confirms: `88CCE4` resolves a synthetic color object with type=2/subtype=1/data-byte `0x5A`; the real `887000 -> 88A274 -> 887C40` path writes the expected packed nibble bytes.

**Proven:** color object magic `*0x2C70`; resolved type=2/subtype=1 solid-nibble path; color byte written as 4bpp nibbles.  
**Not proven here:** full palette mapping of nibble values to visible colors, or semantics of other color types/subtypes. The 88E868 transparency table source is in low RAM (not in the firmware image); verification stubs it with a normal-solid table and records the stub.

### 6.4 GUI_FLAG `*0x2C24` (partial, `[RE]` + `[EMU]`)

- `0x887000` reads `*0x2C24`; when non-zero it halves vertical coordinates: `h = (h + (y & 1)) >> 1; y = y >> 1`. `x` and `w` are unchanged in this path. Confirmed by emulation (flag set vs clear mutation control).
- `0x889700` and `0x8899CC` also reference `*0x2C24` (structural RE observation); their exact halving semantics are not fully characterized here.
- **Hypothesis:** subsampled/alternate display mode. Not proven.

### 6.5 Buffer ownership (partial)

- GUI_CTX is obtained via `*0x00002C2C` in guarded primitives/redraw. Ownership/lifecycle is managed by Canon GUI code, not by Silver Lantern.
- Drawing primitives lock/release `ctx+0x14` through `0x88A1CC/0x88A218`. Callers should not bypass this protocol.
- **Hypothesis:** buffer at `ctx+0x10` is Canon-owned display/context memory valid during GUI draw operations in flasher context. Do not assume persistent ownership outside the draw callback.

## 7. Calling conventions and GUI task restrictions

### 7.1 Calling convention (proven `[RE]`, consistent with existing payloads)

- ARM state, AAPCS-like register usage observed: args in r0-r3, additional args on stack, callee-saved r4-r11/fp as needed, return in r0.
- Flasher/old-APCS stack alignment caveat remains relevant for custom code: `sl_text` build uses `-march=armv5t` and avoids libgcc helpers; stack alignment may be only 4-byte at call sites (see `docs/SL_TEXT.md`).
- Indirect callback dispatch in `gui_redraw` uses `mov lr,pc; ldr pc,[r7,#0x20]` and ignores return.

### 7.2 GUI restrictions (proven `[RE]`/`[EMU]`)

- Guarded primitives require GUI task + current draw window. Calling them outside that context returns 0xD / no-draw.
- `text_draw` has known behavior from prior work: returns 0xD if not in drawing context.
- Primitives touch Canon GUI state/locks; do not call from arbitrary tasks or interrupt contexts without proof.

## 8. Feasibility of bounded rectangle rendering for native Silver Lantern GUI

**Conclusion: Feasible in principle, within the proven flasher GUI draw-callback model.** `[RE]`/`[EMU]`

### Evidence supporting feasibility

- `box_fill 0x88BD24` is a guarded rectangle fill primitive with explicit `(win,x,y,w,h,color)` shape and window-local coordinates.
- It translates by window origin and dispatches to `0x887000`, which applies ctx checks, clip intersection, and buffer writes.
- The redraw path provides clip setup/restore around the draw callback.
- This is the same execution context already proven for run-time text rendering (`sl_text`, `[EXEC]` on hardware for text path; box_fill itself not yet hardware-exercised by this investigation).

### Risks / unknowns (must not be collapsed into camera proof)

- **No camera execution evidence for new primitives.** Host/emu disassembly proves structure, not on-device visual correctness.
- **Color argument semantics unproven.** `box_fill` passes a 6th arg through to low-level fill; exact encoding (nibble color, palette index, YUV component) needs dedicated verification.
- **Pixel format semantics partial.** Nibble-packed addressing is proven; color space not fully proven.
- **GUI context lifetime/ownership** outside draw callback is not proven.
- **Task/MPU/cache constraints** remain as in `SL_TEXT`: only draw-callback-context behavior is evidenced.

### Minimal safe next experiment (documented only; not executed)

If/when authorized by the normal project gate, the smallest bounded rectangle test should reuse the existing `sl_text` draw-callback path and call `0x88BD24` with conservative window-local coordinates inside the known dialog box, using the same confinement/guard discipline. This investigation does not create or deploy such a candidate.

## 9. Verification

`tools/verify_native_display.py` checks, against the real decrypted 1.0.6 image (`30d106.dec`, SHA-256 `2f6c14d6...a5f`). It fails hard if `capstone` or `unicorn` are missing (no silent skip).

### 9.1 Structural checks (Capstone, real image)

1. Guard pattern present for six guarded primitives (positive).
2. `GCTX_CHECK 0x88A1CC` is not misclassified as a guarded draw primitive (negative control).
3. `box_fill` calls `taskIdSelf` and `low_box_fill 0x887000`.
4. `gui_redraw` calls `clip_set`, `clip_restore`, and has indirect callback dispatch.
5. Clip set/restore store expected ctx clip fields.
6. `GCTX_CHECK` references `GUI_MAGIC *0x2C10`.
7. `window_create` stores callback/user/origin/size fields.
8. No forbidden instructions in scanned guarded primitive prologue/epilogue region.
9. Bitmap dispatch primitive calls `0x889C14` and `0x889D70`.
10. `low_box_fill` references `GUI_FLAG *0x2C24`, ctx buffer `+0x10`, and clip intersect.
11. `fill_dispatch 0x88A274` structure: checks color type==2/subtype==1 and dispatches to `887C40/887F38/888254/88A3A4`.
12. `fast_fill_nibble 0x887C40` structure: half-stride, ctx+0x10 buffer, `mla` row addressing, table/memset helpers.
13. `color_resolve 0x88CCE4` structure: references `GUI_COLOR_MAGIC *0x2C70`, stores resolved fields, calls `C1F8/C200`.
14. No-skip guard: script source contains no SKIP-on-missing-unicorn path and requires unicorn for emu checks.

### 9.2 Emulated rendering checks (Unicorn, synthetic GUI_CTX, guarded buffers)

All emu checks execute real firmware code in Unicorn (ARM946). Stubs are used only for OS/lock/post-draw/table helpers and are explicitly recorded; tests assert that expected real functions executed and expected stubs were called.

15. **Clip intersect (real `0x88A5E4`):** inside, partial left/top, partial right/bottom, outside-right/left/bottom return/clip values; mutation control with wide clip shows no clipping. Real clip code executed.
16. **Box fill coordinate translation (real `0x88BD24`, stubbed low fill):** window origin (20,10) translates local (3,4) to absolute (23,14); mutation control with origin (0,0) gives (3,4). Real box_fill executed; low_box_fill stubbed/distinguished.
17. **Packed-pixel stride semantics (real `0x887C40`):** stride field 8, half_stride 4 bytes/row; fill at x=2,y=1,w=4,h=2 writes expected packed bytes. Real fast_fill_nibble executed.
18. **Packed-pixel odd edge (real `0x887C40`):** odd-x nibble RMW preserves low nibble and writes high nibble of color (`0x11 & 0x0F | 0x30 = 0x31`). Real code executed.
19. **Stride semantics (real `0x887C40`):** row pitch comes from `stride>>1`, not pixel width. Mutation: wrong stride gives different layout.
20. **Guarded buffer overflow (negative, real `0x887C40`):** in-bounds fill no fault; out-of-bounds write hits unmapped guard page (fault/exception). Guard pages are unmapped around the mapped buffer.
21. **Low box fill clipping+translation (real `0x887000/88A274/887C40/88A5E4/88A1CC/88A228/88CCE4`):** clipped fill writes only inside clip; pixels outside clip untouched. Real render path executed; lock/post-draw/table stubs distinguished.
22. **Box fill end-to-end translation (real `0x88BD24 -> 0x887000 -> 0x88A274 -> 0x887C40`):** window-local rect translated and rendered at absolute position.
23. **GUI_FLAG halving + mutation (real `0x887000`):** flag set halves y/h; flag clear leaves y/h unhalved. Mutation control confirms difference.
24. **Stride mutation control:** wrong stride produces different output than correct stride.
25. **Executed vs stubbed distinction:** asserts fast_fill_nibble body PCs executed (>10), and stub addresses recorded as stubbed.
26. **Color resolve + encoding (real `0x88CCE4`):** resolves synthetic color object to type=2/subtype=1/data pointer; confirms solid-nibble byte feeds 88A274/887C40 path.

Observed result on 2026-12-01: **PASS: 26 checks** (structural + emulated, real image, Unicorn required).

## 10. Open questions

- Exact semantics of `prim_be84`, `prim_bf20`, `prim_c208` (line, frame, gradient, patterned fill, etc.).
- Full palette mapping of 4bpp nibble values to visible colors on the 30D display (color space/lookup not proven).
- Semantics of non-solid color types/subtypes in `88CCE4/88A274` (only type=2/subtype=1 solid byte path exercised).
- Real contents of 88E868 transparency table at low RAM `0x91E8` (not present in image; emu stubs with normal-solid table).
- Exact meaning of `*0x2C24` GUI_FLAG across all paths (`887000` y/h halving confirmed; `889700/8899CC` not fully characterized).
- Full GUI_CTX struct layout beyond observed fields.
- Whether any additional guarded primitives exist outside the scanned `0x88BDxx-0x88C2xx` cluster.
- Camera-side confirmation of box_fill color semantics and visual correctness.
