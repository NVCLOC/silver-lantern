# EOS 30D bootloader: offline compatibility and recovery assessment (fw 1.0.6 body)

Prepared 2026-12-02 on `research/bootloader-image-assessment-5b7e`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/bootloader-image-assessment-5b7e`, from `8707d93`.
Offline only. There was no camera, CF card, flash, NVRAM, bootflag or MPU access, and nothing
was deployed. Release gates are unchanged. Tags follow `PROJECT_STATE.md`.

**Input.** The 64 KB window `0xF87F0000`–`0xF87FFFFF`, read from this 30D by the bootloader
video capture (`docs/BOOTLOADER_CAPTURE_30D.md` §10, `[EXEC]` `[FEAT]`):

- SHA-256 `8b0ec62dd00315d2e4050389e5e2700b884872fd77d9513c125f6e4c62b1080e`;
- CRC-32 `F2139226`, equal to the camera's own control page;
- it matches the fingerprint of the hardware probe.

The image was not re-acquired or re-validated. It is Canon code and stays outside git.

**Method.** `tools/bootloader_check.py` re-derives every fact below on each run.

- **Executed `[EMU]`.** Canon's own code runs under Unicorn on an ARM946 model: the power-on
  decision, the card-marker check, the file loader, update mode and the `AUTOEXEC.BIN` handoff.
  Hardware is stubbed at the stated boundaries.
- **Static `[RE]`.** Every other fact is read from the image.
- **Controls.** Each of the 12 checks has a negative control that must trip that check alone.

`tools/lifecycle_check.py` re-runs the recovery model with the new evidence. In that tool's
vocabulary, Canon code executed in emulation is `PREDICTED`.

## 1. Answer

1. **The 30D bootloader is now known, not inferred.** These items close at `[RE]` + `[EMU]`
   on this body's own bootloader:
   - its power-on decision (B-R1);
   - its card-boot path, including markers, `AUTOEXEC.BIN`, load base and entry (B2, F3–F6);
   - its flag consumer and polarity (F7, F8);
   - the state it hands over (R-60 (1)).

   No fact used here comes from another model.
2. **Route B has an evidenced loader and a Canon-designed way back.** The flow is:
   - With `0xF8000004 = 0xFFFFFFFF` and a FAT12/16 card marked `EOS_DEVELOP` at `0x2B` and
     `BOOTDISK` at `0x40`, the bootloader loads `AUTOEXEC.BIN`. It checks no ID and no
     checksum, and enters it at `0x00800000`.
   - With no marked card, the same flag value leads to a normal jump to `0xFF810000`.
   - The bootloader never talks to the MPU, so no update session is open when the card path
     runs. That session is the cause of R-14.

   What remains is camera execution of this path. The first run needs one sector-0 write (M4),
   unless the flag is already set (§7.2).
3. **Recovery limits, now exact:**
   - The bootloader reads no byte of the main image and has no key trigger. An image that
     installs and then does not boot therefore still has no way back (B-R5; route C stays
     rejected).
   - An armed update marker does reach update mode, which loads the highest-named valid `.FIR`
     on the card. The MPU's acknowledgement of the flasher (B-R2) is the one unknown left on
     that path.
4. **Correction to the record.** Every menu-launched FIR enters bootloader update mode, and
   update mode first erases sector 0 (8 KB) and programs back 16 bytes. This is unconditional.
   So every route-A run, like every official update, crosses a short window in which a power
   loss leaves sector 0 erased. Route A is write-free for SL's own code, not for Canon's launch
   path (new risk R-62).
   *Reviewed 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md` §2):* a power loss during the erase can
   also leave the RAM-exec flag set. That state skips update mode and has no Canon way back.
5. **Alpha verdict.** The runtime can progress toward a minimal normal-operation alpha on route
   B. Route B is evidenced and reversible at the loader, but it is **not yet supported**. The
   smallest next step that writes nothing new is the read-only flag readout **D-FLAGS** (§7.2).
   The steps after it are M4 decisions, and the normal-context services remain open (§7.3).
   *Reviewed 2026-12-02:* D-FLAGS writes through Canon's launch rewrite. The zero-write check
   **D-FLAGS-0** comes first, and the runtime's entry state diverges from Canon's cold path
   (R-63). See `docs/DFLAGS_REVIEW_30D.md`. *Reassessed 2026-12-02 (bootflag enable acceptable
   in principle):* R-63 is reconciled offline. Route B is the normal-operation architecture. Its
   only persistent change is the flag, and R-62 is confined to enabling it. See
   `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md`.

