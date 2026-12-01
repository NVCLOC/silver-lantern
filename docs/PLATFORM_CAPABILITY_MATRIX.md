# PLATFORM CAPABILITY MATRIX — Canon EOS 30D (fw 1.0.6), Silver Lantern

_Consolidated 2026-12-01. Offline only: no camera access, no firmware change, nothing written to a
camera, CF card, flash, NVRAM or MPU. No subagent was used._

This is the single authoritative statement of **what the 30D platform can and cannot do for Silver
Lantern**, and of the evidence behind each line. It consolidates four research lines that had been
running in parallel:

| Source | Commit | What it contributed |
|---|---|---|
| `master` platform record | `341d22a` | Flash geometry, ROM-manager store ownership, type-4 write target, route A–D lifecycle model, normal-boot no-go |
| Recovery blockers | `38ad36c` (`research/firmware-recovery-blockers`) | FIR checksum gate, unchecked main-image write, main-firmware erase-site inventory, session handshake order, failure-mode matrix FM1–FM16, recovery layers L0–L4, evidence order E1–E5 |
| Synthetic lifecycle model | `3c01c8b` (`platform/persistent-cfw`) | Power-loss model over five bootloader variants, journal/ordering requirements for a hypothetical route B, 45 host tests |
| Platform base record | `master` | `CF_STARTUP_LOADING.md`, `CF_READONLY_ACCESS.md`, `VOLATILE_COEXISTENCE.md`, `FIRMWARE_RECOVERY_ASSESSMENT.md` R1–R8, `HARDWARE_MAP.md`, `PLATFORM_RESOURCE_BUDGET.md` |

Where this document and an older one disagree, this document wins and the disagreement is listed in
§7. The detailed argument, addresses and reproductions stay in the underlying documents, which are
cited by section.

The two branch documents this consolidation draws on — `docs/RECOVERY_ARCHITECTURE.md` (at
`38ad36c`) and `docs/LIFECYCLE_MODEL.md` (at `3c01c8b`) — are **not on this branch**. Read them with
`git show <commit>:<path>`. Their internal R-numbers are the branch's own; C-1 in §7 maps them onto
the single register used here.

## 1. How to read this

Evidence tags are those of `PROJECT_STATE.md`. Capability states are:

| State | Meaning |
|---|---|
| **WORKS** | Demonstrated on a physical 30D (`[EXEC]`/`[FEAT]`), scoped to the artefact tested |
| **READY** | Implemented and verified offline only (`[SRC]`/`[HOST]`/`[EMU]`/`[RE]`); never run on a camera |
| **ABSENT** | Traced absent in the relevant firmware context (`[RE]` negative) |
| **UNKNOWN** | No evidence either way. Not to be assumed in either direction |
| **BLOCKED** | A prerequisite or gate is unresolved; no work may proceed past it |

Every UNKNOWN below is an entry in §8. Every requirement is an entry in §9.

## 2. Startup: what runs at power-on, and where our code can be

### 2.1 The evidenced chain

```
bootloader           0xF87F0000 (8 × 8 KB); 0xFFFF0000 alias is inference   code: NOT IN ANY ARTEFACT
  │
  ├─ normal: main firmware at 0xF8010000, linked/run at 0xFF810000   [RE] + [EXEC] (stock boots)
  │     └─ usrInit → kernelInit → usrRoot → Canon app init 0xFF8112E4
  │           └─ Firmware-update menu: StartFirmup 0xFF81E144 sends {0x61,0} to the MPU
  │                 └─ MPU replies → settings save → SelfReset 0xFFB289A0 (watchdog)
  │
  └─ update: bootloader loads the whole FIR file at 0x800000, so flasher code runs at 0x800030
        ├─ {0x61,1} + untimed wait           0x806290                          [RE] R15
        ├─ dialog; FIR vs body ModelID compare             0x804F4C/0x802060/0x8020B8
        ├─ {0x61,2} + untimed wait           0x806330                          [RE] R1
        ├─ marker 0xF8000000 := 0xFFFFFFFF   0x8022A8 (block RMW)              [RE] R1, R2
        ├─ item driver 0x8042C8              dispatch 0x804454                [RE] R3
        ├─ marker := 0 on success           0x806388                          [RE] R1
        └─ {0x61,3}, "Update completed", MPU powers the body off             [RE] R1, [EXEC] observed
```

The update branch is the **only** path on which any Silver Lantern code has ever run on this body.
Every `[EXEC]`/`[FEAT]` claim in the project sits inside it.

### 2.2 Startup matrix

