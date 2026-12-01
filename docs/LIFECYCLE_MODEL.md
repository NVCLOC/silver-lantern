# Synthetic firmware lifecycle model (persistent install, route B)

Prepared 2026-12-01 on `platform/persistent-cfw`. **`[HOST]` only.** The model runs on a PC
against mock storage and simulated interfaces. It reads no firmware image, names no patch
location, and writes nothing to a camera, card or flash. Nothing here is evidence of camera
behaviour. Each 30D behaviour the model depends on is listed in §4 as **unverified**.

- Model: `tools/lifecycle_model.py`
- Tests: `tools/test_lifecycle_model.py` (24 tests, including negative controls)
- Background: `docs/CF_STARTUP_LOADING.md` (route B, bootflag write shape, power-loss table)

```
python3 tools/test_lifecycle_model.py      # via WSL; stdlib only, about 15 s
```

## 1. What is modelled

| Part | Mock |
|---|---|
| Parameter flash | 64 KB NOR array. Erase sets a whole block to `0xFF`. Program can only clear bits and is done in 256-byte pages. The flag is a word at offset 4, `0xFFFFFFFF` = on, `0` = off. Adjustment data sits at `0x2000`, and settings regions at `0x4000`+ (layout from CF_STARTUP_LOADING §2.3). The flag's erase block is a parameter: 8 KB (**isolated**) or 64 KB (**shared** with Canon data) |
| Main firmware | An opaque CRC-checked blob. Only the simulated Canon FIR update writes it |
| CF card | A file dictionary plus a bootable marker. Writes go in 512-byte chunks, so power loss leaves a truncated file. Rename is one step |
| Power | Loss can be injected at any primitive step: one erase, one page program, one card chunk, one rename or delete, or one marker change |
| Boot chain | Bootloader → (`AUTOEXEC.BIN` stub → SL init) → Canon firmware |
| Canon firmware | Boots (`canon`) only when its main firmware and every parameter byte other than the flag word match what Canon last wrote. Otherwise the result is `canon-fault`. Canon can save its own settings at run time (`canon_save_setting`) |
| SL init | Gets a `SimulatedInterfaces` view in which flash writes raise `PermissionError`. Its outcome can be injected as `ok`, `error`, `hang` or `flash-write` |

**Canon functionality is preserved by architecture, not by convention:**
- The stub always hands over to Canon's firmware, so the possible results are `canon+sl`,
  `canon`, `canon-fault` and `hang`. There is no SL-only state.
- SL init cannot write flash. Only the installer and uninstaller (run as a volatile FIR,
  route A) and the stub's journal replay ever erase anything, and they erase only the
  flag's block.
- New block images are built from the block's current contents. A snapshot taken at
  install time would revert Canon's later settings. This was caught while building the
  model: the first design used an install-time `BACKUP.BIN` and was replaced.
- Install refuses any firmware other than 1.0.6 and writes nothing.

## 2. Design under test

| Step | Install (idempotent) | Uninstall (idempotent) |
|---|---|---|
| 1 | Write `SL.BIN` and `AUTOEXEC.BIN` | Write the `UNINSTALL` marker |
| 2 | Mark the card bootable | Clear the flag (journalled) |
| 3 | Set the flag (journalled) | Mark the card non-bootable and delete the SL files |

**Journalled flag rewrite:** write `PENDING.BIN` (the whole new block image with a CRC) to
the card, erase the block, program every page with the **flag's page last**, then delete
`PENDING.BIN`. Programming the flag's page last means that until the rewrite finishes, the
flag reads as erased (`ON`). The bootloader therefore autoloads the stub, and the stub
replays the journal. Replay runs only when the flag is `ON` and the block differs from the
journal image. A truncated journal means the erase never started, so the journal is simply
deleted.

**The stub, in order:**
1. Replay the journal.
2. Finish a pending uninstall.
3. If the previous SL init never finished (`BOOTING` is still on the card), quarantine
   `SL.BIN` as `SL.BAD` and boot Canon.
4. Check `SL.BIN`'s CRC. If it fails, boot Canon.
5. Write `BOOTING`, run SL init, then delete `BOOTING`.
6. Boot Canon.

## 3. Results (`[HOST]`, 2026-12-01)

