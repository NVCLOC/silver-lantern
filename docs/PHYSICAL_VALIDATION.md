# Physical-camera validation — EOS 30D

This is the **only** procedure that may touch real hardware, and even it changes nothing
persistent. **Do not run it yet**: it depends on addresses not confirmed on hardware and on
a loader image not yet built (see `PROJECT_STATE.md`, `HARDWARE_MAP.md §5`). It is written
now so the plan is reviewable. Nothing here enables the bootdisk or flashes firmware.

## Test SL-VAL-1 — "does our code execute on this 30D?"

**Purpose.** Prove that a Silver Lantern payload executes on the operator's physical 30D and
that the firmware signature gate works — using LED feedback only, writing nothing.

**Prerequisites.**
- Canon EOS 30D on firmware **1.0.6** (verify in-camera: menu → firmware version). If it is
  1.0.4/1.0.5, update with Canon's official 1.0.6 first, or stop — the payload refuses to
  run on any other version by design.
- A fully charged battery (or the ACK-E2 AC adapter). Do **not** attempt on low battery.
- A plain CF card (not Eye-Fi), freshly FAT-formatted **in the camera**.
- The signed, volatile diagnostic FIR (`30D00107.FIR`, built from `payload/`). **This file has
  been built and run once on hardware (2026-11-30, `[EXEC]` scoped to the diagnostic).** Its
  LED protocol is the one in `payload/src/diag.c` / `payload/runtime/task.c`, not the older
  "2 blue / 3 blue / solid blue" description below (stale; see `VERIFICATION.md`).

**What it does / does not do.**
- Does: blink the LED, check ModelID/version, (optionally, only if explicitly enabled) write
  `A:/SL_DIAG.TXT`, then hand control back to Canon firmware.
- Does **not**: write the bootflag, write NVRAM, erase/flash firmware, or alter any setting.

**Expected result (success, current protocol in `payload/src/diag.c`).**
1. Three quick blinks of the CF lamp — code is executing and the ROM fingerprint matched
   30D 1.0.6 (the diagnostic payload's phase 1).
2. Slow steady heartbeat — payload's main loop (phase 2), reachable only after phase 1.
   If the fingerprint fails instead: a fast stuttering blink.
3. Solid off after battery removal — recovery; camera returns to normal and still reports 1.0.6.

The older "2 blue / 3 blue / solid blue" description above is stale and must not be used.

**Failure signatures (all non-destructive).**
- Solid red for ~1 s then off = wrong camera/firmware; the gate stopped it. Nothing changed.
- No LED at all = code did not execute (loader/address problem). Remove battery, remove card.
- Two red blinks (only if FIO logging was enabled) = file write failed; no damage.

**Compatibility checks before running.**
- Confirm firmware 1.0.6 on the body.
- Confirm the FIR's embedded ModelID is `0x80000234` (it is built that way; verify with
  `tools/fir_dissect.py`).
- Confirm the card boots/reads in the camera normally first.

**Recovery.**
- The diagnostic makes no persistent change, so recovery = remove battery, remove card,
  reinsert, power on. The camera is unchanged.
- Bootflag-touching phases (later, **not** this test): an official Canon FIR re-flash restores the
  main firmware but, in every traced step, does not clear the bootflag
  (`docs/CF_STARTUP_LOADING.md` §2.4). Recovery from those phases is not established on the 30D.

**Diagnostic info to collect and report back.**
- Exact LED sequence observed (count and color), and timing.
- Whether the camera returned to normal operation afterwards.
- If enabled, the contents of `A:/SL_DIAG.TXT`.
- Battery level before/after; any warmth of the body (for later thermal-sensitive tests).

**Stop criteria (abort the test).**
- Any unexpected LED pattern not listed above.
- The camera fails to return to normal shooting after a power cycle.
- Battery drops below ~50 %.
- Any error code on the top/rear display.
In every stop case: remove the battery, remove the card, and report what was seen. Because
the test writes nothing persistent, stopping is safe at any point.

## Not authorized without a separate, explicit go-ahead

- Writing the BOOTDISK flag (`EnableBootDisk`) — the first persistent change. Gated behind a
  successful SL-VAL-1, a Skeptic pass (AGENTS M4), and the operator's explicit authorization.
- Any firmware flash. Silver Lantern never cross-flashes another model and never writes the
  main-firmware region.
- Sustained/continuous sensor readout (Live View bring-up) — evaluated conservatively for
  thermal and mechanical limits first (RISK_REGISTER R-08), after execution is proven.
