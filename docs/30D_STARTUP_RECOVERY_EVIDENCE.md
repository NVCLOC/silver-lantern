# EOS 30D startup and recovery: outstanding evidence, public sources, and acquisition plan

Prepared 2026-12-01 on `master`. Offline only: no camera, CF card, flash, NVRAM or MPU was
touched, and no firmware was deployed. No subagent was used. This report does **not** re-derive
the 1.0.6 flasher analysis already recorded in `docs/FIRMWARE_RECOVERY_ASSESSMENT.md`,
`docs/NORMAL_BOOT_FEASIBILITY.md`, `docs/CF_STARTUP_LOADING.md` and
`docs/VOLATILE_COEXISTENCE.md`. It adds public-source research, authorized-artifact provenance,
two new offline firmware results (a bootloader-item negative and a version-specific identity
fingerprint), and a plan for the evidence that is still missing.

Tags follow `PROJECT_STATE.md`. Because most public sources are not 30D evidence, every claim
also carries one of these scope labels:

| Label | Meaning |
|---|---|
| **V30D** | Verified from a 30D body, a 30D firmware image, or Canon 30D documentation |
| **C30D** | 30D-specific community report, not independently verified here |
| **SIB** | Evidence from a sibling EOS body (5Dc, 40D, 400D, 350D, 600D), not a 30D fact |
| **GEN** | General EOS/ML documentation, no model-specific force |

---

## 1. What is still outstanding

The recovery gate has not moved. These are the evidence requirements, not new analysis:

| ID | Missing evidence | What would close it | Current class |
|---|---|---|---|
| **B-R1** | What the 30D bootloader does at power-on when the update marker is armed, the main image is invalid, or a forced-update condition exists | 30D bootloader bytes, or a read-only UART/fromutil observation | Unknown; marker inference is **SIB** |
| **B-R2** | Whether the MPU acknowledges `{0x61,2}` in a session the main firmware did not open | MPU-side observation or a documented sequence; every active probe is an intercom write (R-20) | Unknown/inference |
| **B-R3** | A backup of sector 0 (`0xF8000000`), board adjustment (`0xF8002000`), `UserSetting` (`0xF8004000`–`0xF800FFFF`) and `ProductParameter` (`0xF8630000`–`0xF87EFFFF`) | A read-only dump to the card, hashed off-camera | Not done |
| **B2** | The 30D bootloader's card-marker and `AUTOEXEC.BIN` handling | Bootloader bytes | **SIB** only |

*2026-12-02:* B-R1 and B2 are closed `[RE]` `[EMU]` from the bootloader read on this body (`docs/BOOTLOADER_ASSESSMENT_30D.md`). B-R2 and B-R3 stand; B-R3 for sector 0 reduces to 16 bytes.

| **Q4** | Whether the power switch ends a hosted session without a battery pull | One hardware observation, no write | `[RE]`/`[EMU]`, not recorded |
| **Q5** | Whether `DisableBootDisk` actually disables autoload on the 30D | A bootflag write and observation | Routine `[RE]`, effect unverified |
| **Q7** | Whether the bootloader sets/clears an "update in progress" flag | Bootloader bytes or UART observation | Unknown |
| **Q9** | Whether the four-word `SL_FP_*` fingerprint distinguishes 1.0.4/1.0.5 from 1.0.6 | Compare the four words across the three `MAIN_FIRMWARE` images | **Closed 2026-12-01: it distinguishes; older versions are rejected** |

`ROADMAP.md` P08/P09/P11 therefore stay **BLOCKED**, and Route A (a menu-launched volatile FIR,
nothing persistent) remains the only authorized execution path. Nothing in this report changes
that verdict.

---

## 2. Genuinely new information from this pass

### 2.1 Authorized 30D firmware artifacts, verified

Canon's 30D update is a StuffIt self-extracting `.exe` containing one `.fir`. Three official
versions are public. All three `.exe` files were checked this pass for an Authenticode signature
and a hash match against an archived copy of Canon's own server or a long-lived mirror:

| Version | `.exe` SHA-1 | Authenticode | `.fir` SHA-256 | Item types | Provenance |
|---|---|---|---|---|---|
| 1.0.4 | `DD47901823B139F29A45AFABD1BED7F97D9D13F9` | **Valid, Canon Inc.** | `531afb69a5551b8a17ac768ac6254bfce8e6b971c7cb7beb2dc880ee601a27be` | 8, 3, 4 × 10 | Canon release 2006-03-29; archived mirror `pel.hu/down/eos30d104.exe`, 2014-11-10 |
| 1.0.5 | `970F21866378088C1871D3E04AC4A0774DB3BE30` | **Valid, Canon Inc.** | `69f58f4ee3924512139090a0054f8b95114a3885a900b502edf355d717087faf` | 8, 3, 4 × 10 | Canon Japan `web.canon.jp/imaging/dc/eos30d105.exe`, archived 2007-02-05 |
| 1.0.6 | `4AD846AC0D6FC8611D47D2D7A2F17FE9562A2A56` | **Valid, Canon Inc.** | `1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722` | 8, 3, 4 × 10 | Canon Japan `web.canon.jp/imaging/dc/eos30d106.exe`, archived 2015-11-04 |

The 1.0.6 `.fir` hash is the one already pinned in `tools/cfw_fir.py`. The 1.0.5 `.fir`
hash matches the copy already in the ignored artifacts directory. The 1.0.4 `.fir` is new to
this project. The official Mac package `eos30d106.dmg` is also archived
(`DA7D9F86949AB3A594A58D54B1352BCFCDE31BA0`; archive record 4,742,648 bytes, not fetched). Canon's
30D-specific update instructions are archived as `eos30d_firmup-e.pdf` (113,854 bytes,
archived 2007-02-08). All three decrypted `.fir` headers pass Canon's whole-file checksum and
carry ModelID `0x80000234`, so the item listings and the fingerprint words below are read from
correctly decrypted images. Decryption used the fw2 keystream derived from the 1.0.6
encrypted/decrypted pair (period 512 × 513, `tools/cfw_fir.py`); applying it to 1.0.4 and 1.0.5
yields valid headers and plausible item directories.

The 1.0.4 release note is narrow: it corrects an LCD menu display problem in Chinese. 1.0.6 adds
lens names to EXIF and DPP 3.2 lens-aberration support. None of these release notes mentions a
bootloader, recovery mode, or a service procedure.

Side benefit: 1.0.4 and 1.0.5 are now available for the offline `SL_FP_*` discrimination test
(Q9). The result is new and useful:

| Version | `0xFF810000` | `0xFF9373C8` | `0xFFA06068` | `0xFFB0C370` | Matches 1.0.6? |
|---|---|---|---|---|---|
| 1.0.4 | `E3A00002` | `EB0785DF` | `E1A03000` | `E59F22A0` | **No** |
| 1.0.5 | `E3A00002` | `E92D40F0` | `E92DD800` | `0000D690` | **No** |
| 1.0.6 | `E3A00002` | `E92D40F0` | `E1A0C00D` | `E92D4070` | Yes (current gate) |

The four words are not version-stable. The current gate matches 1.0.6 only and **rejects**
1.0.4 and 1.0.5, which is the safe direction. It also means there is no version-agnostic
fingerprint among these four words: any future 1.0.4/1.0.5 support needs its own word set. This
is a startup-safety result, not a recovery result, and it needed no camera access.

### 2.2 New negative result: no public Canon 30D FIR contains the bootloader

All three official 30D updates carry exactly twelve items: one type 8 (`BIND_RESOURCE`), one
type 3 (`MAIN_FIRMWARE`), and ten type 4 resources. **There is no type 5 (`BOOTLOADER`) item in
1.0.4, 1.0.5 or 1.0.6.** This closes the alternative in B-R1 that suggested looking for an older
30D FIR with a bootloader item: the older public firmware does not have one either.

Consequence: the 30D bootloader cannot be obtained from any public Canon 30D update. It must be
read from the body (flash/ROM dump, or a service tool). This is a **V30D `[RE]`** fact about the
artifacts; it is not evidence about the bootloader's behaviour.

### 2.3 The ROM1 window contains the bootloader

The 30D flash is an 8 MB device at `0xF8000000` (8 × 8 KB + 126 × 64 KB + 8 × 8 KB). Canon
mirrors that flash upward so the ARM reset vector at `0xFFFF0000` can be served from it. The
arithmetic is:

