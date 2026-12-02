# D-FLAGS review, R-62, and the route-B runtime against the loader contract (30D, fw 1.0.6)

Prepared 2026-12-02 on `research/bootloader-image-assessment-5b7e` (worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/bootloader-image-assessment-5b7e`), from `543d1a1`.
Offline only. There was no camera execution, no CF card, flash, NVRAM, bootflag or MPU access,
no persistent configuration change and no deployment. No release gate was edited; the gates
were rerun (§8). Tags follow `PROJECT_STATE.md`.

This is an independent review of `docs/BOOTLOADER_ASSESSMENT_30D.md` §5.1, §6 and §7.2–§8 at
`543d1a1`. It covers the proposed diagnostic D-FLAGS, risk R-62 (the bootloader rewrites sector 0
on every menu launch), whether a read-only alternative exists, and how the route-B runtime
(`payload/autoload`, `payload/runtime/boot.c`) compares with the native loader contract. Three
offline tools carry the evidence:

| Tool | Checks | What runs |
|---|---|---|
| `tools/dflags_check.py` (new) | DF1–DF6, 6 controls | Canon's bootloader code (this body's image) in Unicorn, with a command-level model of the NOR flash in place of the flag-sector stubs; power loss injected at every flash operation |
| `tools/loader_contract_check.py` (new) | LC1–LC4, 6 controls | Canon's bootloader, Canon's main firmware 1.0.6 and the built `AUTOEXEC.BIN`, each run up to `usrInit` with a register-level CP15 model |
| `tools/lifecycle_check.py` (updated) | 9 positive assertions, 9 controls | the recovery state machine, now with the tear outcomes DF3 found |

## 1. Verdict

1. **R-62 is confirmed and is worse than recorded.** Every menu launch runs `FLAG_WRITE(0)`:
   it erases sector 0 and programs back 16 bytes, before any screen, CF power or FIR access
   (DF1). The erase status is never checked. The verify compares 8 of the 16 bytes, and mode 5
   ignores the result (DF2). The register's statement that "a power loss leaves sector 0 erased
   … no state is a brick" holds only if the power loss happens after the erase completes. A
   power loss during the erase can also leave the RAM-exec flag `[0xF8000008] ≠ -1` (DF3). After
   that, every power-on without a startup card jumps to `0x00800000` before the update-marker
   test, so Canon's update mode and its FIR can no longer be reached (BL3, DF3). Canon provides
   no way back from that state. The only exit is a card-boot image that rewrites sector 0, and
   no such image exists (§3).
2. **No fully read-only route gives D-FLAGS's data.** Every FIR load follows the unconditional
   rewrite, and the only write-free loader (mode 6) loads only `AUTOEXEC.BIN` (DF6). A
   **zero-write partial check, D-FLAGS-0**, exists. It answers AC8, the only decision-relevant
   unknown, if the trigger is already set, and it is one-sided if not (§4). Do it first.
3. **The acceptance criteria test less than they claim** (DF4):
   - AC5 and AC6 pass for every possible pre-launch state, because the launch itself makes
     them true. They confirm that the traced rewrite happens on hardware; they do not show the
     body's state.
   - AC3, AC4 and AC7 follow from facts already observed.
   - AC2's second launch doubles the R-62 exposure for no new information.
   - A revised criteria set is in §5.
4. **The runtime's entry state diverges from Canon's own boot.** Measured at `usrInit`, the
   route-B runtime differs from the cold path that the bootloader's contract feeds (LC4) in
   three ways:
   - It writes `c1 = 0x78`, which turns off the protection unit, both caches and both TCMs.
   - It adds 18 MMIO writes.
   - It passes start type 2 where the ROM passes `0xC0000000`.

   Canon's main firmware never sets up the protection unit itself. It records the PU state at
   `mmuLibInit` and enables caches only while the PU is on (LC3). Under SL's runtime, Canon's
   operating system therefore runs with the PU, both caches and both TCMs off for the whole
   session `[RE]` `[EMU]`. The performance and timing effect is unmeasured. The start-type
   difference has no effect on route B (LC4, emulated). Nothing in the runtime was changed
   (§6.4).
5. **Gates.** No gate code was edited. The autoload gate and the FIR release gate stay
   **WITHHELD**. Two gate models disagree with the contract (§6.3), but neither verdict changes.
   Both are recorded for a separately reviewed change.

## 2. The launch rewrite (R-62), reviewed `[RE]` `[EMU]`

Canon's mode 5 runs `FLAG_READ(0)`, then `str -1 → +0xC`, then `FLAG_WRITE(0)` at
`0x1000E0`–`0x1000F8`, with no branch in between (DF6). `FLAG_WRITE` was executed against a NOR
model that follows the AMD/JEDEC command set the code issues: unlock `0x555/0x2AA`, sector erase
`0x80/0x30`, unlock bypass `0x20`, program `0xA0`, bypass reset `0x90/0x00`.

| Fact | Evidence |
|---|---|
| 11 flash operations per launch, in this order: erase sector 0, bypass on, 8 halfword programs, bypass off. All of them come before screen 0, CF power, the FIR directory and the loader, for each of 4 pre-states | DF1 |
| Words 0–2 are programmed back as read. Word 3 is forced to `-1`. `0xF8000010`–`0xF8001FFF` stays erased | DF1, DF4 |
| The erase status (DQ5/DQ7) is not read after `0x101740` | DF2 (`0x103A7C`) |
| The verify compares `r2 = r8 = 8` bytes (`0x103ACC`), so a miss in bytes 8–15 (words 2, 3) goes unnoticed: emulated for word 2, `FLAG_WRITE` returns 0. A miss in word 0 is reported (returns 1) | DF2, emulated silent programming miss |
| Mode 5 ignores `FLAG_WRITE`'s result and continues to screen 0 either way | DF2 |
| Update mode copies the RAM-exec word: a launch from `[+8] = 0` keeps it 0 | DF3 |

**Tear model.** The NOR model applies each operation at once. A power loss is injected at every
operation and the resulting sector is fed into Canon's stage-1 decision (`blc.stage1`), with an
unmarked and a marked card:

- **During a program or bypass step.** Halfword k is left either not programmed or programmed;
  bypass steps leave memory as it was. Outcomes: UPDATE, STOCK or FLAGGED_STOCK.
- **During the erase.** The model enumerates all 8 classes: each of words 0–2 equal to `-1` or
  not. A NOR chip with an embedded erase algorithm programs every cell to 0 before it erases
  (`[DOC]`, AMD/Fujitsu family behaviour, not measured on this part), so an interrupted erase
  can leave a word at 0. Outcomes: UPDATE, STOCK, FLAGGED_STOCK, **RAM_EXEC**.
- **RAM_EXEC** occurs exactly when `[0xF8000008] ≠ -1` and no startup card is inserted. With a
  marked card the same state boots the card (CARD_BOOT).
- The window's length is unmeasured. On NOR flash, a sector erase takes much longer than eight
  halfword programs (`[DOC]`, family behaviour), so most of the window is the erase.

**Corrected recovery table** (replaces the "Sector 0 torn" row of the assessment's §6):

| Sector 0 after the tear | Next power-on | Way back | Evidence |
|---|---|---|---|
| Fully erased (all `-1`) | card check, then update mode (marker) | Canon's FIR as the only FIR on the card; needs B-R2 (MPU acknowledgement) | `[RE]` `[EMU]` BL3, BL6, DF3 |
| Program-phase tear, marker `-1` | update mode | as above | DF3 |
| Program- or erase-phase tear, marker and RAM flag clear, bootflag `-1` | FLAGGED_STOCK: card check fails, stock boot | none needed. The bootflag stays `-1` (every later rewrite copies it); a marked card would now boot | DF3, BL9 |
| Tear that leaves words 0–2 at their old values | STOCK | none needed | DF3 |
| **Erase-phase tear, `[+8] ≠ -1`** | **RAM_EXEC**: stage 1 jumps to `0x00800000` (undefined RAM) on every power-on without a startup card. The marker test comes after it, so update mode is unreachable | **No Canon path.** A marked card with an `AUTOEXEC.BIN` that restores sector 0 (for example by calling the resident `FLAG_WRITE` `0x103A50` with stock words) is `PREDICTED` to run (modes 1, 6 open on `[+8] ≠ -1`), but it is **not built and never run**. Battery pull and Canon FIRs do not help. Hardware-level UART or strap access is outside the operator's means | `[RE]` `[EMU]` BL3, DF3; `[DOC]` for the erase behaviour |

`tools/lifecycle_check.py` now models these tear outcomes. Every flash-writing state, including
the bootloader's launch and update writes, tears to SECTOR0_TORN, SECTOR0_RAMEXEC, FLAGGED_OFF
or STOCK:

- Routes A and B both get stuck states SECTOR0_TORN and SECTOR0_RAMEXEC.
- SECTOR0_RAMEXEC has no edge to update mode. Its only exit is the repair-image edge
  (`UNKNOWN`).
- One control removes that edge: the state then has "no path at any evidence level", which
  makes it a brick in all but name.
- Another control restores the 543d1a1 erased-only model: SECTOR0_RAMEXEC then disappears.

One limitation of the model: its cheapest-path search may treat a second power loss during a
repair write as an `RE` edge back to STOCK. This is an artefact of how power loss is modelled,
not a recovery procedure.

**Consequence.** Every route-A run, every official update and every proposed D-FLAGS launch
crosses this window. A power loss inside the erase can leave the camera unbootable until an
SL-built repair image exists. Under AGENTS.md M4 ("flashes persistent state"), the launch
rewrite is a flash write of persistent state even though Canon's code performs it. Past route-A
runs crossed it without that being recognised. This review recommends that any further route-A
launch, D-FLAGS included, be an explicit operator decision that accepts R-62 as corrected here.
This is a recommendation; no gate was changed.

## 3. Repair path for the RAM-exec state (not built)

DF3 and BL3/BL11 show what a repair would need:

1. The `[+8] ≠ -1` state opens the card check exactly as the bootflag does.
2. With a FAT12/16 card carrying `EOS_DEVELOP`/`BOOTDISK`, mode 6 loads `AUTOEXEC.BIN` and
   enters it, with no flash write (BL7, BL11).
3. The image would have to rewrite sector 0 to the stock words (marker 0, bootflag as before, RAM
   flag `-1`, `+0xC` `-1`). Stage 2's `FLAG_WRITE` is still resident at `0x103A50` when
   `AUTOEXEC.BIN` runs (stage 2 holds `0x100000`–`0x141BB0`, §5.3 of the assessment).

That image would itself be an M4 item (a flash write, with its own tear window). It is listed so
that R-62's exposure can be judged, not as a plan.

## 4. Is there an entirely read-only alternative?

**For the full D-FLAGS data (all four words, the rest of the sector, the board ID): no, on current
evidence.**

- Every FIR load is reached only through mode 5, after the unconditional rewrite at
  `0x1000F8`. The loader `0x101FD8` is called from exactly four places (`0x1001D8`,
  `0x100214`, `0x10029C`, `0x10105C`). Mode 6 loads only `"AUTOEXEC.BIN"`. `0x10105C` belongs to
  a mode stage 1 never passes (DF6).
- The main firmware has no loader for SL code without a FIR (route C is rejected), and Canon's UI
  does not show these words.
- The UART menus need hardware access.

**D-FLAGS-0: a zero-write check of the decision-relevant word (recommended first).** It uses a
FAT16 card with the `EOS_DEVELOP`/`BOOTDISK` markers and no `AUTOEXEC.BIN`, inserted at power-on.
DF5 runs Canon's stage 1 and stage 2 end to end, with flash and card writes monitored:

| Hidden state | Observable | Writes |
|---|---|---|
| bootflag `-1`, marked card, no `AUTOEXEC.BIN` | modes 1, 6 → UART menu, **blank LCD** | 0 flash, 0 card |
| bootflag clear, marked card | stock boot; the bootloader never reads the card | 0, 0 |
| bootflag `-1`, card markers not recognised | stock boot (**same observable** as flag clear) | 0, 0 |
| bootflag `-1`, marked card, `AUTOEXEC.BIN` present | the image is entered (not part of D-FLAGS-0) | 0, 0 |

- **Reading the result.** The camera boots stock 1.0.6 without the card, so `[+8] = -1` and the
  marker is clear. A blank LCD therefore means the bootflag is `-1`. A stock boot means the flag
  is clear, *or* this body did not accept the card's markers. BL4's acceptance of the project's
  card image is `[EMU]`, not `[EXEC]`, so this outcome is one-sided.
- **Recovery.** Nothing is written. Remove the card and power-cycle; if the power switch is not
  served from the UART menu (the bootloader sends nothing to the MPU, BL8), pull the battery.
  Both return to the pre-test state. The main firmware may write to the card's file system on a
  stock boot, so use a dedicated card.
- **What it gives.**
  - Blank LCD: route B's trigger is already armed. No M4 enabler is needed, and a write-free
    `AUTOEXEC.BIN` readout (mode 6, no flash write: BL7, BL11) can then read all of D-FLAGS's
    data with no launch rewrite at all. Mode 6 sets no LCD screen, so that readout needs its own
    output channel, for example the CF lamp `0xC02200A0` (`[EXEC]` as an output). Not built.
  - Stock boot: the flag is most likely clear, and route B needs the M4 enabler regardless. The
    remaining D-FLAGS data (AC6, AC7) then matter only as a pre-write record. The enabler is a
    route-A launch, so it crosses R-62 anyway.
- **Status.** A design. It needs its own M1 review (card image without `AUTOEXEC.BIN`, operator
  steps) before any physical test. Nothing was built.

## 5. Acceptance criteria, reviewed (DF4)

| # | 543d1a1 | Finding | Revised |
|---|---|---|---|
| AC0 | — | preconditions were spread across §7.3 | **New.** AC adapter or full battery. A recovery card holding only Canon's `30D00106.FIR`. D-FLAGS as the only FIR on its card (BL6 loads the highest name; one bad checksum stops the search). The operator has accepted R-62 as corrected in §2. D-FLAGS-0 done first |
| AC1 | static audit | sound | unchanged |
| AC2 | identical values on two launches | each launch is a further R-62 crossing; the second adds nothing the first cannot show | **One launch.** Read every word twice in the session, show both, require equality |
| AC3 | `[+0] ≠ -1` | holds in every pre-state that boots stock (8/8), and route A starts from a stock boot. It cannot fail unless the model is wrong | keep as a consistency check, not as evidence |
| AC4 | `[+8] = -1` | as AC3 | as AC3 |
| AC5 | `[+0xC] = -1` | true for all 32 pre-states: the launch writes it | **reclassified:** hardware confirmation that the traced rewrite ran |
| AC6 | USED `0000`, CRC-32 `4D1AFB06` | true for all 32 pre-states, including one with a non-erased rest: the launch erases it. A pass shows what is left *now* (16 bytes to back up), not what existed before the first rewrite | **reclassified** as AC5. A failure falsifies BL6/DF1 and means stop |
| AC7 | board ID ∈ {`-1`, `0x234`, `0x80000234`} | exactly the set on which Canon's 1.0.6 FIR is accepted (BL5), and 1.0.6 was accepted on this body `[EXEC]` | consistency check |
| AC8 | bootflag recorded | the only body-specific unknown | answered first by D-FLAGS-0, where its result is decisive |
| AC9 | power switch ends the session | sound | unchanged |

## 6. The route-B runtime against the native loader contract (LC1–LC4)

**The contract** (`docs/BOOTLOADER_ASSESSMENT_30D.md` §5.3; BL10–BL12):

- Stage 1 sets `c1 = 0xC005107D`: PU, D-cache, I-cache, DTCM and ITCM on, V = 0. The value is
  composed from the c1 writes at `0xFFFF1E04` and `0xFFFF015C`–`0xFFFF01B0`.
- Stage 2's automatic paths change only `c1.V` and run cache maintenance.
- On a stock boot, stage 1 jumps straight to `0xFF810000`.
- In mode 6, the built `AUTOEXEC.BIN` (4,156 B, SHA-256 `15d6b55f…edf6`) is entered at
  `0x00800000` with `r0 = 0`, `r1 = 0x00800000`, `lr = 0x10BBE4`, `sp = 0x40000D4C` (DTCM),
  SVC, IRQ/FIQ off (LC1).

### 6.1 Canon's own path (LC2, LC3)

- **Cold path, `0xFF810000 → usrInit 0xFF810B6C`** (executed):
  - no CP15 operation at all;
  - exactly two MMIO writes, `[0xC0400008] = 0x430005` and `[0xC0000010] = 0xD9C50000`;
  - `sp = 0x1900`, `fp = 0`;
  - `.data` copied by the DMA routine `0xFF8100BC(0xFFB58FD0, 0x1900, 0x357C words)`. That
    routine's only CP15 operation is `mcr p15, 0, r0, c15, c8, 2` at `0xFF810138`, the
    ARM946E-S wait-for-interrupt (`[DOC]`).
  - **`r0 = 0xC0000000`, not 2.** The `mov r0, #2` at `0xFF810000` is overwritten by the IO
    base at `0xFF810054`/`0xFF810060`, and `0xFF81008C` passes it on. This corrects
    `HARDWARE_MAP.md` ("`usrInit 0xFF810B6C(2)`") and the comment in
    `payload/runtime/boot.c`.
- **The block `entry.S` transcribes (`0xFF81017C`–`0xFF810254`)** has no branch or literal
  reference anywhere in the image. Canon's own restart routine at `0xFF810408` (`sysToMonitor`;
  VxWorks names here and below are inferred from behaviour) calls `vmEnable(FALSE)`. It then
  jumps to `0xFF810004` when the ROM header matches, otherwise to `0xFF810000`, and both lead to
  the same cold path at `0xFF810054`. (The block ends `sub sp, pc, #0xD4; mov r0, #2; b usrInit`.
  That is VxWorks' `sysInit` pattern, the entry of a downloaded RAM image. This identification
  is an inference.)
