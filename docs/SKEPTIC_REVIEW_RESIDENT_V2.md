# Skeptic Review — Resident Payload V2 (post-fix re-review) — M4 prep

**Reviewer:** Skeptic subagent (independent).
**Date:** 2026-11-30.
**Scope:** Offline only. No hardware, no flash. Source: `payload/resident/*` plus
Canon 30D 1.0.6 ROM (`artifacts/.../item1_MAIN_FIRMWARE.bin`). ROM addresses verified
by direct disassembly (capstone) using load base **0xFF810000** (correct base; the
firmware image starts at 0xFF810000, not 0xFF800000).

**Verdict: APPROVE for FIR-first test (no bootflag).** All three blocking bugs (A, B, C)
are fixed correctly, and BSS zeroing is added correctly. No new blocking issues found.
Non-blocking items (c9 lockdown, task relocation) remain tracked for M4.

---

## 1. Bug A fix — thunk encoding

Source line 72: `ldr r1, =0xE51FF004` (`ldr pc,[pc,#-4]`), stored at `0xFF811328`;
`sl_hook` stored at `[r0,#4]` = `0xFF81132C`.

Verification: at execution, PC = `0xFF811328 + 8 = 0xFF811330`; offset `-4` → load from
`0xFF81132C` = `sl_hook`. This is the standard ML thunk form and matches the required
target. **Correct.** (Previous encoding `0xE59FF000` loaded from `0xFF811330` = Canon's
`pop {pc}` → crash; fixed.)

## 2. Bug B fix — cache enable order