- flash offset `0x7F0000` = `0xF87F0000`, the start of the 8 × 8 KB bootloader sectors;
- `0xF87F0000 + 15 × 0x800000 = 0xFFFF0000`, so the bootloader is also visible at the reset
  vector through the mirror;
- a 16 MB `ROM1` image loaded at `0xFF000000` covers both mirrors, so it contains the
  bootloader at `0xFF7F0000` and `0xFFFF0000`, and the main firmware at `0xFF810000`;
- the parameter sectors (`0xF8000000`–`0xF800FFFF` and `0xF8620000`–`0xF87EFFFF`) are **not** in
  a `ROM1` image that starts at `0xFF000000`. They need a separate read.

The mirror rule is **SIB/GEN** (ML developers, DIGIC 2–5); the 8 MB geometry and the
`0xF87F0000` sector table are **V30D `[RE]`**. Together they say a 16 MB `ROM1` dump (if that is
the size the tool produces for the 30D) is enough for B-R1/B2, but not for B-R3.

### 2.4 A public, 30D-targeted rescue FIR already exists — untested

`DUMP_30D.FIR`, published by a1ex in the ML "Portable ROM dumper" thread, is a 67,704-byte
30D-targeted FIR. This pass decrypted and structurally checked it:

| Property | Value |
|---|---|
| ModelID | `0x80000234` (30D) **V30D** |
| FIR version | `1.1.1` (synthetic, above 1.0.6 so the menu offers it) |
| Header | `hsz = 0x120`; header checksum valid after decryption |
| Encrypted SHA-256 | `7ff41070e9f5c5675c164ab994ca1829ec83aaaef4042a91d7f33410b40eee74` |
| Decrypted SHA-256 | `d2e68b76c3554e690d0edb8e926ecf58b8b00da2861dd569b99c19a79b9f17f7` |
| Published | 2022-06-30 snapshot; SHA-1 `6ED1D033365ADAF45F261411F734B5471604A916` |
| Licence | GPLv2 (ML recovery branch) |
| ML status | **Blue: not tested on 30D** |

Unlike a Canon update it has no item directory: the data-offset field is not a valid offset, and
the whole body after the `0x120`-byte header is one self-contained payload. The payload includes
FullFAT/CF code, a `RESCUE.LOG` writer,
`ROM0.BIN`/`ROM1.BIN` dumping, boot-flag readout, bootloader probing (`0xFFFF0000`,
`0xFF810000`), and literals for the parameter area (`0xF8001000`, `0xF8002000`, `0xF800F000`,
`0xF800FC00`). It also contains a "Patching %X from %x to %x" path, which is a RAM patching
mechanism, not a flash writer as far as strings show; that must be confirmed by disassembly
before it is run.

Why this matters:

- It is a public artifact that combines a 30D ModelID, a valid FIR header, a self-contained FAT
  writer, and bootloader/parameter probes. It is a better starting point for B-R1/B2/B3 than a
  bespoke dump FIR.
- The 30D entry is blue, not green. The 400D, 40D, 450D and 5D entries are green; the 1000D is
  also plain/blue. No 30D `RESCUE.LOG` or `ROM1.BIN` has been published in the thread.
- In 2015 a1ex's earlier 30D display FIR did not run: kitor reported "30D no luck (so I guess
  signature is bad)". The 2016 `DISP_30D.FIR` was explicitly "not tested". In 2019 a1ex asked
  for a 30D test of the portable dumper; a 30D owner volunteered, but no result was posted.
  There is therefore no `[EXEC]` for any public 30D FIR.

### 2.5 Public 30D-specific research status

| Source | What it establishes | Class |
|---|---|---|
| ML forum thread "Magic Lantern for 30d" (2012–2015) | No developer had a 30D; coutts gave the 5Dc/40D recipe; webflunkie extracted 1.0.6 and started ARM Console in 2014, then stopped; the thread went cold | **C30D** |
| ML wiki `digic` page | Digic 2 code execution is marked for 5D, 400D and 350D only; 30D is absent | **GEN** |
| ML "Portable ROM dumper" thread | 30D FIR exists, blue/untested; 400D/40D/450D/5D confirmed | **C30D** for status, **SIB** for behaviour |
| ML "Display access from bootloader" thread | 2015 30D FIR failed; 2016 30D display FIR not tested | **C30D** |
| CHDK "For Developers" | 30D is listed in the DIGIC II table; CHDK never ported an EOS body | **GEN/SIB** |
| Canon 30D service manual / parts catalog | 194-page service manual, adjustments section, parts catalog; main PCB part numbers | **V30D `[DOC]`** |