- **Canon never sets up the protection unit** (static):
  - Of the 7 `mcr c1` sites, one sets bit 0 (`0xFFB30178` in `0xFFB3016C`). Two take it from
    an operand: the RMW `0xFFB2D228`, installed at `[0xE298]`, and `0xFFB2D250`, which nothing
    references.
  - `0xFFB3016C` is called only from the restore at `0xFFB56BC8` (if `[0x25334] ≠ 0`) and
    from `vmArchEnable`'s TRUE branch (`0xFFB56E90`).
  - `[0xE298]` is called only from `vmArchEnable`'s TRUE branch (`0xFFB56E78`) and from
    `cacheEnable` (`0xFFB580E8`). The `cacheEnable` call sits behind the PU test `0xFFB57B94`,
    which is `[0xE294]() & 1`, with `[0xE294] = 0xFFB2D214 = mrc c1`.
  - `[0x25334]` is a .bss word. It is written only by `mmuLibInit` (`0xFFB56FEC`, c1 & 1) and
    by `vmArchEnable` (`0xFFB56EE8`).
  - `vmArchEnable` `0xFFB56E28` is reached only through the mmuLib table (`.data 0xEDAC` →
    `0x26C0C`) from `vmEnable` `0xFFB3E858`. That function is installed at `vmLibInfo+0x14`
    (`0xEA40`), whose only reader is `sysToMonitor`, with `r0 = 0` (`0xFF810430`).
