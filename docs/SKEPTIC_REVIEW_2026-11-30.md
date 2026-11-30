# Skeptic Review — Silver Lantern (M0/M1/M2 follow-up, 2026-11-30)

Independent Skeptic pass. Scope: warm-restart viability, pool-exhaustion & sub-MCU claims,
emulator coverage, identity gate, address provenance, evidentiary weight of LED/blinks,
next acceptance milestone. Offline only; no hardware was touched.

## Confirmed observations

- **Diagnostic payload did run on a real 30D.** VERIFICATION records a user-run test on
  2026-11-30: card held only `30D00107.FIR` (sha256 `dfb5dc6f…9dbf`), menu offered
  1.0.6→1.0.7, no Canon update UI, CF access lamp gave the slow steady heartbeat — the
  pattern only reachable after the 4-word fingerprint check. Recovery by battery removal
  left the camera shooting normally at 1.0.6. This is the strongest evidence in the repo.
- **LED address confirmed.** `0xC02200A0` bit 1 = CF access lamp blinked under our RMW
  (`[EXEC]`). Store audit of `sl_diag.elf`: 6× `str [sp,#n]` + 6× `str [r4,#0xA0]`,
  `r4=0xC0220000`; nothing else written; IRQ/FIQ masked at entry. Safety property of the
  *diagnostic* payload holds.
- **FIR delivery channel works.** Canon's signed 1.0.6 FIR was accepted via Firmware-update
  and rebooted to 1.0.6. Packer round-trips Canon's FIR byte-exact (`tools/fir_build.py`).
- **Identity gate was broken and fixed.** M0 found `0xFF810000`=reset stub `0xE3A00002`, not
  ModelID; `0x80000234` nowhere word-aligned. Replaced with 4-word fingerprint in
  `payload/src/stubs_30d_106.h`. Gate now fails safe.
- **Warm restart does NOT restore normal operation.** Confirmed by VERIFICATION's own text:
  - Test A (64 KB reserve): task gave its 3 blinks, then Canon app layer never came up
    (LCD black, no shooting, no capture files — FIO never available); 2-blink failure signal.
  - Test A2 (8 KB reserve): LCD showed Canon's menu (display came up, unlike A) but frozen
    — no input, no capture files. Camera only recovered after battery removal.
- **Reserve size affects symptoms but is not the sole cause.** Cutting 64 KB→8 KB changed
  "black LCD" to "menu visible but frozen." If pool exhaustion were the only cause, 8 KB
  should have been far closer to stock; it was not.
- **An earlier runtime version crashed the camera.** `payload/runtime/task.c` was modified
  (uncommitted) from an 86400-byte bitmap probe to a 64-byte probe because the full probe
  "crashed the camera." This is a real, undocumented incident.
- **Documentation contradictions exist.**
  - ROADMAP Phase 0 still has `- [ ] First demonstrated execution on a real 30D [EXEC]`
    unchecked, while PROJECT_STATE and VERIFICATION claim `[EXEC]` achieved 2026-11-30.
  - PROJECT_STATE says Phase 2 "Not executed," but the runtime was executed (Tests A/A2)
    and failed to complete startup.
  - PHYSICAL_VALIDATION.md still says the diagnostic FIR "does not exist yet" and requires
    M1 before production, and its expected LED protocol (2 blue / 3 blue / solid blue)
    does not match `diag.c` (3 quick blinks, then heartbeat or stutter). Stale.
- **Emulator evidence is not reproducible from the repo.** `tools/emu_boot.py` is referenced
  in VERIFICATION as a scratchpad artifact; it is not committed. No runtime test exists in
  the repo.
- **`bl_match` in `task.c` tests 5D/400D constants on 30D hardware.** It compares
  `MEM(0xFFFF8AE0)==0xE52DE004` and `MEM(0xFFFF89F0)==0xE92D41F0`, which are sibling-body
  constants; on a 30D these addresses may not hold those values even if boot-flag routines
  exist elsewhere. The flag is read from `0xF8000004` without provenance.
- **M1 and M2 Skeptic passes were waived by the user.** VERIFICATION records M1's full
  report was not carried into the session that rebuilt the FIR; M2 was waived for token
  budget. AGENTS.md lists M1 and M2 as milestones requiring a Skeptic pass before proceeding.

## Hypotheses (unverified)

- **Pool exhaustion caused Test A failure.** No measurement supports this. The pool size
  itself is unverified: RISK_REGISTER says "~1.3 MB," while HARDWARE_MAP derives Canon heap
  `[0x200000,0x800000)` (≈6 MB) with sysMemTop 0x180000. These are not reconciled.
  Partial recovery at 8 KB weakens but does not disprove it.
- **Power/input sub-MCU still in firmware-update mode.** No evidence. Display came up in A2
  but input did not; many causes (input task not started, polling not armed, LV state, etc.)
  are equally plausible.
- **Full-field Live View feasibility.** String/xref presence of `LiveviewImagePass` and
  `SetLvFrameRateTime` proves the engine exists; it says nothing about readout window, fps,
  thermal limit, or whether full-field (vs 5×/10× crop) is reachable. `[RE]` only.
