# EOS 30D bootloader video capture: the full 64 KB window, read-only (fw 1.0.6)

Prepared 2026-12-02 on `platform/bootrom-video-capture-8e3d`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/bootrom-video-capture-8e3d`, from `3be0c17` (the
reviewed bootloader fact probe), with the physical probe record and `tools/bootrom_verify.py`
brought in from `master` `8b6480e`. Offline only: no camera, CF card, flash, NVRAM, bootflag or
MPU access, no deployment. Tags follow `PROJECT_STATE.md`.

## 1. Answer

The fact probe (`b32e147`) ran on the 30D: the window `0xF87F0000`–`0xF87FFFFF` is readable from
Canon's update dialog, its CRC-32 is `F2139226`, and the SL text and input paths drew and stepped
32 pages (`[EXEC]` `[FEAT]`, `VERIFICATION.md`). The open facts (card marker offsets, string
callers, flag consumer, recovery path) need the whole image, and photographing it page by page
is impractical.

This branch delivers the capture as working code:

- **`payload/text/bootcap.c`**, a client of the same SL text and SL input glue, in the same
  two-word `30D00107.FIR` container as the probe. The first key reads the window once and shows
  its CRC-32 and used-byte count, which must equal the probe's `F2139226` / `0E496`. SET then
  plays the window as **2,428 self-checking data pages** of 27 bytes in automatic bursts. Each
  burst covers 0x80 pages at a dial-selected pace, and a STEP mode is the fallback.
- **`tools/bootcap_decode.py`** reads a video of the LCD, or frames, or transcribed text. It uses
  the flasher's own font bitmaps as OCR templates and fits the dialog box corners to the known
  text grid. It checks every page, votes across frames and passes, and rebuilds the 64 KB image.
  It writes the image only when every page is present and the image's CRC-32 matches the CRC
  the camera showed. The image must also match the hardware probe fingerprint
  (`tools/bootrom_verify.py`).
- **`tools/bootcap_fir.py`** packages and verifies the blob in emulation, and
  **`tools/bootcap_m1_review.py`** repeats the probe's M1 access audit and protection-unit trace
  on it.

Status: **built and verified offline; M1 self-review below says GO for a physical run, which
still needs the operator's explicit authorization.** No `[EXEC]` claim is made for the capture.
Every ROM used here is synthetic.

## 2. What is reused, unchanged

| Item | Source | Evidence |
|---|---|---|
| Window `[0xF87F0000, 0xF8800000)` | Canon's type-5 digest window (`bootprobe_fir.window_fact`, re-checked each run) | `[RE]`; read on the 30D `[EXEC]` |
| Container: draw callback word `0x801C60`, case-7 word `0x806280`, blob at `0x904A00` | `sl_input_fir.place` via `bootprobe_fir.image` | `[EXEC]` (every SL input FIR, the probe) |
| Text: `sl_text.c` (box, font, text), 3 lines × 23 columns | compiled unchanged | `[EXEC]` |
| Input: `sl_input.c` (Quick Control Dial, SET; message task) | compiled unchanged | `[EXEC]` `[FEAT]` |
| Redraw: `show 0x88BAB0` + `flush 0x88F6D0` from the message task | as `sl_msg` | `[EXEC]` |
| Nothing read before the first key (Canon's `{0x61,1}` handshake follows the first draw) | as the probe | `[EXEC]` on the probe |

The blob calls only these six externals; `tools/bootcap_m1_review.py` A checks that set.

## 3. Design

### 3.1 Pages

All values are hexadecimal. Offsets are relative to `0xF87F0000`.

| Page | Line 0 | Line 1 | Line 2 |
|---|---|---|---|
| Before the first key | `CAP F87F0000-F87FFFFF` | `SET OR DIAL: READ ROM` | `BOOTCAP 1 PAGES 097C` |
| Control | `CRC cccccccc USED uuuuu` | `NEXT pppp/097C PASS n` | `MODE m BURST 80` or `MODE 0 STEP` |
| Data page `p` | `oooo` + 9 bytes | `kkkk` + 9 bytes | `pppp` + 9 bytes |

- Data page `p` (`0` to `0x97B`) shows the 27 bytes at offset `o = 27·p`. The last page starts
  at `0xFFE5` and overlaps the one before it by 20 bytes, so every page is full.
- `kkkk` is CRC-16/CCITT-FALSE (poly `0x1021`, init `0xFFFF`) over the offset (2 bytes, big
  endian), the page number (2 bytes, big endian), and the 27 data bytes. One misread digit, a
  torn frame, or a wrong page/offset pairing is rejected (tests: every single-digit error).
- Every glyph is one of the 16 hex digits or a space in a fixed column. The font is monospaced
  at 22 px, so a line uses 526 of the 560 px.

### 3.2 Controls (Quick Control Dial and SET only)

| State | Dial | SET |
|---|---|---|
| Before the first key | Any first event reads the window (CRC-32, used count), then shows the control page | Same |
| Control page | `MODE` 0..8, wraps | `MODE ≥ 1`: show 0x80 pages from `NEXT`, each followed by `2^(MODE+16)` delay-loop iterations, then the control page. `MODE 0`: show page `NEXT` and stay |
| Data page | Previous / next page; off either end returns to the control page | Next page |

- A pass ends on the last page: the burst stops, `NEXT` wraps to 0 and `PASS` counts up.
- A full pass is 19 SET presses.
- The default `MODE` is 5 (2^21 iterations per page).
- Wall time per iteration on DIGIC II is **not measured**. The operator picks the mode on the
  first burst (§6), and the decoder reports frames per page with a pacing hint.

### 3.3 Reads, writes, timing

- **Reads.** Every flash access goes through `rom8()`: `lsl #16; lsr #16; add #0xF8000000;
  add #0x7F0000; ldrb`. So every address is inside the window by construction. Reads happen
  only in Canon's message task: the first-key scan (65,536 bytes once) and `load()` (27 bytes
  per page). Draws format from RAM (`cur[]`), so no draw reads flash.