## 2. Identity and layout `[RE]`

| Item | Value | Check |
|---|---|---|
| Banners | `<<<<< Boot loader Ver 0.51 >>>>>`, `[K234-DD2 FROM-8M SDRAM-256M]`, `<K234 Board> SystemCLK 108MHz`. `K234` matches the 30D ModelID `0x80000234`. `FROM-8M` matches the 8 MB flash map (R9) | BL2 |
| Reset vector | `0xFFFF0000`: `ldr pc, [pc, #0x18]` → `0xFFFF0044` | BL2 |
| Stage 1 | runs from ROM at `0xFFFF0000`; offsets `0x0000`–`0x26EF` | BL2 |
| Stage 2 | copied by `0xFFFF0F9C` from ROM `+0x26F0` to RAM `0x00100000`–`0x0010C3D4`; bss to `0x00141BB0`; called with `r0` = mode | BL2 |
| Text end of stage 2 | `0x0010BC08`; strings, cipher tables and data follow | BL7 |
| Identity | SHA-256 above, plus the probe fingerprint (`tools/bootrom_verify.py`) | BL1 |

## 3. The normal startup lifecycle (stock body) `[RE]` `[EMU]`

1. The MPU powers the DIGIC. The CPU fetches the reset vector at `0xFFFF0000`.
   - `0xFF800000`–`0xFFFFFFFF` is the 8 MB flash at `0xF8000000`, seen a second time. The main
     firmware stored at `0xF8010000` runs at `0xFF810000`.
   - This window (`0xF87F0000`) runs at `0xFFFF0000`. Its own literals and copy source
     confirm it, and BL12 gives the ROM region `0xFF800000`, 8 MB.
2. **Stage 1, before any decision (`0xFFFF0044`–`0xFFFF01B0`):**
   - clocks, SDRAM controller and UART `0xC0800000`;
   - the mode stacks, in DTCM at `0x40000000`;
   - the protection unit (`0xFFFF1E04`, §5.3);
   - the ITCM, followed by a copy of the 16 vector words to address 0 and V cleared;
   - the DTCM.
3. **Stage 1 decision (§4).** With the WDT bit clear, the factory strap open, the bootflag
   `≠ -1`, the RAM flag `= -1` and the marker `≠ -1`, it executes `mov pc, #0xFF810000`
   (`0xFFFF021C`). No card access, no LCD and no flash write happen on this path, and nothing
   of the main image is read first (BL3: 0 reads with that image erased).
4. **Main firmware.** It enters at `0xFF810000` and follows the cold-start chain in
   `docs/LOADER_MECHANISMS_30D.md` §2: `usrInit` → `usrRoot` → `CreateTask("Startup")`
   (`0xFF811328`) → `ShootMain`/`MainCtrl`.
5. **The firmware-update menu.** It sends `{0x61,0}` to the MPU and resets by watchdog
   (`docs/VOLATILE_COEXISTENCE.md` P1–P4). Stage 1 sees bit 0 of `0xC0410008`, prints
   `System reset by WDT` and enters update mode (§5.1). That is the path every `[EXEC]`
   route-A run and the 2026-11-30 re-flash took. The main firmware has no FIR reader, so this
   bootloader is the FIR loader (`docs/CF_STARTUP_LOADING.md` §2.1).

## 4. Power-on decision (stage 1) `[RE]` `[EMU]`

Stage 1 reads exactly these inputs, in order:

- `0xC0410008` bit 0 (WDT reset);
- `0xC0220080` bit 0 (a factory strap);
- the three flag words: bootflag `0xF8000004`, RAM flag `0xF8000008`, update marker
  `0xF8000000`;
- the card check's result `r10`.

Each flag counts as set only when it equals `0xFFFFFFFF` (`cmn rX, #1`). Executed for all 64
input combinations, each result equals this table (BL3):