- **Identity fingerprint is sufficient for safety.** Collision resistance unanalyzed; a
  firmware sharing those 4 words at those addresses would pass. (Low probability, but the
  gate's purpose is safety, so it deserves scrutiny.) Also, all four addresses fall inside
  the extracted MAIN_FIRMWARE image (0xFF810000–≈0xFFB44000), so the "must re-verify on a
  full ROM dump including the bootloader region" caveat is partly moot/misleading — the real
  gap is that no address has been confirmed on hardware, and the fingerprint has not been
  checked against 1.0.4/1.0.5 to confirm it actually distinguishes versions.
- **Warm-reset transcription is byte-exact.** The emulator skips CP15 and only runs to the
  usrInit hand-off; it never executes Canon's app layer, so a transcription error in the
  warm-reset block that only manifests later would not be caught. Test A running our task
  shows the block partially worked, but app failure is consistent with a late transcription
  error too.
- **Heartbeat attribution.** The observed slow blink is attributed to our payload's loop.
  Plausible given the fingerprint gate and the pattern, but no timing measurement or
  persistent artifact confirms it was our code rather than Canon's own LED routine being
  triggered by an unexpected state.
- **Boot flag address and bootloader entry addresses** (`0xF8000004`, `0xFFFF8AE0`,
  `0xFFFF89F0`) are 30D-correct. Borrowed/unverified; the test reads them but never
  validates them against a 30D ROM.

## Defects / errors

1. **Status contradictions (above)** — ROADMAP, PROJECT_STATE, and PHYSICAL_VALIDATION are
   out of sync with VERIFICATION and with what actually happened.
2. **"Pool ~1.3 MB" is unverified and likely wrong** (see hypothesis above).
3. **M1/M2 waived** despite AGENTS.md requiring Skeptic passes; unanswered findings may
   exist. The M1 finding about the LED block (`0xC02200A0` "never used") was rebutted, but
   only that one finding is recorded as resolved.
4. **`task.c` bl_match is testing sibling-body constants** on 30D hardware; its result is
   not interpretable as "bootloader matches."
5. **No size guard in build.** `link.ld` reserves 8 KB (`0x17E000`–`0x180000`) and the
   whole image (code + data + bss) must fit; `build.sh` does not check `_image_end` against
   `0x180000`. Overflow would silently corrupt pool memory.
6. **Integrity gate is shallow.** `boot.c` checks only 3 words of `usrInit` plus
   `_bss_end <= sysMemTop`. A wrong/partial firmware sharing those words passes.
7. **No RISK_REGISTER entry for the runtime crash** (86400-byte probe) or for the
   non-functional warm restart, despite R-01/R-02/R-11 being the relevant risks.
8. **`task.c` was edited in the working tree without a commit or a note in VERIFICATION**
   beyond the diff; the crash incident is not formally logged.
9. **Emulator claim not reproducible**: `emu_boot.py` not committed; no CI/test for the
   runtime boot path.

## What is NOT evidence

- `[HOST]` film-engine tests validate portable image math only; they say nothing about
  camera behaviour, timing, or memory.
- `[EMU]` up to the usrInit hand-off does not imply warm-restart success, app startup, pool
  sufficiency, or input/display correctness. CP15 is not modelled.
- LED blink patterns are observable output with no persistent artifact; attribution to our
  payload's specific code path is inferred, not proven.
- `20D ≡ 20Da` byte-identical says nothing about the 30D's readout window (different
  body, 2007 ROM, only the engine code is shared).
- Presence of `LiveviewImagePass`/`SetLvFrameRateTime` strings does not imply full-field
  preview capability.
- Address lists are `[RE]` from scans/xrefs; none are `[EXEC]`-validated except
  `0xC02200A0`.
- The user's recovery report is anecdotal; no independent verification of post-test camera
  state beyond the user's statement.

## Recommended next steps (offline only)

1. **Reconcile docs first.** Update ROADMAP Phase 0 checkbox, PROJECT_STATE Phase 2 status
   ("executed, did not complete startup"), PHYSICAL_VALIDATION LED protocol and FIR-availability
   notes to match `diag.c` and the built artifact. Mark waived Skeptic passes explicitly.
2. **Log the incidents.** Add RISK_REGISTER entries for (a) the 86400-byte probe crash and
   (b) the non-functional warm restart; note recovery method.
3. **Reproduce the emulator claim.** Commit `emu_boot.py` (or a `tools/` equivalent) and
   automate the clone-vs-ROM comparison; add an image-size check to `build.sh`.
4. **Measure, don't hypothesize.** Instrument the warm-restart path to report pool free and
   the last successful stage (which init completed, whether `CreateTask` succeeded, whether
   the menu task ran). Determine the actual cause of the frozen startup before attributing
   it to pool or sub-MCU.
5. **Pin address provenance.** On a 30D ROM dump: locate the 30D's `create_task_cmd_shell`
   equivalent, FIO wrappers, boot-flag location, and display shadow table; replace the
   5D/400D constants in `bl_match` or relabel them as "sibling comparison only."
6. **Check the fingerprint distinguishes versions.** Compare SL_FP_* words against 1.0.4/1.0.5
   (if available) to confirm the gate actually rejects older firmware.
7. **Hold the line on persistence.** Do not call `EnableBootDisk` or touch NVRAM until a
   warm-restart test ends with the camera shooting normally (R-01, M4).

## Verdict

`[EXEC]` for the **volatile diagnostic payload** is supported, but thinner than the repo's
rhetoric implies: LED attribution is inferred, the M2 Skeptic pass was waived, and there is
no persistent artifact. The **resident runtime is not functional** — both warm-restart tests
failed to bring the camera to normal operation, and the "pool exhaustion" / "sub-MCU" causes
are unverified hypotheses, one of which is internally inconsistent with the repo's own RAM
map. `[FEAT]`/`[PHOTO]` remain none.

Recommendation: keep `[EXEC]` scoped to the diagnostic only; do not advance Phase 2 to
"functional"; block any bootflag/NVRAM work; and require a retroactive M2 Skeptic pass plus
a **functioning warm-restart milestone** (camera shoots normally after restart, or a
documented, repeatable, instrumented failure) before the next hardware run. The next
acceptance milestone is not another LED blink — it is a camera that boots and shoots after
our code runs.