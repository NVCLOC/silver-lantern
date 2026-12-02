# EOS 30D CF startup compatibility: independent assessment (fw 1.0.6)

Prepared 2026-12-01 on `research/30d-cf-startup-assess-a91e`, branched from `604b605`. This is
offline research only. No camera was accessed, no firmware was changed, nothing was deployed,
and nothing was written to a card, the flash, NVRAM or the MPU. No subagent was used.

**Method.** The existing record was re-read: `CF_STARTUP_LOADING`, `NORMAL_BOOT_FEASIBILITY`,
`FIRMWARE_RECOVERY_ASSESSMENT`, `CF_READONLY_ACCESS`, `VOLATILE_COEXISTENCE`,
`COEXISTENCE_ARCHITECTURE` and `RISK_REGISTER`. All five offline checkers were rerun on Canon's
1.0.6 images (§4). Public Canon documentation was searched (§5). Each startup capability below is
then classed by the strongest evidence available for **this body**:

- **Established:** `[EXEC]` on this 30D, `[RE]` from the 30D 1.0.6 images and re-derived by a
  checker that has negative controls, or `[DOC]` from Canon.
- **Inferred:** consistent with the 30D record, but the evidence comes from sibling bodies
  (`[SIBLING]`) or other generations (`[COMMUNITY]`).
- **Unknown:** no evidence for the 30D at any level.

## 1. Verdict

The CF card is established as a way to **launch SL by hand**: the user chooses *Firmware update*
from the menu at each session. SL then runs inside Canon's flasher, and a battery pull returns the
camera to stock.

**No CF startup path that SL could use during normal operation is established.**

- The main firmware loads no executable file from the card (`[RE]`, scoped).
- The only known automatic route is the bootflag. It is a sector-0 flash write, and everything
  it would depend on is either inferred from sibling bodies or unknown: the bootloader's
  `AUTOEXEC.BIN` path, its card-marker check and its fallback when no bootable card is present.

This agrees with the earlier no-go (`NORMAL_BOOT_FEASIBILITY.md` §1). One gap was not recorded
before; see §3, G1.

## 2. Evidence matrix

### 2.1 Established

| # | Capability | Tag | Evidence |
|---|---|---|---|
| E1 | With a card that holds an SL FIR, the camera powers on into stock 1.0.6. SL does not run at power-on | `[EXEC]` | Every route-A hardware test started from a normal boot (`CF_STARTUP_LOADING.md` §1, §3) |
| E2 | The main firmware checks the card for a `.FIR` and offers *Firmware update*. It only checks that the file exists; the user must start the update | `[RE]` `[EXEC]` | `CheckUpdateFile` `0xFFAAB1C8` and the GUI check `0xFF86794C`. Every FIR test started from the menu (§2.1) |
| E3 | Once launched from the menu, SL code runs inside Canon's flasher (VxWorks at `0x800000`) | `[EXEC]` | Diagnostic, SL text and SL input runs (`PROJECT_STATE.md`) |
| E4 | A battery pull after route A returns the camera to stock 1.0.6, and it shoots normally | `[EXEC]` | `CF_STARTUP_LOADING.md` §3 |
| E5 | No startup code in the main firmware executes a card file. No `AUTOEXEC`, `BOOTDISK` or `EOS_DEVELOP` string; the 12 call sites of the FIO open wrapper are data paths only (`MCTEST.BIN`, logs, `comstate.tof`, debug `*.IMG`, WFT adapter firmware, which is read and not run) | `[RE]`, negative, scoped | `cf_startup_check` F1 and F5. Scope: named paths and the FIO wrapper; direct card access that bypasses the wrapper was not traced exhaustively |
| E6 | In normal firmware the card is mounted as `A:` through the `FIO_*` calls, VxWorks ioLib, Canon's `catFs` FAT driver, `cacheLRU6` and the ATA driver at `0xC0600000`–`0xC0608FFF` | `[RE]` | `cf_readonly_check` C3 and C6 |
| E7 | The flasher, the only context SL has run in, has no filesystem, no `A:` device and no CF driver. The ROM's FS globals overlap the flasher's `.bss` | `[RE]` | `cf_readonly_check` C1, C2, C4, C5 and C7 (R-23) |
| E8 | `EnableBootDisk` `0xFF9373C8` and `DisableBootDisk` `0xFF9374AC` set the word `0xF8000004` by a copy/erase/program of the whole block | `[RE]` | `cf_startup_check` F2 |
| E9 | That block is sector 0 (`0xF8000000`–`0xF8001FFF`, 8 KB), shared with the update marker. Board adjustment is in sector 1, and `UserSetting` is at `0xF8004000`–`0xF800FFFF` | `[RE]` | `recovery_check` R9 and R10 |
| E10 | An official 1.0.6 update rewrites sector 0 twice and keeps the flag. It never writes the bootloader, so re-flashing does not clear a set flag | `[RE]` | `recovery_check` R1–R4, R8 and R11 |
| E11 | A firmware update is a session supervised by the MPU, and Canon's code ends it only with a power-off. Three warm restarts from the flasher into the main firmware froze | `[RE]`, plus `[EXEC]` failures | `VOLATILE_COEXISTENCE.md` §2–3 (R-14) |
| E12 | Canon's startup task set, priorities, watchdog period, MPU key path into `MainMessQueue` (depth 100) and GUI queue | `[RE]` | `coexist_check` K1–K7 |
| E13 | The camera takes CF Type I and Type II cards and Microdrive | `[DOC]` | Canon EOS 30D instruction manual (§5) |
| E14 | Canon warns that a power failure while the firmware is being written may disable the camera. Canon requires a fully charged battery or the ACK-E2 adapter, the card-slot cover kept shut and no button presses | `[DOC]` | Canon's 1.0.6 update notes, as reproduced by a download mirror (§5) |