- **Emulated** `mmuLibInit(0x1000)`, then `cacheEnable(DATA)` and `cacheEnable(INSTRUCTION)`,
  on Canon's code:
  - c1 = `0x78`: flag 0. Neither call writes c1. The caches are recorded only in the shadow
    `0xEEBC` (`0x100C`), and `cacheDataEnabled` stays 0.
  - c1 = `0xC005107D` (stock): flag 1.
  - c1 = `0x79` (control: PU on, caches off): flag 1, and c1 becomes `0x107D`. The gate is
    real.

### 6.2 Reconciliation at `usrInit` (LC4)

The built image ran in emulation from LC1's entry state to the moment it calls its `usrInit`
clone. Its state there is compared with LC2's state at ROM `usrInit`:

| Item | Canon cold path | SL runtime | Verdict |
|---|---|---|---|
| Entry | — | offset 0 at `0x00800000` (`b sl_entry`), as the contract enters it | MATCH |
| Mode | SVC, IRQ/FIQ off | same | MATCH |
| Start type `r0` | `0xC0000000` | 2 | **DIVERGES**, no effect on route B: the only reader, `0xFF8105A8` (bootline set-up, called from `usrRoot`), tests bit 1. With `[0x1000] = 0`, as mode 6 leaves it, both values take the default branch `0xFF8105E4`; a non-empty bootline is kept under the ROM value only (emulated). This assumes nothing writes `[0x1000]` before `usrRoot`. The same holds for both paths, since both start their stack at `0x1900` (8 B apart) |
| Stack | `0x1900` | `0x18F8` (the `sl_boot_c` frame) | MATCH |
| `.data` copy | DMA routine `(0xFFB58FD0, 0x1900, 0x357C)` | the same call | MATCH |
| **c1** | `0xC005107D` (inherited) | **`0x78`** | **DIVERGES**: PU, I/D caches and TCM enables off; by LC3 they stay off for the session |
| TCM regions (c9) | DTCM `0x40000006`, ITCM `6` | the same values written | MATCH (regions only; the enables are in c1) |
| MMIO before `usrInit` | 2 writes | the same 2, plus `0xC020000C`–`0xC020010C` (17 × `0xFFFFFFFF`, interrupt masks), `0xC0400004 \|= 2` with a delay loop, and a repeated `0xC0400008` | **DIVERGES**: these come from the `0xFF81017C` block, which no Canon path runs. The meaning of `0xC0400004` bit 1 is unsourced |
| `usrInit` | ROM `0xFF810B6C` | RAM clone at `0x17F040`: 16 branches retargeted to the same ROM targets; `0xFF810C0C` `mov r3, r0` → `sub r3, r0, #0x2000`; literal `0xFF810C60` `usrRoot` → `sl_root` | BY DESIGN |
| Memory | — | image `[0x17E000, 0x17F734)` inside the 8 KB reserve below `sysMemTop` `0x180000`; no overlap with stage 2 `[0x100000, 0x141BB0)` or the load `[0x800000, 0x80103C)` | MATCH |

