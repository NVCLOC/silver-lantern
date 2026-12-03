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
  burst covers up to 0x80 pages at a dial-selected pace and ends after the page on screen as
  soon as a key or the power switch is waiting (§9). A STEP mode is the fallback.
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

**Update 2026-12-02 (§10): run on the 30D `[EXEC]` `[FEAT]`.** The capture ran from the card and
a hand-held video of one pass decodes to the full window: 2,428/2,428 pages, CRC-32 `F2139226`,
probe fingerprint match, SHA-256 `8b0ec62d…1080e`. The camera's LCD shows each glyph row twice,
which `bootcap_decode.py` does not model; `tools/bootcap_track.py` does.

## 2. What is reused, unchanged

| Item | Source | Evidence |
|---|---|---|
| Window `[0xF87F0000, 0xF8800000)` | Canon's type-5 digest window (`bootprobe_fir.window_fact`, re-checked each run) | `[RE]`; read on the 30D `[EXEC]` |
| Container: draw callback word `0x801C60`, case-7 word `0x806280`, blob at `0x904A00` | `sl_input_fir.place` via `bootprobe_fir.image` | `[EXEC]` (every SL input FIR, the probe) |
| Text: `sl_text.c` (box, font, text), 3 lines × 23 columns | compiled unchanged | `[EXEC]` |
| Input: `sl_input.c` (Quick Control Dial, SET; message task) | compiled unchanged | `[EXEC]` `[FEAT]` |
| Redraw: `show 0x88BAB0` + `flush 0x88F6D0` from the message task | as `sl_msg` | `[EXEC]` |
| Nothing read before the first key (Canon's `{0x61,1}` handshake follows the first draw) | as the probe | `[EXEC]` on the probe |
| Message-task queue `*0x1BDC`: `CreateMessageQueue 0x8C01A8(0x801284, 0x28)` on the error path; type word 4 at `+0`, waiting-message count at `+0x18` (Canon's own accessor `0x8C0DB4`) | read, never written, by `pending()` (§9) | `[RE]`; `[EMU]` with Canon's queue code on the booted flasher kernel (`bootcap_m1_review.py` D) |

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
| Control page | `MODE` 0..8, wraps | `MODE ≥ 1`: show up to 0x80 pages from `NEXT`, each followed by `2^(MODE+16)` delay-loop iterations, then the control page. Before each page the burst stops if any message waits for the message task (§3.3). `MODE 0`: show page `NEXT` and stay |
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
  per page). Draws format from RAM (`cur[]`), so no draw reads flash. `pending()` reads the
  RAM word `0x1BDC` and, only for a word-aligned pointer in `[0x1000, 0x1FFFE0)`, words 0 and
  6 of the object it points to.
- **Writes.** The blob writes only its own variables and the stack. The static audit resolves
  all 42 stores (§5).
- **During a burst** the message task does not return to its queue between pages. That task
  also receives the power switch: the MPU's `TERMINATE` (`0x5C`) is posted as message 5, whose
  case sends `COM_CMD_SHUT_DOWN`, and the MPU's `SHUT_DOWN` (`0x52`) as message 6. Before each
  page, the burst reads the queue's waiting-message count (as Canon's accessor `0x8C0DB4`
  does) and ends if it is not zero, or if the queue object is not recognisable. A key or the
  power switch therefore waits at most for the page on screen (its pace, `2^(MODE+16)`
  iterations), and a SET still waiting behind another message shows no page. NEXT keeps the
  next unshown page, so no page is skipped (§9).
- **Stack.** The burst path adds `sl_msg` 8 + `sl_input_key` 16 + `sl_input_event` 48 = 72 B
  before Canon's flush. Its draw chain is 120 B. The probe's hardware-run path was 0 + 136 B.
  That is +56 B on a 4,096 B task stack whose headroom is unmeasured (R-16, R-61).
