# SL text: run-time text on the 30D LCD through Canon's flasher GUI

Goal: Silver Lantern code composes text at run time and draws it on the 30D rear LCD. This
replaces the static dialog strings of the `cfw-display-baseline` tag. Nothing is written to
flash, NVRAM or the bootflag. Prepared 2026-11-30, firmware 1.0.6.

**Status: PASSED on hardware, 2026-11-30 (`[EXEC]` `[FEAT]`, operator report).** Candidate
`f8f7a27b…fd31` (tag `sl-text-candidate-1`) ran on the operator's 30D, and the box showed the
three run-time lines of §2. It is kept as the verified baseline, tag `sl-text-verified-1` (§5).
Skeptic M1: **APPROVE WITH CONDITIONS** (`docs/SKEPTIC_REVIEW_SL_TEXT.md`); the answers are in
`VERIFICATION.md`. A portable menu built on this interface is in §6 (offline only).

## 1. What changed from the baseline

The baseline (`tools/cfw_fir.py`, hardware-verified) keeps Canon's 1.0.6 flasher byte-exact.
Its only change is the 55 bytes of the error dialog's three strings. A data index that
deliberately fails its checksum forces Canon's write-free error path (`docs/CFW_DISPLAY_POC.md`).

`tools/sl_text_fir.py` builds the same container with two differences:

1. **Canon's dialog strings are left as they are.** The one flasher change is the dialog's
   draw-callback pointer: the literal word at `0x801C60` changes from `0x8019F0` to `0x904A00`.
   That is 4 bytes, of which 3 differ.
2. **Silver Lantern code is appended after the 0x18-byte data index**, at file offset
   `0x104A00` (RAM `0x904A00`). It is built from `payload/text/` and is 784 B.

The data index is unchanged, so the flasher still fails its check and opens the same 560×200
box. Canon's GUI then calls our `sl_draw` instead of its own callback. `sl_draw` makes the
same GUI calls that Canon's callback makes, with text that `sl_text_render()` composes when it
runs.

## 2. Interface (`payload/text/sl_text.h`)

```c
void  sl_text_line(int line, const char *s);   /* line 0..2; cut to 23 chars; non-ASCII -> '?' */
char *sl_str(char *p, const char *s);           /* append string, NUL-terminate, return end   */
char *sl_hex(char *p, unsigned v, int digits);  /* append hex                                  */
void  sl_text_render(int x, int y, int w, int h);  /* client: called on every (re)draw         */
```

- `sl_text.c` holds the Canon glue and the line drawer. It is the reusable part.
- `demo.c` is the client. Its three lines are all composed at run time:
  - `SILVER LANTERN`: our own string, not a Canon dialog string.
  - `ID 80000234 V 1.0.7`: the ModelID and version, read from the FIR header in RAM at draw time.
  - `N01 000,000 230x0C8`: a draw counter, plus the redraw rectangle Canon passed in.

  The counter and the rectangle can only be known when the box is drawn. Line 3 also records
  the GUI's real call arguments on the LCD, which helps later work.
- To show other text, write another `sl_text_render`. A line is drawn only while
  `sl_text_render` runs: Canon's text primitive returns `0xD` without drawing unless the caller
  is the GUI task and that window is the one being drawn (`0x88BDB0` checks `0x2C54`/`0x2C50`).

Build (any arm-none-eabi-gcc; WSL works):

```
wsl -e bash payload/text/build.sh  # -> build/text/sl_text.bin, linked at 0x904A00
python tools/sl_text_fir.py <30d00106.fir> <30d00106 decrypted> build/text/sl_text.bin <out>/30D00107.FIR
python tools/test_sl_text_fir.py <30d00106.fir> <30d00106 decrypted> build/text/sl_text.bin
```

Compile notes: `-march=armv5t`, not `armv5te`. GCC otherwise emits `LDRD` for the stack
arguments, and on ARMv5TE `LDRD` needs 8-byte alignment, while Canon's old-APCS caller keeps
`sp` only 4-aligned. The link has no `-lgcc`, so any helper call (division, `memcpy`) fails the
build. Stack use is 104 B down to Canon's text call, against 112 B for Canon's own callback
(`-fstack-usage`).

## 3. Evidence chain (flasher RAM addresses, 1.0.6)