**What the c1 divergence means.** `543d1a1` §8 called the `c1 = 0x78` replay safe, and for the
image's own start it is: the image was written through the uncached view, both caches were
invalidated before the jump, and the clone is executed with caches off. But the replay also
decides Canon's state for the whole session:

- Canon's OS runs with no cache, no PU and no TCM. On the stock cold path the same code runs with
  all three on, inherited from stage 1.
- The cost in speed and timing is **unmeasured**. Any figure would be an estimate.
- Canon's main image holds 23 literal words inside the DTCM window `0x40000000`–`0x40000FFF`.
  19 are exactly `0x40000000`, usable as a base or as a mask. Four are other values:
  `0xFF8DBD9C` → `0x40000BF0`, `0xFF8DBDC0` → `0x40000B00`, `0xFF8EF94C` → `0x40000F0F` and
  `0xFF90A1F4` → `0x400000E0`. Whether any of them addresses the DTCM, which is disabled under
  the runtime, is **unknown**. No user was traced.
- The same replay ran in the failed warm-restart builds of R-14. The established cause there is
  the open MPU session (C1). Uncached execution is an additional, uncontrolled difference in
  those runs, not a demonstrated cause.

### 6.3 Gate models that disagree with the contract (no gate changed)

- `tools/transition_audit.py` starts every FIR it emulates with `c1 = 0`. Under the contract a
  FIR receives `0xC005107D` (§5.3). Rule C ("I/D cache and PU off at boot entry") demands the
  state of the `0xFF81017C` block, while the stock cold entry itself has PU and caches on. Rule C
  is evaluated only for builds that already fail rules S and H, so no verdict changes.
