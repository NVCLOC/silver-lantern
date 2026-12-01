# Synthetic firmware lifecycle model (persistent install, route B)

Prepared 2026-12-01 on `platform/persistent-cfw`; reconciled the same day with the recovery
findings at `38ad36c` (`research/firmware-recovery-blockers`,
`docs/RECOVERY_ARCHITECTURE.md`; R-numbers and FM-rows below refer to that document).
**`[HOST]` only.** The model runs on a PC against mock storage and simulated interfaces. It
reads no firmware image, names no patch location, and writes nothing to a camera, card or
flash. Nothing here is evidence of camera behaviour. Each 30D behaviour the model depends on
is listed in §4 as **unverified**.

- Model: `tools/lifecycle_model.py`
- Tests: `tools/test_lifecycle_model.py` (45 tests, including negative controls)
- Background: `docs/CF_STARTUP_LOADING.md` (route B, bootflag write shape)

```
python3 tools/test_lifecycle_model.py      # via WSL; stdlib only, about 12 s
```

## 0. What changed after 38ad36c

| 9abd8ab assumed | 38ad36c found | Consequence in the model |
|---|---|---|
| The flag's erase block is 8 KB (isolated, holding nothing else) or 64 KB (shared) | One static sector table: 8 × 8 KB at the bottom (R10, B-R4 closed). Sector 0 also holds Canon's **update marker** at word 0 (R1) and per-body data (FM15). Board adjustment is in the next sector; UserSetting is `0x4000+` (R6 correction) | One 8 KB block, and it holds Canon data. The 64 KB variant is dropped. Journal and write order are now required, not optional |
| An interrupted rewrite leaves the flag erased (`ON`), so the bootloader runs the stub, which replays the journal | The marker is in the **same page** as the flag. Erased, it reads `0xFFFFFFFF` = armed (R1). What the bootloader does with an armed marker, and in which order it checks marker and boot disk, is unknown (B-R1, B-R2) | Recovery is not assumed. Every dependent scenario runs against five bootloader variants (§1). The 9abd8ab order (flag page last) kept the marker armed for all 32 program steps; the new order programs the marker word first (control in §3) |
| Canon's FIR only rewrites the main firmware | Each official update rewrites sector 0 twice, arming and clearing the marker by block copy (R1, R2), and ignores erase and program status (R12) | Canon's FIR is modelled that way. A silent fault still clears the marker (FM9) |
| A damaged main firmware can still reach Canon's FIR (U8) | L1 needs a main firmware that boots to the menu. Without an armed marker there is no known way back (FM9, FM10) | U8 is replaced by §3 "Unsuccessful restoration": no recovery unless the marker is armed and the bootloader honours it |
| A stale journal could revert Canon settings in a shared block | Canon's run-time writes stay out of sector 0 except the boot-disk words (R13). The marker is the sector-0 word Canon still changes | Stale-journal risk is now "replaying over Canon's armed marker" and "journal from another body" (§2) |
| U10: power loss never tears a page | Not addressed by 38ad36c | Torn erase and program are modelled, including an erase stopped after preprogramming |

## 1. What is modelled

