# Controlled Physical Test — Resident Payload (Cache-Hook Approach)

Candidate: `artifacts/candidates/resident/30D00107.FIR`
Build: cache-hook (multi-line cache fake). Objective: determine whether the resident
platform can run within Canon's normal boot without freezing, proving the cache-hook
approach works on the 30D.

## Candidate identity
- Filename: `30D00107.FIR`
- SHA-256: `e6a382d872cfc051f6fad2976751ed6210191ed6fd1406bc8dbb03b7613f3841`
- Size: 728 bytes
- ModelID: 0x80000234 (Canon EOS 30D)
- Target camera firmware: 1.0.6
- FIR version string: 1.0.7
- Hook point: 0xFF811328 (CreateTask "Startup") → sl_hook
- Task: LED heartbeat (200ms on / 800ms off). No photography. No framebuffer writes.

## Prerequisites
- Canon EOS 30D on firmware 1.0.6.
- Fully charged battery or ACK-E2 AC adapter.
- CF card with candidate FIR as the only .FIR (already deployed).
- Official Canon 1.0.6 FIR on computer for recovery.

## Expected behavior
1. Firmware update → Yes (same as before).
2. Camera boots. Canon's normal startup runs (with faked cache invalidates).
3. At the "Startup" task creation point (0xFF811328), I-cache has our hook → jumps to sl_hook.
4. sl_hook creates "SilverLantern" task (LED heartbeat) and "Startup" task.
5. Camera continues normal boot → menu appears, responsive.
6. LED blinks slowly (200ms on, 800ms off) — our task running.

## Three possible outcomes
- **A: LED blinks + normal menu + responsive + shooting works** → cache-hook works! Major milestone. Proceed to M4 (bootflag) with Skeptic review.
- **B: No LED + normal boot** → cache fake didn't stick (evicted or D-cache issue). Non-destructive. Camera works normally. Document and iterate.
- **C: Crash / hang** → battery removal → normal boot. Non-destructive. Document.

## Observations to record
1. Did the LED blink? (slow heartbeat = success)
2. Did the Canon menu appear?
3. Was the menu responsive (navigate, change settings)?
4. Could you take a photo (shutter, capture file in DCIM)?
5. Any error codes?
6. Time from boot to menu.
7. Battery before/after; body warmth.

## Stop criteria
- Camera fails to return to normal after power cycle.
- Battery below ~50%.
- Any error code.
- Body unusually warm.

## Recovery
- Remove battery, remove card, reinsert, power on → normal boot (confirmed).
- If needed: firmware-update with official Canon 1.0.6 FIR.
- Note: CF card removal recovery is assumed from siblings, NOT 30D-tested. Battery removal and re-flash are the 30D-confirmed paths.