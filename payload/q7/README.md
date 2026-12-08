# payload/q7: route-B staged photography engine (Q7)

Status: `[SRC]` `[RE]` `[EMU]` `[HOST]`. RAM-only by design: no flash, bootflag, NVRAM or MPU
writes. The only card writes are Silver Lantern's own files in `A:/SL/`: `Snnnn_kk.JPG`, its
`Snnnn_kk.THM` preview, and `Q7DIAGkk.TXT` diagnostic logs.

**Q7/Q7b hardware runs (2026-12-03): develop cancelled (`ERR 0107`); root cause proven & fixed in Q7c.**
Q7b's exact card log `A:/SL/Q7DIAG00.TXT` (`HEAD=0x10010107`, `K=0x10000006`, `Q=4, V=3`, `T=49.19 s`,
`R=0xAD`, all LCD/GUI/window/capture/CF fields healthy) proved the cancel came from Canon's 1 s Menu
RTC minute-rollover Date/Time refresh (`0xFF82EF54` → `0xFF82AFEC` → `0xFF825C98`, `RESEARCH.md` §4ae,
`RISK_REGISTER.md` R-86). **Q7c** coexists with exact `0x10000006` without weakening any capture,
half-shutter, shutdown, CF-protect, or non-`0x10000006` cancel guard. No `[EXEC]`, `[FEAT]` or `[PHOTO]`
claim exists for develop until Q7c runs on hardware.

## The pair

Q7 is two files on an ordinary FAT16 card:

| File | Size | Lives in | Role |
|---|---|---|---|
| `AUTOEXEC.BIN` (`runtime/sl_r78_30d.c` via `payload/r78/build.sh`) | load + BSS ≤ 8 KiB | `[0x17E000, 0x180000)` | Coexistence, CtrlSrv, window, Canon GUI-mode request for JUMP, card session (R-29), SHA-256 pairing, loading and freeing the module |
| `A:/SL/ENGINE.BIN` (`main.c`, `ui.c`, `develop.c`, `bracket.c` + frozen engine) | about 53 KB file, 111,000 B in memory (Q7b) | Canon app heap `0xFFB17F1C`, only while the menu is open | Menu logic, 4bpp rows, DCF discovery, CR2 → JPEG, preview, Q7b record |

- **Loading:** the resident loads `ENGINE.BIN` when the menu opens (`MENU` → Trash, or `JUMP` in
  IDLE) and frees it when the menu closes. Shooting therefore holds 0 B of Canon's heap.
- **JUMP entry:** JUMP in IDLE first asks Canon for its Menu mode (`0xFF825930(2, 0)`, the
  request the MENU button makes). The panel then opens over Canon's Menu with the rear dial and
  SET, exactly as after MENU → Trash. JUMP or MENU closes it and returns to shooting
  (`0xFF825930(0, 0)`). See `RESEARCH.md` §4am and R-100 (`[EMU]`; not yet run on the camera).
- **Pairing:** the resident accepts only the `ENGINE.BIN` whose SHA-256 it was built with
  (`pair.inc`), so the pair is always built together.
- **Interface:** `q7.h` is the ABI. The module's only entry point is
  `q7_entry(op, arg)` at offset 0.

Home screen (`docs/GUI_DESIGN_SPEC.md`): every JUMP opens on six tiles in a 2×3 grid plus a
Live View entry in the footer. The Quick Control Dial moves between them, `SET` opens one, and
`INFO` on a page goes back to the tiles. The focused tile is remembered between sessions.
- **Emulsion:** 14 stocks, grain, highlights, contrast, `KEEP CR2` (locked on) and `OUTPUT SIZE`.
- **Fusion:** 3-frame HDR at 1 EV / 2 EV, 2X–4X multi-exposure and the ADD/AVG/LIGHTEN/DARKEN blend.
- **Exposure:** marked unavailable. EV comp, metering and zebras are listed with the reason
  (Canon keeps exposure; zebras need a live image). `SET` changes nothing.
- **Low Light:** chroma NR.
- **System:** live heap and state, plus Q7b record words `H` and `W`.
- **Live View:** marked unavailable (no live image source yet, R-07; `docs/LIVE_VIEW_PLAN_30D.md`).
- **Develop:**
  - Three actions, `DEVELOP LATEST`, `VIEW LAST` and (Q8) `DEVELOP LAB`. The dial moves between
    them and wraps. `SET` runs the selected action.
  - A state line (`STATE`, `CODE`, `ROW`) and an output line (`OUT`, `FRAMES`, `KEEP CR2`).
  - Lines with the Q7b record: `D T R`, `E P Q`, `V K N` (Q8 moves `G C S` to `SYS`).

