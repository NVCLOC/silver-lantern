# CF-based application loading at normal startup: feasibility (EOS 30D, fw 1.0.6)

Prepared 2026-11-30. Offline review only: no camera deployment, nothing written to the camera,
CF card, flash or NVRAM. Facts tagged per `PROJECT_STATE.md`. The `[RE]` facts in §2 are
re-checked by `tools/cf_startup_check.py` (positive run plus four negative controls; §6).

**Question.** Can Silver Lantern load from the CF card *during normal camera startup* without
modifying the internal firmware or NVRAM? And what happens on power loss, and how does the
camera fall back to stock?

## 1. Answer

**No, not under that constraint.** The 30D has no card-only route to run code at normal power-on.

| Route | Runs at normal power-on? | Writes internal flash/NVRAM? | Status on 30D |
|---|---|---|---|
| A. Firmware-update menu → our FIR (current method) | **No**: the user starts it from the menu after every power-on | No | `[EXEC]`/`[FEAT]` (diagnostic, SL text, SL input) |
| B. Bootflag + bootable card + `AUTOEXEC.BIN` (ML/350D/5Dc method) | Yes, once the flag is set | **Yes**: `EnableBootDisk` erases and reprograms a flash block (§2.2) | flag routine `[RE]`; bootloader side unverified, sibling inference only |
| C. A card file that the main firmware reads at startup | None found (§2.1) | — | `[RE]` negative, scoped as in §2.1 |
| D. FIR → warm restart into Canon firmware with our task | It would start the camera with SL running, but only from route A | No | three hardware tests failed (R-14) |
| E. Cache hook in Canon's normal boot | Needs a loader at boot: B (flag) or A+D (restart) | Through B | design only (`docs/CACHE_HOOK_DESIGN.md`) |

Within the constraint, route A is the only working way to run SL: an **explicit launch each
session** from the Firmware-update menu. It runs in Canon's flasher (a separate VxWorks
instance loaded at `0x800000`), not alongside the shooting application. So SL cannot run while
the camera takes photos, and leaving SL means a power cycle.

Persistent autoload (route B) is a **constraint blocker**. The bootflag lives in internal flash,
and setting it means erasing and reprogramming that block. It also stays behind the M4 gate and
R-01.

## 2. Evidence

### 2.1 The main firmware has no code path that loads from the card `[RE]`

- `MAIN_FIRMWARE` (1.0.6) and Canon's flasher contain no `AUTOEXEC`, `BOOTDISK` or
  `EOS_DEVELOP` string (F1). On sibling bodies, the card-autoload check is in the bootloader
  (`0xFFFF0000`), which is not in the FIR image. So route B's loading logic cannot be
  inspected from our files.
- The card files that the main firmware names are all data: `A:/MCTEST.BIN` is `CFTestTask`'s
  write/read-back pattern test (`0xFF95952C`; it writes 100 × 400 B of `0x55…` and reads them
  back), `A:/log%03d.log` is a debug log, `A:/comstate.tof` holds transfer-order state, and
  `A:\C.IMG`/`M.IMG`/`Y.IMG` are debug image dumps.
- The Canon FIO open wrapper `0xFFAAEBA4` has exactly 12 call sites (F5): CFTestTask; the
  adapter-firmware check `[ADP] CheckAdapterFirmware`, which reads firmware for an external
  WFT adapter and does not run it on the camera; TOF read/write (`tomGetTOFInfo`,
  `tomReadTOFEntry`, `tomWriteTOFEntry`); and the generic file reader/writer jobs (`FR_*`,
  `FW_*`). None of them hands the data to an execution path that we found.
- `[DRV] CheckUpdateFile` (`0xFFAAB1C8`, `DrvMgr_CheckPresentFileFromExtension`) and the GUI
  `.FIR` check (`0xFF86794C`) only check whether a file exists. That is how the menu decides to
  offer *Firmware update*. Starting the update is still a menu action (`[EXEC]`: every FIR test
  on this body started from the menu).
- Scope: this is a negative search over string-named paths and the FIO wrapper. Lower-level
  card access that bypasses the wrapper was not traced exhaustively.

### 2.2 How the bootflag is written: a whole-block erase and reprogram `[RE]`

`EnableBootDisk` `0xFF9373C8` (and `DisableBootDisk` `0xFF9374AC`, same shape) (F2):

1. `r6 = 0xF0000004 + 0x08000000 = 0xF8000004`.
2. Find the flash block that contains `r6` (`0xFFB22478`, `0xFFB22348`; a run-time block list
   at `*0xE0B8`).
