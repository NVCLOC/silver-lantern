# Controlled Physical Test — DRAW=0 Isolation Build

Candidate: `artifacts/candidates/draw0/30D00107.FIR`
Build: DRAW=0 (no framebuffer writes). Objective: determine whether the minimal platform
can coexist with Canon firmware while preserving normal camera functionality, and whether
the "frozen menu" observed in Test A2 was caused by our band drawing or by Canon's own
startup path.

## Candidate identity
- Filename: `30D00107.FIR`
- SHA-256: `361de5487b86634d6bdc19d4c44d7e5ab6002d0fb8a2e00025de9efa19a1cc2e`
- Size: 1662 bytes
- ModelID: 0x80000234 (Canon EOS 30D)
- Target camera firmware: 1.0.6
- FIR version string: 1.0.7 (so the version gate accepts it)
- Runtime image: 1614 bytes (<= 8 KB reserve)
- Config: SL_DRAW_BANDS=0 (no framebuffer writes); all other defaults

## Prerequisites
- Canon EOS 30D on firmware 1.0.6 (verify in-camera).
- Fully charged battery or ACK-E2 AC adapter.
- Plain CF card, FAT-formatted in camera.
- Candidate FIR as the **only** .FIR on the card.
- Official Canon 1.0.6 FIR available on the computer for recovery (not on the card).

## Expected diagnostic behavior
1. Insert card, Firmware update → Yes (same as previous tests).
2. Three quick CF-lamp blinks (phase 1: code executing, fingerprint matched 1.0.6).
   - If fingerprint fails: fast stuttering blink instead; test stops there (no harm).
3. One blink: CreateTask succeeded (task created). Two blinks: CreateTask failed (fallback).
   *2026-12-02 (`docs/NATIVE_STARTUP_REVIEW_30D.md` D1/D2): the source of this test read
   `CreateTask`'s task object as a failure, so two blinks here also fit a successful creation.
   Current `boot.c` has no fallback.*
4. ~30 s wait (camera may show menu or stay black).
5. Status blink sequence (measured evidence):
   - 1 or 2 blinks: bl_match (sibling constants equal 5D/400D values) — yes/no.
   - 1/2/3 blinks: boot flag value (1=0 stock/OFF, 2=~0 ON, 3=other).
   - 1 or 2 blinks: bitmap buffer found by heuristic — yes/no.
6. With DRAW=0, **no bands are drawn**. The camera should be left to Canon's own UI.

## Observations to record
- Exact LED sequence (count, timing, color) for each phase.
- Whether the Canon menu appears, and whether it is responsive.
- Whether shutter, dial, and menu navigation work.
- Whether a capture file (CR2/JPEG) is written to DCIM.
- Battery level before/after; body warmth.
- Time from boot to menu (if any).
- Any error codes on top/rear display.

## Stop criteria (abort immediately)
- Any unexpected LED pattern not listed above.
- Camera fails to return to normal shooting after a power cycle.
- Battery below ~50%.
- Any error code on the display.
- Body unusually warm.
In every stop case: remove battery, remove card, report observations. Because the test
writes nothing persistent, stopping is safe at any point.

## Pass criteria (M4)
The test passes only if ALL of:
1. Camera reaches normal shooting screen (not frozen menu).
2. Shutter, dial, menu navigation responsive.
3. A capture file written and readable.
4. Clean recovery (battery removal → normal boot, still 1.0.6).
5. Cause of prior failures documented with measured evidence.

## If DRAW=0 still freezes
Then the freeze is NOT caused by our band drawing. Next suspects: transcription error,
app-init incompleteness, or input state. Instrument further (do not escalate to bootflag).

## Recovery
- Remove battery, remove card, reinsert, power on. Camera unchanged.
- If needed: re-run firmware-update with the official Canon 1.0.6 FIR.