| Route | Starts at normal power-on | Our code runs | Writes internal flash | State | Evidence | Missing evidence |
|---|---|---|---|---|---|---|
| **A. Menu-launched SL FIR** (current delivery) | No — manual launch every session | Yes, as a guest of Canon's update session | No | **WORKS** | `[EXEC]`/`[FEAT]` diagnostic, SL text, SL input (`PROJECT_STATE.md`) | — (limits: no shooting, exit is a power cycle) |
| **B. Bootflag + bootable card + `AUTOEXEC.BIN`** | Yes, once the flag is set | Yes, if the bootloader autoloads | Yes (`EnableBootDisk` whole-block erase/program) | **BLOCKED** | flag routine `[RE]`; bootloader side `[SIBLING]` only | G-1, G-2, G-3 |
| **C. Modified `MAIN_FIRMWARE` via the official flasher** | Yes | Yes, if it boots | Yes | **BLOCKED — structurally rejected** | `[RE]`: marker is cleared on success regardless of write status (R13), so "installed but unbootable" has no trigger at any evidence level | No candidate mechanism exists; see G-1 |
| **D. FIR → warm restart into Canon firmware with our task** | No — starts from A | Yes | No | **BLOCKED** | three hardware runs froze (`VOLATILE_COEXISTENCE.md` §3); cause `[RE]` = main firmware started inside an open MPU session | session resume is not defined by Canon (G-11) |
| **E. Cache hook in Canon's normal boot** | Needs B or A+D | — | Through the host route | **BLOCKED (inherits B/D)** | design only (`CACHE_HOOK_DESIGN.md`) | G-1, G-11 |
| **F. Card file the main firmware reads at startup** | — | — | — | **ABSENT** | `[RE]` negative, 12 `FIO_OpenFile` call sites classified (`CF_STARTUP_LOADING.md` §2.1) | lower-level access bypassing the wrapper not traced (G-6) |

**Verdict: no supported normal-boot architecture today.** This is a no-go for persistent
integration, not a proof of impossibility. Route A is the only supported lifecycle.

## 3. Resource ownership

Silver Lantern currently owns **nothing on the camera**. It borrows Canon's updater context: its
code is patched into Canon's flasher image, it runs in Canon's tasks, and it uses Canon's display
and input paths. The matrix below is the ownership record that any future context has to beat.

### 3.1 RAM

| Region | Range | Size | Owner | Evidence | SL access |
|---|---|---|---|---|---|
| Exception/reset vectors, `cstart` SP | `SP = 0x1900` (flasher) | — | Canon boot code | `[RE]` `HARDWARE_MAP.md` §3 | none |
| Main-firmware `.data` image | `0x1900`.. | 0xD5F0 B copy | Canon | `[RE]` `HARDWARE_MAP.md` "Runtime boot" | none |
| VxWorks kernel pool | `[0x0002CE70, 0x00180000)` | ≈ 1.39 MB | VxWorks (`kernelInit` args) | `[RE]` `RUNTIME_FAILURE_DIAGNOSIS.md` §4 | none — no allocator |
| Debug-log region | `[0x00180000, 0x00200000)` | 128 KB | Canon (`0xFF811158` → `0xFFB1F238`) | `[RE]` `HARDWARE_MAP.md` | none; **not free** |
| Canon heap | `[0x00200000, 0x00800000)` | ≈ 6 MB | Canon (`0xFF8112E4`) | `[RE]` | none — no Canon malloc hook |
| Canon image buffers | `0x00800000`+; uncached `0x10800000` | — | Canon | `[RE]` | none |
| FIR file image | from `0x00800000` | FIR size | Canon flasher | `[RE]` `[EMU]` `CFW_DISPLAY_POC.md` | **our code occupies a patched window at `0x00800030`+** |
| Flasher `.bss` | `[0x00005570, 0x00015510)` | 64 KB | Canon flasher (zeroed at `0x800F5C`) | `[RE]` `CF_READONLY_ACCESS.md` §3.1 | none directly; it **overlaps the ROM's FS globals** |
| Flasher heap + task stacks | up to `0x00200000` | — | Canon flasher | `[RE]` | none |
| Resident reserve (abandoned design) | `[0x0017E000, 0x00180000)` | 8 KB | proposed SL resident build | `[RE]` `PLATFORM_RESOURCE_BUDGET.md` | **not reachable**: route D failed (R-14) |

Consequences, in order of severity:

1. **There is no SL-owned allocator in any proven context.** `platform_malloc` is unimplemented;
   `PLATFORM_RESOURCE_BUDGET.md` says so. Every runtime structure must be static or carved from a
   buffer the platform hands over — and no platform hands one over today.
2. **The 8 KB image reserve belongs to a context that does not work.** It was subtracted from the
   VxWorks pool top for route D. The working route A occupies Canon's flasher image instead. The
   two figures are not interchangeable and must not be quoted as one budget.
3. **The measured runtime need is 28× the cache-hook reserve**: a 30D RAW job peaks at 232 KB
   (ARM `[EMU]`) and the library is ~103 KB of text, against an 8 KB image reserve and an
   unmeasured 64 KB target (R-24). No context has been shown to provide either number.

### 3.2 Internal flash

One 8 MB device at `0xF8000000`; both images build the sector table in code
(`Install_mbm29dl64df`: flasher `0x8D2928`, main `0xFFB28A5C`), 8 × 8 KB / 126 × 64 KB / 8 × 8 KB.