| Condition (first match) | Stage 2 modes run | Ends at |
|---|---|---|
| WDT reset | 5 (update), then 0 | UART `FROMUTILITY` menu if update mode returns |
| Factory strap | — | factory adjustment program `0xFFFF15C8` (UART), then reset |
| Bootflag `= -1` **or** RAM flag `≠ -1` | 1 (card check: CF power, `BOOTDISK(1)`) | — |
| …card is a startup disk | 6 (`AUTOEXEC.BIN`) | the loaded image; UART menu if it fails or returns |
| …card is not, RAM flag `≠ -1` | — | `mov pc, #0x00800000` (RAM execution, no load) |
| …card is not, marker `= -1` | 5, then 0 | update mode |
| …card is not, otherwise | — | `0xFF810000` (main firmware) |
| Otherwise, marker `= -1` | 5, then 0 | update mode |
| Otherwise | — | `0xFF810000` |

- **No image check.** In all three combinations that end at `0xFF810000`, the main firmware's
  entry page is erased in the emulation and no read of `0xFF800000`–`0xFFFEFFFF` happens before
  the jump.
- **No key trigger.** No button or MPU input exists in the list above (BL3, BL8).
- **Flag polarity agrees with the main firmware.** `EnableBootDisk` writes `0xFFFFFFFF` and
  `DisableBootDisk` writes `0`; the bootloader tests for `0xFFFFFFFF` (BL9). This closes F7.

## 5. Loading mechanisms `[RE]` `[EMU]`

| Mechanism | Trigger | Loads | Checks | Writes | Usable by SL? |
|---|---|---|---|---|---|
| **Update mode** (mode 5) | WDT reset (the menu), or marker `= -1` at power-on | the highest-named `*.FIR` whose ModelID matches; decrypted at `0x10800000`, entered at `0x10800030` | ModelID vs board ID, checksum | **sector 0 rewrite, always** (§5.1) | Yes: route A, `[EXEC]` |
| **Boot disk** (modes 1 + 6) | bootflag `= -1` (or RAM flag `≠ -1`) and a marked card | `AUTOEXEC.BIN`, written via `0x10800000`, entered at `0x00800000` | markers only; no ID, no checksum | none (BL7, BL11) | Route B; needs the flag (§7) |
| RAM execution | RAM flag `≠ -1` and no startup disk | nothing: jumps to `0x00800000` | none | none | No: RAM contents at power-on are undefined |
| Factory program | strap `0xC0220080` bit 0 | — | — | through its UART menu only | No (hardware strap) |
| UART menus | after failed modes 5/6, after a returning image, or by strap | `COMMAND MENU Ver 0.02` (`WRITE`, `READ`, `FACTADJ`, `FROMUTILITY`, `TORNADO`); `FROMUTILITY MENU Ver 0.51` (`7.Write from CF <*.bin>`, `D.UpDate flag is written in FLASH ROM`, card-marker write) | operator input | only after a UART command (BL7) | No: no UART access on this body is known |
| Main firmware | default | — | none | none | Canon |

### 5.1 Update mode (mode 5)

The sequence (BL6):

1. **Flag rewrite.**
   - `FLAG_READ(0)` `0x103B40` copies the 16 bytes at `0xF8000000`.
   - Word `+0xC` is set to `0xFFFFFFFF`; the other three words are kept.
   - `FLAG_WRITE(0)` `0x103A50` erases sector 0 at `0xF8000000`, programs 8 halfwords back and
     verifies them.

   This happens on every entry: with a FIR, without one, and when nothing changes.
2. LCD screen 0 from the bind resource (`0x104064`), then CF power.
3. FIR directory. Names are tried highest first:
   - a name whose ModelID check fails is marked and skipped (`ID is different`);
   - the first match is read whole, checksummed and decrypted.
4. Jump through `0x10133C`, which prints `Now jump to %s!!`.

Failures are shown, then update mode returns (stage 1 then enters the UART menu):

- no file, or no file with the right ID: screen 1 (`File(*.fir) not found` / `Error File(*.fir)`);
- a bad checksum on the first ID match: screen 2. **No other FIR is tried.**

