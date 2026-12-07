# Independent recovery: blockers B-R1–B-R6, architecture and failure modes (EOS 30D)

Prepared 2026-12-01 on branch `research/firmware-recovery-blockers` (from
`research/firmware-recovery-assessment` at `3f801b4`). This continues
`docs/FIRMWARE_RECOVERY_ASSESSMENT.md` §6 and does not repeat it. Offline only: no camera access,
no persistent write, no deliberate failure, no safeguard change, no subagent. New `[RE]` facts
R9–R15 are re-derived by `tools/recovery_check.py` from Canon's decrypted FIRs, with 18 negative
controls in total (§8).

**Question.** Can a stock 1.0.6 camera still be recovered when the main firmware was *written
successfully* but does not boot, as opposed to an update that was interrupted? Which bootloader
entry conditions and integrity checks are evidenced? Where do resource writes land?

## 1. Answer

**Not established. It also cannot be established from any artifact we have or could find.**

1. **No flash-resident signal survives a successful install.** The only "do not boot the main
   firmware" word in flash is `0xF8000000`. Canon's flasher clears it after the item driver
   returns success (R1). The main-firmware handler returns success whatever the erase and program
   calls report, and nothing reads the flash back (R13). So after *any* completed install, even
   an official one with a flash fault, the word reads "boot the main firmware".
2. **No reference value exists to validate the installed image.** No FIR item carries a digest
   of the main image (item list: R8; resource contents: §3). The image has no byte-sum
   self-checksum word. A bootloader image check, if one exists, cannot compare against an
   installed digest. It could only be structural or self-contained. Nothing shows that it exists.
3. **The second known entry path needs the main firmware.** The menu starts the updater without
   writing `0xF8000000`: the main firmware's only direct flash-erase sites are
   `EnableBootDisk`/`DisableBootDisk` (word `+4`, block copy preserves word 0), board adjustment
   (`0xF8002000`) and the ROM manager (R14). That the ROM manager stays inside its own stores is
   inferred. The entry is triggered by `{0x61,0}` to the MPU. So a
   non-flash update request exists (`[EXEC]`: every FIR run on this body started this way), but
   only a main firmware that boots as far as the menu can raise it.
4. **What would be needed lives in the bootloader**, which no official 30D package contains
   (§2, B-R1). That could be a boot-disk (`AUTOEXEC.BIN`) check before the main firmware, a
   power-on key or MPU request, or an image check. None is evidenced on the 30D.

Consequence: a main image that installs cleanly and fails before the menu has no known way back.
`ROADMAP.md` P08 stays BLOCKED. **No modified main image may be written** (R-22, R-99).

## 2. Blocker status

| # | Before (assessment §6) | Now | Tag |
|---|---|---|---|
| B-R1 | Bootloader behaviour unknown; look for an older 30D FIR with a type-5 item | **Narrowed, open.** Canon released only two 30D FIRs, 1.0.5 and 1.0.6 (1.0.4 shipped in bodies; no FIR for it was found). 1.0.5 is local (sha256 `69f58f4e…7faf` encrypted, `ac3067d3…4c73` decrypted). It carries types 8/3/4 only, and its flasher is **byte-identical** to 1.0.6's. No official package contains the bootloader. Sibling evidence only (§4): Magic Lantern names word 0 the `MAIN_FIRMWARE` flag (non-zero = disabled) on DIGIC IV/V | `[RE]` for 30D; sibling labelled |
| B-R2 | MPU ack of `{0x61,2}` in a bootloader-started session unknown | **Narrowed, open.** The flasher's first MPU exchange is `{0x61,1}` with an untimed wait. It is sent before any dialog, and on the bad-file path too (R12, R15). The flasher never reads `0xF8000000`, and no other entry-path input was found, so as traced it behaves the same on every entry path. If the MPU does not answer an unrequested `{0x61,1}`, the flasher hangs before any GUI or write: fail-safe, but no recovery | `[RE]` |
| B-R3 | No backup of per-body data | **Open, now scoped exactly** (R9, R10–R11, §5 FM15) | `[RE]` scope |
| B-R4 | Erase-block size at `0xF8000000` unknown (run-time list) | **Closed `[RE]`.** Both the flasher and the main firmware build one static sector table for `Install_mbm29dl64df` at `0xF8000000`: 8 × 8 KB, 126 × 64 KB, 8 × 8 KB = 8 MB (R9). The marker/bootflag block is **`0xF8000000–0xF8001FFF`**. Board adjustment (`0xF8002000`) is in the next sector and is **not** rewritten by marker or bootflag writes | `[RE]`, Canon's code model; part not physically identified |
| B-R5 | Success-cleared marker does not cover "written but unbootable" | **Confirmed and widened.** The clear does not depend on write status (R13), so a flash fault during an official update also ends "successful" | `[RE]` |
| B-R6 | `WriteResource` target not traced | **Closed `[RE]`.** Type-4 items become properties in the **ProductParameter** store, `[0xF8630000,0xF8650000)` + `[0xF8650000,0xF87F0000)` (R10–R11). **Correction:** the assessment's §4 region pairing was wrong. **UserSetting** is `0xF8004000–0xF800FFFF` (both of its areas are in the bottom 8 KB sectors) | `[RE]` |