| Range | Sectors | Owner | Who writes it | Evidence |
|---|---|---|---|---|
| `0xF8000000`–`0xF8001FFF` | 0 | **shared**: update marker `+0`, bootflag `+4`, rest unknown | Canon flasher (marker, twice per update) and `EnableBootDisk`/`DisableBootDisk` (flag) | `[RE]` R1, R2, R9 |
| `0xF8002000`–`0xF8003FFF` | 1 | board adjustment data (`ResetBoardAdjData`, magic `0x1FF`) | Canon service/factory path; **no FIR carries it** | `[RE]` R9, F4 |
| `0xF8004000`–`0xF800FFFF` | 2–7 | ROM-manager `UserSetting` (2 banks) | main firmware's ROM manager | `[RE]` R10 |
| `0xF8010000`–`0xF85EFFFF` | 8–101 | main firmware (94 × 64 KB, linked `0xFF810000`) | flasher type-3 item | `[RE]` R3, R9 |
| `0xF85F0000`–`0xF861FFFF` | 102–104 | bind resource | flasher type-8 item | `[RE]` R5 |
| `0xF8620000`–`0xF862FFFF` | 105 | **unattributed** | unknown | `[RE]` geometry only |
| `0xF8630000`–`0xF87EFFFF` | 106–133 | ROM-manager `ProductParameter` (2 banks); receives FIR type-4 resources | ROM manager via `0x8D0968` | `[RE]` R10, R11 |
| `0xF87F0000`–`0xF87FFFFF` | 134–141 | bootloader (alias `0xFFFF0000`) | nothing in 1.0.5/1.0.6: no type-5 item | `[RE]` R4, R8 |

Ownership rules that follow, and that any design must enforce:

- **Sector 0 is shared with Canon and has never been backed up.** A torn marker/bootflag rewrite
  loses all of it; the marker then reads armed and the flag reads enabled.
- **Every official 1.0.6 update rewrites sector 0 twice** — once to arm the marker, once to clear
  it — and therefore crosses the same power-loss window that `EnableBootDisk` opens.
- **No FIR carries sectors 0–7, the bootloader, the MPU/LPU ROM or the EEPROM.** Official updates
  cannot restore them and no SL tool can either.

### 3.3 Display, input, CPU, intercom

| Resource | Owner | SL position | Evidence |
|---|---|---|---|
| LCD frame buffer / shadow table | Canon flasher GUI | SL draws **inside Canon's own dialog** via the patched draw-callback word; no buffer of its own | `[EXEC]`/`[FEAT]` `CFW_DISPLAY_POC.md`, `SL_TEXT.md` |
| Bitmap overlay buffer (main firmware) | Canon | address not known; set at run time | `[RE]` `HARDWARE_MAP.md` §5 |
| Display shadow table addresses | Canon | `0x0001B7D8`, `0x0001BAC8` (`[RE]`, pool refs); display controller `0xC0F14000+` | `[RE]` `RUNTIME_FAILURE_DIAGNOSIS.md` |
| Key input | Canon flasher | SL hooks the message task's case-7 word `0x806280`; Quick Control Dial + SET only | `[EXEC]`/`[FEAT]` `SL_INPUT.md` |
| Message-task stack | Canon | 4096 B total; SL uses 136 B; Canon's share unbounded offline | `[RE]` R-16; headroom unverified (G-10) |
| Task priorities | Canon | flasher support task prio `0x19`; SL has no task of its own | `[RE]` `HARDWARE_MAP.md` |
| Intercom ICU↔MPU (`0x8B9B84`) | Canon update session | SL sends **no** message; rule M rejects any build that reaches the sender | `[RE]` + tool `transition_audit.py` (R-20) |
| CPU/cache/MPU control | Canon | SL runs in the flasher's ordinary task context | `[RE]` |

**Display is the one device SL provably drives** — through Canon's callback, inside Canon's dialog.
That matters for G-8 (§8): it is the only evidenced byte-exfiltration channel.

The merged v0.2 adapter (`runtime/sl_30d.c`, `604b605`) is consistent with this: it writes packed
4bpp nibbles into the surface a draw callback hands it, requires the GUI task and current window,
and validates the rect before writing (`[RE]` `[EMU]`, `docs/PLATFORM_ADAPTER_30D.md`). The
nibble→visible-colour mapping is **not** proven (R-26), so its RGB→luma-nibble conversion is a
labelled convention, and nothing in it is camera evidence. It needs the same RAM, stack and storage
that no context has (§3.1, §4).

## 4. Filesystem availability

