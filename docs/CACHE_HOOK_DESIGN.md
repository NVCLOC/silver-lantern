# Cache-Hook Design — Silver Lantern (Platform, M4 prep)

Baseline: 40d8ba2. Offline design; no hardware yet.

> **Status 2026-12-01:** this is a sibling-template design, not an evidenced 30D loader.
> `docs/LOADER_MECHANISMS_30D.md` §3.2 establishes that the 30D has Canon's c9 lockdown
> sequence only in the uncalled warm-reset block, and that a data-side store still cannot
> change what an instruction fetch at a ROM address returns (D4). Do not put this mechanism
> on the normal-boot critical path. The design is kept for the record and for the sibling
> comparison.

## 1. Why pivot from warm-restart
Warm-restart (Tests A, A2, S-DRAW0) failed to restore normal operation even with DRAW=0.
The freeze is in Canon's startup path, not our display code. Warm-restart leaves hardware
in a state Canon's app layer cannot recover from. The sibling `cache_hack` approach was to
let Canon boot normally and hook the first task instead of restarting it (status note above).

## 2. Hook point (verified offline)
- Canon's `usrRoot` (0xFF810A10) calls 0xFF8104B0 → 0xFF8112E4, which creates the
  "Startup" task:
  ```
  CreateTask("Startup", prio=0x19, stack=0x2000, entry=0xFF810F9C, arg=0)  @ 0xFF811328
  ```
- Re-derived 2026-12-01 by `tools/loader_check.py` L4-L6 from the 1.0.6 main image.
- Hook address: **0xFF811328** (the `bl CreateTask` instruction).
- Context: the hook runs in the **root task**, after the kernel and heap
  (`[0x200000,0x800000)`) exist and **before** the `Startup` task installs the flash device.
  No Canon driver or service installed by `Startup` (flash, ROM manager, the tasks it creates)
  is up yet; do not call one from the hook body.
- `usrRoot` returns right after `CreateTask`, and `Startup` runs at priority 25. A guest task
  at priority 25 is queued beside `Startup`, not after it; use a lower priority (higher
  number) or a signal if the guest must run after Canon's bring-up.
- A `bl` at 0xFF811328 reaches 0x00800000 by the 32-bit wrap (delta 0x00FEECD0), so the
  transfer itself needs no trampoline (`docs/LOADER_MECHANISMS_30D.md` §2, L10).
- Patch: replace the `bl` with a branch to our hook function, which:
  1. Creates our task ("SilverLantern", prio 0x19, stack 0x2000, entry=sl_task, arg=0).
  2. Calls the original CreateTask for "Startup" (preserved instruction).
  3. Returns to Canon's flow.

## 3. Cache primitives on the 30D `[RE]`

Canon's own CP15 sequences are at `0xFFB2FE40`+ (maintenance) and `0xFF81017C` (warm reset).
The 30D does **not** contain a cold-boot path that installs instructions into a cache line.

- Warm-reset/low-power block `0xFF81017C` (no `bl` caller, no literal reference; P8):
  `0x78` is written to `c1` (the cache and protection-unit enable bits are clear), the write
  buffer is drained, the I-cache (`c7,c5,0`) and D-cache (`c7,c6,0`) are invalidated, then
  `0x40000006` is written to `c9,c1,0` and `6` is ORed into `c9,c1,1`. This locks what is
  already cached before a DRAM self-refresh; it is not a code-injection primitive.
- Maintenance routines: I-cache invalidate all at `0xFFB2FEE0` (`c7,c5,0`), D-cache
  clean+invalidate at `0xFFB2FE60` (`c7,c14,2`), clean-by-MVA and drain
  (`0xFFB2FE90`, `0xFFB2FE78`), plus disable/invalidate helpers at `0xFFB2FF44`.
- The end-to-end gap is D4: on a Harvard-cache ARM9 a data-side store cannot change what the
  instruction side fetches. A store to `0xFF811328` either hits NOR flash (R-21) or a D-cache
  line no instruction fetch reads.

Therefore the original "lock I-cache lines containing our hook" step is an **architecture
assumption**, not a verified 30D procedure. Nothing here can place our instructions in the
line that the fetch reads.

Reference: the warm-reset block and `0xFFB2FE40-0xFFB2FF90` maintenance routines.

## 4. Resident payload layout (AUTOEXEC.BIN)
- The load base is **unknown**. `0x00800000` (+0x30 header) is the FIR layout observed on this
  body; it does not evidence where the bootloader places `AUTOEXEC.BIN`. The link address here
  is a sibling precedent, not a 30D value (`docs/LOADER_MECHANISMS_30D.md` §3.1).
- Must be small (≤ 8 KB or Canon's bootflag buffer limit — TBD).
- Contains: hook/cold-start replay, sl_task, and the original CreateTask call.
- Runs within Canon's normal boot (no warm restart, no freeze).
- Must preserve Canon's full startup (all tasks, GUI, input).

## 5. Bootflag integration (M4 gate — requires authorization)
- EnableBootDisk (0xFF9373C8) sets 0xF8000004 = 0xFFFFFFFF by erasing/reprogramming the
  flash sector. Persistent. Reversible via DisableBootDisk (0xFF9374AC).
- Recovery: **not** an official FIR re-flash. Canon's flasher rewrites the flag's block only to
  set and clear its update marker, and copies the flag unchanged (`[RE]`,
  `docs/CF_STARTUP_LOADING.md` §2.4, corrected 2026-12-01; 1.0.6 never erases the bootloader). Only DisableBootDisk (effect unverified) or a non-bootable
  card (sibling assumption) are candidate recoveries.
- Authorization: granted by user (2026-11-30). Execution pending resident payload completion.

## 6. What must happen before hardware test
1. Implement resident payload + I-cache hook in a new build (not the 8 KB one-shot).
2. Skeptic review of the resident payload (M4).
3. Write AUTOEXEC.BIN to CF card.
4. Write bootflag (authorized).
5. Power on; verify Canon boots normally with our task running (LED + responsive menu + capture).
6. Recovery test (battery removal → normal boot, still 1.0.6).

## 7. Offline work remaining
- Find Canon's cache line size and number of lockable lines (CP15 c0/c15 reads exist at
  `0xFFB2FF7C` and `0xFFB3217C`; the fields are not decoded).
- Establish an instruction-side install path, or withdraw the hook (current state: withdrawn
  from the 30D normal-boot design, `docs/LOADER_MECHANISMS_30D.md` §3.2).
- Design the resident payload linker script around the *actual* bootloader load base once the
  read-only dump exists (H-6).
- Emulator: extend to model cache lockdown (currently skips CP15). Optional.

## 8. What I need from you (hardware step)
- CF card in reader (already there).
- Fully charged battery / AC adapter (already there).
- Final go-ahead after resident payload + Skeptic review.