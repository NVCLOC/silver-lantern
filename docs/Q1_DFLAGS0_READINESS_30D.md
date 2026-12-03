# Q1 readiness: the zero-write D-FLAGS-0 diagnostic on the EOS 30D (fw 1.0.6) — M1 review

Prepared 2026-12-02 on `review/q1-readiness-e5d2` (worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/q1-readiness-e5d2`), from `87a235c`. Offline only:
no camera execution, no CF card written, no flash, NVRAM, bootflag or MPU access, no
deployment. No release gate was edited; the gates were rerun (§9). Tags follow
`PROJECT_STATE.md`.

## 1. Verdict

**GO for Q1 (D-FLAGS-0) as a supervised, non-writing physical diagnostic.** The user runs it
from the operator sheet (§8). Nothing is deployed from here. Q1 is the earliest physical stage of
the qualification ladder (`docs/NATIVE_STARTUP_REVIEW_30D.md` §8), and it is the only stage
whose prerequisites are all met. It runs no Silver Lantern code, launches no FIR and asks Canon's
code for no flash write.

The reasons for GO:
1. **Every offline prerequisite is met with evidence (P1–P9, §3).**
   - The card is pinned and reproducible.
   - Both branches make 0 flash writes and 0 card writes under this body's own bootloader.
   - The observation decides the flag across all 8 flag classes.
   - The read-back is checkable on a real card.
   - The release gates are unchanged.
2. **It is non-writing.** The procedure gives Canon's code no input that writes, and no
   persistent state of the camera is changed. Without UART input, the flag-set branch waits in
   Canon's menu and writes nothing (`[EMU]`, QR4). The flag-clear branch boots stock without
   reading the card.
3. **The one residual, R-79, is bounded and smaller than a risk already accepted.**
   - In the flag-set branch only, the camera waits in a UART menu that writes once it receives
     the right input, which is at least 3 framed bytes (§6).
   - Whether the RX line idles on this body is not evidenced. AGENTS self-review item 1 records
     this as a deferred risk, not as a pass.
   - The sheet bounds the exposure to ≤ 15 s per run, with nothing connected to the camera.
   - It needs input that nothing in Q1 supplies. By contrast, every route-A `[EXEC]` run already
     accepted R-62's *deterministic* sector-0 erase and program.
4. **The result is needed and cannot be obtained offline.** The flag state (AC8) decides
   whether route B needs the M4 enabler (Q2) at all.

The verdict becomes **NO-GO** if any rerun in §9 differs or the user cannot meet P10 on the
day. A stop rule (§8.5) also ends the session.

Everything after Q1 stays **NO-GO**:
- Q2 (the M4 bootflag enabler) needs explicit M4 authorization and its own review.
- Q3 needs the flag set and its own M1 review of `payload/recovery/passthrough/`.
- Q4 and Q5 need Q3.
- `repair_ramexec` and `clear_bootflag` are M4 items.
- Both release gates stay `WITHHELD`.

At `87a235c` Q1 was not ready to hand over. Four concrete deficiencies stood between the
built artifact and a qualified run. Each is resolved here, with evidence (§4):

| # | Deficiency at `87a235c` | Resolution |
|---|---|---|
| Q1-D1 | No M1 review of Q1 was recorded, and no operator sheet existed. §8 requires one per stage, and DFLAGS §4 asked for it | This document: §8 is the operator sheet, §10 the self-review; `VERIFICATION.md` records it |
| Q1-D2 | The card image had no recorded hash. "Card hash unchanged" could not be checked: `verify-dflags0` rejects a whole-card read-back, and a raw hash cannot tell Canon's or Windows' own file writes from a camera-side boot-region write | Image pinned (SHA-256 `22d5f55c…1669`, reproducible across processes, directories and Windows/WSL Python). New `autoload_card.py check-dflags0-card` judges the boot region exactly and the file system by root entries, with 7 positives and 10/10 controls (§7) |
| Q1-D3 | The pass criterion "blank LCD" does not reliably fit this body: the 30D's rear LCD need not light after a normal power-on either, and what the top LCD panel shows while the bootloader waits is untraced. The stop rule "card hash changed" also fired on the stock-boot branch, where Canon's main firmware may write the card | The branch is decided by Canon's UI response (MENU), not by a dark screen. The card rule is per branch (§8.4) |
| Q1-D4 | In the flag-set branch the camera parks in Canon's UART `FROMUTILITY` menu, whose commands erase sectors, erase all flash and write the flags. Nothing bounded what stray serial input could do there | Enumerated by emulation (QR3–QR5, §6). No single line writes or leaves the menu. Every write needs a one-character command line and then a second line. For `B`/`C`/`D` that second line is *any* line, so the shortest write-capable input is 3 bytes. The sheet bounds the dwell to ≤ 15 s, and new R-79 records the residual |

## 2. What Q1 is and what it decides

The camera is powered on with a FAT16 card that carries the `EOS_DEVELOP`/`BOOTDISK` VBR
markers and holds no `AUTOEXEC.BIN` and no FIR (`tools/autoload_card.py build-dflags0`). Canon's
bootloader decides from the sector-0 flag words:

- With the bootflag `[0xF8000004] = -1`, stage 2 checks the card (mode 1), tries to load
  `AUTOEXEC.BIN` (mode 6), finds none and waits in its UART menu. The main firmware does not
  start, and Canon's UI does not respond.
- With the bootflag clear, stage 1 boots the main firmware without reading the card.

Each branch makes 0 flash writes and 0 card writes (RP2, DF5, `[RE]` `[EMU]`). The result
answers AC8, the only body-specific unknown before route B (`docs/DFLAGS_REVIEW_30D.md` §5):

- No UI response: the bootflag is already `-1`. Route B needs no M4 enabler (Q2 is skipped).
- Stock boot: the flag is clear, *or* this body did not accept the markers. This outcome is
  one-sided, and route B then needs the M4 enabler (Q2).

## 3. Prerequisites and their status

Sources: `docs/NATIVE_STARTUP_REVIEW_30D.md` §8 (common rules, Q0 and Q1 rows),
`docs/DFLAGS_REVIEW_30D.md` §4, `docs/RECOVERY_PAYLOADS_30D.md` §7–§8, AGENTS.md M1.

| # | Prerequisite | Status at `87a235c` | Now | Evidence |
|---|---|---|---|---|
| P1 | A marked FAT16 card image without `AUTOEXEC.BIN` or a FIR | built (`build-dflags0`, 24 checks, 9/9 controls) | **met**; image pinned and reproducible | QR1 |
| P2 | Zero writes on both branches, from this body's bootloader | RP2, DF5 `[RE]` `[EMU]`; BL7 static | **met**; rerun unchanged | §9 |
| P3 | The observation decides the flag | stated in prose (87a235c review) | **met**; QR2 shows it over all 8 flag classes, with the precondition shown necessary | QR2 |
| P4 | Q0: rebuilt images and every §9 gate output unchanged | reproduced at `87a235c` | **met**; rerun on this branch | §9 |
| P5 | Fixed pass, stop and recovery criteria that fit this body | partly (Q1-D3) | **met** | §8.4–§8.6 |
| P6 | Card hash before and after, checkable on a real card | not checkable (Q1-D2) | **met** | §7 |
| P7 | What stray UART input could do in the flag-set branch's write-capable menu is bounded | unassessed (Q1-D4) | **met**: enumerated (no single line writes; shortest write 3 bytes). The dwell is bounded to ≤ 15 s; the residual is R-79 | §6 |
| P8 | Operator sheet | absent (Q1-D1) | **met** | §8 |
| P9 | M1 self-review recorded in `VERIFICATION.md` | absent | **met** | §10 |
| P10 | Common rules: a full battery or the AC adapter; a dedicated plain CF card; a Canon-FIR-only recovery card at hand; a video from power-on; 1.0.6 read from Canon's menu; no FIR launch, no flash write | operator-side | **checked by the sheet on the day** (§8.1–§8.3) | — |
| P11 | The user's explicit go-ahead | — | **open: the user's decision** | — |

## 4. Deficiencies resolved

**Q1-D1: M1 package.** §8 below is the hand-off. It follows the earlier M1 hand-offs
(`BOOTLOADER_PROBE_30D.md` §7, `BOOTLOADER_CAPTURE_30D.md` §6). §10 is the self-review.

**Q1-D2: card identity.** `build-dflags0` is deterministic: no timestamps, and a fixed
volume serial `SLD0`. Two separate processes writing to two directories, and Windows Python
3.12.10 against WSL Python 3.12.3, all give 67,108,864 B with SHA-256
`22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669`.
`tools/q1_readiness_check.py` pins this hash (QR1). Any rebuild that differs fails Q0.

**Q1-D3: observables.** At a normal power-on the 30D shows its settings on the top LCD panel.
The rear LCD need not light until a button asks for it (operator knowledge of this body, not
traced). A "blank LCD" therefore does not reliably tell the branches apart. The decision is
Canon's UI response instead:
- MENU shows Canon's menu on the rear LCD: the main firmware ran.
- No response to MENU and none to a half-press of the shutter within the window: the bootloader stopped.

The top panel and the CF lamp are recorded, but they are not used to decide. No code that
drives the panel was traced in the bootloader state, and the lamp reflects stage 2's card
access.

**Q1-D4: stray serial input.** See §6.

## 5. Decision basis (QR2, `[RE]` `[EMU]`)

Canon's stage 1 from this body's image (`dflags_check.outcome` → `bootloader_check.stage1`)
is run over every combination of the three decision words. The word at `+0xC` is `-1`, and
its value does not enter the decision:

| Precondition (card-less power-on) | With the D-FLAGS-0 card | Meaning |
|---|---|---|
| stock boot (`STOCK` / `FLAGGED_STOCK`) only when marker `[+0] ≠ -1` and RAM-exec `[+8] = -1` | bootflag `-1` → card path (`CARD_BOOT`: modes 1, 6, UART menu); bootflag clear → `STOCK` | decisive for the bootflag, given that the markers are accepted |
| not a stock boot (update screen, or dark from a RAM jump) | — | stop: the body is not in a state Q1 may test |

Control: without the precondition, 2 flag-clear classes (a RAM-exec word `≠ -1`) also give the
card path. A dark camera with the card would then not decide the flag. That is why the sheet
requires a card-less stock boot immediately before the card power-on (§8.3 steps 2–3).

## 6. The UART menu where the flag-set branch waits (QR3–QR5, R-79)

`FROMUTILITY MENU Ver 0.51` (`0x1004B0`; `[RE]`, strings at `0x1005D0`–`0x100824`) offers:

| Item | Menu text |
|---|---|
| `0` | Exit from FLASH ROM utilities |
| `1` | Rom Contents Display |
| `2` | Erase Sector select |
| `3` | Erase all sectors |
| `4` | Erase TORNADO and Command area |
| `5` | Erase Program area (`0xF8010000`–`0xF862FFFF`) |
| `7` | Write from CF |
| `8` | Write from DRAM |
| `9` | A Volume Label and Code are written to CF |
| `A` | Exec Program from CF |
| `B` | Boot flag is written in FLASH ROM |
| `C` | RAM Execution flag is written in FLASH ROM |
| `D` | UpDate flag is written in FLASH ROM |
| `Z` | Bind/Brdchk/Flash .bin are written in FLASH ROM |

During the flag-set branch the camera sits in this menu until the battery is pulled.

- **QR3 `[RE]`.** The menu reads a whole line (`0x107558`). A line ends at CR or LF, or
  unterminated after 127 bytes. The menu dispatches only when the second byte is NUL
  (`0x100570`–`0x10057C`), so a line of two or more characters is rejected before any
  dispatch.
- **QR4 `[EMU]`.** Canon's stage 1 and stage 2 run from power-on into this menu, with the
  bootflag set and the D-FLAGS-0 card, behind a modelled UART. The 1.0.6 main firmware is in
  the program area. The input was enumerated as follows (counts in §9):
  - **One line (510 inputs):** each of the 254 non-terminator bytes ended by CR and by LF,
    plus the two empty lines.
    - None makes a flash bus write or a card write, or reaches any of the bootloader's write
      sinks (`bootloader_check.sinks`). None leaves the menu.
    - Every rejected line returns the machine to the prompt state exactly, apart from the
      stale line buffer.
    - Only `1` (ROM display, read-only) changes that state. A line that opens a sub-prompt
      waits for a second line.
  - **Two lines.** Every line was tried after every command that opens a sub-prompt or
    changes state: 255 second lines each, ended by CR. The writes are exactly the `[RE]`
    reading:
    - `B`/`C`/`D` (either case) call `FLAG_WRITE(0)` **whatever the second line is**, even an
      empty one. That is a sector-0 erase and program, the R-62 window. The flag values change
      only on `Y`/`N`, and `C` then `Y` sets RAM-exec, the R-62 dead end. **The shortest
      write-capable input is 3 bytes: `B`, CR, CR.**
    - `3`/`4`/`5` then `Y`/`y` erase the whole chip (including the bootloader), the TORNADO
      and command area, or the program area.
    - `9` then `Y`/`y` writes the card's VBR (LBA 2048).
    - `0` then one line leaves for stage 1's `COMMAND MENU`. That menu upper-cases the line
      and matches it as a prefix:
      - `F` → `FACTADJ` (the factory program, `0xFFFF15C8`).
      - `T` → `TORNADO` (a jump to `0xFF800000`, sector 0 as code).
      - `C` and `X` → a call into a 1.0.6 main-firmware block whose name starts with that
        letter.
      - Bytes ≥ `0x80` index past the 128-entry case table, and most of them then match a
        block. Where they land depends on flash contents the model does not have.
    - `1`, `2`, `7`, `8`, and `0` followed by `W`/`R` (`WRITE`/`READ`) wait for a third
      line. Three-line inputs are not enumerated.
    - `A` and `Z` need files the card does not hold.
  - A 127-byte unterminated second line answers like a terminated one.
- **QR5: detector and controls.**
  - The scan sees each typed-in-full write: `B`/`Y` (sector 0 erase and program), `3`/`y`
    (chip erase), `5`/`Y` (program-area erase) and `9`/`Y` (VBR write).
  - With the program area erased in the model, `5` finds nothing to erase. The main firmware
    must therefore be loaded for the scan to be complete.
  - With the dispatch patched so that `B` writes at once, the one-line scan catches it.
  - With TORNADO's jump patched into a return, `T` drops out of the exits.
- **No external path is known.**
  - No UART access on this body is known (`docs/BOOTLOADER_ASSESSMENT_30D.md` §5).
  - The bootloader never talks to the MPU (BL8).
  - The pull state of the RX line is **not evidenced**.

New **R-79** records the residual. Until the battery is pulled, the flag-set branch rests in a
menu that would erase and reprogram sector 0 after 3 framed bytes of the right form at the
right baud. The sheet bounds this:
- it keeps the dwell to ≤ 15 s from power-on;
- nothing is connected to any camera port;
- nothing in Q1 sends serial data.

Related-model reports cannot carry this over to the 30D (AGENTS self-review item 3). For
example, later Canon bodies are routinely battery-pulled out of a bootflag hang. Such reports
are not used as evidence.

## 7. Card read-back rule (`check-dflags0-card`)

`python3 tools/autoload_card.py check-dflags0-card --readback FILE --stage STAGE` compares
the first 64 MiB of a raw read of the card with the reference image. A read of the whole card
is accepted, and the tail is ignored.

| Region | Rule |
|---|---|
| MBR (LBA 0), gap (LBA 1–2047), VBR (LBA 2048: BPB, markers) | must be byte-identical in every stage. These are what stage 1/2 read, and what the bootloader's marker writer would change |
| FATs, root, data | judged by the root entries: `SYSTEM~1` is allowed in every stage (Windows' *System Volume Information* on a mounted removable volume); `DCIM` and `MISC` are allowed only after a stock boot (Canon's main firmware). Anything else is refused, including `AUTOEXEC.BIN` and any `.FIR`. The bootloader image contains none of these names (`[RE]`) |

Stages: `before` (OK, or `NOT_READY` = do not start), `after-blank` and `after-stock` (OK or
`STOP`). Self-test (`self-test-readback`): 7 positives, and 10/10 controls rejected. The
controls are: a marker byte, a BPB byte, the MBR entry, a gap sector, `AUTOEXEC.BIN` or a FIR
in the root, `DCIM` outside a stock boot, and a short read.

## 8. Operator sheet (hand-off: prepared, not executed)

This step needs the user's go-ahead. It writes nothing to the camera. AGENTS M1 applies, and
nothing here is M4. Stop at any stop rule (§8.5). A stop ends the session, and a further
attempt needs a new review.

### 8.1 Materials
With a single CF card, `docs/QUALIFICATION_SINGLE_CARD_30D.md` §6 maps these items. The
recovery card is then kept as files on the PC, since Q1 never uses it.

- The EOS 30D, a fully charged battery (or the AC adapter), and a spare charged battery.
- **A dedicated, genuine CF card** of at least 128 MB that has worked in this camera, not a
  microdrive and not an adapter. Its contents will be destroyed.
- **A recovery card**, kept aside and not used in Q1. It holds only Canon's `30D00106.FIR`
  (SHA-256 `1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722`). Using it is a
  route-A launch (R-62) and is not part of Q1.
- A PC with a CF reader and a raw image writer and reader run as administrator (for example
  Win32 Disk Imager: *Write*, and *Read* with *Read Only Allocated Partitions*).
- A second device that films the camera's top panel, rear LCD and CF lamp from power-on.
- **Nothing connected to the camera**: no USB, video, remote (N3) or PC-sync cable, no
  battery grip and no flash unit. The camera has no known serial access (R-79). This rules out
  any external source of line activity.

### 8.2 Prepare the card (PC)
1. `python3 -I tools/autoload_card.py build-dflags0 --out <dir>/dflags0.img` must print
   `sha256 22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669` and
   `build-dflags0-verify: PASS (24 checks, 0 failed)`.
2. Write `dflags0.img` raw to the CF card. **Check that the target device is the CF card**
   (size and drive letter) before writing.
3. Read the card back raw to `before.img`. Do not open the card in Explorer.
4. `python3 -I tools/autoload_card.py check-dflags0-card --readback before.img --stage before`
   must end `check-dflags0-card before: OK`. `NOT_READY` means: do not use the card. Rewrite
   it and repeat from step 3.
5. Eject the card safely.

### 8.3 Session (camera)
Start the video before step 2 and keep it running to the end of step 7.

1. With no card in the camera, power on. Read *MENU → Firmware Ver.*. It must show **1.0.6**.
   Power off with the switch.
2. With no card, power on and off five times. On the video, measure the time from the switch
   to the top-panel settings (the baseline for Q3). **The fifth run is the precondition:**
   confirm a normal stock start, with settings on the top panel and Canon's menu on MENU, then
   power off with the switch.
3. Within a minute, and with nothing else done to the camera, insert the D-FLAGS-0 card
   **with the camera off**.
4. **The Q1 power-on.** Power on with the card, counting seconds from the switch:
   - at 3 s, press **MENU** once;
   - at 4 s, half-press the shutter once;
   - at 5 s, press **MENU** once more;
   - at 6 s, classify.
   If step 2's baseline was above 2 s, add the difference to each time.
5. Classify the branch (§8.4).
6. End the branch:
   - **Stock boot:** press MENU to close the menu. Power off with the switch, wait for the CF
     lamp to go dark, then remove the card.
   - **No response:**
     - Set the switch to OFF.
     - At once, open the battery door and remove the battery. This must happen **no later
       than 15 s** after step 4's power-on, whatever the lamp shows. The bootloader has no
       card-write path (BL7, QR4), and the battery pull ends the R-79 dwell.
     - Then open the CF door and remove the card.
     - Reinsert the battery with no card.
7. With no card, power on. A stock start must follow (top-panel settings, Canon's menu on
   MENU). Power off with the switch.
8. Read the D-FLAGS-0 card back raw to `after.img` on the PC, and run `check-dflags0-card`
   with `--stage after-blank` or `--stage after-stock`, matching the branch.

### 8.4 Reading the result

| Observation at step 4 | Branch | Card rule (step 8) | Result |
|---|---|---|---|
| Canon's menu appears on MENU; the top panel shows settings | stock boot | `after-stock` OK | **flag clear, or markers not accepted** (one-sided). Route B needs Q2 (M4) |
| no rear-LCD response to either MENU press or to the half-press by 6 s | bootloader stopped (card path) | `after-blank` OK | **bootflag already `-1`**. Q2 is not needed; Q3 is next, after its own M1 review |

A `STOP` from `after-blank` because the root holds `DCIM` or `MISC` means Canon's main firmware
ran: the branch was misread. Record it as a stop, not as a flag result.

### 8.5 Stop rules (end the session, record, report)
- Step 1 shows a version other than 1.0.6.
- Any card-less power-on in step 1 or step 2 does not reach a stock start. An update screen
  or a dark camera there means the body is in a state Q1 must not test (§5).
- Any Canon error screen. A Canon card error in the stock branch still counts as the stock
  branch; do not format the card in the camera.
- Any screen in step 4 that is neither Canon's UI nor dark (for example an update screen).
- In the no-response branch, the battery could not be removed within 15 s.
- Step 7 does not reach a stock start.
- `check-dflags0-card` gives `STOP`.

### 8.6 After a stop
Nothing in Q1 writes flash, so a stop is a recording event, not a recovery event. Leave the
card out and the camera off, and report. Do **not** use the recovery card, launch any FIR or
format any card unless a new review asks for it. If the camera will not start without a card
on a charged battery, try the AC adapter once, then leave it off.

### 8.7 What to send back
- The video.
- The step 2 timings.
- The branch observed, the top-panel and lamp notes.
- Both `check-dflags0-card` outputs.
- `before.img`/`after.img` SHA-256. Keep the files; they are not committed.

## 9. Results and reproduce

The runs were made in WSL Ubuntu 24.04 with `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`,
Python 3.12.3, unicorn 2.1.4 and capstone 5.0.7. The pinned Canon inputs are git-ignored:
- the bootloader window `8b0ec62d…1080e`;
- the 1.0.6 `MAIN_FIRMWARE` `0eb3bf7f…88e3`;
- `30D00106.FIR` `1108426e…3722`.

**`tools/q1_readiness_check.py` (full scan, 13 min 48 s): PASS, 5 checks, 8/8 controls.**

| Check | Result |
|---|---|
| QR1 card image | Two processes in two directories each give 67,108,864 B, `22d5f55c…1669` (the pinned hash). `verify-dflags0` 24 checks; `self-test-dflags0` 9/9; `self-test-readback` 7 positives, 10/10 controls |
| QR2 inference | Over the 8 flag classes, a card-less stock boot happens only for {marker ≠ −1, RAM-exec = −1}. There the card gives `CARD_BOOT` iff the bootflag is −1. Control: without the precondition, 2 flag-clear classes also go dark |
| QR3 one-line guard | `0x10056C` reads a line (`0x107558`); `0x100570` `ldrb [sp,#0xC1]; cmp #0; bne 0x10108C` |
| QR4 stray input | Results are below |
| QR5 detector | `B`/`Y` → sector-0 erase; `3`/`y` → chip erase; `5`/`Y` → program-area erase; `9`/`Y` → card write at LBA 2048; the patched dispatch is caught at the one-line input (`B`, CR) |

QR4 results:
- **One line (510 inputs):** 0 flash bus writes, 0 card writes, 0 write sinks, 0 exits. One state-changing line (`1`).
- **Sub-prompts:**

  | Line | Address |
  |---|---|
  | `0` | `0xFFFF031C` |
  | `2` | `0x100AD4` |
  | `3` | `0x100B5C` |
  | `4` | `0x100CFC` |
  | `5` | `0x100D38` |
  | `7` | `0x100D7C` |
  | `8` | `0x100DFC` |
  | `9` | `0x1010F0` |
  | `A`/`a` | `0x101050` |
  | `B`/`b` | `0x1009A4` |
  | `C`/`c` | `0x100A08` |
  | `D`/`d` | `0x100A70` |

- **Two lines (4,335 inputs = 17 first lines × 255):** the writes and exits match the `[RE]` reading.
  - Writes:
    - `3`, `4`, `5` and `9` write only after {`Y`,`y`}.
    - `B`, `C`, `D`, `b`, `c` and `d` write after any line (255/255).
  - Exits: `0` leaves the menu after 127 of the 255 second lines:
    - `F`/`f` → `FACTORY`;
    - `T`/`t` → `TORNADO`;
    - `C`/`c`/`X`/`x` → main-firmware blocks;
    - 119 of the 128 bytes ≥ `0x80`;
    - no other line.
  - The 127-byte unterminated line answers; a 126-byte one does not.
  - Shortest write-capable input: 3 bytes.
- **Need a third line:** `0`, `1`, `2`, `7` and `8`.
- **Emulation boundaries:** none.

Controls (all rejected or detected):

| # | Control |
|---|---|
| 1 | QR2 no-precondition ambiguity |
| 2 | QR5 `B`/`Y` |
| 3 | QR5 `3`/`y` |
| 4 | QR5 `5`/`Y` |
| 5 | QR5 `9`/`Y` |
| 6 | QR5 erased program area hides `5` |
| 7 | QR4 patched one-line write |
| 8 | QR4 patched TORNADO exit |

The regression suite was rerun on this tree (`VERIFICATION.md`, 2026-12-02 Q1 readiness entry). The results are unchanged from `87a235c`, and the release gates stay `WITHHELD`.

```
python3 -I tools/q1_readiness_check.py <30D_F87F0000_64K.bin> --main <item1_MAIN_FIRMWARE.bin> [--quick]
python3 -I tools/autoload_card.py self-test-readback
```

## 10. Self-review (AGENTS.md checklist, M1)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with one deferral.** The flag decision, the zero-write branches and the menu's write conditions come from this body's own bootloader window, executed with the 1.0.6 main firmware. The rear-LCD behaviour after a normal power-on is operator knowledge, not traced, so it is not used to decide. **Deferred as R-79:** the RX line's idle state on this body. |
| 2 | Addresses traced | **Pass.** Every address QR3–QR5 relies on is in `RESEARCH.md` §4x: the menu, line reader, one-character guard, dispatch, flag prompts and their `Y`/`N` stores, `FLAG_WRITE`, stage 1's `COMMAND MENU`, the matcher, the case table and the TORNADO jump. |
| 3 | No related-model carry-over | **Pass.** Every address is from the EOS 30D 1.0.6. Related-model experience with bootflag hangs is named and not used (§6). |
| 4 | Performance measured or labelled | **Pass.** The 3 s, 6 s and 15 s times are operator bounds, not performance claims. Step 2 measures the power-on time. |
| 5 | Reversibility and brick safety | **Pass, residual recorded.** Q1 asks Canon's code for no write. Both branches end with the power switch or a battery pull. Only the PC writes the card, beforehand. Nothing is M4. The only path to a persistent write is R-79's unsupplied serial input, which the sheet bounds to ≤ 15 s with nothing connected. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Canon's real stage 1, stage 2 and 1.0.6 main firmware run on the real card image. Every positive has a failing control: QR 8/8, read-back 10/10, card 9/9. Modelled: the UART, the flash physics (writes are counted), the CF I/O and the file reader. |
| 7 | Evidence tags and verdict | **Pass.** The tags are `[RE]`, `[EMU]` and `[HOST]` only. There is no `[EXEC]`, `[FEAT]` or `[PHOTO]` claim, and both gates are unchanged. |

## 11. Limits

- The UART is modelled (status bit 0 = byte ready, bit 1 = transmitter ready). CF sector I/O
  serves the reference image. The bootloader's file reader is stubbed to "no such file", and
  BL7's static walk covers its real code. TCM writes are dropped.
- The bootloader's handling of the real card is `[EMU]` (BL4, RP2), not `[EXEC]`. A stock
  boot is therefore one-sided.
- The pull state of the UART RX line and the top panel's content in the bootloader state are
  not evidenced. R-79's bound is a property of Canon's menu code, not of the line.
- QR4 enumerates one- and two-line inputs. Three-line inputs (after `1`, `2`, `7`, `8`,
  `0`/`W`, `0`/`R`) are not enumerated. They lie beyond the 3-byte bound and do not change it.
- After `0`, where the stage-1 block calls land depends on flash beyond the 1.0.6 main
  firmware, which is not dumped. The model holds it erased.
- The flash model accepts any bus write as a write (it is counted, not decoded), except in
  sector 0, where `dflags_check.Flash` decodes the commands.
- Q1 gives no `[EXEC]` for Silver Lantern code (none runs). A blank-branch result is a
  `[FEAT]`-level observation of Canon's bootloader on this body: it confirms BL3/BL4's card
  path on hardware. It changes neither gate.
