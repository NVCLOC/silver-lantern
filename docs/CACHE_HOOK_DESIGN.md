# Cache-Hook Design — Silver Lantern (Platform, M4 prep)

Baseline: 40d8ba2. Offline design; no hardware yet.

## 1. Why pivot from warm-restart
Warm-restart (Tests A, A2, S-DRAW0) failed to restore normal operation even with DRAW=0.
The freeze is in Canon's startup path, not our display code. Warm-restart leaves hardware
in a state Canon's app layer cannot recover from. Pivot to the standard ML cache_hack
approach: let Canon boot normally, hook into boot to inject our task. No restart, no freeze.

## 2. Hook point (found offline)
- Canon's `usrRoot` (0xFF810A10) calls `0xFF8104B0` → `0xFF8112E4`, which creates the
  "Startup" task:
  ```
  CreateTask("Startup", prio=0x19, stack=0x2000, entry=0xFF810F9C, arg=0)  @ 0xFF811328
  ```
- Hook address: **0xFF811328** (the `bl CreateTask` instruction).
- Patch: replace the `bl` with a branch to our hook function, which:
  1. Creates our task ("SilverLantern", prio 0x19, stack 0x2000, entry=sl_task, arg=0).
  2. Calls the original CreateTask for "Startup" (preserved instruction).
  3. Returns to Canon's flow.

## 3. I-cache lock procedure (ARM946, Canon's own CP15 ops)
Canon's warm-reset block (entry.S) and cache routines (0xFFB2FE40+) provide the template:
- Disable interrupts (MSR cpsr).
- Clean+invalidate D-cache (MCR p15, c7, c14, #2 over ranges).
- Invalidate I-cache (MCR p15, c7, c5, #0).
- Lock I-cache lines containing our hook (MCR p15, c9, ... on ARM9; Canon uses c15,c8,#2 for
  self-refresh — we use standard c9 lockdown).
- Write the hook instruction into the locked cache line.
- Enable I-cache (MCR p15, c1, c0, #0, bit 12).
- Restore interrupts.

Reference: entry.S warm-reset block + 0xFFB2FE40-0xFFB2FF2C cache routines.

## 4. Resident payload layout (AUTOEXEC.BIN)
- Loaded by Canon's bootflag mechanism (EnableBootDisk) at the flasher load address 0x00800000.
- Must be small (≤ 8 KB or Canon's bootflag buffer limit — TBD).
- Contains: I-cache patch setup, hook function, sl_task, and the original CreateTask call.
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
- Implement cache lock/unlock in ARM assembly (entry_cache.S).
- Design resident payload linker script (different from link.ld).
- Find Canon's cache line size and number of lockable lines (from CP15 c0 or Canon docs).
- Emulator: extend to model cache lockdown (currently skips CP15). Optional.

## 8. What I need from you (hardware step)
- CF card in reader (already there).
- Fully charged battery / AC adapter (already there).
- Final go-ahead after resident payload + Skeptic review.