- `tools/startup_lifecycle_emu.py` executes every CP15 operation as a no-op, so it cannot see
  the cache or PU state; its results make no claim about it.
- `tools/autoload_check.py` has no CP15 criterion, and its gate stays WITHHELD.

### 6.4 What a reconciled runtime would need (not done here)

Matching the stock state at `usrInit` means:

1. keeping stage 1's c1 instead of writing `0x78`;
2. cleaning the D-cache and invalidating the I-cache over the relocated image and the clone
   before executing them (ARM946E-S c7 operations, `[DOC]`);
3. leaving the `.data` DMA target without stale lines;
4. dropping the 18 extra MMIO writes;
5. passing `0xC0000000` as the start type, or keeping 2 with the bootline argument above.

That is a payload change, a new build hash and a new M1 review. It is logged as R-63 and not made
here. The payload, its hash `15d6b55f…edf6` and every gate are unchanged.

*Done 2026-12-02 (`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §4).* Items 1–5 are implemented, with
start type `0xC0000000`. The new image is `ce81516a…3c2e`. `loader_contract_check` LC4 now expects
MATCH everywhere except `usrInit`, and the new LC5/LC6 checks pass, with 15/15 controls. The M1
review is still open.

## 7. Recommended order (none of it authorized here)

1. **D-FLAGS-0** (zero writes; M1 review first). It decides whether the route-B trigger is armed.
2. If armed: design a write-free `AUTOEXEC.BIN` readout of sector 0 and the board ID (mode 6, no
   launch rewrite), with an output channel. D-FLAGS (route A) is then not needed.
3. If not armed: D-FLAGS with the revised criteria (§5), as an explicit R-62-accepting decision,
   or go straight to the M4 enabler with its own recovery plan. Both cross the same window.
4. Before any route-B `[EXEC]`: decide R-63. Either reconcile the entry state (§6.4) or measure
   the uncached session and accept it. *2026-12-02:* reconciled offline. The full ordered
   prerequisites, including the repair image before any enabler, are in
   `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §7.

## 8. Reproduce (WSL) and results

```
python3 -I tools/dflags_check.py <30D_F87F0000_64K.bin> --fir <30d00106.fir>
python3 -I tools/lifecycle_check.py
OUT=/tmp/sl_autoload bash payload/autoload/build.sh
python3 -I tools/loader_contract_check.py <30D_F87F0000_64K.bin> --main <item1_MAIN_FIRMWARE.bin> \
    --payload /tmp/sl_autoload/sl_autoload.bin --symbols /tmp/sl_autoload/sl_autoload.syms
```

Environment: WSL Ubuntu, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7, arm-none-eabi-gcc 13.2.1
(13.2.rel1-2). Inputs stay outside git:

- bootloader window `8b0ec62d…1080e`;
- `30d00106.fir` `1108426e…`;
- `item1_MAIN_FIRMWARE.bin` `0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3`.

| Run | Result |
|---|---|
| `dflags_check` | DF1–DF6 PASS. Controls: `no-erase` trips DF1–DF4 (all four rest on the erase); `verify-16-bytes` DF2; `no-ram-exec` DF3, DF4; `no-plus-c` DF4; `marker-offset` DF5; `autoexec-fir` DF5, DF6. Each trips exactly its declared set. `RESULT: PASS`, about 6 s |
| `lifecycle_check` | `positive: PASS`, 9/9 controls (two new: the erased-only tear model never reaches SECTOR0_RAMEXEC; without the repair edge, SECTOR0_RAMEXEC has no path at any evidence level) |
| `loader_contract_check` | LC1–LC4 PASS. Controls: `entry-keeps-c1` LC4, `vmenable-true` LC3, `cold-path-cp15` LC2, `cache-gate-removed` LC3, `bootline-zero-kept` LC4, `stage1-pu-map` LC1. `RESULT: PASS`, about 17 s |
| `bootloader_check` (unchanged) | `positive: PASS`, 12/12 controls isolated, `RESULT: PASS` |
| `payload/autoload/check.sh` (unchanged gate) | self-test 14/14, 7/7 gate controls; **gate: WITHHELD**; `RESULT: PASS (artifact deployable: False)`. Rebuilt `sl_autoload.bin` = `15d6b55f251e8dee5f592fc0cb7eb88a5a47bc5e51eac2ea0943f8cdee65edf6`, identical across two builds |
| `tools/test_fir_release.py` (unchanged gate) | exit 0, 25 controls behaved, "all FIR release controls behaved as required" |

## 9. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every code fact comes from this body's bootloader or the 1.0.6 main image. The NOR erase behaviour (pre-programming, indeterminate tear) and the c1/c9 bit meanings are `[DOC]` family or ARM documentation, labelled as such |
| 2 | Addresses traced | **Pass.** Each address is re-derived by a named check and listed in `RESEARCH.md` §4r |
| 3 | Related-model carry-over | **Pass.** None |
| 4 | Performance | **Pass.** No timing claim. The R-62 window and the uncached-session cost are stated as unmeasured |
| 5 | Reversibility and brick safety | **Pass, with a correction.** Nothing ran on a camera. The review withdraws "no state is a brick" for R-62 and records the RAM-exec state. D-FLAGS-0 writes nothing; D-FLAGS and any route-A launch are flagged as R-62-accepting decisions |
| 6 | Real behaviour, controls | **Pass, scoped.** Canon's real code runs in emulation; the NOR model, the CP15 model, the DMA stub and plain-memory MMIO are stated boundaries. That is `[EMU]`, not `[EXEC]`. 6/6, 9/9 and 6/6 controls; the reruns of the existing gates have their own controls |
| 7 | Tags | **Pass.** `[RE]` `[EMU]` `[SRC]` `[HOST]` `[DOC]`. No new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

## 10. Limits

- The flash model applies operations at once. Erase-phase tears are enumerated over the
  decision-relevant classes, not simulated. The NOR part is identified only by Canon's driver
  name (`Install_mbm29dl64df`, `[RE]`).
- The CP15 model holds register values only: no protection faults, no cache and no TCM. The
  emulated `mmuLibInit`/`cacheEnable` runs therefore show which c1 writes Canon makes, not what
  the hardware then does.
- The static scans follow direct branches, literal pools and literal-based loads and stores. A
  pointer formed any other way would be missed.
- The `.data` DMA routine is stubbed in both paths (it waits for a DMA interrupt). MMIO is plain
  memory, so `0xC0400004 |= 2` shows as `= 2`.
- D-FLAGS-0's one-sidedness rests on BL4 being `[EMU]`.