The public record is consistent with the project's own conclusion: extraction and static
analysis exist for the 30D, but no one has published code execution on it.

The people most likely to hold the missing 30D-specific knowledge are:

| Person | Project / role | Why relevant to the 30D |
|---|---|---|
| **a1ex** | ML core; portable ROM dumper; 30D FIRs | Built the only public 30D-targeted rescue/display FIRs; knows their test status |
| **coutts** | ML; 5Dc, 40D and 1000D ports | Author of the bootflag signature method and `cache_hack`; gave the 30D recipe in 2012 |
| **g3gg0** | ML low-level; QEMU/TriX | Flash mapping, emulator and camera diagnostics |
| **kitor** | ML contributor | Ran the 2015 30D FIR and reported the signature failure |
| **Walter Schulz** | ML contributor/tester | 40D/30D testing and forum triage |
| **nikfreak** | ML contributor; JTAG/UART | Received a donated 30D; teardown/debug-port work |
| **Dayton** | Donated the 10D/20D/30D/40D/50D/1000D/650D batch to nikfreak | The batch included a 30D board for teardown work |
| **webflunkie** | 30D community | Extracted 1.0.6 and started ARM Console; may still have notes or a local dump |
| **eduperez** | 400plus lead maintainer | Closest DIGIC II/VxWorks sibling with a maintained bootflag/runtime |
| **0xAF** | 400plus maintainer | 400D bootflag/JTAG experience; 400plus credits |
| **arm.indiana**, **frantony** | FIR tooling (400plus/ML) | FIR packing, decryption and dissection |
| **jplxpto** | 40D/1000D LED/bootflag work | Sibling bootflag signature location |

Historical 400plus credits (owerlord, Seklth, thaibv, Sergei, vatoz, mx3, ASalina, Foldesa) are
recorded in the 400plus wiki but are not all reachable today. Ask the current maintainers first.

### 2.6 Manufacturer-supported recovery options

These are the options Canon itself documents or provides. None is a substitute for a verified
30D recovery path, and none is user-accessible for an unbootable body.

1. **Official firmware update procedure.** Canon's knowledge base (ART180770; Canadian KN11472
   lists the EOS 30D as an applicable model) says: use a fully charged battery or AC adapter;
   do not power off, open the card slot, or press buttons during the update; if an error occurs,
   remove the battery, check the battery and the card, and restart the procedure; if it still
   cannot complete, contact Canon Customer Support. This is the procedure the project already
   used successfully while the main firmware still booted.
2. **Regional support differs.** Canon U.S.A. now says "Support for this product is no longer
   available" for the 30D. Canon UK/Europe still exposes a firmware tab and a 2020 firmware
   upgrade FAQ that lists the 30D. A regional service partner may therefore still accept the
   body even where the U.S. consumer channel does not.
3. **Authorized service and main-PCB initialization.** The Canon EOS 30D service manual (194
   pages, including adjustments and circuit diagrams) and the SPT service-adjustment software
   list the 30D. SPT's "Initialize Board" procedure sets default calibration and imports data
   from the other boards; SPT states that the replacement main PCB must be firmware-updated
   first and then initialized. This is the documented service path for a dead main board or lost
   calibration data, and it is service-only. It matches the project's `[RE]` finding that board
   adjustment and ROM-manager data are outside the main firmware, which is why no FIR can
   restore them.
4. **No documented user bootloader mode.** Canon's public 30D update instructions describe only
   the menu-driven updater; no key combination, jumper, or card-only forced-update mode is
   documented for the 30D. The ML/community fromutil/UART behaviour is **SIB/GEN**.

---

## 3. Sibling evidence vs verified 30D evidence

This is the distinction that matters for the recovery gate. Do not promote any row below its
class.