3. Allocate a RAM buffer the size of the block (`0xFFB28BE8`) and copy the whole block into it
   (`0xFFB4CA08`).
4. Set the flag word in the copy to `0xFFFFFFFF` (Disable: `0`).
5. **Erase the whole block** (`0xFFB221D8`), then **program the whole block** back from RAM
   (`0xFFB220D4`), but only if the erase succeeded.

The block size comes from the run-time block list, so it **cannot be determined offline**.
*Corrected 2026-12-01:* the list is filled from a static table, and the block is 8 KB (§2.3).

### 2.3 What else is in the first 64 KB of flash `[RE]`

| Address | Owner | Evidence |
|---|---|---|
| `0xF8000004` | boot-disk flag | F2 |
| `0xF8002000` | board adjustment data (`ResetBoardAdjData` `0xFFB0CBDC`) | F4 |
| `0xF8004000`–`0xF8007FFF` | ROM-manager region (getter `0xFFB26634`) | F4 |
| `0xF8008000`–`0xF800FFFF` | ROM-manager region (getter `0xFFB26674`) | F4 |

The ROM manager's error strings name `UserSetting` and `ProductParameter`. Which region holds
which is not traced. Whether the flag's erase block also covers `0xF8002000` and above depends
on the unknown block size. The region boundaries (8 K / 8 K / 16 K / 32 K) look like a classic
parameter-block layout, which would put the flag alone in an 8 KB block. That is an
**inference, not evidence**. *Confirmed 2026-12-01 `[RE]`:* both images build the sector table
in code (8 × 8 KB, 126 × 64 KB, 8 × 8 KB), so the flag and the marker share sector 0
(`0xF8000000`–`0xF8001FFF`) and nothing else from this table. Board adjustment is in sector 1,
and `UserSetting` is at `0xF8004000`–`0xF800FFFF` (`docs/NORMAL_BOOT_FEASIBILITY.md` §2).

*Resolved 2026-12-01 `[RE]` (`docs/RECOVERY_ARCHITECTURE.md` R9–R11):* the block list is
filled from a static `Install_mbm29dl64df` table: 8 × 8 KB, 126 × 64 KB, 8 × 8 KB, at
`0xF8000000`. The flasher and the main firmware build it identically. So the flag's block is
the 8 KB sector `0xF8000000`–`0xF8001FFF`, and board adjustment data is in the next sector.
`UserSetting` is `0xF8004000`–`0xF800FFFF`; `ProductParameter` is `0xF8630000`–`0xF87EFFFF`.
This is Canon's code model of the part, not a reading of the chip.

### 2.4 Canon's FIR rewrites the bootflag block but preserves the flag `[RE]`

Canon's flasher (F3):
- can rewrite the bootloader at `0xF87F0000` as 8 × 8 KB sectors, only if it differs from the
  new one (`0x8029D8`). *Corrected 2026-12-01:* this runs only for a type-5 FIR item, and
  `30d00106.fir` has none, so 1.0.6 never erases the bootloader
  (`docs/FIRMWARE_RECOVERY_ASSESSMENT.md` R3, R4, R8);
- erases the main firmware from `0xF8010000` in 94 × 64 KB steps (`0x802C0C`).

*Corrected 2026-12-01:* every official update also sets the update marker `0xF8000000` to
`0xFFFFFFFF` before writing and back to `0` after success. It does this with a block
read-modify-write (copy, erase, program) of the block that also holds the flag `0xF8000004`
(assessment R1, R2). The copy preserves the flag, so an official re-flash still does **not
clear** it. But the block *is* erased and reprogrammed twice per update. 1.0.6 carries no
MPU/LPU/EEPROM/patch item (R8). The `WriteResource` target is not traced. The claim that
"re-flashing Canon's FIR restores normal boot" (formerly in `CACHE_HOOK_DESIGN.md` §5 and
`PHYSICAL_VALIDATION.md`) stays **unsupported** for a set flag.

## 3. Power-loss resilience

