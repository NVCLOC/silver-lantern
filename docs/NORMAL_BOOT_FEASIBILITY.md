# Normal-boot extension architecture: feasibility (EOS 30D, fw 1.0.6)

Prepared 2026-12-01 on `master`. Offline only. No firmware change, no deployment, and nothing was
written to a camera, CF card, flash, NVRAM or MPU. No subagent was used for review. Tags follow
`PROJECT_STATE.md`. The new `[RE]` facts (R9–R11) are re-derived by `tools/recovery_check.py`.
The lifecycle results are produced by `tools/lifecycle_check.py`. Both have negative controls
(§6).

**Question.** Can Silver Lantern start at normal power-on, alongside Canon's shooting
application, with a stock fallback and an independent way back to stock 1.0.6? What can the
firmware images and public documentation settle offline, and what stays open?

## 1. Answer

**Update 2026-12-02 (`docs/BOOTLOADER_ASSESSMENT_30D.md` §7).** B-R1 and B2 are closed `[RE]` `[EMU]` on the 30D's own bootloader, and `tools/lifecycle_check.py` was re-run with the new edges:

- B's card-removal fallback is Canon code (`PREDICTED`).
- A torn sector 0 leads to update mode, not to an unknown state; no state in A or B is a brick.
  *Corrected 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md` §2):* only for a tear after the erase. A
  tear inside the erase can leave the RAM-exec flag set. That state bypasses update mode and has
  no Canon exit, only an unbuilt repair image.
- Route A gains the launch window of R-62.

Verdicts are unchanged: no route is supported; B lacks `[EXEC]` and B-R2.

**No supported normal-boot architecture exists today.** This is a no-go for persistent
integration, not a proof that it is impossible.

| Candidate | Starts at normal boot | Recovers on hardware-seen (`[EXEC]`) edges only | SL resident while shooting on `[EXEC]` edges | Verdict |
|---|---|---|---|---|
| A. Menu-launched SL FIR, a guest of Canon's update session (current) | No | **Yes** | No (not a resident mode) | Supported, but not a normal-boot architecture |
| B. Bootflag, a bootable card and `AUTOEXEC.BIN` | Yes | **No.** 10 reachable states have no `[EXEC]` exit | No (`[UNKNOWN]`) | Blocked on evidence: it passes once the unknowns are assumed to work |
| C. Modified `MAIN_FIRMWARE` written by Canon's flasher | Yes | **No.** "Installed but does not boot" has no exit at any evidence level | No (`[UNKNOWN]`) | Rejected on structure (B-R5) |
| D. FIR, then a warm restart into Canon firmware | No | Yes | No: three hardware runs froze | Blocked (R-14) |

Route A stays the only supported lifecycle. B is the only normal-boot candidate that could
become supportable. Its blockers are pieces of evidence, listed in §5.

## 2. Unknowns closed offline in this pass `[RE]`

### R9: erase-block geometry (closes B-R4 and `CF_STARTUP_LOADING.md` B3)

Both images install a single flash device at `0xF8000000`. Each uses a sector table that its
own code builds (`Install_mbm29dl64df`):

- flasher: `0x801178` calls `0x8D2928` with `0xF8000000`;
- main firmware: `0xFF810FB4` calls `0xFFB28A5C` with `0xF8000000`.

The table loop's bounds are 7, `0x85` and `0x8D`, and its sizes are `0x2000`, `0x10000` and
`0x2000`. That gives the following map:

| Sectors | Range | Size | Contents |
|---|---|---|---|
| 0 | `0xF8000000`–`0xF8001FFF` | 8 KB | update marker `0xF8000000`, bootflag `0xF8000004`, rest unknown |
| 1 | `0xF8002000`–`0xF8003FFF` | 8 KB | board adjustment data (`ResetBoardAdjData`) |
| 2–7 | `0xF8004000`–`0xF800FFFF` | 6 × 8 KB | ROM-manager **UserSetting** store (R10) |
| 8–101 | `0xF8010000`–`0xF85EFFFF` | 94 × 64 KB | main firmware |
| 102–104 | `0xF85F0000`–`0xF861FFFF` | 3 × 64 KB | bind resource |
| 105 | `0xF8620000`–`0xF862FFFF` | 64 KB | not attributed |
| 106–133 | `0xF8630000`–`0xF87EFFFF` | 28 × 64 KB | ROM-manager **ProductParameter** store (R10) |
| 134–141 | `0xF87F0000`–`0xF87FFFFF` | 8 × 8 KB | bootloader (matches R4) |

The block lookups that the marker/bootflag read-modify-write uses (`0x8CCF50`, `0x8CD080`) walk
the device list at `*0x4838`. The install routine registers its table on that same list
(`0x8CCB14`).

Consequences:

- A torn marker or bootflag rewrite loses **sector 0 only**. The marker then reads armed, the
  bootflag reads `-1` (enabled), and the other words of sector 0 are lost.
- The board adjustment data and the user settings are **outside** that window. This narrows
  R-18 and `FIRMWARE_RECOVERY_ASSESSMENT.md` §4.
- What else sector 0 holds (`0xF8000008`–`0xF8001FFF`) is still unknown, and it has never
  been backed up (B-R3).

### R10: the two ROM-manager stores (corrects R7's pairing)

`0x8D00D4` evaluates the getters and creates two stores. Each store is a pair of adjacent banks:

- **UserSetting** (`*0x111AC`): `0xF8004000`–`0xF8007FFF` and `0xF8008000`–`0xF800FFFF`.
- **ProductParameter** (`*0x111B0`): `0xF8630000`–`0xF864FFFF` and `0xF8650000`–`0xF87EFFFF`.

The names come from the ROM manager's own error strings (`0x8D0058`, `0x8D0094`). The earlier
reading, which paired the bottom banks with the top banks, is withdrawn.

### R11: type-4 items (`WriteResource`) go into ProductParameter (closes B-R6)

The type-4 handler `0x802DBC` calls `0x8CD0F8`, which tail-branches to `0x8D0968`. That routine
writes through the ProductParameter store (`*0x111B0`, `0x8CF7E8`) and never touches
UserSetting.

So an official 1.0.6 update writes these regions:

- sector 0, twice;
- the main firmware;
- the bind resource;
- the ten parameter items, into ProductParameter.

It leaves the user settings, the board adjustment data and the bootloader alone.

One question stays open. The property store may compact or rewrite its other entries when one
entry changes. If ProductParameter holds per-body entries beyond the ten that the FIR carries,
that would matter. Its internals (`0x8CDB7C`, `0x8CEE6C`, `0x8CFCF4`) were not traced.

### Firmware files checked for a bootloader image

- `30d00104.fir`, `30d00105.fir` and `30d00106.fir` all decrypt with the 30D keys. Each carries
  only item types 8, 3 and 4, so **none** has a type-5 bootloader item.
- `20d00203.fir` and `20da0203.fir` (sibling bodies) do not decrypt with the 30D keys.
- No public Canon 30D update therefore contains the 30D bootloader. B-R1 cannot be closed from
  firmware files. The 1.0.4 result and the artifact hashes are in
  `docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §2.1–§2.2.