| Claim | Class | Basis |
|---|---|---|
| 30D 1.0.4/1.0.5/1.0.6 carry only item types 8, 3 and 4; no type 5 | **V30D** | Decrypted directories, this pass |
| 30D flash is 8 MB at `0xF8000000`; sector 0 is 8 KB; bootloader is 8 × 8 KB at `0xF87F0000` | **V30D `[RE]`** | `docs/NORMAL_BOOT_FEASIBILITY.md` R9 |
| `EnableBootDisk`/`DisableBootDisk` copy, erase and reprogram the block holding `0xF8000004` | **V30D `[RE]`** | `docs/CF_STARTUP_LOADING.md` §2.2 |
| 30D bootloader reads the update marker and enters update mode at power-on | **Unknown** | Marker design; no 30D bootloader bytes |
| ARM reset vector at `0xFFFF0000`; the 30D bootloader sectors at `0xF87F0000` map there through the 8 MB mirror | **V30D geometry + GEN** | R9; ML DIGIC 2–5 mirror rule |
| Bootloader helper addresses `0xFFFF8AE0`/`0xFFFF89F0` (5Dc `read_bootflag`/`write_bootflag`) | **SIB** | 5Dc values. The 40D uses `0xFFFF63A8`/`0xFFFF62B8`, so these are model-specific |
| 400D bootloader 0.13 card offsets (`EOS_DEVELOP`/`BOOTDISK` at `0x2B`/`0x40`, `0x47`/`0x5C`) | **SIB** | 400plus/ML wiki; 30D bootloader version unknown |
| 600D boot sequence: `0xF8000000` armed → search `.FIR`; `0xF8000004`/`0xF8000008` flags; `0xF8000010` | **SIB** | DIGIC 4 model; supports the 30D marker inference but is not 30D evidence |
| CF card removal returns a stuck body to stock | **SIB** | 5Dc/400D/350D install notes; untested on 30D |
| `DisableBootDisk` actually disables autoload on the 30D | **V30D routine, effect unverified** | `[RE]`, never run |
| MPU acknowledges a bootloader-started `{0x61,2}` | **Unknown/inference** | No MPU firmware or observation |
| `DUMP_30D.FIR` runs on a 30D and writes `RESCUE.LOG`/`ROM1.BIN` | **C30D/untested** | Valid 30D FIR header (ModelID, version, checksum); ML marks it blue |
| Canon service can restore an unbootable 30D | **V30D `[DOC]` for the service path; capability unverified** | Service manual/SPT listing; no published success case |

The project's hardware-executed FIRs (`[EXEC]` 2026-11-30) remain the only 30D code execution
evidence. They are volatile guest code, not a loader and not a recovery tool.

---

## 4. Concise technical questions for maintainers

These are written to be answerable from memory or from an existing archive. Ask only the ones
whose answer changes a decision.

### To a1ex (ML; author of the portable dumper and the 30D FIRs)

1. **Is `DUMP_30D.FIR` blue because it was never run on a 30D, or because a run failed?** Do you
   have a 30D `RESCUE.LOG`, `ROM0.BIN` or `ROM1.BIN` from 2019 or later?
2. **Does the 30D rescue payload dump only `ROM0`/`ROM1`, or can it also dump the
   `0xF8000000`–`0xF800FFFF` and `0xF8620000`–`0xF87EFFFF` parameter windows?** If not, is the
   dump range a build-time constant that can be changed without touching the CF writer?
3. **In the FIR path, does the payload use its own FullFAT/CF driver, or does it call bootloader
   stubs?** The 30D updater context has no filesystem in our analysis, so this decides whether a
   read-only parameter dump is practical from the flasher context.
4. **What was the root cause of the 2015 `30d.fir` failure?** kitor reported "no luck (signature
   bad)". Was it the FIR signature/checksum, the load address, or the payload?
5. **Is there a 30D ROM dump, stub file, or QEMU model anywhere in the ML test suite?** If yes,
   can it be shared under GPLv2, with the dump's SHA-256?

### To coutts (5Dc/40D/1000D ports; bootflag signature method)

6. **Do you still have any 30D notes from 2012–2013**, in particular the 30D
   `read_bootflag`/`write_bootflag` addresses or a 30D bootloader dump? The 5Dc and 40D values
   differ, so a 30D value cannot be inferred.