| Fact | Evidence | Tag |
|---|---|---|
| Window-create `0x88B6B8` stores the draw callback at `win+0x20` and its user word at `win+0x24` | disassembly | `[RE]` |
| GUI redraw `0x88C33C` sets `*0x2C50 = win` and `*0x2C54 = current task`, then calls `cb(win, win->user, x, y, w, h)` with `mov lr,pc; ldr pc,[r7,#0x20]` at `0x88C424`. r0 is overwritten right after, so **the return value is ignored** | disassembly | `[RE]` |
| Canon's callback `0x8019F0` does `box(win,x,y,w,h,user)` (`0x88BD24`), `font = 0x874DE0(0xC)`, then 3× `text(*0x1C20, *0x1C24, x+0x14, y+0x14+0x32·i, str, font, 0, 0)` (`0x88BDB0`) | disassembly, and reproduced by the emulated control (§4) | `[RE]`+`[EMU]` |
| The callback literal `0x801C60` is the only word equal to `0x8019F0` in the flasher, loaded at `0x801C10` for window-create | scan in `place()`, run on every build | `[RE]`/`[HOST]` |
| The flasher font is a fixed 22 px cell, 20 px high. 23 chars fit in the box (20 + 23·22 = 526 < 560), and Canon's own longest line here is 23 chars | font table parse (`Font` in the tool) | `[RE]` |
| The loader copies the file into RAM **through its last byte**. Canon's 1.0.6 index `[…, 0x1E0, 0x37FCD5]` makes `0x801624` sum up to file offset `0x48487D`, which is exactly the file size (4,737,149 B). That check passed during the official update on this body. Residual: a different file size could in principle be handled differently, but every size observed from 392 B to 4.7 MB has been accepted | data-index arithmetic + the official update on this body | `[RE]` |
| The flasher's own memory does not reach `0x904A00`. `.data` is DMA-copied to `0x1900..0x5570` (`0x8000CC`), `.bss` is zeroed over `0x5570..0x15510` (`0x800F5C`), and the heap and task stacks are in `0x15510..0x200000` (`0x800BB8`, `0x8004E0`). Code above `0x900000` already runs (`0x8010E0: bl 0x900178`) | disassembly (Skeptic F2) | `[RE]` |
| Our variables in the blob (`0x904xxx`) are writable from the GUI task while the box is drawn. `sl_draw` writes `font`, `org_x` and `org_y` before the first text call, and line 3 needs the `draws` write, yet the text appeared. This resolves Skeptic F3 for this context; whether cacheLib (`0x8FE9D8`, `0x8D9684`) protects other regions is still unknown | hardware pass (§5) | `[EXEC]` |
| No flash write is reachable: the error path is unchanged (`docs/CFW_DISPLAY_POC.md` §1). Our code calls only the three GUI primitives above (enforced in emulation) | message-flow trace + emulation confinement | `[RE]`+`[EMU]` |

## 4. Offline verification (runs on every build)

`tools/sl_text_fir.py` aborts unless all of these pass:

- **Container** (`cfw_fir.selfcheck`): the output decrypts back to the image; the checksum
  and ModelID are valid; the flasher differs from Canon's **only** in the 4-byte callback word;
  the emulated FIR check `0x801624` takes the error (dialog) path, and Canon's FIR passes it
  (control).
- **Harness control:** Canon's own callback `0x8019F0` runs in Unicorn against stubbed
  primitives. The recorded calls must equal Canon's known pattern and strings ("Error with
  update file." …). This shows the stubs read the real calling convention.
- **SL callback:** the patched pointer (read from the built image, not from a symbol) is run
  for a full draw, a second full draw, and a partial redraw `(0x10,0x20,0x40,0x30)`. Each draw
  must make **exactly Canon's call pattern**: the same box arguments, font id, window, ctx and
  positions, with our run-time strings. The counter must go from N01 to N02 to N03, and the
  partial redraw must move the text with the rectangle, as Canon's code does.
- **Registers:** the emulator models the ARM946 core. `r4–r11` are seeded with canaries and must
  come back unchanged, while each stub clobbers `r1–r3`, `ip` and the flags, as real code may.
  Canon's own callback passes this check, which serves as the control.
- **Confinement:** code may run only inside the blob or at the three primitives, and may write
  only to its stack and its own 16 B of variables. Every executed instruction is disassembled
  and checked against a forbidden list (`ldrd`/`strd`, coprocessor ops, `svc`).
- **Sanitizer fault injection:** line 0 is redirected to a 40-byte string with `0x01` and
  `0xFF` bytes. The result must be cut to 23 chars, with both bytes shown as `?`.
- **Font fit:** every glyph is in `HCanonGothic`, and every line fits the box width.
  `<out>.preview.png` renders the box from the flasher's own glyph bitmaps:

  ![preview](evidence/sl_text_preview.png)