`DEVELOP LATEST` works on the newest DCF folder in `A:/DCIM` (`100`–`999`). It takes the 1–4 newest
`XXXXnnnn.CR2` there and writes `A:/SL/Snnnn_kk.JPG` (exclusive name, `kk` = 00–99, `nnnn` from the
newest CR2). Since Q8.2 it then copies that JPEG into the same DCIM folder as `IMG_mmmm.JPG`,
following the lab's export rules below. Originals are only ever opened read-only.

**Preview and `VIEW LAST` (Q7b):**
- **Preview file:** each developed row is also box-averaged into a 288×170 luma preview. A develop
  that succeeds writes the preview beside the JPEG as `A:/SL/Snnnn_kk.THM`: a 16-byte header
  (`SLT1`, size, BCD name) followed by 48,960 samples. A name slot is free only if neither the
  `.JPG` nor the `.THM` exists, so an old preview is never overwritten.
- **What `VIEW LAST` shows:** the preview developed in this menu session, from memory. Otherwise it
  reads the newest `.THM` in `A:/SL` inside the card session; the read is read-only. A missing or
  malformed preview gives `ERR 010C`.
- **Display:** each preview pixel takes the nearest live neutral ink, with no dithering (smooth
  tones can band), and fills the panel. `DIAL`, `SET` or `INFO` returns to the menu, and `MENU`
  closes it.

**Q7b diagnostic record:**
- **When it is written:** at the first check of a job that is not `GO`.
- **What it holds:** 14 words in resident BSS: the failed conditions, Canon state, times, rows and
  command counts (`q7.h` `Q7D_*`).
- **Where it goes:** the next job first writes the record to an exclusive `A:/SL/Q7DIAGkk.TXT`, as
  one line: `Q7D1` + 14 hex words + CRLF.

| Word | DEV/SYS label | Meaning |
|---|---|---|
| 0 `HEAD` | `D` | Bits 28..31 are `Q7_WHY_*` >> 4: 1 REQUEST, 2 PANEL, 4 STOCK, 8 CAPTURE. Bits 16..27 are flags: LCD_ON, LCD_DISABLED, GUI_SUSPENDED, BLIT_SUSPENDED, CMD_HOLD, POWER_OFF, NO_INK, LOST, NO_WINDOW, EVEN_REQ, DISMISSED, BLOCKED. The low 16 bits are the job status. |
| 1 `T_EVENT` | `T` | ms from the job start to the event (Canon clock `[0xE01C]`) |
| 2 `ROWS` | `R` | Row at the event << 16, plus the last row reached |
| 3 `T_TOTAL` | `E` | ms for the whole job |
| 4 `T_PREPASS` | `P` | ms to the first developed row |
| 5 `REQUEST`, 6 `DEV_REQ` | `Q`, `V` | The resident's request counter and the job's request |
| 7 `LAST_CMD` | `K` | The last CtrlSrv command the prefilter saw |
| 8 `COUNTS` | `N` | Commands << 16, plus panel draws during the job |
| 9 `GUI` | `G` | `[0x1BEC]` << 24, `[0x5C2C]` << 16, `[0x286C0]` << 8, `[0x1E90]` |
| 10 `CAPTURE` | `C` | `CaptureEventFlag` bits |
| 11 `MAIN_STATE` | `S` | `[0x27160]` |
| 12 `HEAD_WIN`, 13 `OWN_WIN` | `H`, `W` (SYS) | Canon's top window `[0x5C48]` and the resident's window |

## Q8: colour and the Develop Lab (`RESEARCH.md` §4af, §4ag)

Status: `[SRC]` `[RE]` `[EMU]` `[HOST]`. Q8 has not been run on a camera.

**Colour.** Q7c was flat. The develop now applies four fixes:
- dcraw's EOS 30D camera matrix;
- black 128 and white 3,100;
- a base tone table (`base_tone.inc`, rebuilt by `tools/q8_base_tone.py --check`), fitted to
  Canon's own in-camera JPEGs;
- each stock's tone as a mid-grey-anchored curve.

The first menu open of each boot sets `HILIGHT STD` and `CONTR 0`. Measured against Canon's
rendering, STD is 2.3–4.1 mean ΔE00, and the L* spread is 28.4 vs 28.3 on `_MG_2758`.