7. **Would the 5Dc `cache_hack` boot method need a 30D-specific task hook or heap adjustment**,
   or is the 40D `init.c` shape sufficient as a starting point?
8. **From your 5Dc/40D experience, does the bootloader's card check live in the same mask-ROM
   region as the bootflag routines?** This decides whether one `ROM1` dump answers both B-R1
   and B2.

### To eduperez / 0xAF (400plus maintainers)

9. **Did 400plus research ever touch the 30D or 20D?** Any 30D bootloader dump, bootflag offset,
   or `EOS_DEVELOP`/`BOOTDISK` observation would be directly useful.
10. **On the 400D, what actually happens if a bootflag write is interrupted, and how reliable is
    the "remove the card" fallback?** This is sibling evidence, but it calibrates the 30D risk
    in R-18/R-01.

### To nikfreak (JTAG/UART; received a 30D in the donated batch)

11. **Was the donated 30D opened?** Are there UART/JTAG test pads, a bootloader log, or board
    photos? A read-only UART capture at power-on would answer B-R1/B-R2 without a flag write.
12. **Is the 30D's flash package readable in-circuit** (the firmware names an
    `Install_mbm29dl64df` device), or is it BGA/under-shield? A chip-off read is a last resort,
    not a first step.

### To g3gg0 (ML low-level/QEMU)

13. **Does TriX/QEMU have a 30D model or a 30D ROM dump?** If not, is the 30D close enough to the
    5Dc/40D model to boot a dump once one exists?

### To Canon service (not a maintainer)

14. **Can an authorized service partner reflash or initialize a 30D whose main image does not
    boot?** Is the 30D service manual/SPT still available to independent repairers, and what is
    the official procedure when an update is interrupted?

---

## 5. Evidence acquisition plan

Ordered by evidence value per unit of risk. No step writes flash, NVRAM or MPU until Stage 5.

### Stage 0 — Artifact provenance and the 1.0.4 negative (done in this pass)

- Acquire official 1.0.4/1.0.5/1.0.6 `.exe` from Canon or an archived Canon copy.
- Verify Authenticode, SHA-1, extracted `.fir` SHA-256, and the item directory.
- Result: all three carry no type-5 item. Store nothing in the repository except hashes.
- **Closes:** the B-R1 "older FIR" alternative (negative). **Does not close:** B-R1 itself.

### Stage 1 — Offline audit of `DUMP_30D.FIR` (M1 review, no hardware)

**2026-12-01 follow-up.** The public dumper was recovered from the archive. The encrypted
and decrypted SHA-256 values match §2.4. The body beginning at FIR offset `0x120` sets up its
own processor mode and stack. The header's data-section
field is outside the file. The candidate replaces Canon's updater rather than reusing its
session code.

`tools/transition_audit.py` passed its Canon facts and synthetic controls using the pinned
1.0.6 inputs. It classified this FIR as `replacement fails=S` and reached its 400,000-instruction
limit. The test leaves the dump and patch routines' write targets unresolved. The replacement lacks the reviewed
Canon session path, so the archived FIR remains withheld. A later candidate needs an independently
traced CF write path and an updater session and shutdown compatible with the 30D. Qualify those
paths offline before using a scratch card for a physical dump.

- Disassemble the decrypted payload with Capstone. Classify every store whose target can be
  `0xF0000000`–`0xFFFFFFFF`, every MPU/intercom access, and the "Patching" path.
- Confirm the header/model/version and that the payload's only writes are to the CF card.
- Build a patched variant only if the audit shows a safe, reviewable diff.
- **Closes:** the safety case for Stage 2. **Deliverable:** a short `[RE]` note with the
  disassembly evidence and negative controls (a mutant with a flash store must be rejected).

### Stage 2 — Read-only bootloader dump (M1, hardware)

- Run only a dump candidate that has passed Stage 1 and received explicit hardware-test
  authorization. Use a scratch CF card and an AC adapter or full battery.
- Preserve the original capture and any dump log. Verify any checksums supplied by the dumper
  and record each file's SHA-256.
