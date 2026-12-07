# Independent firmware recovery assessment (EOS 30D, fw 1.0.6)

Prepared 2026-12-01 on branch `research/firmware-recovery-assessment`. Offline only: no firmware
change, no deployment, nothing written to a camera, CF card, flash, NVRAM or MPU, no subagent.
Tags per `PROJECT_STATE.md`. Every new `[RE]` fact (R1–R8) is re-derived from Canon's decrypted
`30d00106.fir` by `tools/recovery_check.py`, with eight negative controls (§8).

**Question.** Can official firmware 1.0.6 be restored when the main firmware cannot boot,
including after an interrupted update? Which recovery mechanisms are verified, which are
assumed, and what still blocks recoverable firmware modification?

## 1. Verdict

**Update 2026-12-02 (`docs/BOOTLOADER_ASSESSMENT_30D.md` §6).** The 30D bootloader was read from this body and executed in emulation. These rows of §3 change:

- "Bootloader enters update mode when the marker is armed" is now `[RE]` `[EMU]`: update mode loads the highest-named valid FIR.
- "…when the main image is invalid, or by a key combination" is now **no**, `[RE]` `[EMU]`: no image check and no key trigger exist (B-R5 confirmed).
- "CF card removal returns a stuck body to stock" is now Canon code `[EMU]` (bootflag set, no marked card → `0xFF810000`).

New: every update-mode entry erases sector 0 and reprograms only its first 16 bytes (R-62). B-R2 is unchanged; the bootloader sends nothing to the MPU.

**Not established.** No recovery path for a body whose main firmware cannot boot is verified on
the 30D. Canon's own update was built so that recovery would work: the bootloader and the MPU
are never written by 1.0.6, a persistent marker stays armed for the whole write window, and the
flasher is self-contained. But the step that decides whether recovery happens is not in any image
we have. That step is what the bootloader does at power-on when the marker is armed or the main
firmware is invalid. The MPU's acknowledgement is also needed and is also unobserved.

| Scenario | Can 1.0.6 be restored? | Evidence |
|---|---|---|
| Main firmware boots (any state Route A can leave) | **Yes.** Battery pull; then re-flash Canon's 1.0.6 FIR from the menu | `[EXEC]` 2026-11-30 |
| Official 1.0.6 update interrupted while it writes the bind resource, the main firmware or the resources | **Plausible, unverified.** Bootloader and MPU are intact by construction (R3, R8) and the marker reads "armed" (R1). Whether the bootloader then loads a FIR from the card is unknown | `[RE]` preconditions; consumer of the marker not in our images |
| Official update interrupted inside one of its two marker-block rewrites | **Same as above for the main firmware.** Any other data in that block is lost (§4). Canon's FIR cannot restore it | `[RE]` R1, R2; block size unknown |
| Main firmware written successfully but does not boot (for example a modified image) | **No known mechanism.** The marker is cleared on success (R1), so it does not help. A second bootloader trigger (an image check or a key combination) would be needed. None is evidenced | `[RE]` R1; bootloader not in our images |
| Bootloader (`0xF87F0000`) damaged | **No.** No in-repo tool, and no traced Canon path, rewrites it without a running flasher | 1.0.6 cannot cause this (R8) |
| MPU/LPU ROM or EEPROM damaged | **No.** Not in the FIR, and no tool here | 1.0.6 cannot cause this (R8) |
| Per-body data lost (board adjustment, ROM-manager regions) | **No.** These are not in the FIR, and no backup exists | §4 |

Read the table as follows. Restoring 1.0.6 is verified only while the main firmware still boots.
Everything past that point depends on the 30D bootloader, which Canon's 1.0.6 package does not
contain (R8). So it cannot be settled offline from the files we have.

## 2. How an official update runs, traced `[RE]`

Main-firmware side, from `docs/VOLATILE_COEXISTENCE.md` P1–P4. The menu sends `{0x61,0}` to the
MPU, saves settings on the MPU's reply and resets by watchdog. The main firmware has no FIR
reader. So the code that loads the FIR to `0x800000` runs without the main firmware. **New in
this assessment (flasher, valid-file path, `0x806330..0x8063B4`, R1):**

1. Send `{0x61,2}` to the MPU and wait for its acknowledgement. The wait has **no timeout** (R6).
2. Set flash word `0xF8000000` to `0xFFFFFFFF`, the **update marker** (R1). This is done by the
   block read-modify-write `0x8022A8` (R2): find the block, copy it to RAM, change the word,
   erase the whole block, program it back.