| Part | Mock |
|---|---|
| Parameter flash | 64 KB NOR array. Erase sets a whole block to `0xFF`. Program can only clear bits (pages of 256 bytes, or single words). Neither reports status (R12). Sector 0 (8 KB): marker word at 0 (`0` = boot main firmware, `0xFFFFFFFF` = armed), bootflag at 4 (`0xFFFFFFFF` = on), per-body filler after. Board adjustment at `0x2000`, per body. Settings at `0x4000`+. `stuck` cells model a silent flash fault |
| Main firmware | An opaque CRC-checked blob. Only the simulated Canon FIR update writes it |
| CF card | A file dictionary plus a bootable marker. Starts with `SL.FIR`, the route A installer. Writes go in 512-byte chunks. Rename is one step |
| Power | Loss can be injected at any primitive step. `torn=None`: the lost step does nothing. `'half'`: half of it is done (half an erase, half a page or word, half a card chunk). `'zero'`: as `'half'`, but a lost erase leaves the block preprogrammed to `0x00` |
| Bootloader | Five variants (`BOOTS`): marker read before or after the boot-disk check, times an armed marker doing `fir` (L2 loads `CANON.FIR`, else `SL.FIR`, else hangs), `hang` (B-R2) or `none` (marker not read) |
| Boot chain | Bootloader → (L2 FIR) or (`AUTOEXEC.BIN` stub → SL init) → Canon firmware |
| Canon firmware | Boots (`canon`) only when the main firmware and every parameter byte except the marker and flag words match what Canon last wrote. Otherwise `canon-fault` (U5) |
| Canon FIR update | Block copy of sector 0 arming the marker (ascending pages, no verify), the main firmware in chunks, block copy clearing it. `fault=True` corrupts the image and still clears the marker |
| SL init | Gets a `SimulatedInterfaces` view in which flash writes raise `PermissionError`. Outcome injectable as `ok`, `error`, `hang` or `flash-write` |

**Canon functionality is preserved by architecture:** the stub always hands over to Canon; SL
init cannot write flash; only the installer, uninstaller and journal replay erase anything,
only sector 0, and every image is built from the block's current contents, so Canon's
per-body data and marker are carried over. Install refuses any firmware other than 1.0.6,
and refuses to touch flash while Canon's marker is armed.

## 2. Design under test

| Step | Install (idempotent) | Uninstall (idempotent) |
|---|---|---|
| 1 | Write `SL.BIN` and `AUTOEXEC.BIN` | Write the `UNINSTALL` marker |
| 2 | Mark the card bootable | Clear the flag (journalled) |
| 3 | Set the flag (journalled) | Only if step 2 verified: mark the card non-bootable, delete the SL files |

**Journalled flag rewrite:**
1. Write `PENDING.TMP`: body id (CRC of board adjustment), the block before, the block after.
2. Rename it to `PENDING.BIN`. This is the commit: from here the erase may have started.
3. Erase sector 0. Program the **marker word first**, then pages 1–31, then the rest of page 0
   except the flag word.
4. Read the block back. If it differs, stop: the flag word is still erased (`ON`), so the
   boot-disk entry stays and every boot retries. Return `failed`.
5. Program the **flag word last**, read back again, delete `PENDING.BIN`.

**Replay** (run by the stub, by `SL.FIR` under L2, and before every flag change):
- `PENDING.TMP` → the erase never started. Delete it. Flash is not touched.
- `PENDING.BIN` and the block equals the "after" image → delete it, no write.
- `PENDING.BIN` from another body, or the block is exactly one of our images except a marker
  armed since (Canon took over, R1) → **stale**: rename to `PENDING.OLD`, write nothing.
- Otherwise rewrite the "after" image as above. Return `replayed` or `failed`. A failed
  journal is kept.