| Context | FAT volume | Driver | CF controller | Read | Write | State | Evidence |
|---|---|---|---|---|---|---|---|
| **Main firmware (normal shooting)** | Yes, `A:` mounted by the card manager | Canon `catFs` FAT12/16/32 ("1.41t") over VxWorks ioLib, with `cacheLRU6` and an ATA driver | `0xC0600000`/`2000`/`4000`/`6000` windows, `0xC0608040/44/48` | `FIO_OpenFile` `0xFFAAEBA4`, `FIO_ReadFile`, `FIO_SeekFile`, `FIO_GetFileSize` | `FIO_CreateFile`/`FIO_WriteFile` | **READY, but unreachable** — SL never runs in this context | `[RE]` `CF_READONLY_ACCESS.md` §2 (C1, C3, C6) |
| **Canon updater / flasher (where SL runs)** | **None** | ioLib linked (`open` `0x8EEECC`, `read` `0x8EEA44`, …) but `iosDrvInstall` has one caller (tty) and `iosDevAdd` two (`/null`, `/tyCo/0`) | **absent**: zero references to the CF windows or registers as literal or as computed constant | no device → no path | no device → no path | **ABSENT** | `[RE]` `CF_READONLY_ACCESS.md` §3 (C1, C2, C4, C5) |
| **Borrowing the ROM's FS from the flasher** | — | ROM globals `0xD240`, `0xD2FC`, `0x24728`, `0x2AE80`, `0x2BEC0` sit inside the flasher's `.bss`/heap | — | — | — | **ABSENT (closed as impractical)** | `[RE]` C7 |
| **Bootloader** | — | — | — | it reads the FIR from the card (proved by every `[EXEC]` FIR run) | — | **UNKNOWN internals** | no dump (G-1) |
| **SL-owned CF stack** | — | — | — | design only: ATA PIO + FAT reader (B2) | not designed, not evidenced | **ABSENT** | `docs/CF_READONLY_ACCESS.md` §5 |

Consequences:

1. **In the only context Silver Lantern runs in, there is no filesystem at all.** Profiles, RAW
   input, config persistence, and *data export* are all unavailable. Contract bits
   `SL_CAP_FILE_*` stay clear and `SL_STORAGE_FS_MOUNTED`/`FIO_AVAILABLE`/`WRITE_SAFE` stay unset.
2. **`A:/log%03d.log` in the flasher is dead code** (`DbgMgr` library reached through a state
   table), not evidence of card access.
3. **Read and write are independent gaps.** `CF_READONLY_ACCESS.md` plans a *read-only* SL stack.
   Several recovery and evidence plans assume a *write* (a dump to the card) that no document
   requires, designs or evidences: see G-8. This is the largest unrecorded dependency in the
   platform record.

## 5. Independent recovery

### 5.1 Recovery layers

| Layer | Entry condition | Needs a booting main firmware | Restores | State | Evidence |
|---|---|---|---|---|---|
| **L0** Volatile only (route A) + battery pull | any route-A run | No | stock behaviour (nothing persistent was changed) | **WORKS** | `[EXEC]` |
| **L1** Canon re-flash from the Firmware-update menu | `.FIR` on card, menu, `{0x61,0}` | **Yes** | main firmware, bind resource, resources | **WORKS** | `[EXEC]` (operator re-flash, 2026-11-30) |
| **L2** Bootloader update entry on an armed marker | marker ≠ 0 at power-on, and the MPU answers `{0x61,1}` / `{0x61,2}` | No | same as L1 | **BLOCKED** | preconditions `[RE]` (R1, R2); entry and MPU unverified (G-1, G-2) |
| **L3** Recovery for a cleanly written but unbootable image | a bootloader trigger that does not depend on flash state | No | same as L1 | **BLOCKED — no mechanism evidenced** | `[RE]` negative: no installed digest, no self-checksum, no second trigger (G-1) |
| **L4** Bootloader, MPU/LPU ROM, EEPROM, per-body data | — | — | — | **ABSENT** | nothing in any FIR (R8); no backup (G-3) |

### 5.2 Blocker status

| Blocker | Question | Status now | What closes it |
|---|---|---|---|
| **B-R1** | What does the bootloader do at power-on with the marker armed, flag `-1`, or a bad main image? Does it read the marker, check the image, load `AUTOEXEC.BIN`, honour a key combination? | **Narrowed, open.** Canon shipped two 30D FIRs (1.0.5, 1.0.6); neither has a type-5 bootloader item, so no official package can be inspected for it. All Magic Lantern evidence is DIGIC IV/V and is labelled sibling | G-1 (read-only dump) |
| **B-R2** | Does the MPU answer `{0x61,1}`/`{0x61,2}` in a session the main firmware never opened? | **Narrowed, open.** The flasher's first exchange is `{0x61,1}` with an untimed wait (R15), on every entry path including a bad file (R12). As traced, the flasher makes no entry-path decision of its own — so a bootloader-started session behaves identically *if* the MPU answers | G-2 (intercom, M4 only) |
| **B-R3** | Is there a backup of the per-body data? | **Open, scope now exact:** sector 0, sector 1, `UserSetting`, `ProductParameter`, `0xF8620000` | G-3 (same dump as G-1) |
| **B-R4** | Erase-block geometry at `0xF8000000` | **CLOSED `[RE]`** (R9): 8 KB sector 0, and board adjustment is outside it | — |
| **B-R5** | Does anything cover "written successfully but does not boot"? | **CLOSED as a finding, and widened:** the handler ignores erase/program status (R13), so even a *flash fault* during an official update ends "successful" | Only B-R1 could show a second trigger |
| **B-R6** | Where do type-4 resource writes land, and can store maintenance rewrite per-body data? | **CLOSED `[RE]`** (R11) for the target (`ProductParameter`, never `UserSetting`). **Open:** the store's compaction internals (`0x8CDB7C`, `0x8CEE6C`, `0x8CFCF4`) | G-5 (offline trace) |