**`DEV` → `DEVELOP LAB`** (the third DEV action):
1. **Resolve the photo.** The lab reads the photo playback last showed (`[0x4198]` →
   `GetDirNumFromDcfID`/`GetFileNumFromDcfID`). If playback has not run since power-on, it falls
   back to the newest CR2 and the panel shows `NEWEST`.
2. **Find the RAW.** It finds `DCIM/ddd*/XXXXnnnn.CR2` for that number, which covers RAW+JPEG
   pairs.
   - If only a JPEG has the number: `NO RAW: JPEG ONLY PHOTO ddd-nnnn`.
   - If nothing has it: `PHOTO NOT ON CARD`.
3. **Load the preview.** It reads the CR2's 384×256 IFD2 strip once, then WB, the camera matrix
   and a 288×170 base. It never touches the 7 MB RAW.
4. **Pick a stock.** Each dial step re-renders the current stock's tone, colour, halation and
   bloom over that base. The result is quantised to 14 colours plus black and white, then
   programmed into Canon's overlay palette (`0xFFA1173C`).
   - The caption shows the stock, `ddd-nnnn` and `COLOR:FULL` or `COLOR:16`.
   - SET is accepted only once the shown preview is the selected stock.
   - **COLOR FULL** (the default where Canon offers the plane): the render also goes, in full
     colour, to Canon's YUV image plane (`0xFFA12F08`, `RESEARCH.md` §4an). Overlay entry 2
     turns transparent over the photo window. The plane is handed back to Canon's own buffer
     and layer state on COLOR 16, MENU, SET and every exit, before the buffer is freed.
     Canon refusing the plane (TV out, LCD off, no playback buffer) falls back to 16.
   - **COLOR 16**: each preview pixel takes its nearest palette colour, with no dithering, by
     the owner's choice (2026-12-07). Q8.3c's error diffusion (`RESEARCH.md` §4al) and Q8.3b's
     4×4 Bayer dither are removed; smooth gradients can band in 16 colours.
5. **SET.** It develops that CR2 with the chosen stock (single frame, HDR and multi-exposure
   off) into `A:/SL/Snnnn_kk.JPG`, then copies it to `DCIM/ddd*/IMG_mmmm.JPG`. The number
   mmmm is the highest free one below the source, else the highest free one below the folder's
   highest number.
   - It never overwrites a file and never raises the folder's highest number.
   - On a full card or a cancel, it removes the partial DCIM file.
   - The DEV tab then shows `OUT:Snnnn-kk DCIM:ddd-mmmm`.
6. **Exit.** MENU, JUMP, half-shutter or capture cancels. Every exit restores Canon's palette,
   provided it is still the lab's.

The lab does **not** open from inside PLAY (R-89). It is unproven that Canon playback indexes
and opens the export (R-90).

**Q8.1 (`RESEARCH.md` §4ah):**
- **Same-photo check.** Running the card's Q7c `ENGINE.BIN` on the card's `_MG_2759.CR2` reproduces the real `S2759_00.JPG` byte for byte with PORTRA, SOFT, −2. That JPEG is 14.8 ΔE00 from Canon's own rendering; Q8 PORTRA STD 0 is 5.3, and Q8 STD is 4.2.
- **Exif.** Every JPEG (`A:/SL` and the DCIM copy) now starts with an Exif APP1: Orientation copied from the CR2, Make/Model, ExifVersion, sRGB and size. Portrait frames therefore display upright.
- **Duplicate numbers.** When two CR2s share the photo's number in one folder, the lab refuses with `DUPLICATE CR2 NUMBER ddd-ffff` (`0x112`). The same number in different folders resolves by folder.

**Q8.2 (`RESEARCH.md` §4ai):**
- **Canon's JPEG layout.** Develops encode 4:2:2 (`SL_JPEG_H2V1`, `engine/src/jpeg.c`), and the file is Exif-only (no JFIF APP0): `SOI, APP1 Exif, DQT, SOF0(0x21/0x11/0x11), DHT…`, as in Canon's own JPEG embedded in the 30D's CR2s.
- **DEVELOP LATEST → DCIM.** DEVELOP LATEST also copies its JPEG into the folder, with the lab's rules: highest free number below the source, never above the folder's highest number, never overwriting. A failed copy reports `0x110`/`0x111`/`0x107`/`0x108`, and the `A:/SL` JPEG stays.
- **Stock looks.** A camera-side look layer (`develop.c` `LOOKS[]`) gives each stock its own WB, saturation, contrast, fade and split tone. B&W stocks get colour-filter responses (TMAX32 red, DELTA32 yellow, TRI-X mild yellow). The develop and the lab preview apply it at the same point. `engine/profiles` is unchanged.
- **Playback rotation.** Not implemented (R-93). Canon's Auto rotate set to On (computer only) shows portrait frames full-size and upright when the camera is held vertically.