## 3. Unknowns that stay open, with public documentation

| Unknown | Public documentation found | What it supports on the 30D |
|---|---|---|
| **B-R1.** What the bootloader does at power-on with the marker armed or the main image bad | The Magic Lantern community wiki *Bootflags* page, read through a search summary (the page refuses automated fetches). It gives base `0xF8000000` for DIGIC 4/5-era bodies and a "FIRMWARE" flag with negative logic: when it is `-1`, the camera asks for a firmware update. ML's FAQ: the bootloader at `0xFFFF0000` starts the main firmware at `0xFF810000`. Canon community forum reports for 70D, 6D Mark II and 5D Mark III: after a failed update, the body powers straight into the update screen | `[COMMUNITY]`, other generations. It matches the 30D flasher's marker semantics (R1), which makes the inference stronger. It is not 30D evidence |
| **B-R2.** Whether the MPU acknowledges `{0x61,2}` in a session the bootloader started | None found | Unknown |
| **B2.** The 30D bootloader's check for `AUTOEXEC.BIN` and the card markers | ML `src/bootflags.c` writes `EOS_DEVELOP` and `BOOTDISK` at boot-sector offsets `0x2B`/`0x40` (FAT16) and `0x47`/`0x5C` (FAT32). The 400plus wiki (400D) gives the same offsets. A forum post on the 450D port puts the bootflag at `0xF8000004` | `[SIBLING]`. It matches the 30D's `EnableBootDisk` target `0xF8000004` (`[RE]`) |
| Stock fallback when the card is removed while the flag is set | ML and 400plus install notes (sibling bodies) | `[SIBLING]`. It can be observed on a 30D only after a flag write (M4) |
| B-R3. Backup of sector 0, sector 1 and the ROM-manager stores | — | Not done. Needs the read-only dump FIR (M1) |

## 4. Lifecycle validation, offline

`tools/lifecycle_check.py` models A–D as state machines:

- Every edge carries its evidence level: `EXEC`, `RE`, `PREDICTED`, `SIBLING`, `COMMUNITY` or
  `UNKNOWN`.
- Power loss is injected at every state. A state that writes flash goes to its declared torn
  state; a model that writes flash without one is rejected as ill-formed. Any other state goes
  to its powered-off state.
- The torn states come from R2 and R9.

Two different questions use different edges:

- "What can happen" uses every edge.
- "Can it get back" uses only `EXEC` edges. So the check never assumes that recovery works.

Results, 2026-12-01:

- **A.** All 3 reachable states return to stock 1.0.6 through a battery pull (`[EXEC]`). The
  power-switch exit is `PREDICTED` and is not needed.
