# Normal-operation GUI display adapter (`runtime/sl_gui_d30.c`)

**Status:** `[SRC]` `[HOST]` offline only. No camera execution, no firmware change, no
deployment, and no updater-dialog dependency.
**Date:** 2026-12-01
**Files:** `runtime/sl_gui_d30.h`, `runtime/sl_gui_d30.c`, `runtime/sl_30d_pixel.h`,
`runtime/sl_30d_pixel.c`, `runtime/test_gui_d30.c`, `runtime/controls_gui_d30.sh`
**Related:** `docs/handover/NATIVE_GUI_NORMAL.md` (the evidenced draw context, palette and
ownership rules O1–O6), `docs/GUI_COEXISTENCE.md` (stock/SL arbitration model),
`docs/COEXISTENCE_ARCHITECTURE.md` §3 (GUI ownership, per-row revocation),
`docs/PLATFORM_ADAPTER_30D.md` (the contract adapter's present path), `RISK_REGISTER.md`
R-26/R-27/R-32.

## 1. The gap this closes

The 30D evidence establishes exactly one valid normal-operation draw context: Canon's
`gui_redraw(win, x, y, w, h)` sets `*0x5C58`/`*0x5C5C`, clips, calls the window's draw
callback, then clears both to 7 (`NATIVE_GUI_NORMAL.md` §3). The context exists only inside
that callback, and the guest owns the **window**, not the screen.

The tree already had two halves:

- the canonical GUI (`gui/sl_gui_model.c`, `gui/sl_gui_render.c`) renders through
  `sl_gui_backend_t` fill/span callbacks and needs no framebuffer;
- the Platform Contract adapter (`runtime/sl_30d.c`) can clip a rectangle to the window, map
  RGB to the live palette and write packed 4bpp rows with a per-row ownership check.

What was missing is the entry point that runs **inside** Canon's callback and drives the
canonical GUI there. The runtime's own step (`sl_rt_step`) presents rows from SL's task, which
the emulator accepts because it models `draw_context` as a flag; on a camera,
`display_begin` succeeds only inside the callback. `sl_gui_d30.c` is that entry point. It
does not invent the callback installation — that physical interface is unverified and is
listed as fail-closed below.

## 2. API

```c
sl_status_t sl_gui_d30_init(sl_gui_d30_t *d, const sl_30d_services_t *svc,
                            int (*capture_active)(void *ctx),
                            sl_gui_display_t *authority);
int  sl_gui_d30_present(sl_gui_d30_t *d, const sl_gui_app_t *app);
void sl_gui_d30_close(sl_gui_d30_t *d, const char *reason);
```

The display triple and `ctx` are the same `sl_30d_services_t` fields the contract adapter
uses, so there is one service shape; the capture predicate is the one input that table does
not carry. Results are `PRESENTED`, `NOT_OWNER`, `CAPTURING`, `LOST` and `INVALID`.

## 3. Rules, and where each is enforced

| # | Rule | Enforcement |
|---|---|---|
| O1 | Draw only inside a Canon draw callback, for the window the callback names | `display_begin` is called per present; a refused context returns `INVALID` with no writes. The view's window is validated before a pixel is touched. |
| O2 | Never keep the context, framebuffer or palette pointer after returning | The view is a stack local; nothing is stored in `sl_gui_d30_t`. `display_end` is called on every path after a successful `begin`. |
| O3 | Clip every rectangle to window ∩ context ∩ LCD | `d30_fill`/`d30_span` intersect with the view window; the view itself is validated against the 320x240, stride-320 context. Fully outside is a no-op; partially outside is counted and clipped. |
| O4 | Re-check ownership before each row and stop on loss | `row_ok()` calls `display_owned` per row; loss sets `lost`, stops all later writes and returns `LOST`. |
| O5 | Release the GUI lock on every path | `display_end` runs after the render, after a bad view, and after a loss. Tests assert `begin == end` and `lock_depth == 0` on every outcome. |
| O6 | Do not restore Canon's pixels; Canon's redraw does | `close()` writes no pixel. A test proves the SL frame survives until `sl_30d_emu_stock_redraw`, then equals Canon's pristine screen byte for byte. |
| O7 | Never draw during a capture | The capture predicate is checked before the context is entered and again before every row, before `display_owned`. A capture yields the display through the authority. |

Ownership is the single `sl_gui_display_t` (`gui/sl_gui_display.h`): the adapter reads it
before a frame, re-reads it per row, and writes STOCK through the one `grant()` API when it
stops. It is never initialized or duplicated here, so the coexistence policy
(`runtime/sl_coexist.c`) and the GUI model (`gui/sl_gui_coexist.c`) keep one owner.

## 4. Pixel mapping

`sl_30d_pixel.c` is the single RGB888 → packed 4bpp mapping used by both present paths
(`sl_30d.c` and `sl_gui_d30.c`): nearest live-palette entry by 2R + 5G + 1B with ties to the
lower index, even x low nibble, odd x high nibble, read-modify-write at both edges. The palette
is read from the view on every frame and never written. This removed a duplicate copy that the
GUI adapter would otherwise have needed, and the existing `test_30d` mutants "packed nibble
order swapped" and "live palette ignored" now mutate the shared module.

## 5. Fail-closed inventory

| Interface | Why it is not used | Behaviour |
|---|---|---|
| Installing/replacing a Canon window callback; creating/destroying a window | No normal-operation evidence for the registration or window-lifecycle API; the only proven example is the updater dialog, which is out of scope | Not implemented. The integration supplies the callback invocation; the adapter never touches Canon's callback table or window list. |
| Canon `box_fill`/`low_box_fill` from SL | They are the guarded primitives Canon's own callback uses; SL's copied window context is not a Canon window record | Not called. The adapter writes the packed buffer only inside the validated window. |
| Palette programming (`SetYUVPaletteToDisplayDevice`/`SetRGBPaletteToDisplayDevice`) | The values Canon loads are runtime data, not firmware constants | Never written; the live table is consumed from the view. |
| A draw context that is not 320x240 / stride 320 / packed 4bpp | The evidenced geometry is the 30D rear LCD | `bad_views` is counted and the frame is refused with `INVALID`. |
| Window smaller than the GUI's 320x240 logical area, or scaling | No evidence for a scaled/offset guest window | The overlap is drawn 1:1 and clipped; nothing is scaled or invented. |
| Missing capture signal | Without it "never draw during capture" cannot be guaranteed | `sl_gui_d30_init` returns `SL_ERR_INVALID_ARG`. |
| Uninitialized display authority (owner NONE) | No single owner to preserve | `sl_gui_d30_init` returns `SL_ERR_INVALID_ARG`. |
| Restoring stock pixels, or triggering Canon's redraw | Only `gui_redraw` is evidenced to repaint the stock window, and it is Canon's to call | `close()` returns the display and stops; the next Canon redraw restores. |

## 6. Close and stock restoration

`sl_gui_d30_close()`:

1. sets `closed`, so a later `present` returns `NOT_OWNER` even if something re-granted SL;
2. returns the display to STOCK through the authority (idempotent);
3. writes no pixel and keeps no pointer.

That is the whole restoration contract on this evidence: SL only ever wrote inside a window
Canon was painting through its own callback, so Canon's next redraw of that window repaints it
from the stock callback. The adapter cannot and does not repaint Canon's pixels, invalidate a
window, or dismiss one. Triggering that redraw from the integration is a remaining,
unverified step (`gui_redraw` is Canon's; no evidenced "invalidate/redraw window" wrapper is
used). The adapter is deliberately single-session: a reopened menu needs a fresh init.

## 7. Verification

All commands run in WSL (Ubuntu 24.04, `cc` 13.3.0). From `runtime/`:

```
make clean && make test
make controls
make arm
```

From the repository root:

```
python3 tools/arm_alpha_build.py
python3 tools/arm_alpha_build.py --controls
```

From `gui/`: `make test` and `make controls` (unchanged renderer/coexistence model).

### Results

| Check | Result |
|---|---|
| `test_gui_d30` | **203 passed, 0 failed** |
| `controls_gui_d30.sh` | **12/12 mutants rejected** |
| `test_runtime` | 452 passed, 0 failed |
| `test_30d` | 502 passed, 0 failed |
| `test_cf` | 542 passed, 0 failed |
| `test_input_30d` | PASS, 0 failing checks |
| `test_integrated` | 1342 passed, 0 failed |
| runtime controls | 18/18, 15/15 (30D), 34/34 (CF), 15/15 (integrated), 12/12 (GUI display) rejected |
| GUI model/coexistence | 279 + 661 passed, 0 failed; 14/14 mutants rejected |
| `make arm` (runtime) | stack gate OK (worst frame 920 B), libc gate OK; `libslruntime.a` text 121,709 B |
| ARM alpha driver | 82 checks on armv5te and on host, 0 failures; artifacts byte-identical; text 196,508 B ≤ 196,608 B, data 2,024 B, BSS 206,284 B; 29/29 modules classified and documented |
| ARM alpha controls | 17/17 rejected |
| Toolchain | gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1 20231009 |

`sl_gui_d30.o` and `sl_30d_pixel.o` are in the product link set; `sl_gui_d30_init`,
`sl_gui_d30_present` and `sl_gui_d30_close` are product-closure roots and pull the pixel
module in through `sl_30d_pack_row`, so their target build and dependencies are gate-checked.
The alpha harness does not yet drive a Canon callback, so the linker drops them from the
emulated image; the image budget is unchanged.

### Coverage

Init rejection (NULL, missing `display_begin`/`display_end`/`display_owned`, missing capture
signal, uninitialized authority); stock gate with zero service calls; capture gate before the
frame; a complete frame compared byte-for-byte with an independently mapped golden (renderer
RGB → live palette → packed nibbles); clipping to an interior odd-x window and to the
right/bottom edge; ownership loss after three rows; capture onset mid-frame; four unverified
view geometries plus "outside a draw callback"; close (owner STOCK, no further context, no
self-restore, Canon redraw byte-for-byte, idempotent); 16 repeated sessions; and the
coexistence model opening and closing SL over the same authority.

### Negative controls

Each mutant removes one guard; `test_gui_d30` must fail, and does:

| Mutant | Failing checks |
|---|---:|
| stock-owner gate removed | 11 |
| capture pre-gate removed | 5 |
| per-row capture check removed | 4 |
| per-row ownership check removed | 7 |
| mid-frame loss keeps the display | 4 |
| closed adapter draws again | 3 |
| close keeps the display | 19 |
| capture signal optional at init | 1 |
| unverified stride accepted | 4 |
| window clipping removed | 2 |
| bad view keeps the GUI lock | 3 |
| live palette ignored | 3 |

### Source hashes (SHA-256)

```
sl_gui_d30.c          634ec86ae3cfd9aeba91ef79f1234a22eff7b6306acad0d569a23eeaf67e468b
sl_gui_d30.h          4caf1e7cb71a6d37820b4d36c2fd15521c4827637854af25277221fcae24fd8d
sl_30d_pixel.c        44053842c90e2a07c9bae2b7665e00b06b616e0cc614d66c7f61931c653b5d77
sl_30d_pixel.h        9f7ce04157485d5c5dd5d8d7e74cae2e263bd34f047b4480dfb0e9f9af685fb6
test_gui_d30.c        dead5cdc79a07d531e4bdf1b5d5b284c9300c190506ec19dea243015c273d732
controls_gui_d30.sh   c2e5da1b4070052667a53b60f485fba5d7b2caf5144bdb7faa6e6f102aa0c168
sl_30d.c              bb1e9d2292a8e2f73b12249a5c971f86db6f588b5f44d56d992fb9a6a5985fe8
sl_30d.h              4b82613ba54608862bd5f8974f77bbbaacee07ee50274cbd920ff4271bac517f
runtime/Makefile      cf51221cc076b88ddf04c0a5fef30d42f44a24023c87dd3b395125a3c2c9491a
arm_alpha/Makefile    00e26ea384ce4b91b3c6c14a77143ab9497e26da73d973d1d0c1fd6d6d3fa74a
tools/arm_alpha_build.py  03afa2f68f3d1899f222cb3b785cff3bda8320691b29c075c4d8d92099c51e12
```

## 8. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The context lifetime, window ownership, packed 4bpp addressing and palette interpretation are 30D 1.0.6 `[RE]`/`[EMU]` facts (`NATIVE_GUI_NORMAL.md` §3–§5). The capture signal is Canon's `CaptureEventFlag`/SCap path (K10) and stays an integration point (R-32), not a proven hook. |
| 2 | Identities, addresses, register meanings traced | **Pass.** No new address is used; the adapter consumes the service view that `sl_30d.h` already documents. The shared pixel module keeps the same fast-fill geometry. |
| 3 | Related-model carry-over labelled | **Pass.** None used. The updater dialog is explicitly out of scope. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** The adapter is O(pixels) with one palette search per pixel; no frame-rate or latency claim is made, and no on-camera cost is measured (R-24/R-26). ARM stack is measured: worst frame 920 B, adapter frames well under the 1 KB gate. |
| 5 | Reversibility / brick safety | **Pass.** Host and arm-none-eabi compile only; the LCD is emulated memory. Nothing writes a camera, flash, bootflag or card. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real adapter, renderer, model, authority and coexistence model run over the SIMULATED service body; the body is labelled, and every guard has a rejected mutant. No result supports a tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

## 9. Open questions

- **Who invokes the callback.** Installing SL's window callback (or obtaining a Canon-owned
  window) is the unverified interface; without it the adapter has no camera caller. R-26/R-27.
- **The real palette values.** Canon programs them at runtime; colour is unclaimed until the
  table is observed on hardware (R-26).
- **Window size and redraw frequency.** Whether Canon gives SL a full 320x240 window, and how
  often it repaints it, are unmeasured (R-24/R-27). A smaller window clips the GUI 1:1.
- **Cost of a full-window nearest-colour blit.** Not measured on DIGIC II (R-26).
- **Triggering Canon's redraw on close.** The adapter relies on Canon's next redraw; an
  evidenced "invalidate/redraw window" path for the normal firmware is not established.
