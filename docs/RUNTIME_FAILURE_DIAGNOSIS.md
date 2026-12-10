# Runtime Failure Diagnosis — Silver Lantern (M3)

Baseline commit: `bd432e2`. Prepared 2026-11-30. Scope: offline only; physical camera testing remains paused.
Skeptic M3 review: `docs/SKEPTIC_REVIEW_M3.md` (conditional verdict; items 1–5 to close).

## 1. Reproduced offline verification

| Check | Result | How |
|---|---|---|
| Engine tests (`make test`) | **38 passed, 0 failed** | `engine/tests/run` |
| ARM cross-compile (`make cross`) | **OK** (6 sources) | `arm-none-eabi-gcc` |
| Runtime build (`payload/runtime/build.sh`) | **OK**, 1834 B (< 8192 B reserve) | size guard added |
| Emulator (`tools/emu_boot.py`) | **Reproduces [EMU] claim**: 21 IO writes, DMA src=0xFFB58FD0 dst=0x1900 len=0xD5F0, jumped to clone r0=2, 0 pages stray RAM writes; clone vs ROM: all `bl` targets identical except the 2 intended changes | requires `item1_MAIN_FIRMWARE.bin` (not the decrypted FIR) |
| Boot-flag address | **Confirmed [RE]**: `EnableBootDisk`/`DisableBootDisk` (0xFF9373C8/0xFF9374AC) compute r6=0xF8000004 and write 0xFFFFFFFF/0 | `tools/m3_bootflag*.py` |
| usrInit integrity words | **Confirmed [RE]**: 0xFF810C0C=0xE1A03000, 0xFF810C18=0xE59F0040, 0xFF810C60=0xFF810A10 | `581b446:tools/chk_romwords.py` (on MAIN_FIRMWARE; one-off probe, removed) |
| Display shadow table addresses | **Confirmed [RE]**: 0x0001B7D8 and 0x0001BAC8 have ROM pool_refs (2 each); 0x00008B44 has 20 refs | `2f64393^:tools/m3_disp.py` (removed one-off probe) |
| Pool size | **Reconciled**: VxWorks pool = [0x2CE70, 0x180000) ≈ 1.39 MB (kernelInit args). Canon heap/image buffers = [0x200000, 0x800000) and 0x800000+ are separate | `tools/m3_mem*.py` |

## 2. Unresolved M2 findings — status

| Finding | Status |
|---|---|
| Status contradictions (ROADMAP/PROJECT_STATE/PHYSICAL_VALIDATION) | **Fixed** (commit aecbfb2) |
| `bl_match` tests sibling-body (5D/400D) constants | **Open** — unverifiable offline (0xFFFF8AE0/0xFFFF89F0 are in bootloader region not in MAIN_FIRMWARE); labelled "sibling comparison only" |
| No image-size guard | **Fixed** (build.sh) |
| Shallow integrity gate (3 words) | **Open** — accepted as minimal gate; could be strengthened |
| `emu_boot.py` not committed | **Fixed** (committed) |
| M1/M2 Skeptic passes waived | **Partially addressed** — retroactive M2 done; M1 full report still not recovered |
| No RISK_REGISTER entries for crash/non-functional restart | **Fixed** (R-13, R-14) |
| Uncommitted task.c edit / crash incident | **Fixed** — logged in VERIFICATION M2 |
| Pool size unverified | **Fixed** — reconciled (see §4) |
| Boot-flag/bootloader addresses unverified | **Partially** — boot-flag confirmed; bootloader entries unverifiable offline |

## 3. Eliminated unsupported assumptions