**The stub, in order:** replay (on `failed`, report Canon's state and stop); finish a pending
uninstall; quarantine SL if `BOOTING` survived; check `SL.BIN`'s CRC; write `BOOTING`, run SL
init, delete `BOOTING`; boot Canon.

## 3. Results (`[HOST]`, 2026-12-01)

Install is 85 steps, the erase is step 49 (`e`). Uninstall is 75 steps, erase at 35.
"Recovers" = battery pulls, then a rerun of the same action from the menu, ends in the
expected boot with Canon's data intact. The tests pin every step that does **not** recover.

| Scenario | Bootloader | Steps that do not recover | Negative control (must fail, and does) |
|---|---|---|---|
| **Normal startup**, stock and installed | all 5 | — (`canon`, then `canon+sl` on every boot) | Oracle: one adjustment byte, one sector-0 byte, or a damaged main firmware → `canon-fault` |
| **SL init** error / flash write / hang / corrupt `SL.BIN` | default | — (`canon`; a hang costs one boot) | No boot marker: hangs every boot. No CRC check: hangs |
| **Interrupted install**, clean power loss | marker-first + `hang` | `e+1` (`hang`): erased, marker not yet programmed | — |
| | other 4 | none | No journal: 33 steps end `canon-fault` |
| **Interrupted install**, torn writes (`half`) | marker-first + `hang` | `e`, `e+1` (`hang`) | 9abd8ab order (flag page last): `e+1` … `e+32` all `hang` |
| | other 4 | none | — |
| **Torn erase stopped after preprogramming** (`zero`) | all 5 | `e` (`canon-fault`): marker 0 and flag 0, so neither L2 nor the stub runs, and sector 0 reads zero. Plus `e+1` under marker-first + `hang` | — |
| **Double fault** in the repair boot (3 first-fault points × every step) | disk-first `fir`, marker-first `fir`, `none` | none | — |
| **Interrupted uninstall**, clean, `half`, `zero` | as install | the same pattern at the uninstall's `e` and `e+1` | Canon's ascending order: 31 steps `canon-fault`. No journal: 33 |
| **Missing recovery entry**: card removed, or `AUTOEXEC.BIN` missing, mid-rewrite | all 5 | `canon-fault` until the card or file is put back (from a PC); then recovers | — |
| **Missing journal** mid-rewrite | all 5 | **terminal** `canon-fault`: no backup (B-R3) | — |
| Armed marker, no FIR on the card | marker-first `fir` | `hang` until `SL.FIR` is put back | — |
| Armed marker | marker-first `hang` | **terminal** `hang`, with or without the card | — |
| **Stale journal**: `PENDING.TMP` / finished `PENDING.BIN` | default | — (dropped, no erase) | — |
| **Stale journal** from another body | default | — (set aside, other body unchanged) | No stale check: that body's sector 0 overwritten, `canon-fault` |
| **Stale journal**, then Canon's update interrupted (marker armed, main fw partial) | disk-first `fir` | `canon-fault` while the SL card is in; a card with only Canon's FIR then lets L2 restore it | No stale check: replay clears Canon's marker, **terminal** `canon-fault` (FM10) |
| **Unsuccessful restoration**: uninstall on a cell that no longer programs | default | `failed` is returned; flag, stub, journal and `UNINSTALL` kept; every boot retries and reports `canon-fault`; ends only if the part is repaired | No read-back: uninstall returns `ok`, deletes the journal, Canon data wrong |
| Replay on such a cell at boot | disk-first `fir` | `canon-fault` on every boot, journal kept | — |
| Canon's update with a silent fault (FM9) | all 5 | **terminal** `canon-fault` | — |
| Damaged main firmware, marker clear (FM10) | all 5 | **terminal** `canon-fault` | — |
| Canon's update interrupted (FM6) | `fir` | recovers (`canon`) | — |
| | `hang` / `none` | `hang` / `canon-fault` | — |
| Canon's FIR after install | default | — (marker cleared, flag kept, SL still loads; uninstall restores stock) | — |

**What the model shows:**
- No ordering removes the armed window. Every sector-0 rewrite, Canon's included, erases the
  marker, so the step between erase and the first program depends on L2 (B-R1, B-R2).
  Programming the marker word first shrinks the window from 32 steps to 1 (2 when torn).
- An erase stopped after preprogramming defeats both entries. Neither the marker nor the flag
  reads as set, so nothing reaches the journal. No design on the card can cover this step.
  The same applies to Canon's own sector-0 rewrites (FM5, FM8).
- Read-back before the flag word is what makes a failed restoration visible and retryable.
  Without it the uninstaller reports success over damaged data, as Canon's flasher does
  (R12).
- The stale-journal checks matter only when the marker or the body has changed. Without them
  a replay can disarm Canon's marker on a half-written main firmware, which turns a
  recoverable FM6 into an unrecoverable FM10.

## 4. Recovery assumptions that remain unverified on the EOS 30D

None of these has 30D evidence. Values from sibling bodies are labelled as such.

| ID | Assumption the model depends on | Basis today | What would verify it |
|---|---|---|---|
| U1 | The bootloader autoloads `AUTOEXEC.BIN` only when the flag word reads exactly `0xFFFFFFFF` and the card is bootable | Sibling bodies; no 30D boot-disk check found (B-R1, FM16) | Read-only bootloader dump (E1) |
| U2 | With no card, a non-bootable card or no `AUTOEXEC.BIN`, and the marker clear, the bootloader boots Canon even with the flag on | Sibling bodies only | E1; a hardware test after M4 |
| U3 | The bootloader runs `AUTOEXEC.BIN` without validating it | Conservative | E1 |
| U4 | ~~Erase-block size~~ **Closed by R10** (8 KB, Canon's code model). Still open: what the rest of sector 0 holds on this body, and whether the fitted part matches Canon's table | R10; part not physically identified | E2 dump |
| U5 | Damaged per-body data or main firmware leave the camera non-functional | Conservative | Not tested on purpose |
| U6 | SL can choose the program order and read back. Canon's routine programs ascending and ignores status (R2, R12), so the design needs an SL-owned NOR routine | Untraced NOR command set (R-21) | Trace the program routine |
| U7 | A FAT write that loses power leaves a truncated file; rename is one atomic directory update | Generic FAT behaviour | Card-image tests under power loss |
| U8 | ~~A faulted camera reaches Canon's FIR~~ **Replaced**: only through L2 with the marker armed (FM6). FM9 and FM10 have no known way back | 38ad36c §5 | E1, E5 |
| U9 | Canon's run-time writes keep sector 0 as found, apart from the boot-disk words and the marker | R13 (direct erase sites); indirect calls not seen | Trace indirect calls |
| U10 | Torn erase and program leave one of the modelled patterns (none, half done, preprogrammed zeros). Real cells can be marginal and read differently later | Model shortcut; AMD-style embedded erase is typical, not shown for the fitted part | Datasheet for the part fitted |
| U11 | The card's bootable marker can be set and cleared from the flasher context | Sibling ML practice | Design and M1 review |
| U12 | Battery-pull recovery behaves the same with the flag on | `[EXEC]` only for route A | Hardware test after M4 |
| U13 | Board adjustment data differs between bodies, so it identifies the body a journal came from | Region is per body by role (FM15); contents not seen | E2 dump of two bodies |
| U14 | Under L2 the bootloader loads a FIR from the card, and which one it picks if several are present (`CANON.FIR` before `SL.FIR` here) | Sibling anecdote; `[EXEC]` only for the menu path | E1 |
| U15 | The bootloader treats any non-zero marker as armed and checks it before or after the boot disk (both modelled) | ML names word 0 `MAIN_FIRMWARE` on DIGIC IV/V (sibling) | E1 |

## 5. Known limits of the design (also modelled)

- **The armed window** (`e+1`, plus `e` when torn) is unrecoverable if the bootloader hangs on
  an armed marker. Only E1 can say whether it does.
- **An erase stopped after preprogramming** is unrecoverable under every bootloader variant.
- **A missing journal** after the erase is unrecoverable: there is no per-body backup (B-R3).
- **Damaged `AUTOEXEC.BIN` with the flag on**: only removing the card recovers (U2).
- **A stale journal whose block was changed by a writer other than Canon's marker and our own
  rewrite** cannot be told from an interrupted rewrite, and would be replayed. No such writer
  is known (R13, U9).
- **A faulty flash cell** stops restoration; the design reports it and keeps retrying, but
  cannot fix it.
- **The repeated-hang SL:** quarantine makes it sticky (`SL.BAD`). Reinstall or uninstall
  clears it.

Nothing here changes the M4 gate (R-01, R-18, R-24; R-22 and R-23 at `38ad36c`). The model narrows what a bootflag
design must satisfy. It does not show that the 30D satisfies it. It shows one step that no design on the card can
recover under any bootloader variant (an erase stopped after preprogramming), and one more
if the bootloader hangs on an armed marker.