ModelID check (BL5): the loader reads the board ID at `0xF8002014`. An erased value counts as
`0x234`. It ORs in `0x80000000` and compares the result with FIR word 0. An erased body, a
`0x234` body and a `0x80000234` body accept ModelID `0x80000234`; any other body value refuses
it. Canon's `30d00106.fir` decrypts byte-exact to the project's `30d106.dec`.

### 5.2 Boot disk and `AUTOEXEC.BIN` (modes 1 and 6)

**Card check** `BOOTDISK(1)` (`0x101CC4`), run by Canon's code against synthetic cards and the
project's own card image (BL4):

| Partition type tested (MBR) | `EOS_DEVELOP` at | `BOOTDISK` at | Result |
|---|---|---|---|
| FAT12 `0x01`, FAT16 `0x06` | VBR `0x2B` | VBR `0x40` | startup disk |
| FAT32 `0x0C` | VBR `0x47` | VBR `0x5C` | startup disk |

- `tools/autoload_card.py`'s FAT16 image passes. With its markers cleared it fails.
- Each FAT type at the other's offsets fails.
- With two partition entries, the later one decides. Tested case: slot 1, type `0x0B`,
  unmarked, overrides a marked FAT16 slot 0.
- Other partition types were not tested.
- No card: `CF LOAD NG`.
- Nothing is written to the card. `BOOTDISK(0)` *writes* the markers, but only from the UART
  menu (BL7).

**Load** (BL5, BL11). Mode 6 asks the loader `0x101FD8` for `AUTOEXEC.BIN`. The loader:

1. zeroes RAM `0x1000`–`0xFFFFF`;
2. reads the whole file to `0x10800000` (an uncached view, §5.3);
3. checks no ModelID and no checksum;
4. enters the image at `0x00800000`, which is file offset 0.

A missing file, or no CF power, goes to the UART menu with no LCD screen. A returning image
prints `Now returned from %s!!` and goes to the same menu. Nothing in mode 6 writes flash or
the card.

### 5.3 What a loaded image inherits `[RE]` `[EMU]`

Stage 1 sets the protection unit at reset, on every path, before any decision (`0xFFFF0158`
→ `0xFFFF1E04`, BL12). Stage 2's automatic paths change only `c1.V` and run cache
maintenance (BL10).

| Region | Base, size | Cached (I/D) | Access |
|---|---|---|---|
| 0 | `0x00000000`, 4 GB | no | full |
| 1 | `0x00000000`, 1 GB | no | full |
| 2 | `0xF8000000`, 128 MB (flash) | no | full |
| 3 | `0xC0000000`, 512 MB (MMIO) | no | full |
| 4 | `0xFF800000`, 8 MB (ROM mirror) | yes | full |
| 5 | `0x00000000`, 128 MB (RAM) | yes | full |

- `c1` sets: PU on, I-cache, D-cache, DTCM enable, bits 30–31.
- ITCM is 4 KB at 0, holding the 16 vector words copied from `0xFFFF0000`; V is 0 (vectors
  low). DTCM is 4 KB at `0x40000000`.
- `0x10800000` falls in region 1 only, so it is uncached. The loader writes the image there
  and enters it at `0x00800000` after invalidating both caches. That makes `0x1080xxxx` an
  uncached view of `0x0080xxxx`, an inference from the loader's own use.

| Entered image | Address | Registers and mode | Memory |
|---|---|---|---|
| Main firmware | `0xFF810000` | SVC, IRQ/FIQ off | as stage 1 left it |
| FIR | `0x10800030` | `r0 = 0`, `lr = 0x10BBE4`, SVC, IRQ/FIQ off, `sp` in DTCM | vectors at 0, RAM `0x1000`–`0xFFFFF` zeroed, I- and D-cache invalidated (not cleaned) |
| `AUTOEXEC.BIN` | `0x00800000` | `r0 = 0`, `r1 = 0x00800000`, `lr = 0x10BBE4`, SVC, IRQ/FIQ off, `sp` in DTCM | as for a FIR; stage 2 still holds `0x100000`–`0x141BB0` |

The probe and capture reads of `0xF87F0000` worked because that window is in region 2: full
access, uncached (R-60 (1), now explained). The bootloader never forms `0x00810000`; the boot
glue's alternative RAM entry (`LOADER_MECHANISMS_30D.md` §3.3) has another writer or none
(F9 negative, BL11).

