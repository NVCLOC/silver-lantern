# Skeptic Review — Silver Lantern M3 (Runtime Failure Diagnosis)

Independent Skeptic pass, 2026-11-30. Scope: offline only; no hardware touched. Baseline
commit `bd432e2`. Subject: `docs/RUNTIME_FAILURE_DIAGNOSIS.md` (plus `PROJECT_STATE.md`,
`VERIFICATION.md`, `RISK_REGISTER.md`, `ROADMAP.md`, `HARDWARE_MAP.md`,
`docs/PLATFORM_CONTRACT.md`, `tools/m3_checks.py`, and the runtime source under
`payload/runtime/`).

AGENTS.md milestones M0–M3 require a Skeptic pass before proceeding. M1 and M2 were
waived by the user; this review covers M3. It does not re-run hardware.

## Confirmed observations

- **Boot-flag address 0xF8000004 is well supported [RE].** Disassembly of
  `EnableBootDisk`/`DisableBootDisk` (0xFF9373C8/0xFF9374AC) computes `r6 = 0xF0000004 + 0x8000000 = 0xF8000004`,
  then `mvn r3,#0` (0xFFFFFFFF) / `mov r3,#0` followed by `str r3,[r7,r2]` at the
  boot-flag offset, and programs the flash sector. Direct code evidence, not table
  inference. This is the strongest new [RE] fact in M3.
- **usrInit integrity words verified on MAIN_FIRMWARE** (0xFF810C0C=0xE1A03000,
  0xFF810C18=0xE59F0040, 0xFF810C60=0xFF810A10). Reproduced.
- **VxWorks pool reconciliation is arithmetically correct.** `usrInit` calls
  `kernelInit(usrRoot, 0x4000, 0x2CE70, sysMemTop())` with `sysMemTop()=0x180000`, so the
  pool is `[0x2CE70, 0x180000) ≈ 1.39 MB`. Canon heap `[0x200000,0x800000)` and image
  buffers `0x800000+` are separate regions. The "1.3 MB vs 6 MB" contradiction is
  resolved and was a category error (kernel pool vs. Canon heap).
- **Display shadow table addresses have the claimed literal-pool counts** in
  MAIN_FIRMWARE: 0x0001B7D8 ×2, 0x0001BAC8 ×2, 0x00008B44 ×20 (little-endian word
  occurrences). [RE] only — counts are occurrences, not proof of function.
- **Emulator reproduces clone entry [EMU].** 21 IO writes, DMA src=0xFFB58FD0
  dst=0x1900 len=0xD5F0, entry into the clone with r0=2, 0 stray RAM pages outside the
  reserve/stack/.data regions. Clone-vs-ROM comparison shows only the 2 intended changes.
- **Warm restart did not restore normal operation.** Test A (64 KB reserve): task ran
  (3 blinks) then black LCD, no shooting, no capture files. Test A2 (8 KB reserve):
  Canon menu appeared but frozen — no input, no capture files. Recovery only by battery
  removal. [EXEC] remains scoped to the volatile diagnostic payload.
- **Reserve size affects symptoms** (64 KB → black LCD, 8 KB → frozen menu) but 8 KB
  still fails completely. The diagnosis's own text records this.
- **`tools/m3_checks.py` passes all its checks** as written. (See defects: several checks
  are tautologies/existence checks, so "passes" is weak evidence.)
- **Engine tests 38 passed / 0 failed** per `engine/tests/RESULTS.md` [HOST]. These
  validate portable image math only and are correctly labelled as such in RESULTS.md.

What the diagnosis got right: it does not promote [EMU] to [EXEC], it does not claim a
root cause, it keeps the acceptance gate as "camera boots and shoots normally," and it
preserves the no-persistence/no-bootflag stance. Those are the honest parts. The
problems are below.

## Hypotheses (unverified)

These are the diagnosis's own §6 hypotheses plus gaps it did not state. None has measured
evidence. All must be treated as unverified.