### 5.3 Failure-mode summary (full table: `38ad36c` §5, FM1–FM16)

| Class | Examples | Way back | State |
|---|---|---|---|
| Volatile failures (nothing written) | FM1 hang, FM2 bad FIR, FM3 wrong model, FM4 MPU silent before any write | battery pull | **WORKS** `[EXEC]`/`[RE]` |
| Power loss inside a sector-0 rewrite | FM5 marker arm, FM8 marker clear | L2 only | **BLOCKED** — 1 exhausted sector, marker reads armed, flag reads enabled |
| Power loss inside a data write | FM6 main firmware, FM7 bind/resource | L2 only | **BLOCKED** |
| Silent flash fault with no power loss | FM9 corrupted main image, update reported complete | none known | **BLOCKED** — marker reads clear (R13) |
| Clean install of a non-booting image | FM10, FM11 | none known | **BLOCKED** — the structural dead end |
| Out-of-scope damage | FM13 bootloader, FM14 MPU/EEPROM | none | cannot be caused by an official update (R8), cannot be repaired by anything we have |
| Per-body data loss | FM15 | none | **BLOCKED** (B-R3) |

The decisive line remains: **a main image that installs cleanly and fails before the menu has no
known way back**, and no ordering or card-side design removes the armed window around the marker
(`3c01c8b`, 45 host tests).

## 6. Consolidated evidence register

**Naming.** Firmware facts are `R1`–`R17`, no hyphen. Risk IDs are `R-01`…`R-27`, with a hyphen
(`RISK_REGISTER.md`); they are a different namespace and must not be confused.

Checked today by `tools/recovery_check.py` on the decrypted 1.0.6 FIR (sha256
`2f6c14d6…591a5f`): `positive: PASS`, **22/22 controls rejected**. `cf_startup_check` 4/4,
`cf_readonly_check` 6/6 and `lifecycle_check` 5/5 pass unchanged. See §10.

| ID | Fact | Source | Tag |
|---|---|---|---|
| R1 | Flasher arms `0xF8000000` before the items and clears it only if the driver reports success; `{0x61,2}` and `{0x61,3}` bracket the write | `0x806330..0x806398` | `[RE]` |
| R2 | The marker write is a whole-block copy → erase → program (`0x8022A8`), same shape as `EnableBootDisk` | `0x8022A8` | `[RE]` |
| R3 | Item dispatch on type at `0x804454`; 3 main fw, 4 resource, 5 bootloader, 8 bind, 9–12 intercom | jump table | `[RE]` |
| R4 | Bootloader is written only by type 5, and only if its digest differs (8 × 8 KB at `0xF87F0000`) | `0x8029D4` | `[RE]` |
| R5 | Bind resource is 3 × 64 KB at `0xF85F0000` | `0x802E94` | `[RE]` |
| R6 | MPU-ack waits arm no timeout (`TakeSemaphore(sem, 0)`) | `0x8C1794`, `0x8013AC`, `0x8062A4`, `0x806348` | `[RE]` |
| R7 | ROM-manager regions start at `0xF8004000`, `0xF8630000`, `0xF8008000`, `0xF8650000` (per-body, in no FIR) | getters | `[RE]` |
| R8 | 1.0.6 carries item types 8, 3 and 4 × 10 only: no bootloader, MPU/LPU ROM, EEPROM or patch item | item directory | `[RE]` |
| R9 | Flash geometry is a static table, not probed: 8 × 8 KB / 126 × 64 KB / 8 × 8 KB at `0xF8000000`; marker+flag share sector 0; block lookups walk the registered device list | both images | `[RE]` code model, part not read |
| R10 | Two ROM-manager stores: `UserSetting` `0xF8004000–0xF800FFFF`, `ProductParameter` `0xF8630000–0xF87EFFFF` | handles `*0x111AC`/`*0x111B0` | `[RE]` |
| R11 | Type-4 `WriteResource` goes to `ProductParameter` (`0x8D0968`), never `UserSetting` | `0x802DBC` | `[RE]` |
| R12 | The flasher gates on the FIR data checksum (`~bytesum`) first; a bad file sends `{0x61,1}`, waits, and returns before any write | `0x801624`, `0x8013AC` | `[RE]` + `[EXEC]` CFW error path |
| R13 | The main-firmware handler ignores erase and program status and returns 0 (`0x802D84`→`mov r0,#0`); there is no read-back, so a flash fault still clears the marker | `0x802C50`, `0x802D24`, `0x802D84` | `[RE]` |
| R14 | Main firmware direct flash-erase call sites: bootflag on/off, board adjustment, ROM manager. None writes the marker. Direct `BL`s only | 9 call sites | `[RE]`, scoped |
| R15 | The update session opens with `{0x61,1}` and an untimed wait **before** the dialog and ModelID check (`0x806290`), then `{0x61,2}` at `0x806330`. The first exchange is therefore not `{0x61,2}`, and it is sent on every entry path | `0x806290`, `0x806330` | `[RE]` |