- Run `python3 -I tools/bootrom_verify.py <capture>` on the 64 KiB bootloader window, the
  8 MiB physical flash image, or the 16 MiB `ROM1.BIN` image. The check uses the physical
  30D probe's CRC-32, per-sector populated byte counts, ARM words and string positions.
  Record its reported file offset and SHA-256 before using the dump for loader decisions.
  The check covers the bootloader window. It cannot establish recovery behaviour or validate
  the per-camera parameter backups required by Stage 3.
- Map the 16 MB `ROM1` at `0xFF000000` (if that is the image the tool produces); read the
  bootloader at `0xFF7F0000`/`0xFFFF0000` and the main firmware at `0xFF810000`.
- Compare the reset vector, fromutil, card-marker check, marker/bootflag readers and update
  dispatch against the 400D/5Dc/40D reference code.
- **Closes:** B-R1 (power-on behaviour), B2 (card markers), Q6 (entry addresses), Q7 (update
  flag), if the dump is clean. **Risk:** the tool is untested on 30D; worst case is a hang,
  recovered by a battery pull. The card filesystem may be corrupted; use a scratch card.
- **Stop condition:** if the audit finds any flash/NVRAM/MPU write, do not run it.

### Stage 3 — Read-only parameter dump (M1, hardware)

- Add a second dump range to the audited rescue payload (or write a small SL diagnostic) for
  `0xF8000000`–`0xF8001FFF`, `0xF8002000`–`0xF8003FFF`, `0xF8004000`–`0xF800FFFF`,
  `0xF8620000`–`0xF87EFFFF`.
- Write to the scratch card only; hash and store off-camera.
- **Closes:** B-R3, and supplies the backup that must exist before any M4 step.
- **Risk:** the CF writer is the same code path as Stage 2; no flash write is added.

### Stage 4 — Read-only observations (no write)

- Record the power-switch exit from a hosted session (Q4).
- If a UART test pad is found, capture the boot log and the fromutil menu at power-on (B-R1/B-R2
  support). This is read-only and does not need a flag write.
- The card-removal fallback cannot be validated on a stock body because the flag is not set; do
  not present it as a tested 30D recovery.

### Stage 5 — Persistent step (M4, explicit authorization only)

- Only after B-R1 and B-R3 are closed, and after a Skeptic pass: write the bootflag, observe the
  card-removal fallback and `DisableBootDisk`, with an AC adapter and a written recovery plan.
- This is the first step that can leave the body unbootable. It remains behind M4 and R-01/R-18.

### Stage 6 — MPU (not pursued)

- R-20 stands. Do not send intercom messages to probe a session resume. Deliberately interrupting
  an official update is not authorized. If a real interrupted-update body becomes available, a
  read-only UART capture is the only acceptable observation.

---

## 6. Artifact register

Canon firmware is copyrighted. The `.exe`, `.fir` and decrypted images are kept outside the
repository (and, where already present, under the ignored `artifacts/` tree); only hashes and
provenance are recorded here.

| Artifact | Size | Hash | Licence / status |
|---|---|---|---|
| `eos30d104.exe` | 4,831,304 | SHA-1 `DD4790…13F9` | Canon, valid Authenticode; not redistributed |
| `30d00104.fir` | 4,709,545 | SHA-256 `531afb69…27be` | Canon; extracted from the above; not redistributed |
| `eos30d105.exe` | 4,858,552 | SHA-1 `970F21…BE30` | Canon, valid Authenticode; not redistributed |
| `30d00105.fir` | 4,736,371 | SHA-256 `69f58f4e…7faf` | Canon; already in ignored artifacts |
| `eos30d106.exe` | 4,858,976 | SHA-1 `4AD846…2A56` | Canon, valid Authenticode; not redistributed |
| `30d00106.fir` | 4,737,149 | SHA-256 `1108426e…3722` | Canon; already pinned in `tools/cfw_fir.py` |
| `eos30d106.dmg` | 4,742,648 (archive record) | SHA-1 `DA7D9F…1BA0` | Canon; archived Mac package; not fetched |
| `eos30d_firmup-e.pdf` | 113,854 | (Canon 30D update instructions) | Canon `[DOC]`; archived |
| `DUMP_30D.FIR` | 67,704 | SHA-256 `7ff41070…ee74`; decrypted `d2e68b76…17f7` | ML recovery branch, GPLv2; public artifact, not committed |