- **Size.** The blob is 2,228 B (the probe's was 4,580 B). The FIR is 1,069,748 B.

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
`2f6c14d6…591a5f`, `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`.

The results below are for the build after the R-61 review (§9). The review first rebuilt
`7369929` independently in a fresh directory and matched its recorded blob `bf06d118…2f00` and
FIR `e8267475…bdb49`; those artifacts are superseded.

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
| Message queue (ROM A, R-61) | `*0x1BDC` points at an object laid out as `CreateMessageQueue` builds it; messages arrive during a page's pace as `PostMessageQueue` counts them. One message during page 1 or page 0x40: the burst ends after that page, the message is still waiting, NEXT is the next page. SET, SET and `TERMINATE` during page 5: no page after page 5, both waiting SETs show only the control page, `TERMINATE` is next. A dial during a burst ends it and then changes MODE. A null, unaligned, below-`0x1000`, window or sysMemTop pointer and a type-5 object each stop the burst with no page, no ROM read and no pace; STEP still shows a page with no queue object. A pass of 35 randomly interrupted bursts decodes byte-exact |
| `pace()` | real loop: n iterations (0 → 1), `2n+1` instructions, no memory access |
| Confinement | code only in the blob, Canon's case 7 and the stubs; writes only stack and blob; no forbidden instruction; every glyph exists and every line fits |
| Controls (each must be rejected) | **19/19**: mirror read; store into the window; read before the first key; draw reads ROM; CRC-16 polynomial; offset not in CRC; last page not clamped; pace count wrong; burst past the pass end; MODE dial ignored; byte order in a line; queue ignored (the `7369929` behaviour); queue checked only after a page; STEP depends on the queue; queue type not checked; capacity read as the count; queue pointer not bounded; case-7 hook not patched; Canon's draw callback kept |
| Reproducible build | three fresh output directories: blob `5502a172541c0677d9e65c86bf040441e47ecefb11d97c076811f77911971803`; FIR `85eb1a4e34dec9c08bf418201571ae8937fc084a45dbc63cd450898879a2b2b8` (1,069,748 B) from two of them, identical; the control build inside `bootcap_fir.py` also matches |
| `bootcap_m1_review.py` A | 452 code words; one window load (`0x904C7C`, in `rom8`, sequence proven); all 42 stores resolved to the blob's variables or stack; `0x1BDC` the only Canon variable added, loads through it Canon-owned; externals exactly the six `[EXEC]` ones; 6/6 binary mutants rejected (store into window, load through ROM data, branch to ROM data, CP15 write, unbounded offset, store into Canon's queue) |
| `bootcap_m1_review.py` B | flasher PU trace unchanged from the probe review (B1–B3 + 2 controls) |
| `bootcap_m1_review.py` C | burst 72 B before flush + draw 120 B = 192 B SL share (probe on camera 136 B, +56 B); read paths: page 104 B, scan 96 B, queue 72 B |
| `bootcap_m1_review.py` D | Canon's code on the booted flasher kernel: the error path's `CreateMessageQueue(0x801284, 0x28) → *0x1BDC` (both copies); accessor `0x8C0DB4` reads type 4 and `+0x18`; `CreateMessageQueue` + `PostMessageQueue`: count == accessor == `+0x18` after each post, post 41 fails `0xD`; the blob's `pending()` equals Canon's count for 0..0x28 and reads only `0x1BDC`, `+0`, `+0x18` (control: a load moved to `+0x1C` disagrees); 6 unusable queues return 1; Canon's `TERMINATE` poster `0x805C14` posts `{5,0,0}` with room and asserts (`0x8D286C`, line `0x73A`) into a full queue |
| `transition_audit.py` | this FIR (`85eb1a4e`): hosted, 2 flasher words, **fails=-** (no flash-space literal in the blob); audit facts and controls pass; `RESULT: PASS` |
| `test_bootrom_verify` | 7/7 |
| `test_bootcap_decode` (18 tests) | text: round trip, coverage/overlap, **every single-digit error in 3 pages detected**, torn frames, structure, missing pages listed, ties unresolved / 2:1 resolved, overlap disagreement, camera CRC mismatch, expected CRC, probe fingerprint, CLI + `--partial`. OCR: exact reads in both polarities, control-page CRC, corners off by up to 10 px refined to < 1 px on the text grid; full 2,428-page run (1–2 clean frames per page plus 10 % torn and 6 % smeared transitions): image byte-exact, no clean frame misread, no wrong CRC-valid reading. Video: two passes encoded with x264 (CRF 23, 4:2:0) through Windows ffmpeg 9.1; pass 1 alone fails and lists exactly the dropped range `05DC-06A3`; both passes give the ROM byte-exact with `--expect-crc` |