3. Run the item driver `0x8042C8`. It dispatches each directory item on its type (R3):

   | Type | Handler | Writes |
   |---|---|---|
   | 3 | `0x802C08` | main firmware: erase `0xF8010000` + 94 × 64 KB, program |
   | 4 | `0x802DBC` | `WriteResource [%s]` through the ROM-manager property service `0x8D0968` (flash target not traced) |
   | 5 | `0x8029D4` | bootloader `0xF87F0000`, 8 × 8 KB, **only if its digest differs** from the new image (R4) |
   | 8 | `0x802E74` | bind resource: erase `0xF85F0000` + 3 × 64 KB, program (R5) |
   | 9–12 | `0x8030E4` | over the intercom (classes `0xC6`, `0xC8`, `0xCB`; P10 attributes `0xC6` to MPU/LPU ROM and `0xCB` to EEPROM), plus patch. Type 9 also clears the marker first and ends in a white-balance adjust loop, a factory path |
   | 0–2, 6, 7 | none | — |

4. If the driver reports an error, show the error dialog and **leave the marker armed**. Only on
   success is `0xF8000000` set to `0`, again by block read-modify-write (R1).
5. Send `{0x61,3}` and wait for the acknowledgement, again with no timeout.

**What 1.0.6 actually contains (R8):** item types 8 (`BIND_RESOURCE`), 3 (`MAIN_FIRMWARE`) and
4 × 10 (the parameter items). There is **no type 5 and no type 9–12 item**. An official 1.0.6
update therefore never erases the bootloader and never writes the MPU ROM, the LPU ROM or the
EEPROM. Re-flashing 1.0.6 over 1.0.6 has the same write set.

**The flasher is self-contained `[RE]`.** It is a complete VxWorks instance with its own
kernel, GUI, ROM manager, MTD driver (`../MTD/mbm29lv2mx16`) and multilingual update strings.
None of its literal pools points into the main firmware or the bootloader (`0xFF810000`–
`0xFFFFFFFF`). The only literal in that range, `0xFFE00000` at `0x8D8BD8`, is a floating-point
exponent mask. Once loaded, a re-flash needs nothing from the main firmware. It does need the
MPU's acknowledgements (step 1).

## 3. Recovery mechanisms: verified vs assumed