**Carried, not re-derived in this pass** (no 1.0.5 image in the workspace):

| ID | Claim | Carried from |
|---|---|---|
| R16 | `30d00105.fir` carries item types 8/3/4 only and its flasher is byte-identical to 1.0.6's | `38ad36c` |
| R17 | The 20D/20Da 2.0.3 FIRs do not decrypt with the 30D keys | `341d22a` (`docs/NORMAL_BOOT_FEASIBILITY.md` §2) |

These are labelled CARRIED in §9 (P0-1) and must not be cited as 30D evidence for anything new until
they are re-derived.

## 7. Resolved contradictions

| # | Contradiction | Resolution | Evidence |
|---|---|---|---|
| C-1 | Two independent R-number schemes: master used R9–R11 for geometry/stores/type-4, `38ad36c` used R9–R14 for checksum/status/erase-sites/handshake | One scheme, R1–R15, above. `38ad36c`'s R9–R14 map to R12–R15 plus R9–R11; the mapping is in `tools/recovery_check.py`'s docstring | §6 |
| C-2 | The assessment said the session starts with `{0x61,2}` (`FIRMWARE_RECOVERY_ASSESSMENT.md` §2 step 1); `HARDWARE_MAP.md` and `RESEARCH.md` §4c said the flasher "reports `{0x61,1}`" | Both are true and ordered: `{0x61,1}` at `0x806290`, then dialog + ModelID, then `{0x61,2}` at `0x806330`. The assessment omitted the first exchange; corrected in §2 of that document and recorded as R15 | R15, disassembly of both blocks |
| C-3 | The assessment said "if the driver reports an error … leave the marker armed", which reads as "a failed main-firmware write is recoverable". `38ad36c` found the handler ignores erase/program status | Only a *handler-reported* error leaves the marker armed. A flash fault in the main image reports success, so the marker is cleared and the body is left unbootable with no armed marker (FM9). Both statements are now stated with their scope | R13 |
| C-4 | `FIRMWARE_RECOVERY_ASSESSMENT.md` §1 said the marker block size is "unknown" while §4 said it was closed | §4 is right; §1 corrected to sector 0, 8 KB, board adjustment outside | R9 |
| C-5 | `FIRMWARE_RECOVERY_ASSESSMENT.md` §6 B-R1 offered "find a 1.0.5 FIR with a type-5 item" as a way to close it | Answered: 1.0.5 is local, carries no type-5 item, and its flasher is identical. The only remaining route is the read-only dump. (Carried: R16) | R16 |
| C-6 | `docs/PLATFORM_STATE.md` presents "abandon warm restart, adopt cache_hack" as the active plan with an M4 prep list | Superseded: route D failed on hardware three times and route E inherits it; P08–P12 are BLOCKED by the normal-boot no-go. Document marked superseded | `NORMAL_BOOT_FEASIBILITY.md`, `ROADMAP.md` |
| C-7 | `PLATFORM_RESOURCE_BUDGET.md` lists "our image (loaded) `[0x0017E000,0x00180000)` ≤ 8 KB" as if it were the delivery model | Two different contexts: route A loads at `0x00800030` inside Canon's flasher image; `0x0017E000` was the failed resident reserve. The matrix separates them; the budget doc now carries the distinction | §3.1, `CFW_DISPLAY_POC.md` |
| C-8 | `lifecycle_check.py` described the blocked edge as "MPU acks `{0x61,2}`" | Updated to `{0x61,1}` and `{0x61,2}`; result unchanged (`positive: PASS`, 5/5 controls) | §10 |
| C-9 | `RESEARCH.md` §4d described the assessment as complete on the marker and the item set but did not carry R12–R15 | §4f added, pointing here | §10 |

Document-freshness items, recorded but not edited: `docs/PLATFORM_CONTRACT.md` is v0.1 while
`docs/handover/PLATFORM_CONTRACT_V2.md` is normative for the runtime; `docs/PLATFORM_STATE.md` and
`docs/PLATFORM_RESOURCE_BUDGET.md` are 2026-11-30 snapshots.

## 8. Missing evidence register