`tools/test_sl_text_fir.py` covers the other direction, checking that the verifier rejects
bad builds. It rejects all seven: the baseline (static strings), an unpatched callback, a blob
at the wrong address, a call to an unlisted Canon routine, writes to Canon RAM, a wrong text
position, and an epilogue that does not restore `r4–r7` (the Skeptic's F4 mutant).

What the emulation **does not** prove:
- Pixel output: Canon's primitives are stubs, and the preview is our rendering of Canon's font,
  not Canon's renderer.
- The run-time MPU state (§3, open).
- That the ID line reads real RAM: its expected value is circular in emulation. On hardware it
  is a weak probe of RAM.

## 5. Candidate and physical test

| Field | Value |
|---|---|
| Blob | `build/text/sl_text.bin`, 784 B, sha256 `77debf11686ea1e939ec489e97eeebbc4b72a79e97ae7c150fa71b7c02ce73c3` (arm-none-eabi-gcc 13.2.1, WSL) |
| FIR | `30D00107.FIR`, 1,068,304 B, sha256 `f8f7a27b13d9b0f3078a5bc3a517146cbf091a0069d9f73d233c80ee41e0fd31` (copy in `artifacts/candidates/sl_text/`, git-ignored) |
| Header | ModelID `0x80000234`, version `1.0.7`, `data_off` `0x1049B0` (Canon's) |
| CF card | deployed to `E:\30D00107.FIR` 2026-11-30, hash verified on the card; it replaced the baseline `92fdf14b…` (still kept in `artifacts/candidates/cfw/`); DCIM untouched |

The procedure is the same as `docs/CFW_DISPLAY_POC.md` §4, including the recovery steps.

| Outcome | Meaning |
|---|---|
| Box shows the three lines of §2 | **Pass.** `[EXEC]` of SL code (the first custom *instructions* on this path) and `[FEAT]` run-time text. Photograph it. Record N/x/y/w/h as read from the photo, not from the emulated prediction. |
| Box shows "Error with update file." | Our pointer was not used; the image is not this candidate. Check the card hash. |
| Empty yellow box, no text | `sl_draw` ran the box fill, then either (a) the text calls returned without drawing, or (b) the first write to our own variables hit a read-only MPU region (§3, open), which hangs the GUI task. If the camera stops responding, (b) is likely. Pull the battery and report it. |
| Black LCD or hang, CF lamp off | Likely the blob is not in RAM or our code faulted. Pull the battery. Flash writes are unreachable from our code and from Canon's error path (the write path is unchanged). |

**Result (2026-11-30): pass.** The operator reported the first outcome: the box showed the three
lines of §2. This is `[EXEC]` of Silver Lantern instructions and `[FEAT]` run-time text on the
LCD. Still to add: the photo (`docs/evidence/sl_text_lcd_2026-11-30.jpg`) and the N/x/y/w/h
values read from it. Until then, the line 3 values are only the emulated prediction.

**Verified baseline: tag `sl-text-verified-1`** (same commit as `sl-text-candidate-1`). On
2026-11-30 it was rebuilt from the tag with arm-none-eabi-gcc 13.2.1 (WSL). The blob
(`77debf11…73c3`) and the FIR (`f8f7a27b…fd31`) are identical to the tested files, and all 7
negative controls still reject. Do not change `sl_text.c`, `demo.c`, `link.ld`, `build.sh` or
`tools/sl_text_fir.py` without making a new candidate tag. The blob hash above is the check.

Reverting to the baseline means rebuilding with `tools/cfw_fir.py`. Its output is still
byte-identical to `92fdf14b…b9a1`; this is re-checked after the refactor. The tree that
produces this candidate is tagged `sl-text-candidate-1`.

## 6. Menu (`payload/text/sl_menu.h`): offline only

A minimal menu on top of §2. It has three entries (`FILM SIMULATION`, `MULTI EXPOSURE`, `ABOUT`),
one per line slot, driven by button events from the caller.

```c
enum { SL_BTN_UP, SL_BTN_DOWN, SL_BTN_SET };
void sl_menu_button(int btn);   /* UP/DOWN move the cursor and wrap; SET selects; others ignored */
int  sl_menu_selected(void);    /* last entry selected, or -1                                    */
void sl_menu_draw(void);        /* call from sl_text_render(); line = "<c><s> NAME",
                                   c = '>' under the cursor, s = '*' on the selected entry      */
```

It is portable C. Its only externals are `sl_text_line` and `sl_str`. It is **not** linked into
the verified blob, whose build and hash are unchanged. The camera has no button input path yet,
so on hardware the menu could only show its initial state. `SL_BTN_BACK` (from MENU) clears the
selection. Real keys come from `sl_input` (`docs/SL_INPUT.md`, offline only).

`wsl -e bash payload/text/test_menu.sh` runs three checks:
- **Host test** (`test_menu.c`): ten steps of simulated UP/DOWN/SET presses, including both
  wraps, unknown button values, and moving away from a selection. Each step checks all three
  drawn lines and `sl_menu_selected()`, and that every line fits in 23 printable chars.
  `sl_text_line` only records here, so this is `[HOST]` evidence.
- **Negative controls:** seven mutants of `sl_menu.c` must fail the same test: SET ignored,
  DOWN moves up, no wrap at the bottom, no wrap at the top, cursor not drawn, selection not
  drawn, and lines drawn in the wrong slots.
- **ARM build:** `sl_menu.c` compiles with the blob's flags. Its undefined symbols must be
  exactly `sl_str sl_text_line`, so it has no libgcc helper and no Canon call of its own. It
  must contain no `ldrd`/`strd`/coprocessor/`svc` instruction. A wrap written with `%` was
  checked to trip this guard (`__aeabi_idivmod`).