1. **Warm-reset transcription error (late manifestation).** The emulator skips all 8 CP15
   ops (`mcr`/`mrc p15`) and stops at clone entry; it never executes Canon's app layer.
   A transcription error in the warm-reset block that only manifests during app init
   would be invisible. Test A running our task shows early boot partially worked, but app
   failure is consistent with a late transcription error too. Not measured.
2. **Canon app init incomplete / task not started.** The menu visible in A2 implies
   partial init, but whether `sl_root` ran, whether `CreateTask` succeeded, and whether
   `sl_task` ever executed are all unknown — there is no persistent artifact or log
   capture. The 3 opening blinks were reportedly missed by the user in the diagnostic
   test; attribution is inferred.
3. **VxWorks pool exhaustion.** Weakened but not disproven by the 8 KB reserve (0.6%).
   The diagnosis's "unlikely to be the sole cause" rests on an unverified assumption
   about Canon's allocator granularity: a 4.6% (64 KB) reduction at pool top could break
   a specific large contiguous allocation even if small ones succeed. No measurement of
   free pool exists. The confidence claim is speculation.
4. **Power/input sub-MCU stuck in firmware-update mode.** No evidence. The diagnosis §6
   labels this "Unsupported (no evidence)" while Test A2 / VERIFICATION records it as
   the "Leading hypothesis (unverified)" — an internal contradiction (see defects).
   Input-not-started, polling-not-armed, and LV-state explanations are equally plausible.
5. **Task starving the CPU or corrupting RAM via a misidentified bitmap buffer.** This is
   the most important unexamined contributor and the diagnosis does not discuss it.
   `task.c` searches 0x0001B7D8–0x0001BAC8 for words that pass `plausible()` (range
   0x00200000–0x02000000) and `looks_like_bitmap()` (≥2 distinct high-nibbles in 64
   bytes), then writes bands into that buffer for 30 iterations. If the heuristic
   misidentifies a non-framebuffer, it writes into arbitrary RAM. The "frozen menu"
   could be our own band drawing, not Canon's frozen UI. R-13 covers the 86400-byte
   probe crash but not heuristic writes. This is a plausible cause of both the freeze
   and a crash, and it is currently unexamined.
6. **`bl_match` 5D/400D constants on 30D hardware.** 0xFFFF8AE0/0xFFFF89F0 are in the
   bootloader region, not in MAIN_FIRMWARE. The result is not interpretable as
   "bootloader matches" on a 30D. The code still frames band 1 as "bootloader matches
   the 5D/400D boot-flag routines" (see defects).
7. **Identity fingerprint sufficiency.** Collision resistance unanalyzed; not checked
   against 1.0.4/1.0.5 to confirm it distinguishes versions. All four words lie inside
   the extracted MAIN_FIRMWARE image, so the "must re-verify on a full ROM dump including
   the bootloader region" caveat is partly moot; the real gap is version discrimination.
8. **Heartbeat attribution.** The slow blink is attributed to our payload's loop. Plausible
   given the fingerprint gate and the pattern, but no timing measurement or persistent
   artifact confirms it was our code rather than a Canon routine triggered by an
   unexpected state.
9. **Boot-flag / bootloader entry addresses are 30D-correct.** 0xF8000004 is verified;
   0xFFFF8AE0/0xFFFF89F0 and the `create_task_cmd_shell` offset are not.
10. **Display buffer address is runtime-set and unknown.** `task.c`'s heuristic is the
    only probe; no confirmation that any found buffer is the actual LCD framebuffer.

## Defects / errors

1. **`tools/m3_checks.py` check #3 is a tautology.** `check(True, "boot-flag address
   derived = 0xF8000004 (see m3_bootflag.py)")` always passes and verifies nothing. The
   diagnosis's claim of "automated offline checks — integrity words, boot-flag address,
   pool-size derivation, emulator reproducibility prerequisites" overstates: the
   boot-flag address is not checked by the script at all.
2. **`m3_checks.py` is not reproducible in a fresh clone.** It reads
   `artifacts/recovered_scratchpad/.../item1_MAIN_FIRMWARE.bin`, which is git-ignored.
   "Run before any hardware test" is misleading for anyone without the recovered
   scratchpad.