### 2.2 Inferred: no 30D evidence

| # | Capability | Basis | Consistent with on 30D |
|---|---|---|---|
| I1 | The bootloader at `0xFFFF0000` reads the flag. If the flag is enabled and the card's boot sector carries `EOS_DEVELOP` and `BOOTDISK` (offsets `0x2B`/`0x40` on FAT16, `0x47`/`0x5C` on FAT32), it loads `AUTOEXEC.BIN` | `[SIBLING]`: ML `bootflags.c`, 400plus, the 450D port | The flag address matches E8 |
| I2 | With the flag set but no bootable card, the camera boots stock | `[SIBLING]` | Nothing. It can be observed only after a flag write (M4) |
| I3 | Loading `AUTOEXEC.BIN` is read-only, so a power loss there is retried at the next boot | `[SIBLING]` | Nothing |
| I4 | With the marker armed (`0xF8000000` = `-1`), the bootloader enters update mode | `[COMMUNITY]`: DIGIC 4/5 bodies | The marker semantics match R1 |
| I5 | Bootloader entry points `0xFFFF8AE0` and `0xFFFF89F0` | Values from sibling bodies | Nothing |
| I6 | Eye-Fi and some CF cards stall when the flag is set | `[SIBLING]`, 350D era (R-09) | Nothing |

### 2.3 Unknown

| # | Question | Why it stays open |
|---|---|---|
| U1 | The 30D bootloader's code and behaviour: flag, markers, the `AUTOEXEC` load address, fallback, update mode (B2, B-R1) | No Canon file contains it. The 1.0.5 and 1.0.6 FIRs have no type-5 item, and the 20D FIRs do not decrypt with the 30D keys |
| U2 | What sector 0 holds at `0xF8000008`–`0xF8001FFF` | It has never been read or backed up (B-R3) |
| U3 | Whether the MPU acknowledges `{0x61,2}` in an update session that the bootloader started (B-R2) | No intercom experiment exists that writes nothing (R-20) |
| U4 | Whether `DisableBootDisk` restores the stock boot on this body | The routine is `[RE]`; it has never run |
| U5 | Whether code started from `AUTOEXEC.BIN` can then hand over to Canon's main firmware and stay resident (the ML cache-hook pattern) | It needs I1 first. The flasher-path analogue failed for a different reason (E11) |
| U6 | Whether `FIO_*` is safe from a task that is not Canon's: locking against the `FR_*`/`FW_*` jobs and suspend behaviour (B5) | Not traced. The wrappers take no lock (E6) |
| U7 | The RAM, stack and code space available to a guest in normal operation | Not measured; the 64 KB is a target (R-24) |
| U8 | Card access that bypasses the FIO wrapper | Not traced exhaustively (E5 scope) |
| U9 | Whether the `ProductParameter` store compacts its other entries on a write | Not traced (`NORMAL_BOOT_FEASIBILITY.md` §2, R11) |

## 3. A gap in the recorded plan

**G1: the planned dump has no output channel.** Every open item that blocks route B (U1, U2,
I1–I5) is to be closed by "a read-only dump FIR that writes `0xFFFF0000`–`0xFFFFFFFF` and
`0xF8000000`–`0xF800FFFF` to the card" (`CF_STARTUP_LOADING.md` §7; `FIRMWARE_RECOVERY_ASSESSMENT.md`
B-R1 and B-R3).

A FIR runs in the flasher, and E7 shows that the flasher has no CF driver, no FAT and no `A:`.
So the dump FIR would need one of the following:

- **(a) Its own ATA and FAT write path.** This is a new driver in the SL guest. It is a card
  write, not a camera write, but it is a larger M1 item than "dump", and `CF_READONLY_ACCESS.md`
  scopes even a read-only reader as blocker B2.
- **(b) An output channel that already works.** The SL text path is `[FEAT]` on the LCD. It could
  show hashes of each region, which tells whether the bootloader is identical to a known image,
  or show paged hex, which is slow to transcribe for 64 KB.
- **(c) Another channel.** USB or the serial port, neither of which is traced.