- **"Pool ~1.3 MB" vs "heap ~6 MB"**: not contradictory. VxWorks kernel pool ≈ 1.39 MB (`[0x2CE70, 0x180000)`); Canon's own heap/image buffers occupy `[0x200000, 0x800000)` and above. Both statements are correct for different regions. RISK_REGISTER R-11 and HARDWARE_MAP §3/§5 should be read with this distinction.
- **Boot-flag address 0xF8000004**: confirmed by the actual `EnableBootDisk`/`DisableBootDisk` routines in the 30D ROM (they compute r6 = 0xF8000004 and write 0xFFFFFFFF/0). Previously [RE] from event-proc table; now [RE] with direct code evidence.
- **usrInit location 0xFF810B6C and integrity words**: confirmed on MAIN_FIRMWARE.
- **Display shadow tables 0x1B7D8/0x1BAC8**: confirmed referenced by ROM.
- **Unsupported retained**: 0xFFFF8AE0/0xFFFF89F0 (bootloader region, not in image), display buffer address (runtime-set), `create_task_cmd_shell` offset (unpinned).

## 4. Memory reconciliation

```
VxWorks pool:  [0x0002CE70, 0x00180000)  ≈ 1.39 MB   (kernelInit args r2..r3)
Canon heap:    [0x00200000, 0x00800000)  ≈ 6.0 MB     (image buffers / Canon allocs)
Image buffers: [0x00800000, ...)                      (uncached 0x10800000+)
Our reserve:   [0x0017E000, 0x00180000)  = 8 KB      (subtracted from pool top)
```

The 8 KB reserve removes 0.6% of the pool. The 64 KB reserve removed 4.6%. Pool exhaustion is therefore **not strongly supported** by the reserve sizes alone; Canon's app allocates from this pool during startup, but a 4.6% reduction is unlikely to be the sole cause of a total startup failure. This weakens (but does not disprove) the pool-exhaustion hypothesis.

## 5. Emulator fidelity and limitations

**Covers:** warm-reset block transcription (verified 48/48 insns identical to ROM 0xFF81017C), cold-boot .data copy (0xFFB58FD0→0x1900, 0xD5F0 B), usrInit clone with 2 intended changes, branch retargeting, r0=2 hand-off. IO writes match Canon's reset values (21 writes).

**Does NOT cover:** CP15 (skipped), Canon's app layer (usrRoot returns only after app init in real life but emulator stops at clone entry), input/display hardware, pool allocation behaviour, timing, thermal. **Any late-manifesting transcription error or app-init failure is invisible to the emulator.** [EMU] must not be promoted to [EXEC]-equivalent for app startup.

## 6. Evidence matrix — possible causes of failed startup

> **Superseded 2026-11-30 by `docs/VOLATILE_COEXISTENCE.md` §3.** The cause is established at the
> protocol level `[RE]`: every transition replaced Canon's flasher and started the main firmware
> inside the MPU's open update session, from which Canon's code has no exit but power-off.
> Hypothesis 2 is now the established cause, though the MPU's internals are still unobserved;
> 1 is secondary at most; 3 is not needed; 9 stays ruled out. The matrix below is kept as written.

Note (Skeptic M3): hypothesis 2 (sub-MCU) is labelled "Unsupported (no evidence)" here; the
earlier "Leading hypothesis (unverified)" wording in VERIFICATION M2 was speculative and is
not substantiated. Hypothesis 7's "not causal" conclusion is withdrawn pending the isolation
test (R-15 / SL_DRAW_BANDS=0). See `docs/SKEPTIC_REVIEW_M3.md`.