### Older official packages: what was searched

- Local: `30d00105.fir` and `30d00106.fir`; both decrypt with the existing keys and both pass
  `integrity()` (header and data checksums).
- Online, standard searches 2026-12-01: Canon US/EU support pages list only the current file.
  Forum and DPReview posts give the history: 1.0.4 at launch, 1.0.5 (2006) and 1.0.6 (2007).
  The old archive `eoscard.pel.hu` is now a parked domain, and Wayback has none of its files.
  The `web.canon.jp` firmware pages answer 403 in Wayback. An archive.org search returned no
  30D item.
- `20d00203.fir`/`20da0203.fir` (DIGIC II, related model) are fully encrypted with a different
  cipher. The 30D key streams do not decrypt their version field at any alignment. They were
  not pursued: they could not have given 30D evidence anyway.

## 3. Integrity checks: who checks what

| Check | Where | Effect on failure | Evidence |
|---|---|---|---|
| FIR header checksum: `~bytesum` of the decrypted file, skipping `0x20..0x23` | **Not** in the flasher or the main firmware (no reader). By elimination, the code that loads and decrypts the FIR before the flasher runs, i.e. the bootloader | Unknown | Holds on 1.0.5 and 1.0.6 (`integrity()`). SL builders always set it correctly, so a mismatch has never been run. Checker location: inference |
| FIR data checksum: `~bytesum` of the item directory and data | Flasher `0x801624` (R12) | Error dialog, `{0x61,1}`, return. Neither the marker nor any item is touched | `[RE]` R12; `[EXEC]` 2026-11-30: the CFW FIR (bad index) showed Canon's error dialog, and the camera booted normally afterwards (`CFW_DISPLAY_POC.md`) |
| Model ID: FIR `ModelID` vs. the body | Flasher `0x8062C0` (R15) | Error dialog `0x805408` | `[RE]`; the body-side source `0x8020B8` is not traced |
| Battery level | Flasher strings "Battery level is too low." / "Cannot update." | Refuses to update | String only; check site not traced |
| Bootloader item: skip if digest equal | Flasher `0x8029D4` (R4) | Avoids a needless bootloader erase | `[RE]`; no 30D FIR has the item |
| Main image after programming | **None.** Erase/program status ignored, no read-back (R13) | Marker cleared regardless | `[RE]` |
| Main image at boot | **No reference value installed.** The image has no byte-sum self-checksum (both 1.0.5 and 1.0.6 tested; CRC-type checks not excluded) | Unknown | `[RE]` negative, scoped |
| Bootloader self-check | Unknown | Unknown | Not in any image |

Also relevant: the main firmware's `.FIR` check (`0xFF86794C`) only tests that a file with that
extension exists (`CF_STARTUP_LOADING.md` §2.1). The flasher's own failure text is "Update failed
/ Please try again" (from `0x82888C`), after its "Warning: DO NOT turn off Power switch" (from
`0x8281ED`). Its success text is "Update completed / Please Turn off".
It shows no message for an "interrupted earlier update" state.