3. **`m3_checks.py` checks #5–#7 are existence/string-presence checks**, not substance
   (file exists, "8192" and "exceeds" substrings in build.sh, PLATFORM_CONTRACT.md
   exists). These inflate the "compatibility validation strengthened" claim.
4. **The diagnosis claims `bl_match` is "labelled 'sibling comparison only'" in code.**
   It is not. `task.c` band 1 is documented as "solid = bootloader matches the 5D/400D
   boot-flag routines / fine stripes = it does not", and the file header describes the
   reads as "boot-flag word, two bootloader entry words." The "sibling comparison only"
   label exists only in the diagnosis and in `VERIFICATION.md`, not in the code that an
   operator would read. Overstated.
5. **Hypothesis-ranking internal inconsistency.** §6 marks the sub-MCU hypothesis
   "Unsupported (no evidence)" while Test A2 and VERIFICATION record it as the "Leading
   hypothesis (unverified)." These cannot both be the project's position. Pick one and
   say why.
6. **Unverified assertion presented as fact.** Hypothesis 5 states "Canon uses it
   [prio 0x19] for CFTestTask." No evidence in HARDWARE_MAP or the event-proc table
   supports the CFTestTask priority claim. It is used to dismiss the CPU-starvation
   hypothesis.
7. **Premature causal claim.** Hypothesis 7 declares ROM address errors in task.c "Not
   causal for startup failure" on the assumption that "menu/freeze happens before task
   runs." But the task runs after a 30 s `msleep` following `usrRoot` return, and the
   freeze could be caused by the task's own heuristic buffer writes. The causal
   conclusion is unsupported.
8. **"Pool exhaustion unlikely as sole cause" is speculation about allocator behaviour.**
   The 0.6%/4.6% percentages are correct arithmetic, but the inference about Canon's
   allocation granularity (contiguous vs. pooled) is unmeasured. The diagnosis presents
   reasoning as if it were evidence.
9. **Emulator count precision is undocumented.** The ROM warm-reset block
   0xFF81017C–0xFF810244 is 50 words (42 non-CP15). The diagnosis's "verified 48/48
   insns identical" implies a 48-word range whose boundary and CP15 inclusion are not
   stated. (Minor, but the number cannot be reproduced from the given range.)
10. **CP15 transcription is never executed or verified at runtime.** The emulator skips
    all 8 CP15 ops. The diagnosis lists the warm-reset block under "Covers" without
    noting that the most error-prone part of a warm reset (MPU/cache/TCM) is not
    exercised. This overstates emulator coverage.
11. **The heuristic buffer write risk is not addressed.** `task.c` writes to a buffer
    selected by a 64-byte distinct-nibble heuristic. This is a plausible cause of the
    frozen menu and a crash risk, and it is not covered by R-13 (which covers large
    probes only). The diagnosis does not mention it; RISK_REGISTER has no entry.