- **Writes.** The blob writes only its own variables and the stack. The static audit resolves
  all 41 stores (§5).
- **During a burst** the message task does not return to its queue. Keys pressed meanwhile are
  handled after the burst ends. A power-switch `TERMINATE` is answered at the end of the burst
  (the MPU may cut power first, which is equivalent to a battery pull on a write-free path).
  Keys should not be pressed during a burst.
- **Stack.** The burst path adds `sl_msg` 8 + `sl_input_key` 16 + `sl_input_event` 40 = 64 B
  before Canon's flush. Its draw chain is 120 B. The probe's hardware-run path was 0 + 136 B.
  That is +48 B on a 4,096 B task stack whose headroom is unmeasured (R-16, R-61).
- **Size.** The blob is 2,128 B (the probe's was 4,580 B). The FIR is 1,069,648 B.

## 4. Host decoder

```
python3 tools/bootcap_decode.py --dec <30d106.dec> --corners X0,Y0,X1,Y1,X2,Y2,X3,Y3 \
    pass1.mp4 [pass2.mp4 ...] -o bootloader.bin [--calibrate grid.png] [--partial]
```

1. **Frames.** Videos are decoded with ffmpeg (`--ffmpeg`, `--ffprobe`, optional `--fps`). Image
   files, directories, and `.txt` transcriptions (3 lines per frame) are also accepted. Inputs
   are merged, so a second pass fills the gaps of the first.
2. **Geometry.** `--corners` gives the dialog box's four corners in the video frame (top-left,
   top-right, bottom-right, bottom-left). For each input the decoder refines them:
   - it measures every glyph cell's sub-pixel correlation peak on the best of the first 30
     frames;
   - it fits a homography by least squares, in 3 rounds.

   It fits from three different frame triplets and keeps the candidate (the given corners
   included) under which most of those 30 frames read as CRC-valid pages, so a fit that locks
   onto a wrong grid cannot win. Hand-picked corners within about 10 px are enough. `--calibrate`
   writes the rectified first frame with the expected cell grid.
3. **OCR.** The box is rectified at half scale, about the LCD's own resolution. Each line is
   aligned, each cell is matched by normalised correlation against the 16 hex glyphs from the
   flasher's HCanonGothic, and spaces are found by contrast. Both text polarities are handled.
4. **Checks.**
   - Each frame must have the layout, a page number below `0x97C`, an offset that matches the
     page, and a CRC-16 that matches the shown check. Torn and smeared frames fail here.
   - CRC-valid readings of a page are voted on. A tie leaves the page unresolved.
   - The last page must equal its neighbour in the 20-byte overlap.
   - The image must be complete and its CRC-32 and used count must equal every control page
     read from the video. `--expect-crc` adds an expected value. The probe fingerprint
     (`bootrom_verify.mismatch`) must match unless `--no-probe-check`, which is for synthetic
     tests only.
   - The output file is written only when every check passes. `--partial` writes
     `OUT.partial` with `0xFF` holes and `OUT.missing` with the missing page numbers.
5. **Report.** It lists rejected frames by reason, missing page ranges, readings per page, and
   a pacing hint.

## 5. Offline verification (2026-12-02)