| Moment of power loss | Route A (FIR, current) | Route B (bootflag) |
|---|---|---|
| While SL runs | Nothing was written. The next power-on boots stock 1.0.6. **`[EXEC]`**: battery pulls after the diagnostic and after key-log freezes were followed by normal boot and shooting on 1.0.6 | Same for the SL code itself, provided SL writes nothing |
| While `EnableBootDisk`/`DisableBootDisk` runs, between erase and the end of programming | n/a (never called) | The **whole block is lost or partly programmed**. Erased flash reads `0xFFFFFFFF`, which is the "enabled" value, so an interrupted *disable* fails **open** (autoload stays on). If the block shares data with §2.3 (unknown), that data is lost, and §2.4 shows no traced Canon update path that restores it. Severity: possible persistent damage that an official FIR cannot repair |
| While the bootloader loads `AUTOEXEC.BIN` | n/a | Expected to be read-only on siblings, so a reboot retries. Unverified on 30D |
| During an official Canon FIR update | Not our code path. 1.0.6 erases and rewrites the main firmware, the bind resource and the marker/flag block (twice), never the bootloader (§2.4). Recovery of an unbootable body is unverified (`docs/FIRMWARE_RECOVERY_ASSESSMENT.md`) | same |

Route A is power-loss safe by construction, because nothing it does is persistent. Route B
carries a one-time window, at each flag change, in which power loss can leave the flash in a
state that we cannot repair with tools we have.

## 4. Stock firmware fallback

| Mechanism | Route A | Route B |
|---|---|---|
| Default state | Every power-on is stock; SL runs only when launched | Every power-on runs `AUTOEXEC.BIN` if the card is bootable |
| Battery pull | **`[EXEC]`** restores stock | Restarts into SL again while flag and card stay |
| Remove card / use a non-bootable card | Not needed | **Assumed from siblings** (5Dc/400D/350D), not shown on 30D |
| `DisableBootDisk` | n/a | Routine `[RE]`; effect on boot unverified; it is itself a block erase/program (§3) |
| Official Canon FIR re-flash | Restores the main firmware (`[EXEC]`, operator re-flashed 1.0.6) | **Does not clear the flag** in any traced step (§2.4) |

## 5. Limitations and blockers

**Blockers to autoload at normal startup under the "no internal flash/NVRAM change" constraint:**

1. **B1, the constraint itself.** The only known autoload trigger is the bootflag, an internal
   flash write (§2.2). No card-only trigger exists in the main firmware (§2.1).
2. **B2, the bootloader is not inspectable.** The `AUTOEXEC.BIN` check, the card-marker
   requirements and the no-card fallback live at `0xFFFF0000`/`0xF87F0000`, which our FIR images
   do not contain. Bootloader entry addresses (`0xFFFF8AE0`, `0xFFFF89F0`) remain sibling values.
3. ~~**B3, the flag's erase-block size is unknown**~~ **Closed 2026-12-01 `[RE]`:** sector 0,
   8 KB. The power-loss blast radius (§3) is the marker, the flag and the rest of sector 0, not
   the board adjustment data (`docs/NORMAL_BOOT_FEASIBILITY.md` §2).
4. **B4, no way back to the shooting app from route A.** Warm restart from the flasher failed
   three times (R-14). So route A cannot provide "SL alongside normal shooting" either.

**Limitations of the working route (A):** launched manually from the menu each session; runs in
the flasher, not alongside photography; exit is a power cycle; input is limited to the Quick
Control Dial and SET (R-17); stability is still being measured on hardware (R-16).

## 6. Reproduce

```
python3 tools/cf_startup_check.py      # via WSL; reads artifacts/.../30d106 (git-ignored)
```

On 2026-11-30 the output was: `positive: PASS`, and all four negative controls rejected (an
injected `AUTOEXEC` string, the flag-address `add` removed, the main-firmware erase base
moved to `0xF8000000`, an extra FIO-open call site). F1–F5 in §2 name the checks.

## 7. Next steps that stay within the constraint

- **Dump the bootloader read-only.** A FIR built like SL text could copy `0xFFFF0000`–`0xFFFFFFFF`
  (and `0xF8000000`–`0xF800FFFF`, plus the block list at `*0xE0B8`) to a file on the card. That
  needs a new card *write* from the flasher context, so it is a design and an M1 review, not an
  action taken here. It would close B2 and B3 and turn §2.3/§4 from inference into `[RE]`.
- Keep route A as the delivery method. Any move to route B needs the dump above, a Skeptic pass,
  a fully charged battery or AC adapter during the flag write, and explicit M4 authorization.
- The route-B artifact half is now implemented offline (`payload/autoload/`,
  `tools/autoload_card.py`, `docs/AUTOLOAD_PATH.md`): a load-base-independent `AUTOEXEC.BIN`
  image and a bootable FAT16 card with the sibling markers. It does not change this no-go;
  the 30D bootloader and the flag write are still missing, and the gate stays withheld.