Every ROM is synthetic. Every frame is rendered from the flasher's font and passed through a
simulated camera. The checks show that the capture shows what it claims and that the decoder
rebuilds it. They show nothing about the 30D bootloader or about real LCD footage.

## 6. M1 hand-off (prepared, not executed)

This needs the operator's explicit go-ahead. It writes nothing to the camera. The FIR is not
archived in `FIR_MANIFEST.md` and is not a release.

1. Fully charged battery or AC adapter. Copy `30D00107.FIR` (`85eb1a4e…a2b2b8`, 1,069,748 B, §9) to the root of a CF card
   that holds no other `.FIR`.
2. Put a second camera or phone on a tripod facing the 30D's LCD. Fill the frame with the LCD,
   lock focus and exposure, and avoid glare. Record at 30 or 60 fps.
3. *MENU → Firmware update → OK.* The box shows `SET OR DIAL: READ ROM`. Press **SET** once.
   The control page must show `CRC F2139226 USED 0E496`. If it does not, stop and record it.
4. Start recording. Press **SET** once and watch the burst: page numbers on line 2 should change
   steadily. Leave the controls alone during a burst: any key ends it after the page on screen
   and brings back the control page, with NEXT at the next page, so nothing is lost but the
   burst must be started again. Aim for each page staying up for at least
   3 video frames (0.1 s at 30 fps). After the first burst, the decoder's
   `readings per page` line and pacing hint confirm the rate. When the control page returns,
   change `MODE` with the Quick Control Dial if needed (higher is slower), then press SET for
   the next burst. Repeat until `NEXT 0000/097C PASS 1` (19 bursts at 0x80 pages).
5. Optionally record a second pass, which fills any gaps. Turn the power switch off, or pull the
   battery if the dialog froze. The power switch also works during a burst: the burst ends after
   the page on screen and the camera should switch off within about one page time. Record how
   long it took. Confirm that 1.0.6 boots and takes a picture.
6. Decode with §4. The run is complete only when the decoder prints `PASS` and its CRC-32 equals
   `F2139226`.

**Reading the result.** If no pages change during a burst and only the last page of each burst
appears, the panel does not show flushes made while the message task is busy (R-61 (1); the
flush itself is synchronous, §9). In that case use `MODE 0` (STEP), filming each page with SET.
If SET in `MODE ≥ 1` shows no page and NEXT does not move, the queue check is failing safe;
record it and use STEP. A reset during a burst is not expected, because the flasher services no
watchdog (§9); stop and record it. If the camera stays on clearly longer than one page time
after the power switch, pull the battery and record it. Nothing was written in any of these
cases.

## 7. What remains

- ~~The physical run (§6)~~ done (§10). ~~RE of the full image for B-R1, B2, F4 and F7~~ done
  2026-12-02 (`docs/BOOTLOADER_ASSESSMENT_30D.md`).
- Not recorded in the run: the power-switch time during a burst, and the boot back into 1.0.6.
- `bootcap_decode.py` still assumes 20-row glyphs; fold the doubled-glyph model (§10) into it
  and re-run its synthetic tests with LCD-shaped frames.
- B-R3, the per-camera parameter backup, lies outside this window. This capture does not
  provide it.
- The FIR release gate and `release/autoload/v0.1.0-alpha/GATE.json` stay WITHHELD. Nothing here
  changes a gate.