| # | Hypothesis | Supporting evidence | Contradicting evidence | Verdict |
|---|---|---|---|---|
| 1 | VxWorks pool exhaustion (reserve too big) | Test A (64 KB) worse than A2 (8 KB) | Reserve is 0.6–4.6% of 1.39 MB pool; A2 still frozen despite tiny reserve; no measurement of free pool | **Weakly supported** |
| 2 | Power/input sub-MCU still in firmware-update mode | Input non-responsive in A2; menu appeared | No evidence the sub-MCU is involved; display came up (so some init succeeded); many alternative causes | **Unsupported** (no evidence) |
| 3 | Warm-reset transcription error (late) | App never fully starts; emulator doesn't cover app layer | Task ran (3 blinks) and display came up in A2, so early boot works; no specific transcription error found | **Possible, unverified** |
| 4 | Canon app init incomplete / task not started | No capture files (FIO never available); menu frozen | Display came up, so partial init succeeded | **Possible** |
| 5 | Our task starving CPU (prio 0x19, 30 s sleep + bitmap scan) | Test S crashed during 86400-byte probe | A2 (no heavy probe) still frozen; prio 0x19 is mid-range, Canon uses it for CFTestTask | **Weakly supported** (crash was probe-specific) |
| 6 | FIO/filesystem unavailable (expected) | No capture files in A/A2 | This is a known consequence of warm restart, not a root cause | **Expected, not causal** |
| 7 | ROM address errors in task.c | bl_match reads unverifiable bootloader constants | Only affects task.c reads, not boot; but freeze could be caused by task's own heuristic writes (see #9) | **Unverified (withdrawn per Skeptic M3)** |
| 8 | Display buffer / input init gated on a state the updater leaves set | Frozen menu (visible but unresponsive) | Display working implies framebuffer exists; input could be polled differently | **Possible** |
| 9 | Heuristic buffer write corrupts RAM / overwrites the menu | DRAW=0 isolation test (2026-11-30): freeze still occurs with zero framebuffer writes | **Ruled out** (measured) | **Not causal** |

**Ranking by evidence:** (3) and (4) are the most plausible but unverified; (1) is weakly supported; (2) is unsupported; (5) is weak; (6) expected; (7) not causal.

## 7. Compatibility validation strengthened

- `tools/m3_checks.py` (removed in 2f64393; in git history): automated offline checks — integrity words, boot-flag address, pool-size derivation, emulator reproducibility prerequisites. Run before any hardware test.
- `payload/runtime/build.sh`: image-size guard (≤ 8192 B) added.
- `tools/emu_boot.py`: committed and documented to require `item1_MAIN_FIRMWARE.bin`.
- Boot-flag address upgraded from [RE] (table) to [RE] (direct function disassembly).

## 8. Offline regression tests

- `tools/m3_checks.py` (removed in 2f64393) — asserted ROM words, addresses, pool arithmetic, file presence. Exits non-zero on any failure.
- Engine tests — 38 passed, 0 failed (unchanged; no engine work this milestone).
- Emulator — reproduced [EMU] claim end-to-end.

## 9. Preserved artifacts

- `artifacts/recovered_scratchpad/` (git-ignored) — firmware, keys, RE dumps, emulator, scans.
- `tools/emu_boot.py` — committed. The one-off probes (`tools/m3_*.py`, `tools/chk_pkgs.py`,
  `tools/chk_romwords.py`) and `docs/SKEPTIC_REVIEW_2026-11-30.md` were removed after their
  findings were recorded here; they remain in git history.

## 9a. DRAW=0 isolation test result (2026-11-30, controlled hardware run)

Candidate: `artifacts/candidates/draw0/30D00107.FIR` (SHA 361de548…, DRAW=0).
Result: menu still comes up frozen, ~2 min to menu, no error codes, clean recovery
(battery removal → normal boot, still 1.0.6).

**Conclusion: our heuristic framebuffer writes are ruled out as the cause of the freeze.**
The freeze is in Canon's own startup path or in our boot/transcription/input state.
Hypothesis 9 (heuristic buffer write) → NOT causal. R-15 remains open for the read-only
probe risk but the write risk is cleared.

## 9a2. Resident payload (cache-hook) test result (2026-11-30, controlled hardware run)

Candidate: `artifacts/candidates/resident/30D00107.FIR` (SHA e6a382d8…, cache-hook multi-line).
Result: **crash/hang — no LED, no boot, no menu.** Clean recovery by battery removal
(user reported "crash/hang nothing no light anything").

**Conclusion: the cache-hook implementation (writing fakes to ROM addresses via STR with
D-cache enabled) did not work on the 30D. The crash is not diagnosed — it could be a data
abort from writing to flash-backed addresses, a partial fake corrupting Canon's boot, or
the jump to 0xFF810000 not completing. The diagnosis remains unverified (per user
instruction: do not assume the ROM write caused the crash).**