## 4. Evidence on the bootloader, by source

| Statement | Source | Tag |
|---|---|---|
| Flash is one 8 MB part at `0xF8000000` with 8 KB sectors at both ends | R9 (two Canon images agree) | `[RE]` |
| Bootloader = top 8 × 8 KB (`0xF87F0000`) | R4 (type-5 handler) + R9 | `[RE]` |
| Flash also appears at `0xFF800000`, so the bootloader sits at `0xFFFF0000`, the ARM high-vector reset address | The main firmware is linked at `0xFF810000` and written at `0xF8010000` (R3). The `0xFFFF0000` alias follows if the whole part is mirrored | inference |
| The bootloader contains a CF reader, a FIR decryptor and the header-checksum check | The main firmware only tests that a `.FIR` file exists. The flasher runs decrypted at `0x800000` and never reads the header checksum. `[EXEC]`: custom FIRs are loaded and run on this body | inference by elimination, strong |
| The bootloader enters update mode on a non-flash request (the menu path) | R14 + `[EXEC]` menu runs | `[RE]` + `[EXEC]` |
| The bootloader enters update mode when `0xF8000000 ≠ 0` | The 30D flasher arms the word before writing and clears it only on success (R1). Magic Lantern's installer (`src/installer.c`, GPLv2, DIGIC IV/V) names this word `MAIN_FIRMWARE`, with non-zero meaning disabled. Canon's "Please try again" after a failed update presumes a retry path | **sibling + design inference, not 30D evidence** |
| A failed update re-enters update mode at power-on | Forum reports seen only as search-result summaries, not read in full: a 5D Mark II owner (DIGIC 4) and a 70D brick thread (DIGIC 5; the page refuses automated fetches) | sibling anecdote, unverified |
| The bootloader checks the main image, honours a key combination, or checks a boot disk | Nothing on the 30D | none |

## 5. Failure-mode matrix

Flag = word `0xF8000000`. "L1" = re-flash from the menu (needs a main firmware that boots to the
menu, `[EXEC]`). "L2" = bootloader update entry on the armed flag (unverified, B-R1 + B-R2).

| # | Failure | State left behind | Flag | Main fw boots? | Way back | Status |
|---|---|---|---|---|---|---|
| FM1 | Volatile SL run hangs | RAM only | 0 | yes | Battery pull | `[EXEC]` |
| FM2 | Corrupt or bad-index FIR started from the menu | Nothing written (R12) | 0 | yes | Power off / battery pull | `[EXEC]` (CFW) + `[RE]` |
| FM3 | FIR for another model | Error dialog, nothing written (R15) | 0 | yes | Power off | `[RE]` |
| FM4 | MPU never answers `{0x61,1}`/`{0x61,2}` | Flasher waits forever before any write | 0 | yes after battery pull | Battery pull | `[RE]` (R6, R15) |
| FM5 | Power lost inside the marker-arm block rewrite | Sector `0xF8000000–0xF8001FFF` erased: flag and bootflag read `0xFFFFFFFF`, rest of sector lost; main fw intact | ≠0 | unknown (bootloader) | L2, or the boot-disk path with the bootflag reading enabled | geometry `[RE]`; reaction unknown |
| FM6 | Power lost while the main firmware is erased or written | Main image partial | ≠0 | no | L2 only | `[RE]` precondition; L2 unverified |
| FM7 | Power lost during a bind or resource write | Main image complete; ProductParameter may be mid-maintenance | ≠0 | unknown | L2; ProductParameter properties may be lost | `[RE]` R10–R11; per-body content unknown |
| FM8 | Power lost inside the marker-clear block rewrite | All items written; sector 0 erased as in FM5 | ≠0 | unknown | as FM5 | `[RE]` |
| FM9 | Flash program fault in the main image, no power loss | Corrupt image, update reported complete | **0** | no or erratic | **None known** | `[RE]` R13 |
| FM10 | Modified image installs, fails before the menu | Cleanly written bad image | **0** | no | **None known** | `[RE]` R1 |
| FM11 | Modified image boots but the update menu or `{0x61,0}` path is broken | Same as FM10 for recovery purposes | 0 | partly | **None known** | inference |
| FM12 | Modified image boots to a working update menu | — | 0 | yes | L1 | L1 `[EXEC]` with stock image |
| FM13 | Bootloader damaged | — | — | — | None. No 30D FIR has a type-5 item (R8 on 1.0.5 and 1.0.6), so no official update can cause this | `[RE]` |
| FM14 | MPU/LPU ROM or EEPROM damaged | — | — | — | None. No 30D FIR has a type 9–12 item | `[RE]` |
| FM15 | Per-body data lost: sector 0 beyond word 1; sector 1 board adjustment `0xF8002000–0xF8003FFF`; UserSetting `0xF8004000–0xF800FFFF`; ProductParameter `0xF8630000–0xF87EFFFF`; unattributed `0xF8620000–0xF862FFFF` | — | — | — | None: no FIR carries them, no backup exists | `[RE]` regions; B-R3 |
| FM16 | Bootflag set and the card's `AUTOEXEC.BIN` is bad | — | 0 | depends on the 30D boot-disk check (Q11) | Remove the card (sibling) | unverified (`CF_STARTUP_LOADING.md`) |

