# Normal-operation loading path: the autoload artifact (EOS 30D, fw 1.0.6)

Prepared 2026-12-01 on branch `platform/normal-load-2f7c`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/normal-load-2f7c`, based on `47bde7f`. Offline
only: no camera, CF card, flash, NVRAM or MPU access, no deployment, no subagents. Tags follow
`PROJECT_STATE.md`. New results here are `[SRC]` `[HOST]` `[EMU]` plus the existing `[RE]`;
there is no new `[EXEC]`, `[FEAT]` or `[PHOTO]` claim.

**Question.** Can Silver Lantern load at normal power-on from the CF card on a 30D running
1.0.6, with the runtime still RAM-only, and can the FIR stop being the only place Silver
Lantern runs?

## 1. Answer

**Update 2026-12-02 (`docs/BOOTLOADER_ASSESSMENT_30D.md` §8).** The rows marked SIBLING/UNKNOWN in §4 are now the 30D's own behaviour, `[RE]` `[EMU]`:

- load at `0x00800000`, entry at offset 0, no header or checksum;
- FAT12/16 markers at `0x2B`/`0x40`;
- the flag consumer `0xF8000004 == -1`;
- the card-removal fallback.

The artifact's assumptions hold. What remains is the `[EXEC]` card path (M4 flag write) and the normal-context services.

**2026-12-03 image geometry (R-82).** The image builders default to 72 MiB (4,541 data
clusters). Both verification modes derive the FAT type from the partition geometry and reject
the legacy 64 MiB layout (4,029 clusters), even when its labels and markers say FAT16.

**No supported normal-operation path exists on the current evidence.** The only normal-boot
candidate is route B: the bootloader must load `AUTOEXEC.BIN` from a bootable card. The 30D
bootloader is not in any image the project holds, its card-marker/`AUTOEXEC` behaviour is
`[SIBLING]` only, the trigger is a persistent sector-0 bootflag write behind M4, and there is
no verified recovery for a non-booting result. The gate therefore withholds every route
(`release/fir/v0.1.0-alpha/LOADING_EVIDENCE.json`; `tools/autoload_check.py` prints the seven
missing prerequisites).

**What this branch does establish:** the normal-boot *artifact* is now built and checked
offline. The remaining gap is loader evidence, the one authorized persistent step, and the
normal-context services/RAM grant, not the card or the payload form. Specifically:

- `payload/autoload/` is a raw ARM `AUTOEXEC.BIN` image linked at `0x0017E000` and loaded at
  the sibling base `0x00800000`. It relocates with memmove semantics, replays Canon's cold
  start, and creates `SilverLantern` at priority 30 below every shooting task.
- `tools/autoload_card.py` builds a real MBR/FAT16 card with the `EOS_DEVELOP`/`BOOTDISK`
  markers and an `AUTOEXEC.BIN` that matches the image byte for byte.
- `tools/autoload_check.py` executes the real image and Canon's real 1.0.6 startup code at
  six load bases, rejects six mutations at every base, verifies the card and 14 card
  mutations, and keeps the loading gate closed with seven gate controls.

This is not a "supported" path in the repository's sense: host, emulator and sibling evidence
never satisfy a camera prerequisite (`AGENTS.md`, `PROJECT_STATE.md`). It is the largest
independently achievable portion, with the blockers named below.

## 2. The path

```
stock 1.0.6 power-on
  -> bootloader reads the bootflag at 0xF8000004 (consumer not in any held image)
  -> bootable card: FAT16 partition with EOS_DEVELOP at 0x2B, BOOTDISK at 0x40
  -> AUTOEXEC.BIN loaded at 0x00800000, execution at offset 0
  -> entry.S: keep stage 1's CP15 state, the cold path's two MMIO writes,
             copy image to 0x0017E000, D-clean + drain + I-invalidate
  -> boot.c: Canon .data copy, RAM clone of usrInit
             memPoolEnd = 0x0017E000 (8 KB reserve)
             root routine = sl_root
  -> Canon usrRoot returns after creating Startup (prio 25)
  -> sl_root creates SilverLantern (prio 30, 4 KB stack)
  -> Canon Startup creates ShootMain/MainCtrl; the camera shoots normally
  -> SL's first policy step is WAIT_CANON: no display/input/file/arena call