| Gap | What is missing | Why it matters | Closes with | Gate |
|---|---|---|---|---|
| **G-1** | The bootloader: flag reader, image check, `AUTOEXEC.BIN` check, key entry, header-checksum check, power-on MPU traffic. Also the alias proof (`0xFFFF0000` = `0xF87F0000` + 0x80000000) | It is the whole of B-R1 and L2/L3. Without it every non-booting change is a brick | Read-only dump of `0xF87F0000–0xF87FFFFF` and `0xFFFF0000–0xFFFFFFFF` | M1 review |
| **G-2** | MPU acknowledgement of `{0x61,1}` with no preceding `{0x61,0}` | B-R2; decides whether L2 stalls safely or recovers | Intercom probe (R-20) or an observed interrupted update | M4, not authorized |
| **G-3** | Contents of sector 0 (`+8`..`0x1FFF`), sector 1, and both store regions on *this* body | B-R3; no backup exists, and sector 0 is erased twice per official update | Same dump as G-1 | M1 review |
| **G-4** | Whether the fitted flash part matches Canon's table (8 KB bottom sectors) | R9 is Canon's code model; a different part changes the blast radius | Part identification. **A CFI/autoselect probe is a flash command write and is excluded** | M4 if ever attempted |
| **G-5** | `ProductParameter`/`UserSetting` maintenance internals (`0x8CDB7C`, `0x8CEE6C`, `0x8CFCF4`), and whether compaction rewrites per-body entries | Last open part of B-R6; bounds what a type-4 write can disturb | Offline static trace | none |
| **G-6** | Indirect flash-erase calls in the main firmware (R14 sees direct `BL`s only); lower-level card access that bypasses `FIO_OpenFile` | Both are negative results with a stated scope, not closures | Offline static trace | none |
| **G-7** | A 1.0.5 decrypted image in the workspace | R16/R17 are carried, not re-derived | Obtain and decrypt the file (owner has it) | none |
| **G-8** | **Any proven way to get bytes off the camera from the updater context** — i.e. a card write | The entire G-1/G-3 evidence plan says "dump to the card", but the updater has no filesystem (§4) and only a *read-only* SL stack is planned. The plan therefore depends on an undesigned, unevidenced write capability | Either (a) a proved CF write path, or (b) an exfiltration design over the **proven** display channel / CF lamp | M1 design |
| **G-9** | RAM actually available to SL in the updater context; whether any allocator can be provided | The runtime needs ~232 KB for a RAW job and ~103 KB of text; nothing has been measured in the context SL really runs in | Arena/allocation design on top of a traced flasher heap, or a measured figure | M1 review |
| **G-10** | Message-task stack headroom (`F` value) and the soak | R-16; the freeze fix is `[EXEC]` but headroom is unverified | One clean run of the corrected readout candidate `951ec3d6…02f6` | write-free hardware run |
| **G-11** | Any way to leave or resume Canon's update session without a power cut | Concurrent coexistence and route D/E | Canon defines no session resume; MPU probing is R-20 | M4, not authorized |
| **G-12** | Whether the bootloader leaves the CF controller powered/configured when it hands over to the flasher | Would make an SL-owned card stack cheaper (B4) | Same dump as G-1, plus a controller-state trace | M1 review |

## 9. Prioritized unresolved implementation requirements

Ordering rule: **unblock the record before building on it; prefer steps that are reversible and
need no hardware; never let a persistent write precede the evidence that makes it recoverable.**

### P0 — offline, no gate, do first

| ID | Requirement | Axis | Why first | Done when |
|---|---|---|---|---|
| **P0-1** | Re-derive R16/R17 the moment a 1.0.5 image is available; until then keep both labelled CARRIED | Recovery | Two facts in the blocker record are currently unverified in-repo | `recovery_check.py` run with both files, flasher-identity line printed, 22/22 controls |
| **P0-2** | Finish the `ProductParameter`/`UserSetting` maintenance trace (G-5) | Resource ownership | Last open part of B-R6; bounds the only write that a *supported* (official) update performs in a per-body area | A new R-number with a checker assertion and a negative control |
| **P0-3** | Prove or refute the bootloader alias `0xFFFF0000` from in-hand evidence (image written at `0xF8010000`, linked at `0xFF810000`) and pin the dump target range | Startup | Decides the dump's address range before any hardware step is designed | Recorded in `RESEARCH.md`, or a stated reason it cannot be settled offline |
| **P0-4** | Retire or port the route-B lifecycle model (`3c01c8b`: `tools/lifecycle_model.py`, `tools/test_lifecycle_model.py`, `docs/LIFECYCLE_MODEL.md`) onto master | Recovery | The consolidated record cites 45 host tests that cannot be run from this branch | Either committed and run from `master`, or the citation replaced by "not reproducible here" |

### P1 — needs a design review (M1), still write-free on the camera