Rows FM9–FM11 answer the question in §1: the cleared flag leaves nothing for the bootloader to
act on. Only an undiscovered bootloader trigger could cover them.

## 6. Recovery architecture

### 6.1 Layers, with what each one needs

| Layer | Entry condition | Needs main fw? | Restores | Status |
|---|---|---|---|---|
| L0 Volatile only (Route A) + battery pull | Any volatile run | no | Stock behaviour (nothing persistent was changed) | `[EXEC]`; **the current operating envelope** |
| L1 Canon re-flash from the menu | `.FIR` present, menu, `{0x61,0}` | **yes** | Main fw, bind resource, resources | `[EXEC]` |
| L2 Bootloader update entry on the armed flag | Flag ≠ 0 at power-on; MPU answers `{0x61,1}`/`{0x61,2}` | no | Same as L1 | Preconditions `[RE]`; entry and MPU unverified |
| L3 Recovery for a cleanly written but unbootable image | A bootloader trigger that does not depend on flash state | no | Same as L1 | **No mechanism evidenced** |
| L4 Bootloader, MPU, per-body data | — | — | — | None |

### 6.2 Candidate L3 mechanisms and what blocks each

| Candidate | Idea | Blocked by |
|---|---|---|
| Boot disk | Bootflag + bootable card: the bootloader runs `AUTOEXEC.BIN` before the main fw, and that program re-flashes | B-R1: no 30D boot-disk check found (Q11). Setting the flag is an M4 write in the same 8 KB sector (R-18) |
| Hold the flag armed | Leave `0xF8000000 ≠ 0`, so every power-on goes to the card FIR loader (L2). A card FIR then starts the main fw, or re-flashes | B-R1 (L2 itself) and B-R2. Starting the main fw from a FIR-opened MPU session failed before (`VOLATILE_COEXISTENCE.md`, R-20). Writing the flag is M4 |
| Bootloader image check | Bootloader refuses a bad image and enters update mode | No reference value is installed (§3). Nothing suggests it exists |
| Power-on key / MPU request | Key combination makes the MPU request an update | No evidence. The MPU firmware is not available |
| Service tooling | Canon service bootloader or hot-shoe tool (seen for DIGIC III) | Not available; out of scope |

### 6.3 Rules any recoverable persistent modification must follow (from the evidence)

1. **No modified main image, bootflag or autoload write until an L3 mechanism is evidenced**
   (R-22). L1 alone does not cover FM10–FM11.
2. **Never rely on the flasher's "complete".** An installer for a modified image would need a
   read-back compare before it clears the flag (R13 gap; R-99). That covers FM9, not FM10.
3. **Keep the bootloader, MPU/LPU and EEPROM out of every write set.** That means no type 5 or
   type 9–12 item (R8), and no intercom message (R-20).
4. **Back up per-body data first** (FM15, B-R3), from sector 0 to the top of ProductParameter.
   A restore tool is itself an M4 write.