Environment: WSL Ubuntu, arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3, unicorn 2.1.4,
capstone 5.0.7, numpy 1.26.4, Pillow 10.2.0, ffmpeg 9.1 (Windows build, called from WSL).
Canon inputs (outside the repository): `30d00106.fir` `1108426e…3722`, decrypted
`2f6c14d6…591a5f`, `item1_MAIN_FIRMWARE.bin`.

```
bash payload/text/build_bootcap.sh
python3 -I tools/bootcap_fir.py <30d00106.fir> <30d106.dec> build/bootcap/bootcap.elf build/bootcap/30D00107.FIR
python3 -I tools/bootcap_m1_review.py <30d106.dec> build/bootcap/bootcap.elf
python3 -I tools/transition_audit.py <30d00106.fir> <30d106.dec> <item1_MAIN_FIRMWARE.bin> build/bootcap/30D00107.FIR
cd tools && SL_DEC=<30d106.dec> python3 -m unittest -v test_bootcap_decode test_bootrom_verify
```

| Check | Result |
|---|---|
| Window fact (Canon's type-5 digest window) | ok; moved-window control rejected |
| `cfw_fir.selfcheck` | 6 flasher bytes changed (words `0x801C60`, `0x806280` only); the FIR check takes the error-dialog path; Canon relay control ok |
| Before the first key | `CAP F87F0000-F87FFFFF` / `SET OR DIAL: READ ROM` / `BOOTCAP 1 PAGES 097C`; **zero** ROM reads |
| First key | exactly 65,536 ROM reads (each byte once), no pace; control page CRC-32 == zlib, used count exact |
| Six synthetic ROMs: A sibling-shaped, B erased, C random, D edges, E ascending, F shaped to the hardware probe fingerprint | each: dial wrap of MODE 0..8 (±1, +3, −3, Main Dial), then a full automatic pass of 19 SETs through Canon's real MPU dispatcher and case 7. Every flush runs the blob's real draw. All 2,428 data pages equal the model in order, with one pace of `2^(MODE+16)` and 27 ROM reads per page, and no draw reads the ROM. The control page after each burst is exact, and the pass ends at `NEXT 0000 PASS 1` |
| End to end | the drawn frames, decoded by `bootcap_decode`, give each ROM back byte-exact; ROM F passes `bootrom_verify` (CRC-32 `F2139226`, sector counts, landmarks) |
| STEP mode (ROM A) | SET/dial single steps, a 3-detent step in one redraw, −6 past page 0, both ends to the control page, last page `FFE5`, no pace in STEP |
| `pace()` | real loop: n iterations (0 → 1), `2n+1` instructions, no memory access |
| Confinement | code only in the blob, Canon's case 7 and the stubs; writes only stack and blob; no forbidden instruction; every glyph exists and every line fits |
| Controls (each must be rejected) | **13/13**: mirror read; store into the window; read before the first key; draw reads ROM; CRC-16 polynomial; offset not in CRC; last page not clamped; pace count wrong; burst past the pass end; MODE dial ignored; byte order in a line; case-7 hook not patched; Canon's draw callback kept |
| Reproducible build | three fresh output directories: blob `bf06d118bad816cf0e66a042e849fb2b7eae4361d44c661a8a82a1eba6e12f00`; FIR `e82674754a6663fae07e5d52d83051a4af4ee484f5f5f03acfb1fc62321bdb49` from two of them, identical; the control build inside `bootcap_fir.py` also matches |
| `bootcap_m1_review.py` A | 428 code words; one window load (`0x904C7C`, in `rom8`, sequence proven); all 41 stores resolved to the blob's variables or stack; externals exactly the six `[EXEC]` ones; 5/5 binary mutants rejected (store into window, load through ROM data, branch to ROM data, CP15 write, unbounded offset) |
| `bootcap_m1_review.py` B | flasher PU trace unchanged from the probe review (B1–B3 + 2 controls) |
| `bootcap_m1_review.py` C | burst 64 B before flush + draw 120 B = 184 B SL share (probe on camera 136 B, +48 B); read paths 96 B / 88 B |
| `transition_audit.py` | this FIR: hosted, 2 flasher words, **fails=-** (no `F` this time: no flash-space literal in the blob); audit facts and controls pass; `RESULT: PASS` |
| `test_bootrom_verify` | 7/7 |
| `test_bootcap_decode` (18 tests) | text: round trip, coverage/overlap, **every single-digit error in 3 pages detected**, torn frames, structure, missing pages listed, ties unresolved / 2:1 resolved, overlap disagreement, camera CRC mismatch, expected CRC, probe fingerprint, CLI + `--partial`. OCR: exact reads in both polarities, control-page CRC, corners off by up to 10 px refined to < 1 px on the text grid; full 2,428-page run (1–2 clean frames per page plus 10 % torn and 6 % smeared transitions): image byte-exact, no clean frame misread, no wrong CRC-valid reading. Video: two passes encoded with x264 (CRF 23, 4:2:0) through Windows ffmpeg 9.1; pass 1 alone fails and lists exactly the dropped range `05DC-06A3`; both passes give the ROM byte-exact with `--expect-crc` |

Every ROM is synthetic. Every frame is rendered from the flasher's font and passed through a
simulated camera. The checks show that the capture shows what it claims and that the decoder
rebuilds it. They show nothing about the 30D bootloader or about real LCD footage.

## 6. M1 hand-off (prepared, not executed)

This needs the operator's explicit go-ahead. It writes nothing to the camera. The FIR is not
archived in `FIR_MANIFEST.md` and is not a release.

1. Fully charged battery or AC adapter. Copy `30D00107.FIR` (`e8267475…1bdb49`, 1,069,648 B) to the root of a CF card
   that holds no other `.FIR`.
2. Put a second camera or phone on a tripod facing the 30D's LCD. Fill the frame with the LCD,
   lock focus and exposure, and avoid glare. Record at 30 or 60 fps.
3. *MENU → Firmware update → OK.* The box shows `SET OR DIAL: READ ROM`. Press **SET** once.
   The control page must show `CRC F2139226 USED 0E496`. If it does not, stop and record it.
4. Start recording. Press **SET** once and watch the burst: page numbers on line 2 should change
   steadily. Do not touch the controls during a burst. Aim for each page staying up for at least
   3 video frames (0.1 s at 30 fps). After the first burst, the decoder's
   `readings per page` line and pacing hint confirm the rate. When the control page returns,
   change `MODE` with the Quick Control Dial if needed (higher is slower), then press SET for
   the next burst. Repeat until `NEXT 0000/097C PASS 1` (19 bursts at 0x80 pages).
5. Optionally record a second pass, which fills any gaps. Turn the power switch off, or pull the
   battery if the dialog froze. Confirm that 1.0.6 boots and takes a picture.
6. Decode with §4. The run is complete only when the decoder prints `PASS` and its CRC-32 equals
   `F2139226`.

**Reading the result.** If no pages change during a burst and only the last page of each burst
appears, the display is not presented while the message task is busy (R-61). In that case use
`MODE 0` (STEP), filming each page with SET. A reset during a burst points to a watchdog
starved by the burst (R-61). Use a lower `MODE` or STEP. Nothing was written in either case.

## 7. What remains

- The physical run (§6), then RE of the full image for B-R1, B2, F4 (marker offsets) and F7
  (flag consumer).
- B-R3, the per-camera parameter backup, lies outside this window. This capture does not
  provide it.
- The FIR release gate and `release/autoload/v0.1.0-alpha/GATE.json` stay WITHHELD. Nothing here
  changes a gate.

## 8. Self-review (AGENTS.md checklist, M1 design)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Window, container, text, input and message-task redraw are the probe's `[EXEC]` paths. New and unevidenced: LCD presentation and watchdog service during a multi-second burst in the message task (R-61 (1)) |
| 2 | Identities/addresses traced | **Pass.** No new Canon address. `show`/`flush`/`DLG_WIN` are `sl_input.c`'s; the window is re-checked by `window_fact` each run |
| 3 | Related-model carry-over labelled | **Pass.** None used |
| 4 | Performance measured or labelled | **Pass.** Emulated: scan 65,536 reads, 27 reads per page. Wall time per MODE and per page on DIGIC II is unmeasured and only estimated as operator-tuned (R-61 (4)) |
| 5 | Reversibility / brick safety | **Pass.** Read-only, route A, Canon's write-free error path, no MPU message, no card write. Statically: one bounded window load, every store resolved. Worst cases: freeze, burst invisible, watchdog reset, delayed power-off. Each is recovered by power switch or battery pull, and nothing is written |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real blob runs on Canon's real dispatcher and case 7 under Unicorn; the decoder reads frames rendered with Canon's font through a simulated camera and real H.264. ROMs and footage are synthetic, so this is `[EMU]`/`[HOST]` only. Every positive check has rejected controls (13 + 5 + decoder negatives) |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]`; existing `[EXEC]`/`[RE]` cited. No new `[EXEC]`/`[FEAT]`/`[PHOTO]` |

**M1 verdict: GO** for the physical run in §6 once the operator authorizes it. Residuals are
R-61 (and R-60 (1), (3)); none can write anything, and each is detected by the procedure or the
decoder.