12. **Status-contradiction fix is unverified.** The diagnosis marks "Status contradictions
    (ROADMAP/PROJECT_STATE/PHYSICAL_VALIDATION)" as "Fixed (commit aecbfb2)." ROADMAP
    and PROJECT_STATE were updated, but there is no evidence `PHYSICAL_VALIDATION.md`
    was reconciled (the earlier Skeptic review flagged it stale: FIR "does not exist
    yet", LED protocol mismatched to `diag.c`). Unverified.
13. **Framing risk in §1.** The "Reproduced offline verification" table lists
    38 engine tests (host image math) first, alongside runtime checks, which can read
    as runtime verification. They are not.
14. **"1834 B" runtime size claim unverified in this environment** (no ARM toolchain
    present). Consistent with `build.sh`'s size guard but not reproduced here.
15. **"0 pages stray RAM writes" is partly tautological.** The emulator excludes the
    reserve `[0x17E000,0x180000)` and stack `[0x1000,0x1900)` by construction, and
    filters `.data` pages in the print. The check validates the emulator's own
    exclusions, not absence of stray writes in any absolute sense.

## What is NOT evidence

- `[HOST]` engine tests validate portable image math only; nothing about camera behaviour,
  timing, or memory.
- `[EMU]` up to clone entry does not imply warm-restart success, app startup, pool
  sufficiency, input/display correctness, or CP15 correctness.
- LED blink patterns / heartbeat are observable output with no persistent artifact;
  attribution to our code path is inferred.
- `20D ≡ 20Da` byte-identical says nothing about the 30D's readout window.
- Presence of `LiveviewImagePass`/`SetLvFrameRateTime` does not imply full-field preview.
- Address lists are [RE] from scans/xrefs; only 0xC02200A0 ([EXEC]) and 0xF8000004 ([RE],
  direct disassembly) are well supported. 0xFFFF8AE0/0xFFFF89F0 and `create_task_cmd_shell`
  are unverified.
- The user's recovery report is anecdotal; no independent verification of post-test state.
- `m3_checks.py` passing is weak evidence (tautological boot-flag check, existence checks).
- Pool-exhaustion / sub-MCU / transcription hypotheses are unmeasured.
- The "0 pages stray RAM writes" emulator result is relative to its own exclusions.

## Recommended next steps (offline only)

1. **Fix `m3_checks.py`.** Replace the tautological boot-flag check with an actual
   assertion (or remove it and rely on `m3_bootflag.py` with a WSL-free path). Make the
   firmware path configurable via env/arg with a clear error. Add a check that the reserve
   base in `rom30d.h` matches `link.ld`. Document the git-ignored firmware dependency.
2. **Relabel `bl_match` in `task.c`** as "sibling comparison only (5D/400D constants;
   not 30D-verified)" and remove the "bootloader matches" interpretation from the band
   descriptions. Better still, remove the diagnostic display write until a safe buffer is
   proven — the heuristic write is a crash/corruption risk and a plausible cause of the
   frozen menu.
3. **Add a RISK_REGISTER entry (R-15)** for heuristic buffer writes / display-probe
   corruption, and keep R-13/R-14 open.
4. **Instrument the warm-restart path** to record: clone entered (yes/no), `sl_root`
   ran, `CreateTask` result, `sl_task` ran, bitmap buffer found (yes/no and address),
   and pool free if queryable. Persist via CF if FIO becomes available; otherwise encode
   as LED codes. This converts the §6 hypotheses into measurements.
5. **Answer the single most important diagnostic question:** is the "frozen menu" Canon's
   menu or our band drawing overwriting a misidentified buffer? Answerable by disabling
   the band write (and the buffer search) and re-running on hardware. Do this before
   attributing the freeze to pool or sub-MCU.
6. **Verify the fingerprint distinguishes versions.** Compare `SL_FP_*` against 1.0.4/1.0.5
   if available.
7. **Reconcile `PHYSICAL_VALIDATION.md`** with current state (FIR exists; LED protocol
   matches `diag.c`).
8. **Hold the line on scope.** No film engine, menu system, or Live View expansion until
   a warm restart yields a shooting camera. No bootflag/NVRAM work (R-01, M4). The M1
   full report should be recovered or its findings explicitly waived in writing.
9. **Re-run the waived M1/M2 findings** that remain unanswered before the next hardware
   run.

## Verdict

`[EXEC]` remains scoped to the volatile diagnostic payload only. The M3 diagnosis is a
genuine improvement in documentation and reconciles the memory map, but its hypothesis
ranking is not backed by measurement, contains an internal contradiction (sub-MCU
"unsupported" vs. "leading"), overstates the strength of its automated checks (a
tautological boot-flag check), does not address the most plausible unexamined
contributor (heuristic buffer writes), and leaves `PHYSICAL_VALIDATION.md` unverified.
The resident runtime is still not functional.

Do not advance Phase 2 to "functional"; do not touch the bootflag or NVRAM. The next
acceptance milestone is a warm restart that ends with the camera shooting normally, with
the cause of the prior failures documented by measured evidence — not another hypothesis
table. Skeptic sign-off for M3 is **conditional** on items 1–5 above; the diagnosis
itself does not yet earn an unconditional pass.