**Q8.3 Glitch & Q8.3b preview-display recovery (`RESEARCH.md` §4aj, §4ak).** While the Develop Lab image is showing, INFO cycles
between STOCK, GLITCH and SYNC (updating the strip immediately via `menu_dirty`). The rear Quick Control Dial changes the
highlighted field. GLITCH offers OFF, BRIDGE, CROSS and STUCK. SYNC 0–3
controls horizontal tears independently. Both start at OFF/0 whenever the
Lab opens. SET develops and saves the selection on screen **only after** `paint_lab()` confirms all 170 photo rows of the current `render_gen` have painted (`painted_gen == render_gen`); if repaint fails to complete, the Lab aborts fail-closed with `0x113` (`PREVIEW DISPLAY FAILED`) without touching Canon's palette. These controls
apply to this Lab session. The preview is 288×170 with a narrow non-overlapping settings strip.
See [the 30D qualification sequence](../../docs/Q83_DEVELOP_LAB_30D.md).

| Check | What it runs |
|---|---|
| `q8_preview_quality.py` | Retired with dithering (2026-12-07). It compared Q8.3c error diffusion with the Q8.3b Bayer dither; its evidence stays at `013af76`. `r78_check.py` now rejects any dithered Lab or VIEW pixel (`q8_lab_preview_dithered`, `q7b_view_dithered`). |
| `q8_bend_check.py` | Real 30D CR2s under ARM emulation. INFO and both dial directions, three chroma faults, independent sync, ignored early SET, preview-to-JPEG agreement, palette restore and original hashes. The chroma-disabled, sync-disabled and export-disabled controls fail. |

| Check | What it runs |
|---|---|
| `q8_color_check.py` | `ENGINE.BIN` under qemu-arm on four CR2s against Canon's embedded JPEG: STD ΔE00, L* percentiles and chroma, plus stock distinctness (≥ 1.0 ΔE00, DISTINCT/SUBTLE tier) and, since Q8.2, C6: every pair of stocks ≥ 3.0 mean ΔE00 over the scenes and ≥ 1.5 per scene. `--expect-fail` on a Q7c build is the negative control. `--expect-fail-check C6` on a `Q8_MUTANT=NO_LOOK` build must fail C6. |
| `q8_lab_check.py` | The lab job in the qemu runner (`test_develop.c --lab`), with an emulated 4bpp panel framebuffer (`g_fb`) driven through `Q7_OP_PREP`/`Q7_OP_PAINT`. Scenarios:<ul><li>L1–L9: preview, every stock, switch timing, SET agreement, RAW+JPEG pair, JPEG-only, missing photo, collisions, full card, cancel, loss, MENU exit and palette restore, CR2 hashes, the folder's highest number;</li><li>Q8.1 L10–L11: same number across folders; duplicate CR2 numbers in one folder;</li><li>Q8.1/Q8.2 E1: Exif orientation (`--cr2-portrait`), Canon layout (SOF0 4:2:2, no JFIF APP0, full decode);</li><li>Q8.2 D1–D3: DEVELOP LATEST copy into DCIM, no free number, card full;</li><li>Q8.3b L12–L13: blocked-repaint fail-closed (`0x113` `PREVIEW DISPLAY FAILED`, `commit=0`, palette untouched, 0 writes); middle of 3 RAW+JPEG pairs + pre-existing 0-byte `S2762_00.JPG` orphan recovery → `S2762_01.JPG` + `IMG_2760.JPG`, STD/GOLD/SUPERIA/Glitch distinct in `g_fb`;</li><li>A1: preview vs exported JPEG (tone, blurred ΔE00, chroma).</li></ul>Mutants `IGNORE_STOCK`, `ABOVE_MAX`, `NO_RESTORE`, `TAKE_FIRST`, `ORIENT1`, `NO_LATEST_EXPORT`, `420`, and `ALLOW_UNPAINTED_SET` must fail. |
| `r78_check.py` `lab_session` + `lab_preview_session` | The real resident runs the lab job through Canon's FIO, GUI window compositor, and pinned DCF entry points: refusal paths (JPEG-only `0x10D`, no preview `0x10F`, NULL DCF manager), plus full middle-shot `101-2762` preview session verifying `paint_lab` VRAM, `dev_prog == 0`, `0xFFA1173C` palette, `CMD_CLOCK_TICK` survival, `CMD_INFO` immediate repaint, `CMD_DIAL_CW` `BRIDGE`, early `SET` refusal, `CMD_MENU` clean cancel/palette restore/0 heap leak, and blocked-repaint fail-closed `0x113` (`PREVIEW DISPLAY FAILED`). Mutants `q8_lab_skips_manager_check`, `q8_lab_noraw_not_reported`, `q8_lab_skips_dirty_repaint`, and `q8_lab_allows_unpainted_set` must fail. |