| ID | Requirement | Axis | Why now | Blocked by |
|---|---|---|---|---|
| **P1-1** | Replace the "dump to the card" assumption with an exfiltration design that uses a **proven** channel: Canon's dialog draw callback (SL text, `[EXEC]`/`[FEAT]`) or the CF lamp (`[EXEC]`, bit `0xC02200A0`) | Filesystem, recovery | Closes G-8, which currently makes G-1/G-3 unreachable. The display path is the only device SL provably drives | — |
| **P1-2** | Specify the read-only dump: ranges `0xF87F0000–0xF87FFFFF`, `0xFFFF0000–0xFFFFFFFF`, `0xF8000000–0xF8001FFF`, `0xF8630000–0xF87EFFFF`; hash kept off-camera | Recovery | Closes G-1 and G-3 in one run; unblocks B-R1, B-R3, L2, L3 | P1-1 |
| **P1-3** | Trace `ProductParameter` store maintenance and the flasher's heap to answer G-9 (SL-available RAM in updater context) | Resource ownership | The runtime cannot be sized until the real context is measured | — |
| **P1-4** | Design the SL arena over whatever the flasher's heap turns out to be, and report it through `SlCapabilitySet.ram_budget_bytes`; `platform_malloc` stays unimplemented until then | Resource ownership | R-24 blocks every camera feature today | P1-3 |

### P2 — hardware, write-free, after M1 review

| ID | Requirement | Axis | Why | Note |
|---|---|---|---|---|
| **P2-1** | Run the corrected stack-readout candidate `951ec3d6…02f6` and record `M`/`N`/`F` | Resource ownership | R-16/G-10; the only outstanding verification of the one input path that works on hardware | Write-free FIR; a hang costs a battery pull |
| **P2-2** | Run the P1-2 dump and statically analyse the bootloader for its power-on logic | Startup, recovery | Turns B-R1 from UNKNOWN to `[RE]` on this body | Write-free; the run must also confirm the file/size limit the bootloader accepts |
| **P2-3** | Record the power-switch exit of a hosted SL session (`VOLATILE_COEXISTENCE.md` §8) | Recovery | The only open P07 item; distinguishes "predicted" from `[EXEC]` | No write |

### P3 — behind M4, not authorized, and only after P1/P2 close

| ID | Requirement | Why it must wait |
|---|---|---|
| **P3-1** | First bootflag write (`EnableBootDisk`) with AC adapter, after G-3 backup | The write erased and reprograms shared sector 0; an interrupted *disable* fails open |
| **P3-2** | Intercom experiment for `{0x61,1}` (G-2) | The same link programs MPU/LPU ROM and EEPROM (R-20); there is no restore tool |
| **P3-3** | Any modified main image, `AUTOEXEC.BIN` autoload, or resident/cache-hook build | Requires L3: a trigger that survives a cleanly written non-booting image |
| **P3-4** | SL-owned CF read stack (B2), then a write path | New hardware init (power, timing, reset) on unverified silicon; a write path additionally needs `SL_STORAGE_WRITE_SAFE` |

### Not requirements (recorded so they are not re-litigated)

- **Concurrent coexistence with Canon's shooting application.** Canon ends an update session only by
  MPU power-off; there is no session resume to design against (R-14, R-20). `master`'s coexistence
  scheduler (`docs/COEXISTENCE_ARCHITECTURE.md`, `604b605`) models the arbitration policy and leaves
  this unchanged: it is `[SRC]`/`[HOST]` over a labelled Canon model, and U05 stays BLOCKED.
- **Restoring the bootloader, MPU/LPU ROM or EEPROM.** No FIR carries them and no tool here writes
  them.
- **A CFI/autoselect probe to identify the flash part.** It is a flash command write.

## 10. Reproduce

```
# WSL, Python 3.12.3, capstone 5.0.7. Canon images are git-ignored and not in Git.
python3 tools/recovery_check.py artifacts/recovery/30d106.dec
python3 tools/cf_startup_check.py <dir with item1_MAIN_FIRMWARE.bin + flasher.bin>
python3 -I tools/cf_readonly_check.py <same dir>
python3 -I tools/lifecycle_check.py
```

Results 2026-12-01 on decrypted 1.0.6 (`sha256 2f6c14d6…591a5f`):

| Tool | Result |
|---|---|
| `recovery_check.py` | `positive: PASS`; **22/22 controls rejected** (21 mutants + the checksum flip) |
| `cf_startup_check.py` | `positive: PASS`; 4/4 controls rejected |
| `cf_readonly_check.py` | `positive: PASS`; 6/6 controls rejected |
| `lifecycle_check.py` | `positive: PASS`; 5/5 controls as required |

The route-B model at `3c01c8b` was run in this pass from its branch blob (`tools/lifecycle_model.py`
+ `tools/test_lifecycle_model.py`): **45 tests, OK, 12.4 s**, stdlib only. It is not on `master`
(§9 P0-4).

**Hash for the change:** `tools/recovery_check.py` SHA-256
`ba5e354cf0749bfd2cdb716df525b0b6e89980b27c7856948992c23e8980da58`. Nothing is built, so there is
no build hash; the firmware inputs are not in Git.

Limits: static analysis plus a hand-built lifecycle model. Nothing is emulated here and nothing
touched hardware. The bootloader, the MPU firmware and the fitted flash part are not available.
R14 covers direct `BL`s only. R9 is Canon's code model of the part, not a reading of it.