| Scenario | Result | Negative control (must fail, and does) |
|---|---|---|
| **Normal startup** | Stock boots `canon`. Installed boots `canon+sl` on every boot. Without the card, or with a non-bootable card: `canon` | Oracle: one changed adjustment byte, or a damaged main firmware, gives `canon-fault` |
| **SL init error** | `canon`, Canon data unchanged | — |
| **SL init tries to write flash** | `PermissionError` → `canon`, flash byte-identical | — |
| **SL init hangs** | Hangs once. The next boot after a battery pull gives `canon` and quarantines SL, and later boots stay `canon` | Without `BOOTING`: every boot hangs until the card is removed |
| **Corrupt `SL.BIN`** | `canon` | Without the CRC check: `hang` |
| **Damaged `AUTOEXEC.BIN`** | `hang` until the card is removed (U3) | — (no SL-side mitigation possible, §5) |
| **Interrupted install**, power lost at each of 66 (isolated) / 402 (shared) steps, then a battery pull and a rerun of install | Every step ends `canon+sl` with Canon data intact | Shared block without the journal: 255 of 272 steps end `canon-fault` |
| **Double fault**: second power loss at every step of the stub's journal replay (shared block, 3 first-fault points) | Every case ends `canon+sl` with Canon data intact | — |
| **Stock restoration (uninstall)** | `canon`. The parameter area is byte-identical to what Canon last wrote, and the card is empty | — |
| **Interrupted uninstall**, 56 / 392 steps, then a battery pull and a rerun of uninstall | Every step ends `canon` and fully clean | Shared block with the flag page programmed first: 255 of 392 end `canon-fault`. Without the journal: 255 of 262 |
| **Canon settings saved between install and uninstall** (shared block) | Kept through the stub boot and the uninstall | — |
| **Official Canon FIR after install** | The flag stays on, so SL still loads. FIR alone does not restore stock; uninstall does | — |
| **Damaged main firmware** | `canon-fault` → Canon FIR → `canon` (U8) | — |

**What the model shows:** with the isolated 8 KB block, in which the rest of the block
holds no Canon data (U4), plain block rewrites are already safe. The journal and the
flag-last order matter only if the flag shares its erase block with Canon data. In that
case they are both required, because each control above loses Canon data at 255 steps.
That is the B3 question in CF_STARTUP_LOADING §5.

## 4. Recovery assumptions that remain unverified on the EOS 30D

None of these has 30D evidence. Values from sibling bodies (350D, 400D, 5Dc) are labelled
as such.

| ID | Assumption the model depends on | Basis today | What would verify it |
|---|---|---|---|
| U1 | The bootloader autoloads `AUTOEXEC.BIN` when the flag word is `0xFFFFFFFF` and the card is bootable | Sibling bodies. The bootloader is not in our images (B2) | A read-only bootloader dump |
| U2 | With no card, a non-bootable card, or no `AUTOEXEC.BIN`, the bootloader boots Canon normally even with the flag on. **This is the last-resort recovery** for a hanging `AUTOEXEC.BIN` or SL | Sibling bodies only | Bootloader dump; a hardware test after M4 |
| U3 | The bootloader runs `AUTOEXEC.BIN` without validating it, so a damaged stub hangs | Conservative assumption | Bootloader dump |
| U4 | The flag's erase block size. Isolated 8 KB is an inference from region boundaries; the size is set at run time (`*0xE0B8`). What the rest of the first 8 KB holds is unknown | CF_STARTUP_LOADING §2.3, B3 | A read-only dump of the block list and the first 64 KB |
| U5 | Damaged adjustment data, settings or main firmware leave the camera non-functional | Conservative assumption. The real effect is unknown | Not tested on purpose |
| U6 | SL can control the page programming order. Canon's `EnableBootDisk`/`DisableBootDisk` order is unknown, and if SL uses Canon's routine, flag-last is not guaranteed | Untraced | Trace the program routine, or use an SL-owned NOR routine (which itself needs the untraced NOR command set, R-21) |
| U7 | A FAT write that loses power leaves a truncated file, the rest of the card stays readable, and a rename is one atomic directory update | Generic FAT behaviour, not 30D-specific | Card-image tests under power loss |
| U8 | A camera with a damaged main firmware can still reach the update path, so Canon's FIR can restore it | Not shown on 30D (the 1.0.6 re-flash was done on a working camera) | — |
| U9 | Canon's own run-time settings writes keep the flag word as they find it | Untraced | Trace the ROM-manager writer |
| U10 | Erase and program interrupted by power loss leave all-erased or whole pages, never torn bytes | Model shortcut | NOR datasheet for the part fitted |
| U11 | The card's bootable marker can be set and cleared from the flasher context | Sibling ML practice | A design and M1 review |
| U12 | The battery-pull recovery behaves the same with the flag on | Battery pull is `[EXEC]` only for route A | Hardware test after M4 |

## 5. Known limits of the design (also modelled)

- **Damaged `AUTOEXEC.BIN` with the flag on:** only U2, removing the card, recovers. The
  stub cannot protect itself. Write it before the flag is set (install does), and never
  overwrite it in place on a camera that boots with the flag on.
- **A stale journal:** a completed install that loses power before `PENDING.BIN` is
  deleted, followed by a boot with the card removed in which Canon saves settings to a
  shared block, would replay old contents when the card goes back in. The window is one
  step. Not mitigated.
- **The repeated-hang SL:** quarantine makes it sticky (`SL.BAD`). Reinstall or uninstall
  clears it.
- **Interrupted Canon FIR update:** not modelled. It is Canon's own recovery path.

Nothing here changes the M4 gate (R-01, R-18). The model narrows what a bootflag design must
satisfy. It does not show that the 30D satisfies it.