No document chooses among these. Until one is chosen, the critical-path step "dump the
bootloader" is not implementable as written.

## 4. Reproduction (2026-12-01, WSL, Python 3.12.3, capstone 5.0.7)

Inputs are git-ignored and read in place from the main checkout's `artifacts/`:

- `30d106.dec`: `2f6c14d6…68591a5f`
- `item1_MAIN_FIRMWARE.bin`: `0eb3bf7f…d88488e3`
- `flasher.bin`: `71c4b3ad…6fb6a51eb3`

| Checker | Result |
|---|---|
| `tools/cf_startup_check.py <fw_dl/30d106>` | positive PASS; 4/4 controls rejected; exit 0 |
| `tools/cf_readonly_check.py <fw_dl/30d106>` | positive PASS; 6/6 controls rejected; exit 0 |
| `tools/recovery_check.py <recovery/30d106.dec>` | positive PASS; 13/13 controls rejected; exit 0 |
| `tools/coexist_check.py <item1_MAIN_FIRMWARE.bin>` | PASS, 8/8 facts; 12/12 controls rejected; exit 0 |
| `python3 -I tools/lifecycle_check.py` | positive PASS; 5/5 controls behave as required; exit 0 |

`recovery_check.py` imports `cf_startup_check` as a sibling module. Under `python3 -I` the
script's directory is left off the import path, so the import fails
(`ModuleNotFoundError`). Run it without `-I`; it is project code.

## 5. Public Canon documentation consulted

- [Canon EOS 30D instruction manual (canon.jp PDF)](https://cweb.canon.jp/manual/eosd/pdf/e30dpgj.pdf)
  gives CF Type I and Type II and Microdrive (E13). It was read through a search summary.
- [Canon USA EOS 30D support page](https://www.usa.canon.com/support/p/eos-30d) lists CF Type I and
  Type II as the recording media.
- [Canon's 1.0.6 notes, as reproduced by Softpedia](https://drivers.softpedia.com/get/SCANNER-Digital-CAMERA-WEBCAM/CANON-EOS-30D-Firmware-106.shtml)
  give the 1.0.6 scope (lens names in Exif) and the power-failure, battery or ACK-E2, slot-cover
  and button precautions (E14). This is a mirror of Canon's text, not Canon's own page.
- [Canon community: 30D firmware update in 2023](https://community.usa.canon.com/t5/EOS-DSLR-Mirrorless-Cameras/Canon-30D-firmware-update-in-2023/m-p/430865)
  is a user report that Canon's site no longer lists 30D firmware. It is `[COMMUNITY]`.

No Canon document describes a card autoload, a boot-disk mode or any startup behaviour beyond the
menu-driven update. The `[SIBLING]` and `[COMMUNITY]` sources behind I1–I6 are the ones cited in
`NORMAL_BOOT_FEASIBILITY.md` §6.

## 6. Prerequisites for normal-operation integration

The items are in dependency order. Every one is open.

| # | Prerequisite | Closes | Gate |
|---|---|---|---|
| N1 | Choose and design the output channel for the dump (G1: an ATA/FAT writer in SL, LCD hash/hex, or another channel) | G1 | Design, then an M1 review. *2026-12-01: chosen and built offline* — LCD fact pages for the route-B facts (`docs/BOOTLOADER_PROBE_30D.md`); the full image and B-R3 still need a card channel |
| N2 | A read-only dump FIR for the bootloader, flash `0xF8000000`–`0xF800FFFF`, the ProductParameter store and the block list at `*0xE0B8`. Copies are kept off the camera, with hashes | U1, U2, B-R3; it turns I1–I5 into `[RE]` or refutes them | M1, then a physical test (writes nothing to the camera) |
| N3 | Offline RE of the dumped bootloader: the flag and marker checks, the `AUTOEXEC` load path and address, and the fallback when no bootable card is present | U1, I1–I5 | Offline |
| N4 | An answer for the MPU's acknowledgement in a session the bootloader starts, or a route B that never enters one | U3 (P08) | Design. Any intercom probe is M4-level (R-20) |
| N5 | A resident handover design from `AUTOEXEC.BIN` into Canon's main firmware, with the caches off and no stores to flash (rules C and F) | U5 | `transition_audit`, then M1 |
| N6 | Trace `FIO_*` locking and `FW_Suspend` for a guest task, and any direct card access | U6, U8 (B5) | Offline |
| N7 | Measure the RAM, stack and code budget available to a guest in normal operation | U7 (R-24, P12) | Needs N5 on hardware |
| N8 | The first flag write, a check of the card-removal fallback, and a check of `DisableBootDisk` on this body, on an AC adapter or a full battery | U4, I2 | **M4**: explicit user authorization; nothing before this point can show it |

N1–N3 and N6 involve no persistent change to the camera. N8 is the first step that changes the
camera persistently, and no offline evidence removes the need for it (`NORMAL_BOOT_FEASIBILITY.md`
§5). Until N8 passes, route A stays the only supported way to run SL from a card.