Entry sequence (lines 38–84) now:
1. Disable interrupts (I/F bits).
2. Disable I-cache (c1 bit 12) **and** D-cache (c1 bit 2).
3. Invalidate I-cache (c7,c5,#0) and D-cache (c7,c6,#0).
4. Drain write buffer (c7,c10,#4).
5. Enable I-cache **and** D-cache.
6. Read target lines (`0xFF81018C`, `0xFF810190`, `0xFF811328`) to populate D-cache.
7. Write fakes (NOPs + thunk + `sl_hook`).
8. Drain write buffer.
9. Restore interrupts.
10. Jump to `0xFF810000`.

This matches the required canonical order and the field-tested ML sequence. D-cache is now
on, so `str` to the ROM addresses is captured by D-cache (dirty lines) instead of being
discarded. **Correct.**

## 3. Bug C fix — sl_hook epilogue

Fixed epilogue (lines 107–109):
```
ldmfd   sp!, {r0-r3, ip, lr}   /* restore scratch regs */
add     sp, sp, #4              /* dealloc F's arg slot */
ldmfd   sp!, {pc}              /* pop F's saved lr -> pc */
```

Verified against the ROM. The hooked function F starts at `0xFF8112E4`:
```
0xFF8112E4: push {lr}            (str lr,[sp,#-4]!)
0xFF8112F0: sub sp, sp, #4       (arg slot for CreateTask's 5th param)
...
0xFF811328: bl 0xFFB171C0        (CreateTask)   <- hook point
0xFF81132C: add sp, sp, #4
0xFF811330: pop {pc}             (ldr pc,[sp],#4)
```
So at hook entry, sp → F's 4-byte arg slot, with F's saved `lr` immediately above it
(sp+4). F's body clobbers `lr` via many internal `bl` calls, so `lr` is **not** F's
caller.

Stack trace of the fixed epilogue:
- `stmfd sp!,{r0-r3,ip,lr}` (entry) pushes 24 B below the arg slot (net +24).
- Each CreateTask does `str ip,[sp,#-4]!` + `add sp,sp,#4` (net 0) ×2.
- `ldmfd sp!,{r0-r3,ip,lr}` pops 24 B (sp back to arg slot).
- `add sp,sp,#4` removes F's arg slot (sp → saved lr).
- `ldmfd sp!,{pc}` pops F's saved lr into pc and advances sp.

Net stack delta: 0 (relative to F's caller frame); return target = F's saved lr = F's
caller. **Stack balanced; returns to F's caller.** (Previous `mov pc,lr` jumped into the
middle of F and left sp 8 B too low; fixed.)

Register preservation: r0–r3, ip restored; F discards CreateTask's return value and
uses no registers after the call, so this is safe. `lr` is restored to a stale value but
is unused thereafter, matching Canon's original behaviour.

## 4. BSS zero loop

Lines 27–35:
```
ldr r0, =_bss_start
ldr r1, =_bss_end
mov r2, #0
0:  cmp r0, r1
    beq 1f
    str r2, [r0], #4
    b 0b
1:
```
`link.ld` defines `_bss_start`/`_bss_end` with 4-byte alignment, so the word loop is
exact with no partial tail. Runs before stack assignment (no stack use, no calls), with
caches still off — correct for device/RAM stores. Numeric labels `0`/`1` do not collide
with the earlier delay loop's label `1` (nearest-label resolution; the delay loop's
`bne 1b` binds to its own label). **Correct.**

## 5. New issues introduced by the fixes

None blocking. Minor observations (non-blocking, tracked for M4):

- **c9 lockdown not added** (carried from V1 §8): the fake relies on D-cache residency
  without pinning the lines. Non-blocking for the FIR boot test; required before M4/
  bootflag. Still open.
- **Task relocation** (Bug D, carried): `sl_task` and `sl_hook` live at `0x00800000+`
  (image-buffer region) and may be clobbered by Canon during capture/develop. For the
  FIR boot test (no capture) this will not trigger. Still open for M4.
- **Interrupt restore**: entry re-enables I/F before jumping to `0xFF810000`. This
  follows the approved plan; low risk at this stage (interrupt controller not yet
  enabled). No change requested.
- **LED heartbeat** uses `0xC02200A0` bit 1 (`[EXEC]`-confirmed address) via
  `rom30d.h`. Fine.

No crash-inducing or silent-no-op defects found in the fixed source.

## 6. FIR-first test (no bootflag)

Approved. The image still uses the flasher convention (`b real_entry` + `.space 0xB8`
→ `real_entry` at `0x008000BC`), so the same binary runs from both the FIR flasher
path and the bootflag path. No bootflag write, no NVRAM, no persistent state in this
test. `build.sh` supports `OFFICIAL_DEC`/`K1`/`K2` packaging to `30D00107.FIR`.

---

## Recovery mechanisms — 30D-confirmed vs. sibling-assumed

Re-verified against the ROM and source. The V1 table stands, with the following
confirmation notes:

| Mechanism | 30D status | Evidence |
|---|---|---|
| `EnableBootDisk` / `DisableBootDisk` (`0xFF9373C8` / `0xFF9374AC`) | **Confirmed [RE]** | Direct disassembly: both compute `r6 = 0xF8000004` (`mov r6,#0xF0000004; add r6,#0x08000000`) and operate on that address. |
| Reversibility of DisableBootDisk | **Not tested on 30D** | Routine confirmed; effect unverified. Assumed from siblings. |
| Firmware re-flash via *Firmware update* menu | **Confirmed [EXEC]** | User re-flashed 1.0.6 on 2026-11-30. |
| Battery removal | **Confirmed [EXEC]** | User-performed; clean recovery. |
| CF card removal disables AUTOEXEC.BIN boot | **Assumed from siblings** | 5Dc/400D/350D inference; not `[RE]`/`[EXEC]` on 30D. Do not present as 30D-tested. |
| Re-flashing official Canon FIR restores normal boot | **Confirmed conceptually** | Same channel as firmware update (user-performed 1.0.6). |
| Warm-reset block at `0xFF81017C` (`mov r1,#0x78`; I-cache inv at `0xFF81018C` = `0xEE071F15`; D-cache inv at `0xFF810190` = `0xEE071F16`) | **Confirmed [RE]** | Direct disassembly. |
| CreateTask at `0xFF811328` (`bl 0xFFB171C0`), Startup entry `0xFF810F9C`, name `"Startup"` at `0xFF810F50` | **Confirmed [RE]** | Direct disassembly. |
| Cold-boot entry `0xFF810000` = `mov r0,#2; b 0xFF810054` | **Confirmed [RE]** | Direct disassembly. |
| No I/D-cache invalidate on cold path before `0xFF811328` | **Confirmed [RE]** (per V1 scan) | Scan of `0xFF810000`–`0xFF811328`. |

**Skeptic note (unchanged):** do not tell the user that removing the card guarantees
recovery as if 30D-tested. Battery removal and re-flash are the 30D-confirmed recovery
paths.

---

## What would change this verdict

- A hardware test of the fixed build showing no LED → investigate §4 of V1 (later cache
  invalidate on cold path) and Bug D (relocation) before blaming the approach.
- Discovery that a fix was not actually applied to the built binary → re-review the diff.

*Evidence tags: ROM facts `[RE]` (disassembled from `item1_MAIN_FIRMWARE.bin` at the
addresses cited, base 0xFF810000). No `[EXEC]` claimed. Host/emulator success is not
evidence of camera compatibility (AGENTS.md rule).*