## Card session (R-29, `RESEARCH.md` §4ac)

- **Lock:** `card_lock` calls Canon's `CfProtectOn` only after proving that `SRec_Cf` is parked in
  its receive queue or at its `RecordCfEventFlag` gate. It re-proves this under IRQ lock and
  records Canon's protect generation `[0x1BEC]`.
- **Per-call check:** the module calls `check()` before every card call and every developed row.
  - `CANCEL` (MENU/JUMP/DELETE/PLAY, half-shutter, capture) closes the files and removes the
    partial output. Since Q7b, a cancel also carries every failed condition as `Q7_WHY_*` bits
    (`0x10` request, `0x20` panel, `0x40` stock state, `0x80` capture). These bits only label the
    cancel; any non-zero bit still cancels, exactly as before.
  - `LOST` (generation moved, recorder unparked, power-off) stops with no further card call.
- **Unlock:** `card_unlock` calls `CfProtectOff` only while the generation is unchanged.
- **Yield:** the job sleeps one tick every 8 rows. `PowerMgr` (32) is Canon's idle loop, so this
  sleep is not needed; it is harmless (`RESEARCH.md` §4ad).

## Build and verify (WSL)

```sh
OUT=$HOME/sl-q7 bash payload/q7/build.sh          # SL/ENGINE.BIN, pair.inc, AUTOEXEC.BIN
python3 tools/q7_photo_check.py $HOME/sl-q7 IMG_A.CR2 IMG_B.CR2   # two EOS 30D CR2s (private)
python3 tools/q7_rom_check.py  /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/r78_check.py     /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/loader_contract_check.py /path/to/30D_F87F0000_64K.bin \
    --main /path/to/item1_MAIN_FIRMWARE.bin \
    --payload $HOME/sl-q7/boot/r78.bin --symbols $HOME/sl-q7/boot/r78.syms
python3 tools/autoload_card.py self-test --payload $HOME/sl-q7/AUTOEXEC.BIN
python3 tools/q7_card.py self-test $HOME/sl-q7
python3 tools/q7_card.py build $HOME/sl-q7 Q7.img && python3 tools/q7_card.py verify $HOME/sl-q7 Q7.img
```

| Check | What it runs |
|---|---|
| `q7_photo_check.py` | The exact `ENGINE.BIN` under qemu-arm (ARM926) over real EOS 30D CR2s with POSIX services. Covers every film, HDR, multi-exposure, NR and blend mode, the stack watermark and arena high-water marks, cancel and loss unwinds, and original-CR2 hashes. Q7b adds: every `.THM` equals its JPEG box-downscaled; the diagnostic record and `Q7DIAGkk.TXT`; VIEW in-session, by scan, newest-first; corrupt-preview refusals; stale-preview exclusivity. |
| `q7_rom_check.py` | Canon's real kernel objects and `SRec_Cf` body in Unicorn against the built resident's `card_lock`/`card_unlock`. Six scenarios, each with a resident mutant that must fail. |
| `r78_check.py` | The whole resident with the whole module in Canon's GUI, CtrlSrv and heap code, including `develop_session`: `DEV` → `SET` through Canon's FIO and dirLib wrappers with half-shutter, MENU and card-loss interruptions, each with its Q7b record and the `Q7DIAG00.TXT` save. `view_session` (Q7b) renders a `.THM` through the real resident draw path. |

Host and emulator success is not evidence of camera compatibility (`AGENTS.md`). The CR2
fixtures are private photographs and never enter Git.
# Q8.4 controls and cube development

See [EOS 30D Develop Lab and settings](../../docs/Q84_DEVELOP_LAB_30D.md) for
the current settings, color viewer, `LOOK.SL3`, and fast or full output.
