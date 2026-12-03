# One-card logistics for the physical qualification (EOS 30D, fw 1.0.6)

Prepared 2026-12-02 on `platform/q2-bootflag-fir-c4e1`, from `014cfbf`. Offline only:
- nothing was written to a card, a camera or any physical disk;
- the card was only listed, not read.

**Scope: logistics only.** This document changes none of the following:
- the payloads, the FIR, the card images or their hashes;
- the acceptance criteria and stop rules.

Every stage still runs from its own sheet:
- Q1: `docs/Q1_DFLAGS0_READINESS_30D.md` §8;
- Q2: `docs/Q2_BOOTFLAG_ENABLER_30D.md` §8;
- Q3 and Q4: `docs/QUALIFICATION_PACKAGE_30D.md` §4–§5.

What this document replaces is each sheet's assumption that several cards are at hand at once.
With one card, every card state is kept as a file on the PC, and the single card is rewritten,
and read back, between steps.

## 1. Verdict

| Stage | With one card | Why |
|---|---|---|
| Q1 | **GO** (Q1's own GO stands) | Q1's only multi-card item is the Canon recovery card "kept aside and not used in Q1" (§8.1, P10). §8.6 forbids using it. Its PC copy (§3) replaces it with no effect on Q1 |
| Q2 | **Feasible.** Recovery is written on demand (§6). Residual **R-81**: no spare card | §8.1 already allows R1/R2 "on demand" from a PC and reader. R0 is made the same way, from the card's own backup (§4) |
| R0, R1, R2, C | **Feasible**, written on demand | Each is a file on the PC (§3) |
| Q3, Q4 | **Feasible** | The images are written per stage. Neither stage writes flash |

The one prerequisite one card cannot meet is **redundancy** (§7, R-81). A second genuine CF card
is recommended before Q2. Q1 does not need one.

## 2. The station: `wintop`

Surveyed 2026-12-02, read-only (`Get-Disk`, `Get-Volume`, a root listing).

- **CF reader.** `ICSI IC1210 CF`, USB, Disk 2 at the survey. Disk numbers can change, so
  identify the reader by name and size, never by number.
  - The other slots of the same reader (`MS`, `SM`, `MMC/SD`, at `F:`/`G:`/`H:`) are empty.
    Never select them.
- **The card.** 2,004,516,864 B, MBR.
  - One FAT partition at offset 32,256 (sector 63), label `EOS_DIGITAL`, mounted as `E:`.
  - The root holds `DCIM` (no files), `System Volume Information` and `30D00107.FIR` of
    1,069,748 B. That is the size of the bootloader-capture FIR `85eb1a4e…a2b2b8`.
  - The FIR is identified by size only. It was not hashed here, because reading it could let
    Windows update the card's access date.
  - The capture FIR and the earlier probe FIR ran from a card of this reader, size and label
    (`VERIFICATION.md`, 2026-12-02 capture entry, `[EXEC]`).
- **Disk space.** `C:` has 2.1 GB free. A full backup of the card is 2.0 GB. **Every image and
  read-back goes to `D:`** (253 GB free). Never let a read default to `C:`.
- **Raw imager.** None is installed. **Prerequisite W1:** install Win32 Disk Imager 1.0 (the
  tool the Q1 sheet names) and run it as administrator. It is used in two ways:
  - **Write.**
  - **Read.** Tick *Read Only Allocated Partitions* for the 64 MiB images: their partition
    ends at exactly 67,108,864 B. Leave it unticked for the full backup.
- **Python.** Windows `python` 3.12.10 runs the read-back checkers. They are pure Python.
  WSL works too.

## 3. PC folder

`D:\SilverLantern_Qual_014cfbf\` was built by `tools/qual_package.sh` at `014cfbf`. Its
`package\SHA256SUMS` is identical to the recorded run, and it was checked again after the
folder was copied to `D:`.

```
package\cards\Q1_dflags0.img        22d5f55c…1669   Q1, and Q2 acceptance (e)
package\Q2\30D00107.FIR             64bb6cd9…ded66  Q2 (file copy, not raw)
package\cards\R1_repair_ramexec.img c884cd28…4746   recovery (Q2 §8.5)
package\cards\R2_disarm_marker.img  c649d2af…be30   recovery (Q2 §8.5)
package\cards\C_clear_bootflag.img  393aeed8…c12f   revert, only on decision
package\cards\Q3_passthrough.img    19380792…a19b   Q3
package\cards\Q4_autoload.img       c1134ea7…5a85   Q4
package\build\...                   payloads (the read-back checker needs them)
R0\30D00106.FIR                     1108426e…3722   Canon, recovery R0 (file copy)
card\                               the backup B0, read-backs and CARD_LOG.txt (all made by the operator)
```

## 4. Card states, how to make them, how to accept them

| State | Make (camera off, card in the PC) | Accept |
|---|---|---|
| **B0** (backup) | *Read*, with allocated-only **unticked**, to `card\B0_card.img`. Read again to `card\B0_check.img` | Both SHA-256 are equal. Record the hash in `CARD_LOG.txt`, then delete `B0_check.img` |
| **Q1** | *Write* `Q1_dflags0.img`. *Read* (allocated-only) to `card\Q1_before.img` | `autoload_card.py check-dflags0-card --readback card\Q1_before.img --stage before` ends `OK` |
| **R1, R2, C, Q3, Q4** | *Write* the image. *Read* (allocated-only) to `card\<id>_readback.img` | `card_readback_check.py <read-back> <image> <payload>` ends `OK` |
| **Q2 FIR card** | *Write* `B0_card.img`. In Explorer, delete `30D00107.FIR` from the card root, copy `package\Q2\30D00107.FIR` in, then eject safely | Before ejecting: `Get-FileHash E:\30D00107.FIR` = `64bb6cd9…ded66`, and the root holds no other `.FIR` |
| **R0 card** | If the card holds the Q2 FIR card, skip the write. Otherwise *write* `B0_card.img`. Delete every `.FIR` from the root and copy `R0\30D00106.FIR` in | `Get-FileHash E:\30D00106.FIR` = `1108426e…3722`, and it is the only `.FIR` |
| **Daily use** | *Write* `B0_card.img`, or format the card in the camera | — |

The payload paths for `card_readback_check.py` are:
- `package\build\repair_ramexec\repair_ramexec.bin`
- `package\build\disarm_marker\disarm_marker.bin`
- `package\build\clear_bootflag\clear_bootflag.bin`
- `package\build\passthrough\passthrough.bin`
- `package\build\autoload\sl_autoload.bin`

**Why the read-back rule admits more than an identical hash.** Windows mounts the card after a raw
write and can add *System Volume Information*. A raw hash then differs, even though nothing the
bootloader reads has changed. `QUALIFICATION_PACKAGE_30D.md` §2 step 3 demands an identical hash.
`tools/card_readback_check.py` accepts the read-back in two cases:
- its hash is identical; or
- LBA 0–2048 (MBR, gap, and the VBR with the markers) are byte-identical, **and**
  `autoload_card.verify` passes. That check covers both FATs, the `AUTOEXEC.BIN` entry, its chain
  and bytes, and the entry branches.

The rule mirrors Q1's `check-dflags0-card`, which allows `SYSTEM~1` for the same reason.

The checker's self-test covers each of the five images:
- **Positives (2):** the exact image, and the image with Windows' directory added.
- **Controls rejected (10/10):** a marker byte, a BPB byte, the MBR entry, a gap sector, a
  payload byte, the renamed entry, the FAT dirty bit, the FAT chain, a short read and a
  whole-card read.
- **Wrong-card control:** Q4's image checked as Q3 gives `STOP`.

**Why B0 is the base of the FIR cards.**
- B0 is the card's own camera format (`EOS_DIGITAL`, partition at sector 63).
- FIRs have launched from it on this body (§2).
- Writing B0 back restores that format without the camera. R0 needs exactly that when the camera
  cannot boot to format a card.

The FIR cards are checked at file level, the way the capture run checked them, because their
2 GB raw read-backs would differ wherever Windows touched the volume.

## 5. Rules for every rewrite

1. **Handle the card only with the camera off.**
   - Remove the card only when the camera is off and the CF lamp is dark.
   - In any recovery situation, also take the battery out (or unplug the adapter) while the card
     is at the PC.
   - Nothing changes in flash while the camera is off.
2. **Check the target before every *Write*.**
   - Win32 Disk Imager lists drive letters. The letter must belong to the `ICSI IC1210 CF`
     disk of 2,004,516,864 B (`Get-Disk`).
   - After the first raw write, the letter can change.
   - Never `C:` or `D:`, and never `F:`/`G:`/`H:`.
3. **Read back after every write** (§4).
   - On `STOP` or `NOT_READY`, write once more and read again.
   - A second failure stops the stage. The card or the reader is then suspect (§7).
4. **Keep out of Explorer** except in the FIR-card steps. Eject safely before removing the card.
5. **Keep a card log.** With one card, the log *is* the card's label. After every write, add a
   line to `card\CARD_LOG.txt`:
   - the time;
   - the state written (`B0`, `Q1`, …);
   - the read-back SHA-256;
   - the checker's verdict.

   Keep a note on the card with the same state.
6. **Never power on with a card whose state is not the current step's** (R-76 (4), R-79).
   - Once the flag is set, a marked card without a runnable image (Q1's) parks the camera in the
     UART menu.
   - For any shooting between stages, write B0 first.

## 6. Sequence with one card

**S0: once, before Q1 (PC only).**
1. Install the raw imager (W1).
2. Make B0 and accept it (§4). B0 also keeps the capture FIR exactly as it is today.

**Q1** (`Q1_DFLAGS0_READINESS_30D.md` §8). Only the preparation and the read-backs change:

| Sheet step | With one card |
|---|---|
| §8.1 materials | The "recovery card, kept aside" is `R0\30D00106.FIR` plus B0 on the PC. It is not made. Q1 never uses it (§8.6) |
| §8.2 steps 1–5 | Write the Q1 state and accept it (§4). The image is the one built in the package; its hash is pinned |
| §8.3 session | Unchanged. The card is out of the camera for steps 1–2 and goes in at step 3 |
| §8.3 step 8 | Read (allocated-only) to `card\Q1_after.img`, then run `check-dflags0-card` with `--stage after-blank` or `--stage after-stock`, matching the branch |
| After Q1 | The card is marked. Write B0 before any shooting (§5.6). A stop leaves the card out and the camera off (§8.6) |

**Q2** (`Q2_BOOTFLAG_ENABLER_30D.md` §8). Runs only after a Q1 stock boot.
- **Before the session:** make the Q2 FIR card (§4). The R0/R1/R2 images stay on the PC.
- **During the session:** §8.3 is unchanged.
- **Acceptance (d):** the frame is saved on the Q2 FIR card, which carries no markers. Insert it
  with the camera off.
- **Acceptance (e):** write the Q1 state again and accept it with `--stage before`, then run
  Q1's §8.3 steps. Read back after the run with `--stage after-blank`.
- **After a failure (§8.5):**
  - Take the card out to the PC with the camera off and the battery out.
  - Write the class's card: R2 or R1 (raw, read back), or R0 (FIR swap, §4).
  - Then continue the sheet.
  - In the "words not visible" ladder, each step is: card-less power-on, PC rewrite, try. R1,
    then R2, then R0.

  A 64 MiB write and read-back takes well under a minute. A B0 write (2 GB) takes a few minutes.
  These are estimates, since the reader's speed is not measured. Log each write's time in
  `CARD_LOG.txt`.

**Q3, Q4.**
1. Write and accept the stage's state (§4).
2. At Q3 step 5 (PC), `Get-FileHash E:\AUTOEXEC.BIN` must equal the payload's SHA-256.
3. A `System Volume Information` in the root appears when Windows mounts the card. It is a PC
   change, not a camera change (Q1 §7).
4. Q4 follows the same pattern with its own image.

**C** (only on the user's decision to revert): write and accept C. Then follow
`docs/RECOVERY_PAYLOADS_30D.md`.

**End of the campaign:** write B0 back. With the flag set, B0 boots flagged stock, because it
carries no markers.

## 7. Prerequisites one card cannot meet

| # | Prerequisite (source) | With one card | Effect |
|---|---|---|---|
| 1 | A Canon-FIR recovery card at hand (`NATIVE_STARTUP_REVIEW_30D.md` §8 common rules; Q1 P10, §8.1) | Not as a card: it is kept as `R0\30D00106.FIR` plus B0 | **None for Q1** (§8.6: not used). From Q2 on, R0 takes a few minutes to make |
| 2 | R0 and R1/R2 as separate cards (Q2 §8.1) | Written on demand. §8.1 already allows this for R1/R2 | Minutes of delay, with the camera off. Not blocking |
| 3 | **A spare if the card or the reader fails** | **Not met** | If the only card fails while the camera is in a class that needs a card, recovery waits for a replacement card. Those classes are: RAM-exec dark, update mode, `1 1 1`. **R-81.** Before Q2, get a second genuine CF card (≥ 128 MB, not a microdrive or an adapter) that has worked in this camera. Q1 is not affected: it writes no flash |
| 4 | Shooting between stages | Needs a B0 write each time | Not blocking |

W1 (the raw imager) and the space on `C:` are station prerequisites, not card limits.

## 8. Verification (offline, `[HOST]`)

- **Package.** `ART=… bash tools/qual_package.sh /mnt/c/…/package` at `014cfbf` gave EN1–EN8
  PASS, 17/17 controls, `loader_contract_check` PASS and `recovery_payloads_check` PASS.
  `SHA256SUMS` is identical to the recorded run, and `sha256sum -c` passed after the copy to
  `D:`. `R0\30D00106.FIR` is `1108426e…3722`.
- **Q1 on the `D:` image (Windows Python 3.12.10):**
  - `verify-dflags0` PASS, 24 checks;
  - `check-dflags0-card --stage before` on the image itself: `IDENTICAL`, `OK`;
  - `self-test-readback` 7 positives, 10/10 controls;
  - `self-test-dflags0` 9/9.
- **Q1 readiness (WSL):** `q1_readiness_check --quick`: PASS, 5 checks (QR1–QR5), 8/8 controls.
- **`card_readback_check.py --self-test`:**
  - 5 images × 2 positives, and 10/10 controls rejected each;
  - the wrong-card control gives `STOP`.

## 9. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions | **Pass.** The reader and card facts are from the survey. That the FIR launches from this card's format is `[EXEC]` from the capture run. The write and read times are labelled estimates |
| 2 | Addresses traced | Not applicable: no firmware fact is added |
| 3 | Related-model carry-over | **Pass.** None |
| 4 | Performance | **Pass.** The times are estimates, logged per write |
| 5 | Reversibility | **Pass.** B0 restores the card. Nothing here writes flash or changes a stage's writes. R-81 is recorded |
| 6 | Real behaviour, controls | **Pass at `[HOST]`.** The checker runs on the real images; every positive has rejected controls |
| 7 | Tags | **Pass.** `[HOST]`; `[EXEC]` only as cited from the capture run |