- **B.** Among the states with no `[EXEC]` way back, the evidence missing is:
  - **The card-removal fallback** (`SIBLING`), for the flagged, SL-boot, hung and resident
    states.
  - **The bootloader's reaction to a torn sector 0** (`UNKNOWN`), for the torn and
    hung-update states.
  - **The MPU's acknowledgement** (`UNKNOWN`), for the bootloader-update state.
  - **`DEAD`**, reached through the unknown "nothing boots" outcome, which has no exit at any
    evidence level.
  - **Pristine flash.** Even stock shooting with the flag set has no `[EXEC]` path back to
    unmodified flash: `DisableBootDisk` is a `[RE]` routine whose effect has never been run.
- **C.** `MOD_DEAD` (written cleanly, does not boot, marker already cleared by R1) has no exit
  at any evidence level. A torn write needs the `COMMUNITY` bootloader update mode plus the
  `UNKNOWN` MPU acknowledgement.
- **D.** It recovers by battery pull (`[EXEC]`). The resident goal is reached only through an
  `UNKNOWN` edge; the three runs on hardware froze.

## 5. Decision and what would change it

- Keep route A as the delivery method. `ROADMAP.md` P09 and P11 stay **BLOCKED**, now with this
  record as a no-go for persistent integration rather than an open question.
- **C is rejected.** It would need a second bootloader trigger that does not depend on the
  marker, such as an image check or a key combination. None is evidenced.
- **B could become supportable only with all of the following:**
  1. The 30D bootloader's behaviour for an armed marker, for flag `-1`, and for the card
     markers, closing B-R1 and B2. This needs the read-only dump FIR (`CF_STARTUP_LOADING.md`
     §7), after an M1 review.
  2. The MPU's acknowledgement in a bootloader-started update (B-R2). No experiment that
     avoids the intercom is known. Until it is answered, item 1 can at best show a bootloader
     path that may stall safely.
  3. A backup of sector 0, sector 1 and both ROM-manager stores, kept off the camera (B-R3).
     This uses the same dump.
  4. The card-removal fallback and `DisableBootDisk` observed on this body. Both can be seen
     only after a flag write, which is an M4 step with an AC adapter or a full battery.

  Item 4 cannot come before the first persistent write. So even with items 1–3 closed, the first
  flag write remains a judgement under M4, not something the record already supports.

## 6. Reproduce

```
python3 tools/recovery_check.py artifacts/recovery/30d106.dec   # WSL; git-ignored input
python3 -I tools/lifecycle_check.py                             # no input files
```

Results on 2026-12-01, WSL Python 3.12.3, capstone 5.0.7:

- `recovery_check`, input sha256 `2f6c14d6…591a5f`: `positive: PASS`. All 13 negative controls
  are rejected: the 8 earlier ones, plus:
  - bottom sectors made 64 KB;
  - main firmware installs the flash elsewhere;
  - block lookup walks another list;
  - UserSetting moved into sector 0;
  - type 4 sent into UserSetting.

  Each new control trips exactly the check it targets.
- `lifecycle_check`: `positive: PASS`, and all 5 controls behave as required:
  - A without a battery pull is rejected;
  - A that also writes the flag is rejected;
  - a flash write without a torn state is rejected;
  - B is accepted once recovery is assumed to work, so its rejection rests on evidence, not
    structure;
  - C's dead end becomes a path once a hypothetical second trigger is declared.

Limits: static analysis plus a hand-built model. Each edge's evidence label is a judgement that
cites the record. Nothing is emulated. The bootloader and the MPU firmware are not available.

Sources (public, consulted 2026-12-01): [ML wiki: Bootflags](https://magiclantern.fandom.com/wiki/Bootflags)
(search summary only), [ML wiki: FAQ](https://magiclantern.fandom.com/wiki/FAQ),
[ML source `src/bootflags.c`](https://raw.githubusercontent.com/reticulatedpines/magiclantern_simplified/dev/src/bootflags.c),
[400plus: Firmware Hack Installation](https://github.com/400plus/400plus/wiki/Firmware-Hack-Installation),
[ML forum: 450D port](https://www.magiclantern.fm/forum/index.php?msg=173857),
[Canon community: 70D stuck in update](https://community.usa.canon.com/t5/EOS-DSLR-Mirrorless-Cameras/I-went-to-update-my-firmware-of-70D-suddenly-it-stuck/m-p/427928),
[Canon community: 6D Mark II update](https://community.usa.canon.com/t5/EOS-DSLR-Mirrorless-Cameras/Canon-6D-Mark-II-Firmware-Update-did-not-reach-100/m-p/459620),
[Canon community: 5D Mark III dead during update](https://community.usa.canon.com/t5/EOS-DSLR-Mirrorless-Cameras/5D-III-totally-dead-during-firmware-update/m-p/22345).
