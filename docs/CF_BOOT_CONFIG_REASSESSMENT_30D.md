# Normal operation with Canon's CF boot configuration: reassessment (30D, fw 1.0.6)

Prepared 2026-12-02 on `research/cf-boot-config-reassess` (worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/cf-boot-config-reassess`), from `cf7a033`. Offline
only: no camera execution, no CF card, flash, NVRAM, bootflag or MPU access, no persistent write
and no deployment. No release gate was relaxed; every gate was rerun (§9). Tags follow
`PROJECT_STATE.md`.

## 1. The revised requirement

| | Status |
|---|---|
| Enabling Canon's native CF boot configuration: bootflag `0xF8000004 = 0xFFFFFFFF`, the value Canon's own `EnableBootDisk` (`0xFF9373C8`) writes and the bootloader tests (BL9) | **Acceptable in principle** as the sole intentional persistent change |
| Replacing the main firmware, modifying the bootloader, changing calibration data | Prohibited |
| Silver Lantern itself | RAM-resident only |
| Persistent writes, deployment, relaxing gates during this assignment | Not authorized |

"In principle" is read strictly: the configuration may be the architecture's target, but the
write itself stays an M4 step that needs explicit authorization, and nothing here performs it.

## 2. Verdict

1. **Route B is the normal-operation architecture the revised requirement admits.** Route B is
   the bootflag plus a card marked `EOS_DEVELOP`/`BOOTDISK` plus `AUTOEXEC.BIN`. It changes one
   word in sector 0. It loads SL into RAM from the card at each power-on. It never writes the main
   image, the bootloader, sector 1 or the calibration stores. The other routes:
   - Route A (menu FIR) stays an updater-context path. It crosses R-62 on every launch.
   - Route C (modified main image) stays prohibited.
   - Route D (FIR warm restart) stays blocked (R-14).
2. **R-63 is resolved offline (option (a)).** The runtime now enters Canon's `usrInit` in the
   state Canon's own cold path has: the bootloader's c1 kept (PU, write-back caches, both TCMs),
   exactly the cold path's two MMIO writes, and the ROM's start type `0xC0000000`. The copies it
   makes are cleaned out of the D-cache before they run. `loader_contract_check` LC4 now reports
   every item MATCH except the two documented `usrInit` clone words. The new LC5 cache-coherence
   check passes, and so do 15/15 controls. New image: `ce81516a…3c2e`. Evidence is
   `[SRC]` `[EMU]`; camera confirmation waits for the first route-B `[EXEC]` (§7).
3. **The stock fallback is Canon's own path and keeps Canon's environment.** With the flag set
   and no marked card, stage 1 runs only the card check (mode 1) and then jumps to `0xFF810000`
   (BL3). Mode 1 makes no CP15 write, so the main firmware gets the same c1 as on a flag-clear
   boot. Its only emulated MMIO writes are in the GPIO block `0xC0220000` (LC6). Canon's main
   firmware has no reader of the flag. Neither mode 1 nor mode 6 writes flash or the card
   (BL7, BL11, DF5), so daily operation, with or without the card, adds no persistent write.
4. **R-62, reassessed independently, is confined to the configuration transition.**
   - If the flag already reads `-1`, which the zero-write D-FLAGS-0 decides, enabling needs no
     write at all.
   - Otherwise, enabling crosses two sector-0 erase windows: Canon's launch rewrite and the
     enabler's own block rewrite. Either can tear into the RAM-exec state, which has no Canon
     exit.
   - No erase-free enabler exists (§6.2).
   - Normal route-B operation adds no window.
   - Reverting has an erase-free design (§5.2) and a no-write option (§5.1).
5. **Recovery has one hard gap.** The RAM-exec tear can be exited only through a card-boot repair
   image. That image is route B's own loader running SL code that rewrites sector 0. It is not
   built, and its loader leg has never executed on this body (§5.3). B-R2 stays the unknown on
   every update-mode recovery.
6. **No physical step is authorized.** The ordered prerequisites are in §7.

## 3. The architecture, step by step (flag set)

| Step | Code | Persistent writes | Evidence |
|---|---|---|---|
| 1. Stage 1: clocks, SDRAM, PU regions, caches, TCMs, vectors; flag test | Canon bootloader, unchanged | none | BL3, BL12 `[RE]` `[EMU]` |
| 2. Mode 1 card check: CF power, MBR/VBR read | Canon | none (BL7) | BL4, LC6 |
| 3a. No marked card: mode 1 ends (`0x101CA8`: `[0xC0220084] = 0`, `[0xC0220088] = 0x40`), jump to `0xFF810000` | Canon | none | BL3, LC6 |
| 3b. Marked card: mode 6 zeroes RAM `0x1000`–`0xFFFFF`, reads `AUTOEXEC.BIN` through `0x10800000`, then the jump routine `0x10BBAC` copies the vectors to 0, clears V, invalidates the I- and D-cache and enters `0x00800000` | Canon | none (BL11, DF5) | BL5, BL11, LC1 |
| 4. SL entry: SVC/IRQ/FIQ off (no change), the cold path's two MMIO writes, relocation to `0x17E000`, D-clean, drain, I-invalidate, `sp = 0x1900` | `payload/autoload/entry.S` | none | LC4, LC5 |
| 5. ROM-word integrity check (refuses on mismatch), `.data` DMA copy by Canon's routine, `usrInit` clone with two changed words, D-clean + drain + I-invalidate, `usrInit(0xC0000000)` | `payload/runtime/boot.c` (`SL_NATIVE_ENTRY`) | none | LC4, LC5 |
| 6. Canon's `usrInit` → `usrRoot` (unchanged) → `Startup` → `ShootMain`/`MainCtrl`; then `sl_root` creates `SilverLantern` (prio 30, 4 KB); its first policy step is `WAIT_CANON` | Canon + `payload/startup/task.c` | none | `startup_lifecycle_emu` `[EMU]`, `autoload_check` |

What stays different from a stock boot, by design:

- the 8 KB reserve `[0x17E000, 0x180000)` taken from the VxWorks pool (R-24);
- the SL task;
- stage 2's leftovers: stage 2 itself at `0x100000`–`0x141BB0`, the zeroed low RAM, the loaded
  image at `0x800000`, the CF interface as the loader leaves it, and the CF lamp writes;
- on every flag-set boot, card or not: mode 1's GPIO writes and CF access.

The main firmware's bytes, the bootloader, sector 1, the calibration stores and the marker and
RAM-flag words are never written.

## 4. R-63 resolved: the reconciled entry

| Item | `cf7a033` (`15d6b55f…edf6`, 4,156 B) | Now (`ce81516a…3c2e`, 4,044 B) | Check |
|---|---|---|---|
| c1 | written `0x78`: PU, caches and TCM enables off for Canon's whole session | untouched: `0xC005107D`, as the loader hands it and the ROM keeps it | LC4 MATCH |
| TCM regions (c9) | rewritten with stage 1's values | untouched | LC4 MATCH |
| Mode | SVC, IRQ/FIQ off | same (the `msr` changes nothing under the contract) | LC4 MATCH |
| MMIO before `usrInit` | the ROM's 2 plus 18 extra (R-63): 17 × `0xFFFFFFFF` to `0xC020000C`–`0xC020010C` and `0xC0400004 \|= 2` | the ROM's 2, in its order | LC4 MATCH |
| Start type | 2 | `0xC0000000` | LC4 MATCH |
| Executing written code | caches off, so not needed | D-clean by line over the relocated image and over the clone, write-buffer drain, I-cache invalidate, before each runs | LC5 |
| `.data` DMA target | — | holds no D-cache line when Canon's DMA routine copies `.data` | LC5 |
| Footprint | 5,936 B | 5,824 B of the 8 KB reserve | `build.sh` |

**The cache operations are the ones this body uses.** Canon's bootloader carries the full
ARM946E-S set in stage 2. The jump routine uses three of them before entering any loaded image.

| Routine | Operation |
|---|---|
| `0x10BA4C` | invalidate I-cache |
| `0x10BA6C` | invalidate D-cache |
| `0x10BA8C` | clean D line by address |
| `0x10BACC` | clean and invalidate D line by address |
| `0x10BA98` | clean and invalidate the whole D-cache by index: 4 segments × `0x1000` in steps of `0x20` |

- Every address operation masks with `bic #0x1F`, which with the `0x20` stride gives 32-byte
  lines `[RE]`.
- Canon's main image has its own library of the same kind at `0xFFB2FE60`–`0xFFB2FF60`. It
  cleans by line (`0xFFB2FE90`) and drains the write buffer `c7, c10, 4` (`0xFFB2FE78`, and in the
  block `0xFF81017C` at `0xFF810188`).
- The meanings come from the ARM946E-S documentation `[DOC]`.
- RAM is cacheable and bufferable, so write-back (c2 = c3 = `0x30` for regions 4 and 5, BL12).
  That is why a copy has to be cleaned before it is executed.

**LC5 is a rule model, not a cache.**
- It tracks which 32-byte RAM lines the runtime reads and writes through the cacheable view, and
  which c7 operations it issues.
- It fails if an instruction is fetched from a line written since its last clean, drain and
  I-invalidate. It also fails if a dirty line is invalidated, or if the `.data` DMA target holds
  any line when the copy starts.
- The model starts empty, because the jump routine invalidates both caches (LC1).
- Its controls remove each operation in turn: the image clean, the I-invalidate, the drain and
  the clone clean. A further control moves the stack into the DMA target. Each one fails LC5.
- Unicorn itself has no cache. This is `[EMU]` for the runtime's code and `[DOC]` for the cache
  semantics.

**The dropped MMIO writes.** They came from the uncalled block `0xFF81017C`, which no Canon boot
path runs (LC2). What reaches the runtime instead is what stage 2 leaves behind:

- On its emulated paths, modes 1 and 6 write no interrupt-controller register.
- Stage 2 holds two literals in the `0xC020xxxx` block, plus `0xC022F000` at `0x107474` in the
  same CF driver pool:
  - `0xC0201000`, read as the IRQ number in its own dispatcher `0x103BC8`;
  - `0xC0203000`, used by the stubbed CF driver to write `[0xC0203054] = 4` at `0x1073E4`. The
    main firmware's driver references that register too (literal at `0xFFB63BFC`).
- The same driver code runs on Canon's own flag-set fallback before Canon's main firmware starts.
- What the removed writes meant stays unsourced. So does whether the 17 writes to the
  `0xC0200000` block could have kept the `.data` DMA routine's wait-for-interrupt (`0xFF810138`)
  from waking. R-14's established cause is the open MPU session, not these writes.

**Historical builds are untouched.** The reconciled path in `boot.c` is compiled only with
`SL_NATIVE_ENTRY`, which `payload/autoload/build.sh` passes. `payload/runtime` (`cf3c9c4d…`) and
`payload/startup` (`d8d0f7c9…`) build byte-identical to `cf7a033`.

**What R-63 still lacks:**
- camera execution of the reconciled entry;
- a measured boot against a stock boot;
- the state that the stubbed CF and FAT routines leave behind.

The old open question, whether any of Canon's 23 DTCM-window literals addresses the DTCM, no
longer matters for the runtime: the DTCM stays enabled as on a stock boot.

## 5. Stock fallback and recovery

### 5.1 The fallback ladder (flag set)

| Situation | What happens | Operator action | Writes | Evidence |
|---|---|---|---|---|
| No card, or a card without both markers | mode 1, then stock boot at `0xFF810000` with the flag-clear c1 | none | 0 | BL3, LC6 `[EMU]` |
| Marked card, no `AUTOEXEC.BIN` or no CF power | UART menu, blank LCD | remove the card, power-cycle (battery pull if the switch is not served) | 0 | BL11, DF5 `[EMU]` |
| Marked card, image refuses (a checked ROM word differs) | CF lamp double-blinks forever; Canon is never started. *Since 2026-12-02 (`docs/NATIVE_STARTUP_REVIEW_30D.md` D3) the route-B build holds the lamp lit instead* | remove the card, battery pull | 0 | `boot.c` `refuse()` `[SRC]`; LC8 `[EMU]` |
| Image or Canon hangs after entry | no response | battery pull, remove the card | 0 | RAM-resident by construction |
| Canon runs, SL task misbehaves | camera usable or not | power off, remove the card | 0 | as above |
| Official Canon update with the flag set | the update proceeds; update mode copies the flag, so the configuration survives | none | Canon's own 3 windows | BL6, DF3 |

The flag never has to be cleared to get a stock camera: removing the card is enough, and that is
Canon code with no write. With the flag left set, every power-on still runs the card check. Its
cost is unmeasured (R-76).

### 5.2 Reverting the configuration

| Way | Sector-0 erase windows | Status |
|---|---|---|
| Keep the flag and never insert a marked card | 0 | available; functionally stock (§5.1) |
| **Erase-free clear (design).** A dedicated `AUTOEXEC.BIN` uses stage 2's resident unlock-bypass program primitives (`0x1017CC` on, `0x1017BC` program, `0x1017F4` off; `[RE]`, BL6/DF1 model) to program the bootflag's two halfwords to 0. NOR programming only clears bits (`[DOC]`). A torn program leaves the word at `-1` (still enabled, repeat) or at some other value (cleared). Words 0, 2 and 3 and the rest of the sector are never touched | 0 (one program-only window whose every outcome is safe) | not built; calling conventions to trace; M4 |
| `DisableBootDisk` (main firmware) or the flasher's block RMW `0x8022A8` from a route-A FIR | 1 (plus 1 for the route-A launch) | R-62 class; avoid |

### 5.3 Recovery limitations

- **RAM-exec tear (any sector-0 erase).**
  - With a marked card inserted, stage 1 boots the card ahead of RAM execution (DF3). The only
    exit is therefore a card-boot repair image: it calls the resident `FLAG_WRITE(0)`
    (`0x103A50`) with stock words.
  - That image is not built. It is itself an M4 write with its own erase window.
  - Its tears fall into DF3's classes again. Each class either boots the repair card again
    (flag `-1` or RAM flag `≠ -1`), reaches update mode (B-R2), or boots stock. So a prepared
    repair card plus a Canon FIR card leave no outcome without a next step. The repair body and
    B-R2 stay unverified.
  - Route B's first `[EXEC]` would raise this exit's loader leg to `[EXEC]`. That is only
    possible before any write if the flag is already set (§7).
- **Update-mode states.** These need Canon's `30D00106.FIR` as the only FIR on the card and the
  MPU's acknowledgement (B-R2, unknown).
- **Main image that installs but does not boot.** Canon provides no way back (B-R5). Route B
  never writes the main image, so it cannot cause this.
- **Bootloader, sector 1, calibration and ROM-manager stores.** No tool exists. This
  architecture never writes them.
- **Diagnostics.** The CF lamp is the only output at the entry: blank-LCD outcomes print only to
  a UART this body does not expose.

## 6. R-62, independently reassessed

### 6.1 Rerun

- `dflags_check`: DF1–DF6 pass, 6/6 controls.
- `bootloader_check`: 12/12 checks and 12/12 controls, including BL7 (no automatic write in
  modes 1 and 6) and BL11.
- `lifecycle_check`: 9/9 controls.

The emulated facts behind R-62 stand:
- 11 flash operations per launch;
- the erase status is never read;
- the verify covers 8 of the 16 bytes;
- the RAM-exec outcome occurs only on erase-phase tears.

### 6.2 What the revised requirement changes

- **Every sector-0 rewrite carries the hazard, whoever runs it.**
  - Canon's launch `FLAG_WRITE(0)`.
  - The flasher's block RMW `0x8022A8`, used for the marker on updates and proposed as the
    enabler.
  - The main firmware's `EnableBootDisk`/`DisableBootDisk`, also a block RMW.
  - Enabling therefore has its own RAM-exec window, on top of the launch rewrite that reaches
    it.
- **No erase-free enabler exists.**
  - The flag must read `0xFFFFFFFF`, and NOR programming cannot set bits (`[DOC]`). The only
    exception is a word that already reads `-1` (D-FLAGS-0).
  - The one word that can be changed without an erase so that the card check opens is the RAM
    flag (`[0xF8000008] ≠ -1`). That makes every card-less power-on jump into undefined RAM
    (BL3), which is the hazardous state itself. Rejected.
- **Normal operation is outside R-62.** Modes 1 and 6 write no flash, statically (BL7) and
  emulated (DF5: 0 flash bus writes in 4 runs).

| Event | Sector-0 erase windows |
|---|---|
| Route-A session (each) | 1 |
| Official firmware update | 3 |
| D-FLAGS-0 | 0 |
| D-FLAGS | 1 |
| Enabler (route-A FIR + `0x8022A8` on the flag) | 2 |
| Route-B power-on, card or not | 0 |
| Erase-free clear (design) | 0 |
| `DisableBootDisk` from route B | 1 |
| Repair image (RAM-exec) | 1 |

### 6.3 Assessment

- R-62's severity stays 🟥 for every window: an erase-phase tear has no Canon exit.
- The revised architecture bounds the count. Route A crosses one window per session; route B
  crosses at most two, once, to enable.
- The window's length is unmeasured, and no datasheet value is cited. An AC adapter removes
  supply loss, but not a battery-door or contact interruption. The operator cannot abort the
  window once *Firmware update → OK* is pressed.
- Order matters:
  - If D-FLAGS-0 shows the flag set, route B can be validated with zero writes. The repair
    path's loader is then `[EXEC]` before any write is ever needed.
  - If the flag is clear, the enabler's two windows come first. Their worst outcome's only exit
    has never executed on this body.

## 7. Prerequisites for any future physical validation (none authorized here)

Each step is a separate decision and needs its own M1 review. The order is fixed:

1. **M1 review of the reconciled runtime** (`ce81516a…3c2e`):
   - this document's LC4/LC5/LC6 evidence;
   - the card image from `tools/autoload_card.py`;
   - operator steps.
2. **D-FLAGS-0.** Zero writes: a marked FAT16 card without `AUTOEXEC.BIN` at power-on
   (`docs/DFLAGS_REVIEW_30D.md` §4).
   - A blank LCD means the flag is set: go to step 4.
   - A stock boot means the flag is clear or the card was not accepted (one-sided).
3. **Only if the flag is clear: the enabler (M4).** It needs all of the following first:
   - explicit user authorization;
   - acceptance of the two R-62 windows (§6);
   - an AC adapter;
   - a Canon-FIR-only recovery card;
   - **the repair image built, emulated against the NOR model for every tear class, and
     M1-reviewed beforehand**;
   - a pre-write record of sector 0 if D-FLAGS was chosen.
4. **First route-B `[EXEC]`, in two stages:**
   - **(a) A passthrough `AUTOEXEC.BIN`** that only jumps to `0xFF810000`. *Revised
     2026-12-02 (`docs/NATIVE_STARTUP_REVIEW_30D.md` D5, §8 Q3): it first makes mode 1's exit
     writes (`0x101CA8`).* It checks the card
     path and Canon's boot from a mode-6 handoff with no SL runtime. Accept if the camera
     shoots with the card in and boots stock with the card out (the fallback edge).
   - **(b) The reconciled runtime at `WAIT_CANON`.** Accept if the camera shoots, the task
     starts (one CF-lamp blink), boot time is close to stock (measured), and the camera boots
     stock with the card out.
5. **Normal-context services before any alpha:**
   - display (R-26);
   - input names and JUMP (R-34, R-59);
   - RAM grant (R-24, R-28);
   - storage (R-23, R-29, R-30);
   - power switch (R-31);
   - capture notification (R-32).

   The release gate (R-40) and the autoload gate stay WITHHELD until their own criteria hold.

## 8. Remaining risks

| Risk | State after this assessment |
|---|---|
| R-62 launch rewrite | 🟥, open. Confined to the configuration transition. Enabling costs two windows unless the flag is already set |
| R-63 entry state | Reconciled `[SRC]` `[EMU]` (option (a)). Open until step 4(b) |
| R-76 bootflag-enabled configuration (new) | 🟨, open: per-boot card check, stubbed CF driver state, unauthenticated card boot, flag invisible in Canon's UI |
| B-R2 MPU acknowledgement | unknown; every update-mode recovery depends on it |
| B-R5 main image that does not boot | not reachable from this architecture (no main-image write) |
| R-14 warm restart | unchanged; not on this path (no MPU session is open on the card path, BL8) |
| R-24, R-26, R-34, R-59, R-23, R-29–R-32 | normal-context services, unchanged |

## 9. Reproduce (WSL) and results

```
OUT=<dir> bash payload/autoload/build.sh          # sl_autoload.bin ce81516a…3c2e
python3 -I tools/loader_contract_check.py <30D_F87F0000_64K.bin> --main <item1_MAIN_FIRMWARE.bin> \
    --payload <dir>/sl_autoload.bin --symbols <dir>/sl_autoload.syms
python3 -I tools/bootloader_check.py <image> --fir <30d00106.fir> --dec <30d106.dec> --main <main>
python3 -I tools/dflags_check.py <image> --fir <30d00106.fir>
python3 -I tools/lifecycle_check.py
ROM=<main> bash payload/autoload/check.sh
ROM=<main> bash payload/startup/check.sh
python3 -I tools/test_fir_release.py --official-fir <30d00106.fir> --official-dec <30d106.dec>
```

The inputs stay outside git and are those of `docs/DFLAGS_REVIEW_30D.md` §8. Environment: WSL
Ubuntu 24.04, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7, and arm-none-eabi-gcc 13.2.1
(13.2.rel1-2). The results are in `VERIFICATION.md` under "CF boot configuration reassessment".

`release/autoload/v0.1.0-alpha/GATE.json` measures an earlier payload (`11b78a43…`, 3,932 B),
which predates both `cf7a033` and this build. It is a record, not regenerated here. Its verdict
(`deployable: false`) is structural and unchanged. The gate run in §9 shows the gate still
withholds the new build.

## 10. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The jump routine, the cache routines, mode 1/6 side effects and the cold path come from this body's bootloader and the 1.0.6 main image. ARM946E-S cache semantics and NOR program/erase behaviour are `[DOC]`, labelled |
| 2 | Addresses traced | **Pass.** New addresses are in `RESEARCH.md` §4s and are checked by LC1/LC6 |
| 3 | Related-model carry-over | **Pass.** None |
| 4 | Performance | **Pass.** No timing claim. Boot-time cost of the card check and of the runtime is unmeasured |
| 5 | Reversibility and brick safety | **Pass.** Nothing ran on a camera, nothing was written. The architecture's only persistent change is the flag. Its write and every repair are M4 steps, described and not performed. R-62's windows are counted |
| 6 | Real behaviour, controls | **Pass, scoped.** The built image and Canon's real code run in emulation. Every new check has controls (15/15 as declared). LC5 is a rule model, LC6 stubs CF/FAT, so the result is `[EMU]` |
| 7 | Tags | **Pass.** `[SRC]` `[EMU]` `[RE]` `[HOST]` `[DOC]`. No new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

## 11. Limits

- Unicorn models no cache, TCM, protection fault, DMA or CF controller. LC5 checks the rules the
  code follows, not what the hardware does with them.
- The CF, FAT and DMA routines are stubbed in LC6 and in the runtime path. Their register effects
  are not observed.
- Static scans follow direct branches and literal pools. Addresses formed arithmetically (as
  stage 2's GPIO block is) are found only by emulation.
- The erase-free clear and the repair image are designs. Neither is built or emulated.