## 8. Self-review (AGENTS.md checklist, M1 design)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Window, container, text, input and message-task redraw are the probe's `[EXEC]` paths. One message per SET press and the power-switch shutdown through the message task are `[EXEC]` (key log, probe run). Whether the panel shows each flush made during a busy burst is unevidenced on hardware (R-61 (1)); offline the flush is synchronous (§9) |
| 2 | Identities/addresses traced | **Pass.** New Canon addresses: `0x1BDC` and the queue layout (`0x801350`, `0x8C01A8`, `0x8C0C4C`, `0x8C0568`, `0x8C0DB4`), the `TERMINATE`/`SHUT_DOWN` posters `0x805C14`/`0x805CC8`; traced in `RESEARCH.md` §4p and asserted on each run (`bootcap_m1_review.py` D) |
| 3 | Related-model carry-over labelled | **Pass.** None used |
| 4 | Performance measured or labelled | **Pass.** Emulated: scan 65,536 reads, 27 reads per page, power-switch latency in pages and pace iterations (§9). Wall time per MODE and per page on DIGIC II is unmeasured and only estimated as operator-tuned (R-61 (4)) |
| 5 | Reversibility / brick safety | **Pass.** Read-only, route A, Canon's write-free error path, no MPU message, no card write. Statically: one bounded window load, two queue words read through a bounded pointer, every store resolved. Worst cases: freeze, burst invisible, power-off delayed by one page. Each is recovered by power switch or battery pull, and nothing is written |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real blob runs on Canon's real dispatcher and case 7 under Unicorn, and its queue read runs against Canon's own queue code on the booted flasher kernel; the decoder reads frames rendered with Canon's font through a simulated camera and real H.264. ROMs and footage are synthetic, so this is `[EMU]`/`[HOST]` only. Every positive check has rejected controls (19 + 6 + D's control + decoder negatives) |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]` `[RE]`; existing `[EXEC]` cited. No new `[EXEC]`/`[FEAT]`/`[PHOTO]` |

**M1 verdict: GO** for the physical run in §6 once the operator authorizes it, for the build in
§9 (`7369929` itself is superseded: its bursts could hold the power switch for many bursts).
Residuals are R-61 (and R-60 (1), (3)); none can write anything, and each is detected by the
procedure or the decoder.

## 9. R-61 review of `7369929` (2026-12-02)

Independent review of the capture's burst behaviour, done by the lead from Canon's 1.0.6
flasher code, with the defects it found corrected on this branch. Evidence: `[RE]` (traces in
`RESEARCH.md` §4p), `[EMU]` (`tools/bootcap_fir.py`, `tools/bootcap_m1_review.py` D) and the
existing `[EXEC]` key log and probe run. Nothing here ran on the camera.

| Area | Finding | Result |
|---|---|---|
| Burst scheduling | The burst runs in the message task (priority `0x19`). While it paces, the task holds no Canon semaphore: `show` and `flush` release theirs before returning. Interrupts stay enabled (the blob has no PSR access), so the SIO3 MPU interrupt, its protocol acknowledgement (`0x8B9BC8`) and the timers keep running. Tasks of equal or lower priority do not run while it paces: CtrlSrv (`0x19`) and PowerMgr (`0x20`). Neither reaches display or MPU code. | No defect in the schedule itself; see shutdown latency |
| LCD presentation | Canon's flush `0x88F6D0` posts to no queue anywhere in its call graph. Its waits are GUI mutexes, and on one branch a GPIO sequence (`0xC0220104`–`0x10C`) that sleeps on a semaphore given from a timer callback (`0x8BBA4C`). So each flush draws in the caller's own context and does not depend on another task running. Whether the panel scans out each page long enough for the camera is physical timing (R-61 (1), (4)); the first burst tests it | Narrowed; no defect |
| Watchdog service | Canon's main-firmware watchdog is `0xC0410000`/`0xC0410008` (SelfReset `0xFFB289A0`). The flasher (`0x800000`–`0x9049B0`) addresses that block nowhere: no literal, and no constructed `0x410000` offset. Its `0xC0400000` uses are clock words. The flasher sends nothing periodic to the MPU: its sends are the error-path `{0x61,1}`, message-task cases 1, 2 and 5, and interrupt-side acknowledgements. `[EXEC]`: the probe's dialog stayed up through a whole photo session and shut down by the power switch | Resolved: no watchdog service exists for a burst to starve |
| Shutdown latency | **Defect D1.** `TERMINATE` is acknowledged in the interrupt, but its message 5, which sends `COM_CMD_SHUT_DOWN`, and the MPU's `SHUT_DOWN` (message 6) wait in the message task's FIFO queue behind the burst and behind every key pressed during it, and each waiting SET started a whole new burst. Emulated on `7369929`'s blob at MODE 5, with SET, SET, `TERMINATE` arriving during page 1: **383 more pages** (803,209,216 pace iterations, about 1.6 × 10⁹ instructions) before `TERMINATE` is received; 6.4 × 10⁹ iterations for the same at MODE 8. **Defect D2.** The queue holds 40 messages (`0x801350`). A post to a full queue fails (`0xD`), and Canon's `TERMINATE` and `SHUT_DOWN` posters then call `assert 0x8D286C` from the SIO3 interrupt. Under `7369929` nothing drained the queue during a burst, so keys pressed during bursts could turn the power switch into an assert | **Fixed** |

**Fix.** `pending()` reads the queue's waiting-message count the way Canon's accessor `0x8C0DB4`
does (type word 4, count at `+0x18`), with the pointer bounded to word-aligned RAM in
`[0x1000, 0x1FFFE0)`. `run()` checks it before every page in an automatic MODE and ends the
burst when it is not zero, or when the object is not recognisable. STEP mode never reads it.
After the fix, the same emulated sequence draws **no page** after the messages arrive: the
page in progress finishes its pace, the burst ends, and each waiting SET shows only the
control page. So a key or the power switch waits at most one page (`2^(MODE+16)` pace
iterations plus one load and one flush). The queue now drains as fast as the task can take
messages, so filling it needs 40 key messages within one page time. Pages, page format, the
control page and the decoder are unchanged; an interrupted burst leaves NEXT on the next
unshown page (35 interrupted bursts decode byte-exact).

**Residuals (R-61).** The MPU's tolerance of a reply delayed by one page is unmeasured, as is
the page time itself. Presentation of busy-task flushes on the real panel is untested. The
burst stack is 8 B larger than in `7369929` (+56 B over the probe's hardware path, R-16). The
queue read is new Canon-structure use, confirmed against Canon's code in emulation, not on
the camera. If it failed safe on the camera, bursts would show nothing and STEP would remain.
Any message the MPU sent unprompted would also end a burst early; that costs only a SET,
because NEXT keeps its position. The key log (12 actions, 12 messages) saw none.

## 10. Physical run and hand-held decode (2026-12-02) `[EXEC]` `[FEAT]`

**Run.** FIR `85eb1a4e…a2b2b8` (1,069,748 B, read back from the card by SHA-256) ran from the CF
card on the 30D (1.0.6) under *MENU → Firmware update*. The operator filmed the LCD hand-held
with a phone: `IMG_6046.mov`, 1280×720 H.264, about 55 fps, 342.3 s, 102,168,124 B, SHA-256
`f3bd1b48c3466178c88a4e5e98b10371ce440c20b042a8bd9b7487329e738916`. One full pass ran at the
default `MODE 5` in 19 bursts. The video and the image are kept outside git (Canon code).

**What the run showed** (from the video):

- The control page read `CRC F2139226 USED 0E496` in 5,254 frames: the camera computed the
  probe's fingerprint itself.
- Pages advanced throughout every burst, so the panel shows each flush made while the message
  task is busy (R-61 (1), presentation).
- Page time at `MODE 5` (`2^21` pace iterations + one load + one flush): median **0.091 s**
  (p10 0.055 s, p90 0.109 s; 1,905 page transitions, ±1 video frame ≈ 0.018 s). This is the
  first measurement of R-61 (4).
- No reset or freeze was seen in 342 s. The power-switch time during a burst and the boot back
  into 1.0.6 afterwards were not recorded for this run.

**Why `bootcap_decode.py` read nothing from it** (each measured on this video):

| Cause | Measurement | Handling in `tools/bootcap_track.py` |
|---|---|---|
| Hand-held camera | the dialog moves by tens of pixels within a second | the yellow box is found in every frame (chroma mask, robust edge-line fits); the text grid sits 1.1–1.7 box units inside it (`fit_corners` on CRC-valid chunks, std ≤ 0.6 u) |
| Text vs box contrast | white text vs pale-yellow box: ~10 grey levels in luma, ~65 in blue | the blue channel is read |
| **Glyph height** | the font record is 20 rows (16 inked); on the LCD the ink spans ~36 box units while line pitch (50) and column pitch (22) match the model | **each glyph row is shown twice**: templates are the font rows doubled (40 rows) with a 1 px Gaussian blur, read at scale 1.0. `bootcap_decode.py` (`GLYPH_H` 20) was validated only on frames rendered with the same 20-row assumption |
| Blur | misreads are mostly `6`/`B`/`3`/`9` → `8` | a frame failing CRC-16 is repaired by swapping the runner-up glyph in its 4 least certain cells (singles, and pairs of runner-ups) only if exactly one candidate parses; repairs count only for pages with no direct reading. On a 10 s clip all 57 repairs of directly read pages agreed with them |

Every reading still passes through `bootcap_decode.Assembler` and `finish` (layout, page range,
offset, CRC-16, votes, completeness, overlap, camera CRC-32/USED, expected CRC, probe
fingerprint).

**Decode.**

| Step | Tool | Pages |
|---|---|---|
| Direct CRC-16-valid readings (5,903 frames) | `bootcap_track.py` | 2,166 |
| CRC-guided repairs, pages with no direct reading | `bootcap_track.py` | +250 |
| Targeted re-read of the frames between the neighbouring pages (repairs over 6–8 cells, means of 2–4 frames) | `bootcap_recover.py` | +7 |
| By-eye transcription with uncertain digits as sets; exactly one valid combination each (30 to 6,912 combinations) | `bootcap_transcribe.py`, then `bootcap_recover.py --text` | +5 (`001B 0056 018B 04B6 04CF`) |

Result: 2,428/2,428 pages; image CRC-32 `F2139226`, `USED 0E496`, equal to the camera's control
page and to `--expect-crc`; probe fingerprint match (`bootcap_decode.finish` and
`tools/bootrom_verify.py`). Image SHA-256
`8b0ec62dd00315d2e4050389e5e2700b884872fd77d9513c125f6e4c62b1080e` (65,536 B).

Control pages carry no check digits, so 10 of 5,264 control frames were misread in the same
digit confusions (`0E486`, `0E498`, `F2139228`, …), and `finish` requires every control reading
to equal the image. `bootcap_recover.py` compares with the reading of ≥ 99 % of control frames
and lists the rest; below 99 % it keeps all readings and `finish` fails.

Two broad searches were rejected and are not used. Templates learned from CRC-valid cells blurred
every digit toward `8` (45 valid frames on the clip against 204). A wide OCR-informed search for
`04B6` (78,732 combinations) found three CRC-16-valid pages, two of them chance collisions that
contradict the visible digits. Hence the limit in `bootcap_transcribe.py` (20,000).

**Reproduce** (from the worktree, WSL; `F` = the WinGet ffmpeg links, `DEC` = 30D 1.0.6 decrypted):

```
python3 -I tools/bootcap_track.py $DEC IMG_6046.mov out/bootloader.bin --ffmpeg $F/ffmpeg.exe \
    --ffprobe $F/ffprobe.exe --expect-crc F2139226            # 2416/2428, writes .missing
cp out/bootloader.bin.missing out/bootloader.bin.missing.pass1
python3 -I tools/bootcap_transcribe.py readings.txt out/transcribed.txt     # 5 x "1 valid"
python3 -I tools/bootcap_recover.py $DEC IMG_6046.mov out/bootloader.bin \
    --missing out/bootloader.bin.missing.pass1 --text out/transcribed.txt \
    --ffmpeg $F/ffmpeg.exe --ffprobe $F/ffprobe.exe --expect-crc F2139226  # PASS
python3 -I tools/bootrom_verify.py out/bootloader.bin                       # PASS
```

`readings.txt` holds the by-eye readings of the five pages (Canon data, outside git, next to the
video).

**For the next capture.** A tripod (as §6 asks) removes most of this. `bootcap_track.py` still
needs the doubled-glyph templates; the blue channel suits this panel's colours. `MODE 5` gave
about 5 video frames per page at 55 fps, enough for 2,166 pages read directly.