If the rescue payload is patched and redistributed, the patch and build script are GPLv2 and the
source must accompany the binary. Add it to `THIRD_PARTY_LICENSES.md` at that point.

---

## 7. What this changes in the existing record

- **B-R1:** the "find an older 30D FIR with a type-5 item" alternative is closed negative. The
  remaining routes are a 30D bootloader dump (Stage 2) or a service tool.
- **B-R2:** unchanged. No non-intercom experiment is known.
- **B-R3:** unchanged, but Stage 3 now has a concrete vehicle (the audited rescue payload's CF
  writer) rather than a design from scratch.
- **B2/Q6/Q7:** now have a concrete acquisition path (`ROM1` at `0xFF7F0000`/`0xFFFF0000`).
- **Q9:** closed. The four `SL_FP_*` words are 1.0.6-specific; the gate rejects 1.0.4/1.0.5
  (fails safe). A future multi-version gate needs per-version word sets.
- **P08/P09/P11:** still BLOCKED. Route A is still the only authorized path.
- **Sibling evidence:** unchanged. The 5Dc/40D/400D/600D values remain templates, not 30D facts.

---

## 8. Sources

Public, consulted 2026-12-01. Where a live page refused automated access, an archived copy was
used; the archive timestamp is given.

- ML forum, "Magic Lantern for 30d" (2012–2015): `https://www.magiclantern.fm/forum/index.php?topic=3267.0` (archived copies in `artifacts/recovered_scratchpad/pages/ml30d_0.txt`, `ml30d_1.txt`).
- ML forum, "Portable ROM dumper": `https://www.magiclantern.fm/forum/index.php?topic=16534.0` (2022 archive); 30D entry is blue/untested; 2019 test request.
- ML forum, "Display access from bootloader / Portable binary test": `https://www.magiclantern.fm/forum/index.php?topic=14732.50` (kitor: "30D no luck"); `…14732.75` (`DISP_30D.FIR` not tested).
- ML forum, "Firmware Dumping and Loading into IDA": `https://www.magiclantern.fm/forum/index.php?topic=6785.0` (flash mirror and `0xFFFF0000` reset vector).
- ML wiki, `digic`: `https://wiki.magiclantern.fm/digic` (Digic 2 code execution: 5D, 400D, 350D).
- ML wiki, `firmware:bootable_cards`: `https://wiki.magiclantern.fm/firmware:bootable_cards` (card markers, autoexec load).
- ML wiki, "Boot procedure": `https://magiclantern.fandom.com/wiki/Boot_procedure` (600D `0xF8000000`/`0xF8000004`/`0xF8000008`/`0xF8000010` logic; **SIB**).
- 400plus credits: `https://github.com/eduperez/400plus/wiki/Credits`; repository contributors: `https://github.com/400plus/400plus`.
- Canon U.S.A. EOS 30D support: `https://www.usa.canon.com/support/p/eos-30d` ("Support for this product is no longer available").
- Canon UK EOS 30D support: `https://www.canon.co.uk/support/consumer/products/cameras/eos/eos-30d.html`.
- Canon knowledge base, firmware update procedure: `https://support.usa.canon.com/kb/s/article/ART180770`; Canadian KN11472 lists the EOS 30D.
- Canon EOS 30D service manual listing: `https://smpcshop.com/Canon-EOS-30D-Service-Manual.html`; SPT main-board initialization: `https://spt.info/temp/service-adjustment-software/39.html`.
- Canon 30D firmware update PDF (archived): `http://web.archive.org/web/2007/http://www.canon.co.jp/Imaging/dc/PDF/eos30d_firmup-e.pdf`.
- Canon 30D firmware artifacts (archived): `http://web.archive.org/web/2014/http://pel.hu/down/eos30d104.exe`; `http://web.archive.org/web/2015/http://web.canon.jp/imaging/dc/eos30d105.exe`; `http://web.archive.org/web/2015/http://web.canon.jp/imaging/dc/eos30d106.exe`.
- `DUMP_30D.FIR` (archived): `http://web.archive.org/web/2022/https://a1ex.magiclantern.fm/debug/portable-rom-dumper/new/DUMP_30D.FIR`.

*End of report.*