## 6. Recovery: what the bootloader allows, and its limits

| Situation | Outcome on this bootloader | Evidence | Remaining unknown |
|---|---|---|---|
| Main firmware boots | battery pull; re-flash 1.0.6 from the menu | `[EXEC]` | — |
| Update interrupted after the marker was armed (main firmware, bind resource or resources torn) | every power-on enters update mode; with Canon's `30D00106.FIR` as the only FIR, the flasher is loaded | `[RE]` `[EMU]` (BL3, BL6) | **B-R2**: the MPU's acknowledgement of `{0x61,2}` in a session the main firmware did not open. The bootloader sends nothing to the MPU (BL8) |
| Same, with no valid FIR on the card | screen 1, then the UART menu; power off, insert a FIR card, retry | `[RE]` `[EMU]` | — |
| Same, with an SL FIR on the card | update mode loads the SL FIR (`30D00107` > `30D00106`); the marker stays armed | `[RE]` `[EMU]` | Operator rule: keep only Canon's FIR on a recovery card |
| Same, but the first ID-matching FIR has a bad checksum | screen 2; no other FIR is tried | `[RE]` `[EMU]` | Rule: one FIR per recovery card |
| Sector 0 torn (power lost in any sector-0 rewrite) | ~~all four words read `-1`: the card check runs first, then update mode (marker)~~ *Corrected 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md` §2, DF3):* erased → update mode; program-phase tear → update mode, stock, or stock with the flag `-1`; **an erase-phase tear can leave `[0xF8000008] ≠ -1` → RAM execution at `0x00800000` on every power-on, ahead of update mode** | `[RE]` `[EMU]` (DF3); `[DOC]` NOR erase behaviour | B-R2 for the update-mode rows. The RAM-exec state has no Canon path, only an unbuilt card-boot repair image. After a re-flash the bootflag stays `-1`, because every rewrite copies it |
| Main image installed cleanly but does not boot | the jump to `0xFF810000` is unconditional; no image check, no key trigger | `[RE]` `[EMU]` (BL3) | **No way back** (B-R5); route C stays rejected |
| Bootflag `-1`, card removed | card check fails, then `0xFF810000` (stock boot) | `[RE]` `[EMU]` (BL3) | `[EXEC]` only after a flag write |
| Bootflag `-1`, marked card with no or bad `AUTOEXEC.BIN` | UART menu with a blank LCD; remove the card and power-cycle | `[RE]` `[EMU]` (BL11) | as above |
| Bootloader, MPU/EEPROM, board adjustment, ROM-manager stores damaged | no tool | — | not caused by 1.0.6 or by SL |

**Sector 0 holds four words.** Every update-mode entry erases it and programs only
`0xF8000000`–`0xF800000F` back (BL6). The 2026-11-30 re-flash was such an entry, and so was
every route-A run. On this body, therefore, `0xF8000010`–`0xF8001FFF` is erased unless
something outside the traced code wrote it since. For sector 0, B-R3 shrinks to 16 bytes, to be
confirmed by D-FLAGS (§7.2). Sector 1 and the ROM-manager stores keep the B-R3 status in
`docs/FIRMWARE_RECOVERY_ASSESSMENT.md` §4. Neither the bootflag write nor any update erases
them (R9).

**Route A's launch window (R-62).** The rewrite is unconditional and happens before any FIR
is read. A power loss in it, between `Firmware update → OK` and the bootloader's first screen,
leaves sector 0 erased. That state is the "sector 0 torn" row above. Canon's own updates open
the same window three times (bootloader entry, marker set, marker clear). `lifecycle_check`
now models it:

- every route-A state outside that window still returns to stock by battery pull (`[EXEC]`);
- the torn state needs Canon's FIR on the card (`PREDICTED`) and the MPU acknowledgement
  (B-R2, `UNKNOWN`);
- ~~no state is a brick.~~ *Corrected 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md` §2):* the
  RAM-exec tear (SECTOR0_RAMEXEC) has no Canon exit. Its only edge out is an SL repair image,
  `UNKNOWN` and not built; without that edge it has no path at any evidence level.