```

*Reconciled 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md` §6, `tools/loader_contract_check.py`, R-63).*
The "Canon warm-reset state" step writes `c1 = 0x78`, which no Canon boot path does. On a stock
boot, the bootloader hands `0xFF810000` the PU, both caches and both TCMs switched on, and
Canon's cold path keeps them. Canon never turns the PU on itself, so after this step its whole
session runs uncached, with no PU or TCM. The step also adds 18 MMIO writes, and `boot.c`
passes start type 2 where the ROM passes `0xC0000000` (no effect on this path). Everything else
up to `usrInit` matches. The payload is unchanged; decide R-63 before the first `[EXEC]`.

*Superseded 2026-12-02 (`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §4).* The entry is reconciled.
It keeps stage 1's c1 and c9, makes only the cold path's two MMIO writes, and cleans the image
and the `usrInit` clone out of the D-cache before running them. It passes start type
`0xC0000000`. The new image is `ce81516a…3c2e` (`[SRC]` `[EMU]`; LC4 MATCH, LC5, LC6).

The FIR is **not** in the runtime path. In the target design it is used once as an enabler
that writes the bootflag; after that the camera boots from the card. That enabler is not
implemented, packaged or run here: the flag write is a whole-sector erase/program of
`0xF8000000`-`0xF8001FFF` and stays behind M4, R-01, R-18 and R-22.

So this branch does not leave Silver Lantern confined to the updater: the runtime artifact is
the card image, not an updater FIR. The only FIR-shaped step left is a one-time enabler, and
it is deliberately absent because it is the persistent M4 write, not because the runtime needs
the updater.

## 3. What is implemented

| Component | Path | Verification |
|---|---|---|
| Autoload entry and relocation | `payload/autoload/entry.S` | `[EMU]` at six load bases; entry words at 0x00/0x30/0x40 |
| Cold-start replay and SL task | `payload/runtime/boot.c`, `payload/startup/task.c` | `[EMU]` Canon's real `usrRoot`, `CreateTask`, `Startup` bodies |
| Build guard | `payload/autoload/build.sh` | `_start == 0x17E000`, first word `b sl_entry`, footprint 5,704 B of 8,192 B |
| CF image builder/verifier | `tools/autoload_card.py` | `[HOST]` 32 checks; 14/14 mutations rejected |
| Lifecycle + gate check | `tools/autoload_check.py` | 6 bases x 14 checks, 6 controls per base, 7 gate controls |
| One-command check | `payload/autoload/check.sh` | runs the above from a built payload |

The payload is deliberately the coexistence policy, not the 105 KB imaging runtime. The
runtime's measured 303-305 KB job arena does not fit the 8 KB reserve (R-24, R-28). The task
body therefore stops at `WAIT_CANON` and performs no platform call; the normal-context
display/input/storage binding is still R-23/R-26/R-30.

## 4. Evidence used, and what it is not

| Fact | Tag | Where |
|---|---|---|
| `AUTOEXEC.BIN` is a raw ARM binary loaded at `0x00800000`, execution at offset 0, no header/checksum | **SIBLING** | ML DIGIC II/4/5 developer notes and `Autoexec`/`Autoboot` pages |
| FAT16 boot markers are `EOS_DEVELOP` at 0x2B and `BOOTDISK` at 0x40 in the partition VBR | **SIBLING** | ML `src/bootflags.c`; 400plus |
| The 30D bootflag is `0xF8000004`; `EnableBootDisk`/`DisableBootDisk` do a block RMW | **`[RE]`** | `docs/CF_STARTUP_LOADING.md` §2.2 |
| The flag block is sector 0, 8 KB, shared with the update marker | **`[RE]`** | `docs/NORMAL_BOOT_FEASIBILITY.md` R9 |
| 1.0.4/1.0.5/1.0.6 carry no type-5 bootloader item | **`[RE]`** | `docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §2.2 |
| Canon's first task is `Startup` at `0xFF811328`; `usrRoot` path and `CreateTask` bounds | **`[RE]`** | `docs/LOADER_MECHANISMS_30D.md`, `docs/NORMAL_STARTUP_ALPHA.md` |
| Canon's code ends a firmware-update session only with MPU power-off | **`[RE]`** | `docs/VOLATILE_COEXISTENCE.md` §2-3 |
| What the 30D bootloader does with the flag, the markers, the load base or a bad main image | **UNKNOWN** | no bootloader bytes in any held image |

The new offline checks do **not** promote any sibling fact. They show that *if* the 30D
bootloader behaves as the sibling convention does, this image starts correctly. They cannot
show that it does.

### 4.1 The `0x00810000` question

`docs/LOADER_MECHANISMS_30D.md` §3.3 records a boot-glue dispatcher at `0xFF810408` that can
continue at `0xFF810004` or at a RAM image `0x00810000`, selected by a two-word header check
(`0xE3A00002` and `"Copy"`). That is **not** the autoload base: no code in the image writes
`0x00810000`, and the check is a fallback for a copied main-firmware image. The sibling
`AUTOEXEC.BIN` base is `0x00800000`, so this branch builds for that convention and keeps the
entry position-independent. The 30D value stays inside B-R1.

## 5. Supported CF loading: what Canon supports, and what this is

| CF mechanism | Canon-supported on the 30D? | Runs at normal power-on? | What it can do here |
|---|---|---|---|
| Firmware-update menu -> FIR | **Yes** (`[EXEC]` on this body) | No: the user starts it each session | Runs SL as a guest of the MPU-supervised flasher; no shooting coexistence |
| Bootflag + bootable card + `AUTOEXEC.BIN` | **No 30D documentation**; `[SIBLING]` only | Yes, once the flag is set | The autoload artifact in this branch |
| Card file read by the main firmware | No such path found (`[RE]` negative) | — | Closed negative (`docs/CF_STARTUP_LOADING.md` §2.1) |

So "supported CF loading" in the strict sense is the updater, and it is precisely the mode
that confines SL to the flasher. The normal-boot card is implementable but not supported by
30D evidence. This document does not call it supported.

One specific check on the trigger: the two flag routines are registered by name
(`"EnableBootDisk"` at `0xFF937358`, `"DisableBootDisk"` at `0xFF937368`, through the
registration call at `0xFFB1195C`), not called from the image's own code, and no stock menu
string or action names them. That is why the flag write needs a dedicated enabler rather than
a user-visible setting, and why this branch does not pretend the updater can be skipped.

## 6. What remains, in dependency order

| # | Prerequisite | Current evidence | What closes it |
|---|---|---|---|
| 1 | 30D bootloader marker / `AUTOEXEC` / fallback behaviour (**B-R1**, **B2**) | **UNKNOWN** / `[SIBLING]` | A read-only `ROM1` dump of `0xFFFF0000`-`0xFFFFFFFF` (or UART/fromutil), after a Stage-1 audit of the public dumper (`docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §5, on `master`). *2026-12-01:* the autoload path, marker offsets and flag consumer are now read by a route-A on-screen probe of Canon's own `0xF87F0000` window, built offline and awaiting M1 (`docs/BOOTLOADER_PROBE_30D.md`); the fallback still needs the full image |
| 2 | Bootflag write on this body | routine `[RE]`, effect never observed | M4: AC adapter/full battery, written recovery plan, explicit authorization; first persistent step |
| 3 | Backup of sector 0/1 and the ROM-manager stores (**B-R3**) | **BLOCKED** | The same read-only dump, hashed off-camera |
| 4 | Stock fallback with the flag set / `DisableBootDisk` | `[SIBLING]` / `[RE]` effect unobserved | Only observable after step 2; not claimed |
| 5 | MPU acknowledgement in a bootloader-started update (**B-R2**) | **UNKNOWN** | MPU-side observation; active probes are R-20/M4 |
| 6 | Resident-while-shooting evidence | **UNKNOWN**; this branch is `[EMU]` | A physical run after steps 1-2, with the acceptance criteria in `docs/RUNTIME_FAILURE_DIAGNOSIS.md` §11 |
| 7 | Normal-context display/input/storage adapter and RAM grant | open R-23/R-24/R-26/R-28/R-30 | A loader context and a measured grant; the card root `A:/SL/` must be provisioned |

Items 1 and 3 are the same read-only acquisition. Item 2 is the first irreversible step and
is not authorized by this branch. Until items 1-3 close, no artifact here can be called
deployable or supported.

## 7. RAM-only constraints and recovery gates

- The runtime writes no flash, NVRAM or bootflag; `tools/autoload_check.py` records zero
  writes to ROM/flash at every load base. The only writes are to the reserved RAM
  `[0x17E000,0x180000)` and Canon's own RAM.
- The 8 KB reserve is the top of the VxWorks pool, not a measured normal-operation grant. The
  pool shrinks from ~1.39 MB to ~1.38 MB; the imaging runtime's 303-305 KB job arena is not
  linked, and the 64 KB target remains unmeasured (R-24, R-28).
- No bootflag, no MPU message, no card write and no updater FIR is produced. The card image is
  written by the host builder to a file, never to a card by this branch.
- Recovery is unchanged: if the bootloader does not load the card, the body is stock; if the
  flag write is interrupted, sector 0 is at risk (R-18); no verified recovery exists for an
  unbootable modified image (R-22). The gate is not weakened to make the artifact pass.

## 8. Reproduce

```
# WSL, from the repository root
ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/autoload/check.sh
```

Result on 2026-12-01 (WSL Ubuntu, `arm-none-eabi-gcc` 13.2.1, Python 3.12.3, Unicorn 2.1.4,
Capstone 5.0.7; input `item1_MAIN_FIRMWARE.bin` sha256
`0eb3bf7f...88e3`):

- build: image 3,932 B binary, 5,704 B footprint (text+data+bss) of the 8,192 B reserve;
  `_start = 0x0017E000`, first word `0xEA00000E`.
- emulation: `base 0x00800000 / 0x00100000 / 0x0017C000 / 0x0017DE00 / 0x0017E000 / 0x00180000` all
  `ok (14 checks)`.
- controls: six payload mutations rejected at every base; two ROM mutations rejected at every
  base.
- card: 64 MiB image, 32 checks, 0 failed; 14/14 card mutations rejected.
- gate: `WITHHELD`; seven missing prerequisites listed; 7/7 gate controls behave as required.
- `RESULT: PASS (artifact deployable: False)`.

The existing checkers were also re-run on the same inputs: `tools/cf_startup_check.py`
PASS + 4/4 controls, `tools/loader_check.py` PASS 13 facts + 12/12 controls,
`tools/lifecycle_check.py` PASS + 5/5 controls. See `VERIFICATION.md`.

## 9. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The 30D addresses and task path are `[RE]`/`[EMU]`; the bootloader, load base and markers are labelled `[SIBLING]`/`UNKNOWN`, not presented as 30D facts |
| 2 | Firmware identities/addresses traced | **Pass.** The payload executes Canon 1.0.6 code at re-derived addresses; the image hash is recorded; the bootloader is explicitly absent |
| 3 | No carry-over from related models | **Pass.** `0x00800000` and the marker offsets are labelled sibling; the FIR base `0x00800030` is not reused as the autoload entry |
| 4 | Performance estimates measured or labelled | **Pass.** No timing is claimed; the RAM footprint is measured in the build, the normal-operation grant is labelled unmeasured |
| 5 | Reversibility / brick safety | **Pass.** Offline only; no flag/card/flash/MPU write; the artifact is inert without the M4 step |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The payload, Canon's `usrRoot`, first-task site, `CreateTask`, `Startup` and shooting wrappers are real code under Unicorn; the scheduler and imaging runtime are stubbed and named, so this is `[EMU]` |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]` and existing `[RE]`; no `[EXEC]`/`[FEAT]`/`[PHOTO]` |

## 10. Sources (public, consulted 2026-12-01)

- ML developer guide, "DryOS ... autoexec.bin ... always occurs at 0x80_0000":
  <https://github.com/reticulatedpines/magiclantern_simplified/blob/dev/developer_guide/03_00_architecture.md>
- ML wiki, "Autoexec" (raw ARM binary, `-Ttext=0x800000`, `_start`):
  <https://magiclantern.fandom.com/wiki/Autoexec>
- ML wiki, "Autoboot" (raw binary at `0x800000`, no header/checksum):
  <https://magiclantern.fandom.com/wiki/Autoboot>
- ML `src/bootflags.c` (`EOS_DEVELOP`/`BOOTDISK` at FAT16 0x2B/0x40, FAT32 0x47/0x5C):
  <https://github.com/reticulatedpines/magiclantern_simplified/blob/dev/src/bootflags.c>
- 400plus install notes (sibling bootflag/card practice):
  <https://github.com/400plus/400plus/wiki/Firmware-Hack-Installation>

These are sibling or general sources. None is 30D `[EXEC]`; the 30D bootloader is in no image
this project holds.
