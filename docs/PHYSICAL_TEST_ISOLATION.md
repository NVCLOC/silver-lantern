# Controlled Physical Test — Isolation (Jump to Canon Reset Vector)

Candidate: `artifacts/candidates/isolation/30D00107.FIR`
Build: isolation (no cache fake, no ROM writes). Objective: determine whether jumping
to Canon's reset vector (0xFF810000) from the FIR context works at all.

## Candidate identity
- Filename: `30D00107.FIR`
- SHA-256: `349bb475575f1e0ee8e72ed092f7ac9520feb230ac57eae0fa0749c07cd4e7cb`
- Size: 392 bytes
- ModelID: 0x80000234 (Canon EOS 30D)
- Target camera firmware: 1.0.6
- FIR version string: 1.0.7
- Image: 344 bytes (MMIO setup + jump to 0xFF810000). No cache fake. No ROM writes.

## Prerequisites
- Canon EOS 30D on firmware 1.0.6.
- Fully charged battery or AC adapter.
- CF card with candidate FIR (already deployed, hash verified).
- Official Canon 1.0.6 FIR on computer for recovery.

## Expected behavior
1. Firmware update → Yes.
2. Camera boots. Our payload runs MMIO setup, then jumps to 0xFF810000.
3. Canon's cold boot runs (warm-reset block, .data copy, usrInit, kernelInit, usrRoot).
4. Canon's app layer starts → menu appears.

## Two possible outcomes
- **A: Menu appears and is responsive + shooting works** → The jump works. The resident
  payload's crash was caused by the ROM writes (cache fake). The cache-hack approach is
  broken on 30D; we need a different hook method.
- **B: Crash/hang, no menu** → The jump itself doesn't work in the FIR context. The
  entire "run Canon's boot from FIR" approach is non-viable. Need a different strategy
  (bootflag + different loading, or accept limitation).

## Observations to record
1. Did the Canon menu appear?
2. Was it responsive?
3. Could you take a photo?
4. Any error codes?
5. Time from boot to menu (if any).
6. Battery before/after.

## Stop criteria
- Camera fails to return to normal after power cycle.
- Battery below ~50%.
- Any error code.
- Body unusually warm.

## Recovery (30D-confirmed)
- Battery removal → normal boot, still 1.0.6.
- If needed: firmware-update with official Canon 1.0.6 FIR.
- Note: CF card removal recovery is assumed from siblings, NOT 30D-tested.