5. **AC adapter or full battery** for any flash write. Each official update opens two 8 KB
   sector windows (FM5, FM8) plus the main-image window.

## 7. What cannot be established from available artifacts

- Everything the bootloader does: flag reader, header-checksum check, boot-disk check, key
  entry, image check, MPU dialogue at power-on. It is in no official 30D package (1.0.5 and 1.0.6
  have no type-5 item), and no other official package exists that we could find.
- The MPU's behaviour in a session that the main firmware did not open.
- Which flash part is fitted. R9 is Canon's code model of it. Identifying the part by command
  (CFI/autoselect) is a flash command write and is excluded.
- What ProductParameter and UserSetting hold on this body, which entries are per-body, and
  whether ProductParameter maintenance erases during a 1.0.6 update. The store has erase paths
  (`0x8CDC48`, `0x8CEEBC`, `0x8CFA90`, `0x8CFAE8`). The first-write repair path runs when start-up
  flagged the store (`0x8D09D4`). Both depend on run-time state.
- Indirect flash-erase calls in the main firmware. R14 sees only direct `BL`s.

## 8. Remaining evidence requirements, in order

| # | Evidence | Closes | How, without a persistent write | Gate |
|---|---|---|---|---|
| E1 | Read-only dump of `0xFFFF0000–0xFFFFFFFF` **and** `0xF87F0000–0xF87FFFFF` (comparing them tests the alias) | B-R1 statically: flag reader, image/boot-disk checks, key entry, header checksum, pre-FIR MPU traffic | Hosted dump FIR, as `CF_STARTUP_LOADING.md` §7; reads only | M1 review |
| E2 | The same run dumps `0xF8000000–0xF800FFFF` and `0xF8620000–0xF87EFFFF` | B-R3 backup; actual flag and bootflag words | Same FIR; hashes kept off-camera | M1 review |
| E3 | Static analysis of E1 for a power-on MPU exchange | Part of B-R2 | Offline | none |
| E4 | MPU acknowledgement of an unrequested `{0x61,1}` | B-R2 | Only by intercom (R-20) or by observing a real interrupted update (brick risk) | M4; not authorized |
| E5 | Hardware confirmation of L2 or L3 | P08 | Deliberate interruption or a bad-image install | M4; not authorized |

E1 and E2 are one read-only dump run. E4 and E5 stay unauthorized.

## 9. Reproduce

```
python3 tools/recovery_check.py <30d00106 decrypted> <30d00105 decrypted>   # WSL
```

Decrypt with `tools/fir_decrypt.py k1.bin k2.bin <in.fir> <out.dec>` (keys from
`tools/fir_extract_keys.py`). Inputs are git-ignored.
2026-12-01, WSL Python 3.12.3, capstone 5.0.7: `positive: PASS` on 1.0.6 (decrypted sha256
`2f6c14d6…591a5f`) and 1.0.5 (`ac3067d3…4c73`), with flashers identical. **18/18 negative
controls rejected:** one integrity control (one data byte flipped), the 8 from the assessment,
and 9 new ones:
- data checksum not compared;
- bad file falls through to the update;
- 16 × 8 KB bottom run, in the flasher and in the main fw;
- resources sent to UserSetting;
- stores built from swapped regions;
- program status checked;
- a new main-fw erase site;
- session starting with `{0x61,2}`.

Main-firmware facts (R9 main, R14) use 1.0.6 build addresses and are checked on 1.0.6 only.

Limits: static analysis of Canon code. Nothing is emulated and nothing touched hardware. The only
hardware result cited (the CFW error-path run, L0, L1) predates this work. The Magic Lantern
source was read for the flag's name, not run. No code from it was copied.

Sources (online, 2026-12-01): Magic Lantern `src/installer.c` (reticulatedpines/
magiclantern_simplified, GPLv2), `struct boot_flags` and `MAIN_FIRMWARE flag is DISABLED`;
DPReview "Canon issue new EOS 30D firmware" (1.0.5); Canon Community "Canon 30D firmware update
in 2023" (version history). Read only as search summaries: the Magic Lantern forum 70D brick
thread, and a 5D Mark II update-failure report.