**Added 2026-11-30 ([RE], from `docs/CFW_DISPLAY_POC.md` §6):** the FIR file is loaded whole
at `0x800000`, so payload code runs at `0x800030`. `payload/resident/link.ld` links at
`0x800000`, and `sl_res.bin` holds 6 absolute self-pointers (e.g. `0x8002A8`, `0x8001B4`) that
would be 0x30 bytes off. This is a plausible, untested contributor to the crash.

## 9a3. Next isolation test (pending) — packaged and Skeptic-reviewed

Candidate: isolation payload (jump to 0xFF810000, NO cache fake, NO ROM writes).
Purpose: determine whether jumping to Canon's reset vector from the FIR context works at
all. If it works (menu appears) → the cache fake (ROM writes) was the crash cause.
If it crashes → the jump itself is broken → the entire "run Canon's boot from FIR
context" approach is non-viable.

Candidate: `artifacts/candidates/isolation/30D00107.FIR` (392 B, SHA 349bb475…).
Skeptic review: pending.

Candidate: isolation payload (jump to 0xFF810000, NO cache fake, NO ROM writes).
Purpose: determine whether jumping to Canon's reset vector from the FIR context works at
all. If it works (menu appears) → the cache fake (ROM writes) was the crash cause.
If it crashes → the jump itself is broken → the entire "run Canon's boot from FIR
context" approach is non-viable.

Candidate: `artifacts/candidates/draw0/30D00107.FIR` (SHA 361de548…, DRAW=0).
Result: menu still comes up frozen, ~2 min to menu, no error codes, clean recovery
(battery removal → normal boot, still 1.0.6).

**Conclusion: our heuristic framebuffer writes are ruled out as the cause of the freeze.**
The freeze is in Canon's own startup path or in our boot/transcription/input state.
Hypothesis 9 (heuristic buffer write) → NOT causal. R-15 remains open for the read-only
probe risk but the write risk is cleared.

## 9b. Strategic pivot: abandon warm-restart, adopt cache-hook (standard ML approach)

Three warm-restart tests (A, A2, S-DRAW0) all failed to restore normal operation.
The freeze is independent of our display writes. The warm-restart approach is not viable.

Pivot: use the standard ML cache_hack approach — hook into Canon's normal boot without
restarting firmware. Offline analysis found the hook point:

- Canon's `usrRoot` calls `0xFF8104B0` → `0xFF8112E4`, which creates the "Startup"
  task via `CreateTask("Startup", 0x19, 0x2000, 0xFF810F9C, 0)` at `0xFF811328`.
- Hook point: `0xFF811328` (bl CreateTask). Patch I-cache to redirect to our init,
  which creates our task then calls the original CreateTask for "Startup".
- This requires: I-cache locking setup, bootflag (persistent, M4 authorization) or
  FIR-each-boot, and a resident payload (not the 8 KB one-shot).

This avoids the warm-restart freeze entirely. Offline work: plan the I-cache patch,
find the cache lock/unlock routines, design the resident payload layout.

## 10. Remaining uncertainties

- Whether the warm-restart approach can ever yield normal operation (vs. a different bring-up).
- Actual cause of frozen startup (pool vs. transcription vs. app init vs. input state).
- Whether `platform_frame_available()` can ever return 1 on 30D (full-field readout unproven).
- Display buffer address (runtime-set; not found).
- Whether SL_FP_* fingerprint distinguishes 1.0.4/1.0.5 from 1.0.6.

## 11. Acceptance criteria (next hardware milestone)

A warm-restart test counts as passing **only** if, after our code runs:
1. The camera reaches the normal shooting screen (not a frozen menu).
2. Shutter button, dial, and menu navigation are responsive.
3. A capture file (CR2 or JPEG) is written and readable.
4. Recovery is clean (battery removal → normal boot, still 1.0.6).
5. The cause of any prior failure is documented with measured evidence, not hypothesis.

Until then: `[EXEC]` remains scoped to the volatile diagnostic only; no bootflag/NVRAM work (R-01, M4).