## 7. Toward a minimal normal-operation alpha

### 7.1 Route assessment, updated

| Route | Loader | Recovery on this bootloader | Verdict |
|---|---|---|---|
| A: menu FIR (current) | `[EXEC]` | battery pull `[EXEC]`; launch window R-62 | Supported for updater-context SL; not a normal-boot architecture |
| **B: bootflag + `AUTOEXEC.BIN`** | **`[RE]` `[EMU]` on the 30D's own code** (was `[SIBLING]`) | card removal → stock is Canon code `[EMU]`; reversal does not depend on SL code; torn sector 0 → update mode (B-R2) | **Evidenced and reversible at the loader; not supported** until the card path runs on the camera |
| C: modified main image | Canon's flasher | none for "installs but does not boot" (no image check, no trigger) | Rejected (B-R5, now evidenced) |
| D: FIR → warm restart | `[EXEC]` froze | battery pull | Blocked (R-14) |

Route B is reversible in three independent ways, none of which needs SL code to work:

1. remove the card, which gives a stock boot with no write;
2. write `0` to `0xF8000004` (`DisableBootDisk`, or the flasher's block RMW `0x8022A8`), the
   same mechanism that set it;
3. official updates copy the flag rather than clear it, so a re-flash never leaves a
   half-state.

R-14 does not arise on this path: the bootloader opens no MPU session, so Canon's main firmware
started by `AUTOEXEC.BIN` meets the MPU in its power-on state. That is `[RE]` (BL8 plus the
P1–P4 session trace), not `[EXEC]`.

`tools/lifecycle_check.py` (2026-12-02):

- B's non-torn states need exactly one non-`EXEC` edge to reach shooting: "no marked card →
  `0xFF810000`" (`PREDICTED`, Canon code). The control that puts that edge back on sibling
  evidence fails the check.
- B's torn states need B-R2.
- No state in A or B is a brick.
- B is still not supported. Its fallback and its goal lack `[EXEC]`.

### 7.2 Smallest non-destructive diagnostic: D-FLAGS

> **Reviewed 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md`).** D-FLAGS is not write-free: its launch
> crosses R-62, including the RAM-exec tear. AC5 and AC6 hold for every pre-launch state, so
> they confirm the rewrite rather than the body; AC3, AC4 and AC7 are implied by facts already
> observed; AC2's second launch is dropped. The revised criteria, with a new AC0, are in that
> document's §5. A zero-write check, D-FLAGS-0 (§4 there), comes first. The text below is
> kept as proposed at `543d1a1`.

**Objective.** Read and show, on this body, the state the route-B decision depends on:

- the four sector-0 words;
- the used-byte count and CRC-32 of the rest of sector 0;
- the board-ID word.

D-FLAGS writes nothing beyond Canon's own launch path, which every route-A run and every
update already takes (R-62).

**Form.**
- A route-A FIR in the probe/capture container: two flasher words, the `[EXEC]` SL text and
  input glue, no MPU message.
- Every flash read goes through a bounded accessor confined to `[0xF8000000, 0xF8002000)`, plus
  one word at `0xF8002014`.
- Two pages. Page 1 shows the words at `0xF8000000`, `+4`, `+8` and `+0xC`. Page 2 shows USED
  and CRC-32 of `0xF8000010`–`0xF8001FFF`, and `[0xF8002014]`.
- Each page carries a CRC-16 check, as in the capture.
- It needs its own M1 review before it runs. It is not built here.

**Acceptance criteria.** All must hold. Any deviation means stop and record; no follow-up
write is made.

| # | Criterion | Why |
|---|---|---|
| AC1 | Static audit: every load in `[0xF8000000, 0xF8002000)` ∪ {`0xF8002014`}; every store to the blob or stack; `transition_audit.py` PASS; reproducible build hash recorded | read-only by construction |
| AC2 | Each page's CRC-16 valid; identical values on two launches | legibility, and stability across the bootloader's own rewrite |
| AC3 | `[0xF8000000] ≠ 0xFFFFFFFF` (expected `0`) | the body is not in a pending update |
| AC4 | `[0xF8000008] = 0xFFFFFFFF` | the RAM-execution path is inactive |
| AC5 | `[0xF800000C] = 0xFFFFFFFF` | update mode forces it on this launch (BL6) |
| AC6 | rest of sector 0: USED `0000`, CRC-32 `4D1AFB06` (8,176 × `0xFF`) | on hardware, consistent with the 16-byte rewrite. Any other value falsifies it, and B-R3 for sector 0 then needs the whole sector |
| AC7 | `[0xF8002014]` ∈ {`0xFFFFFFFF`, `0x00000234`, `0x80000234`} | consistent with BL5's ModelID logic, which accepted Canon's 1.0.6 FIR on this body |
| AC8 | `[0xF8000004]` recorded | `0xFFFFFFFF`: route B's trigger is already set, so a marked card alone would start it (re-plan before inserting one). Anything else: route B needs the M4 enabler |
| AC9 | Power switch ends the session; 1.0.6 boots and saves a photo | as every route-A run |

**What a pass closes.**
- B-R3 for sector 0, the only region the route-B enabler and every update rewrite.
- The pre-write state record that M4 requires.
- Whether a persistent write is needed at all.

### 7.3 After D-FLAGS (not authorized; each step is a separate decision)

*Reviewed 2026-12-02:* the order is now D-FLAGS-0 (zero writes), and then, depending on its
result, a write-free `AUTOEXEC.BIN` readout or D-FLAGS/M4 (`docs/DFLAGS_REVIEW_30D.md` §7). R-63
(the runtime's entry state) must be decided before the first route-B `[EXEC]`. *2026-12-02:*
R-63 is reconciled offline. The ordered prerequisites, which put the repair image before any
enabler and a passthrough image before the runtime, are in
`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §7.

1. **M4, the enabler.** Only if AC8 shows the flag clear: a route-A FIR that calls the flasher's
   own block RMW `0x8022A8` on `0xF8000004`. That is the code Canon runs twice per update. Its
   disabler is the same FIR with `0`. Requirements: AC adapter, written recovery plan, explicit
   authorization (R-01, R-18).
2. **First route-B `[EXEC]`.** `payload/autoload` at `WAIT_CANON` on a card from
   `tools/autoload_card.py`. Accept if the camera shoots with the card in and boots stock with
   the card out. That observes the fallback edge.
3. **The services a minimal alpha still lacks**, all open on the camera:
   - normal-context display (R-26);
   - input names and JUMP (R-34, R-59);
   - a measured RAM grant (R-24, R-28);
   - storage boundary and interlock (R-23, R-29, R-30);
   - power-switch handler duration (R-31);
   - capture notification (R-32).

   The release gate (R-40) stays WITHHELD until its criteria hold. This branch changes no gate.

## 8. The route-B artifact against the evidence

| Artifact assumption (`docs/AUTOLOAD_PATH.md` §4) | Was | Now |
|---|---|---|
| Raw binary at `0x00800000`, entry at offset 0, no header or checksum | `[SIBLING]` | **confirmed** `[RE]` `[EMU]` (BL5, BL11). The image also tolerates `0x30`/`0x40` entries, which are not needed |
| FAT16 `EOS_DEVELOP` at `0x2B`, `BOOTDISK` at `0x40` | `[SIBLING]` | **confirmed** for FAT12/16 (BL4, on the project's own card image). FAT32 uses `0x47`/`0x5C`; `autoload_card.py` builds FAT16 only |
| Flag consumer `0xF8000004`, enabled = `0xFFFFFFFF` | consumer unknown | **confirmed** (BL3, BL9) |
| Entry state "Canon warm reset" | assumed | the entry needs only a privileged mode. It receives SVC, IRQ/FIQ off, PU and caches on (just invalidated), TCMs on (§5.3). `entry.S` first writes `c1 = 0x78` and replays Canon's warm-reset block, which is safe because the image was written uncached and both caches were invalidated before the jump. *Reconciled 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md` §6, `tools/loader_contract_check.py`):* safe for the image's own start, but it **diverges** from Canon's cold path. Canon never sets up the PU itself, so its OS then runs with the PU, both caches and both TCMs off for the session. The runtime also adds 18 MMIO writes and passes start type 2, where the ROM passes `0xC0000000` (no effect on route B). See R-63. *Reconciled 2026-12-02 (`ce81516a…`, `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §4):* the entry keeps c1, makes only the cold path's two writes, cleans and invalidates over the copies, and passes `0xC0000000` (LC4 MATCH, LC5 `[EMU]`) |
| RAM before the jump | unknown | `0x1000`–`0xFFFFF` zeroed; stage 2 at `0x100000`–`0x141BB0`; the image's link range `[0x17E000, 0x180000)` and its load at `0x800000` overlap neither |
| Card-removal fallback | `[SIBLING]` | Canon code `[EMU]` (BL3) |

Canon's FAT reader was not executed over the card image: it drives the CF controller's DMA
(`0xC0500000`, `0xC0608000`), which is not modelled. The markers are checked through Canon's
code (BL4), and the FAT16 layout through `autoload_card.py`'s own verifier.

## 9. Reproduce (WSL)

```
python3 -I tools/bootloader_check.py <30D_F87F0000_64K.bin> --fir <30d00106.fir> \
    --dec <30d106.dec> --main <item1_MAIN_FIRMWARE.bin>
python3 -I tools/lifecycle_check.py
```

Results on 2026-12-02 (WSL Ubuntu, Python 3.12.3, unicorn 2.1.4). Inputs, outside git:

- image `8b0ec62d…1080e`;
- `30d00106.fir` `1108426e…`;
- `30d106.dec` `2f6c14d6…`;
- `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…`.

| Run | Result |
|---|---|
| `bootloader_check` | `positive: PASS`, 12/12 checks |
| `bootloader_check` controls | 12/12, each tripping its target alone: `identity`, `stage-2-size`, `flag-polarity`, `marker-offset`, `board-id-ignored`, `fir-retry`, `erase-in-mode-1`, `sio3`, `enable-writes-0`, `pu-reset-in-mode-1`, `autoexec-name`, `flash-cacheable`. `RESULT: PASS`, about 35 s |
| `lifecycle_check` | `positive: PASS` (9 assertions), 7/7 controls, exit 0. *Updated 2026-12-02 with the DF3 tear outcomes: 9/9 controls (`docs/DFLAGS_REVIEW_30D.md` §8)* |

Three controls were changed:

- `board-id-default` became `board-id-ignored`. The old mutation, an erased-ID default of
  `0x238`, also tripped BL6, which legitimately shares that default.
- `erase-in-mode-6` became `erase-in-mode-1` and `pu-reset-in-mode-6` became
  `pu-reset-in-mode-1`. BL11 now executes mode 6, so those mutations move to mode 1, which only
  the static walks see.

## 10. Self-review (AGENTS.md checklist; offline RE)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The bootloader was read from this body (`[EXEC]` capture, camera CRC-32). Every fact here is from its bytes |
| 2 | Addresses traced | **Pass.** Each address in §2–§5 is re-derived by a named check and listed in `RESEARCH.md` §4q |
| 3 | Related-model carry-over | **Pass.** None. Facts that were `[SIBLING]` are replaced, not supplemented |
| 4 | Performance | **Pass.** No timing claim. The window length of R-62 is not measured |
| 5 | Reversibility and brick safety | **Pass.** Nothing is executed on the camera. The new risk R-62 is Canon's own path, now recorded. D-FLAGS adds no write; the M4 steps are only described |
| 6 | Real behaviour, controls | **Pass, scoped.** Canon's real code runs in emulation with hardware stubbed at stated boundaries (CF sectors, whole files, flash primitives, LCD screens). That is `[EMU]`, not `[EXEC]`. 12/12 and 7/7 controls |
| 7 | Tags | **Pass.** `[RE]` `[EMU]` `[SRC]` `[HOST]`; the image's `[EXEC]` acquisition is cited. No new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

## 11. Limits

- **Emulation is not the camera.**
  - Unicorn models no TCM; c9 writes become no-ops in BL3.
  - It models no caches, PU faults, DMA, CF controller or LCD.
  - The flag sector, the board ID and the bind resource are synthetic values.
- **What a stub can hide.** Every claim that rests on a stub names the stub. A path inside a
  stubbed routine, such as the FAT reader or the flash command sequence, is not verified here.
- **No MPU firmware.** B-R2 cannot be closed from this image.