| Mechanism | Needs a booting main firmware? | 30D status | Tag |
|---|---|---|---|
| Battery removal | No | Restores stock after every volatile run | `[EXEC]` |
| Re-flash Canon 1.0.6 from the *Firmware update* menu | **Yes** (menu, `{0x61,0}`) | Completed on this body 2026-11-30; camera on 1.0.6 | `[EXEC]` (Canon's code) |
| Canon's update survives without the main firmware once the flasher is loaded | No | The flasher references nothing in the main firmware | `[RE]` |
| Bootloader enters update mode at power-on when the marker is armed | No | **Assumed.** The marker's design implies a reader at boot (fails toward "armed"; armed until success). No code that reads it is in our images | inference |
| Bootloader enters update mode when the main image is invalid, or by a key combination | No | **Unknown.** Nothing traced; not even sibling evidence in this repo | none |
| MPU acknowledges `{0x61,1}`/`{0x61,2}` in a session the main firmware never opened | No | **Unknown.** Without the ack the flasher waits forever (R6) and writes nothing | inference |
| CF card removal returns a stuck body to stock | No | Assumed from siblings; untested on 30D | inference |
| Power switch ends a hosted session | No | Predicted; not recorded | `[RE]` `[EMU]` |
| `DisableBootDisk` | Yes | Routine traced; effect unverified | `[RE]` |
| Restore the bootloader, MPU/EEPROM, board adjustment or ROM-manager data | — | **None exists** | — |

## 4. The marker block, and what an official update can still destroy

`0xF8000000` (marker) and `0xF8000004` (bootflag) are in the same erase block for any block size
of 8 bytes or more, because `0xF8000000` is the start of the flash. So **every official update
erases and reprograms the bootflag's block twice** (R1, R2). This corrects two earlier
statements: that Canon's FIR "does not rewrite `0xF8000000–0xF800FFFF`"
(`CF_STARTUP_LOADING.md` §2.4) and that it "erases the bootloader" (`RECOVERY.md` §1, §7.3).
The conclusion that a re-flash does **not clear** the bootflag stands: the copy preserves it.

Consequences:
- The R-18 power-loss window is not unique to `EnableBootDisk`. Canon's own update opens the
  same window twice, and the operator's completed re-flash on 2026-11-30 crossed it successfully
  once (`[EXEC]` of Canon's code; one sample, not a reliability figure).
- If power is lost inside one of those rewrites, the block reads erased. The marker then reads
  armed, the bootflag reads enabled (`0xFFFFFFFF`), and any other data in the block is gone.
  *Closed 2026-12-01 (R9, `docs/NORMAL_BOOT_FEASIBILITY.md` §2):* the block is sector 0,
  `0xF8000000`–`0xF8001FFF`, 8 KB. Both images build the sector table in code: 8 × 8 KB,
  126 × 64 KB, 8 × 8 KB. Board adjustment data (`0xF8002000`, `ResetBoardAdjData` checks magic
  `0x1FF` there) is in sector 1, so it is **not** in the window.
- Supporting inference, not evidence: the main firmware's ROM manager erases its regions
  directly (`0xFFB221D8` called from `0xFFB230C8`, `0xFFB2433C`, `0xFFB24F10`, `0xFFB24F68`,
  with no RAM copy). If a 16 KB region at `0xF8004000` were erased with a larger block, every
  settings save would wipe the marker, the flag and the board adjustment data. That points to
  ≤ 8 KB parameter sectors at the bottom of the flash, as at the top (R4). Which of its region
  pairs the ROM manager actually erases was not traced.

Per-body data that **no FIR carries** and that the project has never backed up. *Corrected
2026-12-01 (R10):* the getters `0x8D11B4..0x8D1220` form two stores, each a pair of adjacent
banks, created by `0x8D00D4`. The earlier pairing of bottom with top banks is withdrawn.

| Region | Owner |
|---|---|
| `0xF8000000`–`0xF8001FFF` (sector 0) | update marker, bootflag, rest unknown |
| `0xF8002000`–`0xF8003FFF` (sector 1) | board adjustment data |
| `0xF8004000`–`0xF800FFFF` (two banks) | ROM-manager `UserSetting` |
| `0xF8630000`–`0xF87EFFFF` (two banks) | ROM-manager `ProductParameter`; official type-4 items are written here (R11) |
| `0xF8620000`–`0xF862FFFF` | not attributed |

*Corrected 2026-12-01 (`docs/RECOVERY_ARCHITECTURE.md` R10, R11):* the getter-adjacency pairing
first given here was wrong. The two stores are built from the regions shown above. The sector
table is static: 8 × 8 KB, 126 × 64 KB, 8 × 8 KB. So the marker block is the 8 KB sector
`0xF8000000`–`0xF8001FFF`, and board adjustment data is **not** in it.

## 5. Safeguards this assessment preserves

| Safeguard | Status |
|---|---|
| Bootloader | Not written by any SL path. Not written by 1.0.6 (R8). No proposal here writes it |
| Updater (Canon flasher) | SL stays a guest. Rules S, H, F, M of `tools/transition_audit.py` are unchanged |
| MPU / LPU / EEPROM | No intercom message is proposed. 1.0.6 carries no type 9–12 item (R8). R-20 stands |
| NVRAM, calibration (board adjustment, ROM-manager regions) | No write proposed. A read-only backup is a precondition for any modification (§6, B3) |
| Bootflag | Still behind M4 and R-01/R-18. Now also known to be rewritten by every official update |
| Battery | Every proposed hardware step that could write flash needs an AC adapter or a full battery, as for M4 |

## 6. Remaining blockers to recoverable firmware modification

"Recoverable modification" means a persistent change (main-firmware image, bootflag, or
autoload) such that a stock 1.0.6 camera can be restored even when the change makes the main
firmware unbootable.

*Status 2026-12-01, `docs/RECOVERY_ARCHITECTURE.md` §2:* B-R4 and B-R6 are closed `[RE]`.
B-R1 and B-R2 are narrowed but still open: 1.0.5, the only other 30D package, has no
bootloader item and the same flasher. B-R5 is confirmed: the marker is cleared without any
write verification. B-R3 is open, with its scope now exact.

| # | Blocker | Why it blocks | How to close it without a persistent write |
|---|---|---|---|
| B-R1 | **Bootloader behaviour at power-on is unknown.** Does it read the marker? Does it check the main image? Is there a forced update mode? | The only route to a re-flash on an unbootable body. Without it, every non-booting modification is a brick | Read-only dump of `0xFFFF0000`–`0xFFFFFFFF` by a hosted FIR (design + M1, `CF_STARTUP_LOADING.md` §7). The "older FIR" alternative is **closed negative (2026-12-01)**: all public 30D updates 1.0.4, 1.0.5 and 1.0.6 carry only types 8, 3 and 4, so none contains the bootloader (`docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §2.2). The bootloader must be read from the body |
| B-R2 | **MPU behaviour in a bootloader-started update is unknown.** The flasher's `{0x61,2}` wait has no timeout | If the MPU does not acknowledge, recovery stalls before it writes anything. That is safe but not a recovery | Inferred only. Any probe is an intercom experiment (R-20, M4). Observing a real interrupted update is the only non-intercom evidence, and it is a brick-risk test (not authorized) |
| B-R3 | **No backup of the per-body data in §4** | Loss in a marker-block rewrite, or by any modification, is unrecoverable. A restore tool would itself be an M4 write | Read-only dump to the card of `0xF8000000`–`0xF800FFFF` and `0xF8620000`–`0xF87EFFFF`, kept off-camera with hashes, before any persistent step |
| B-R4 | ~~Erase-block geometry at `0xF8000000` is unknown~~ **Closed 2026-12-01 (R9)** | The marker/bootflag rewrite covers sector 0 only (8 KB) | — |
| B-R5 | **The success-cleared marker does not cover "written but unbootable"** | A modified image that installs cleanly and then crashes leaves no armed marker | Only B-R1 can show whether a second trigger exists. Until then, never write a modified main image |
| B-R6 | ~~Resource writes (type 4) target not traced~~ **Closed 2026-12-01 (R11)** | Type 4 goes into `ProductParameter`, never `UserSetting`. Open: whether that store holds per-body entries that a compaction rewrites | Trace the property store (`0x8CDB7C`, `0x8CEE6C`, `0x8CFCF4`) offline |

Order: B-R1 and B-R3 together, by read-only dump passes after an M1 review
(`docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §5), then re-assess.
B-R2 and any persistent step stay behind M4. The candidate lifecycles are checked against these
blockers in `docs/NORMAL_BOOT_FEASIBILITY.md` (`tools/lifecycle_check.py`).

## 7. What this changes in the existing record

- `CF_STARTUP_LOADING.md` §2.4/§3 and `RECOVERY.md` §1, §3.1, §7.3, §9: corrected. 1.0.6 does
  not erase the bootloader. Every official update rewrites the marker/bootflag block.
- `RECOVERY.md` Q3: narrowed to B-R1/B-R2. Q8: answered for MPU/EEPROM/patch (no such items in
  1.0.6); resources remain (B-R6).
- `RISK_REGISTER.md`: R-18 corrected; R-22 added.
- `ROADMAP.md` P08 stays BLOCKED, now on B-R1/B-R2 specifically.

## 8. Reproduce

```
python3 tools/recovery_check.py artifacts/recovery/30d106.dec    # via WSL; git-ignored input
```

2026-12-01, WSL Python 3.12.3, capstone 5.0.7, input sha256 `2f6c14d6…591a5f`:
`positive: PASS`. All 8 negative controls were rejected: marker clear removed; marker armed after
the driver; RMW erase skipped; type 5 routed to a no-op; bootloader written even if unchanged;
MPU-ack wait given a timeout; FIR retagged to carry a bootloader item; FIR retagged to carry an
MPU-ROM item. `tools/cf_startup_check.py` still passes, and its 4 controls are rejected. Its F3
remains true as code, but the scope of its conclusion is corrected above.

*2026-12-01 follow-up:* R9–R11 (flash geometry, ROM-manager stores, type-4 target) were added
with five more controls. The run gives `positive: PASS` and rejects 13/13 controls
(`docs/NORMAL_BOOT_FEASIBILITY.md` §6).

Limits: static analysis of Canon's flasher, plus the decrypted item directory. Nothing is
emulated. The bootloader, the MPU firmware and the run-time block list are not available. The
type-4 write target is not traced.
