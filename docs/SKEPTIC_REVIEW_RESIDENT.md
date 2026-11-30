# Skeptic Review — Resident Payload (cache-hook approach) — M4 prep

**Reviewer:** Skeptic subagent (independent).
**Date:** 2026-11-30.
**Scope:** Offline only. No hardware, no flash. Candidate reviewed from source
(`payload/resident/*`) plus Canon 30D 1.0.6 ROM (`item1_MAIN_FIRMWARE.bin`).
Candidate binary reported by lead: `/tmp/sl_res2/sl_res.bin` (608 B),
packaged `/tmp/sl_res2/30D00107.FIR` (656 B, SHA-256
`aa88e77ff4624799ba71a4837b5e6aef87dc0196ee85760b56d6ddabe2fa4567`).
Not present in this tree; review is source-based.

**Verdict: BLOCK (current candidate).** The strategy is sound and the FIR-first
test plan is approved, but the resident image as written contains three code
defects that will crash or silently no-op on hardware. Fix them, then this
becomes **APPROVE for FIR-first test, no bootflag**. No bootflag/NVRAM work
until a successful `[EXEC]` (R-01).

---

## 0. Reviewer stance

The cache-fake approach is the standard, field-tested Magic Lantern `cache_hack`
on DIGIC II (5Dc/40D/350D) and is the right pivot away from warm-restart. I am
not blocking the approach. I am blocking *this binary* because of concrete,
traceable bugs. Each is evidenced below with ROM addresses and ARM encodings.

---

## 1. Strategy plausibility on ARM946E-S (item 1)

**Plausible, with one implementation gap.**

- Canon 30D warm-reset block is at `0xFF81017C` (verified: `mov r1,#0x78; mcr c1`
  … `mcr c7,c5,#0` @ `0xFF81018C`; `mcr c7,c6,#0` @ `0xFF810190`). These are the
  I-cache and D-cache all-invalidate MCRs. Replacing them with NOP in I-cache is
  exactly the ML cache-fake technique.
- ARM946E-S has separate I/D caches and CP15 c9 lockdown registers. ML on DIGIC II
  does **not** rely on hardware lockdown for this hack; it relies on (a) keeping
  the target lines resident in D-cache (coherent instruction fetch on this SoC)
  and (b) faking the invalidate MCRs so they are never flushed. This is
  empirically established on 5Dc/40D. The 30D SoC is the same family, so
  plausibility is reasonable — but it is `[RE]`/sibling inference, not
  `[EXEC]` on 30D. Mark as "plausible, unverified on this body."
- **Gap vs. ML:** ML's `cache_hack` also drives the c9 lockdown registers to
  pin the lines against capacity eviction. This resident code fakes invalidates
  only and does not lock. On an 8 KB I-cache a 3-line fake is unlikely to be
  evicted during early boot, but it is not guaranteed. **Non-blocking for FIR
  test; required before M4/bootflag.** See §8.

## 2. Fake instructions (item 2)

| Address | Original (ROM) | Fake written | Correct? |
|---|---|---|---|
| `0xFF81018C` | `mcr p15,0,r1,c7,c5,#0` (inv I-cache) | `0xE1A00000` (`mov r0,r0` NOP) | Yes |
| `0xFF810190` | `mcr p15,0,r1,c7,c6,#0` (inv D-cache) | `0xE1A00000` | Yes |
| `0xFF811328` | `bl 0xFFB171C0` (CreateTask) | thunk + `sl_hook` | **Encoding bug — see below** |

**Bug A (BLOCKING): thunk encoding is wrong.**
Code writes `0xE59FF000` (`ldr pc,[pc,#0]`) at `0xFF811328` and `sl_hook` at
`0xFF81132C`. At execution, PC = `0xFF811328+8 = 0xFF811330`, so
`ldr pc,[pc,#0]` loads from `0xFF811330` — **not** from `0xFF81132C` where
`sl_hook` was stored. `0xFF811330` holds Canon's `pop {pc}` encoding → CPU
jumps to a non-address → crash.

Fix: use `ldr pc,[pc,#-4]` = `0xE51FF004`, which loads from `0xFF811330-4 =
0xFF81132C` = `sl_hook`. This is the standard ML thunk form. Change
`ldr r1, =0xE59FF000` → `ldr r1, =0xE51FF004`.

## 3. Entry sequence (item 3)

**Bug B (BLOCKING): D-cache is never enabled.**

Current sequence enables only I-cache (`orr #0x1000`). The fake mechanism writes
to ROM addresses via `str` and depends on those writes being captured by the
D-cache (dirty line). With D-cache disabled, `str` to a flash address is
discarded (flash is not writable via normal store) and no fake is retained →
hook is never installed → silent no-op (camera boots normally, no LED).

Also missing: disable + invalidate both caches before enabling, so stale lines
from the bootloader do not corrupt the fakes.

Required order (matches the canonical sequence in the task):
1. Disable interrupts.
2. Disable I-cache and D-cache (c1 bits 12 and 2).
3. Invalidate I-cache (c7,c5,#0) and D-cache (c7,c6,#0).
4. Enable both I-cache and D-cache.
5. Read target lines (populates D-cache): `0xFF81018C`, `0xFF810190`,
   `0xFF811328`.
6. Write fakes.
7. Drain write buffer (c7,c10,#4).
8. Restore interrupts.
9. Jump to `0xFF810000`.

The MMIO setup and stack assignment before step 1 stay as-is (they run with
caches off, which is correct for device memory).

## 4. Does the hook survive Canon's warm-reset block? (item 4)

**Yes for the two faked invalidates; risk from later paths.**

- Canon's cold-boot entry (`0xFF810000` → `0xFF810054` → `0xFF81008C` →
  `usrInit`) contains **no** I-cache or D-cache invalidate between
  `0xFF810000` and `0xFF811328` (verified by scan; only `0xFF81018C`/`0x90`
  hit, and those are in the warm-reset block which the cold path does not
  execute). So jumping to `0xFF810000` (cold boot) keeps the hook in D-cache
  without needing the fakes.
- The fakes at `0xFF81018C`/`0x90` are therefore not exercised on the cold path,
  but they are harmless and would protect the hook if a warm reset occurred later.
- TCM setup (c9) in the warm-reset block does not invalidate caches and does not
  evict these lines.
- Residual risk: any later Canon cache routine (e.g. `0xFFB2FE40+`) called
  before `0xFF811328` could invalidate. None found in the cold path scan, but
  usrInit/kernelInit internals were not fully audited. If the hook disappears
  (no LED after boot), this is the likely cause — non-destructive (camera boots
  normally, no hook).

## 5. Jump target (item 5)

**`0xFF810000` is correct.** It is Canon's cold-boot entry
(`mov r0,#2; b 0xFF810054`): MMIO setup + `.data` copy (`0xFFB58FD0` →
`0x1900`, `0xD5F0` B) + `usrInit(2)`. Jumping past it (to `0xFF810054` or
`0xFF81008C`) would skip the MMIO setup or the `.data` copy → broken globals.
Jumping to `0xFF81017C` (warm-reset start) would skip the `.data` copy
entirely (warm-reset tail goes straight to `usrInit`) → broken. Keep
`0xFF810000`.

## 6. sl_hook correctness (item 6)

**Bug C (BLOCKING): return path corrupts the stack.**

Current epilogue:
```
ldmfd sp!, {r0-r3, ip, lr}   /* restores clobbered lr, not F's caller */
mov     pc, lr                /* jumps to a mid-function address in F */
```

At hook entry, `lr` has been clobbered by F's internal `bl` calls
(`0xFFB17E84`, `0xFFB16CE8`, `0xFFB28480`, `0xFFB16FBC`), so it is **not**
F's caller. `mov pc, lr` returns into the middle of F (`~0xFF811310`) and also
leaves F's pre-allocated arg slot + saved `lr` on the stack (sp too low by 8).
Result: crash or runaway execution, and "Startup" task may never be created
(camera hangs at boot).

Fix: replicate F's epilogue by popping the saved `lr` from the stack:
```
ldmfd   sp!, {r0-r3, ip, lr}   /* restore scratch regs */
add     sp, sp, #4              /* dealloc F's pre-allocated arg slot */
ldmfd   sp!, {pc}              /* pop F's saved lr -> pc; sp restored */
```
This is byte-identical in effect to Canon's original `add sp,#4; pop {pc}`.

**Other sl_hook checks (OK):**
- Stack balance: each `CreateTask` does `str ip,[sp,#-4]!` + `add sp,sp,#4`
  (net 0); the outer `stmfd`/`ldmfd` of 6 regs is balanced. OK.
- Register preservation: r0–r3, ip saved/restored; F does not depend on them
  after the call (it discards CreateTask's return value). OK.
- Arguments: matches `CreateTask(name, prio=0x19, stack=0x2000, entry, arg=0)`
  at `0xFF811328`. Our task uses entry `sl_task`; Startup uses `0xFF810F9C`.
  OK.
- `sl_task_name` / `startup_str` are `.asciz` with `.align 4`. OK.
- `.extern sl_task` resolves to task.c's `sl_task(void*)`. OK.

**Bug D (non-blocking, correctness of feature): `sl_task` persistence.**
`sl_task` (and `sl_hook`, one-shot) live at `0x00800000+` (image-buffer
region). Canon may reuse that RAM during capture/develop, clobbering the task
code. For the FIR boot test (no capture) this will not trigger; for M4
(bootflag, persistent) the task must be relocated to the reserved pool region
(e.g. `[0x0017E000, 0x00180000)`, 8 KB) or the reserve enlarged. **Flag for
M4, not blocking the FIR test.**

## 7. Recovery if the cache fake fails (item 7)

**Safe in all failure modes, assuming Bug A/B/C are fixed.**

- If the fakes are not resident (D-cache off, or evicted), the hook is simply
  not installed; Canon boots normally, no LED, no crash. Recovery: none needed
  (camera works). **This is why Bug B (D-cache off) is dangerous in the
  opposite sense: it makes the test a guaranteed silent no-op, wasting a
  hardware cycle.**
- If a fake is wrong (bad encoding), the crash happens during Canon's boot or
  at `0xFF811328`; recovery is battery removal (confirmed, user did it
  2026-11-30) → normal boot, still 1.0.6. No persistent state is written by
  this payload (no bootflag, no flash). Safe.
- No bootflag is written by this payload, so removing the CF card or
  re-flashing the official FIR restores normal boot. See §9.

## 8. Memory (item 8)

- 608 B image vs. an unknown bootflag buffer limit. For the FIR channel the
  payload replaces the flasher at `0x00800000`; official diagnostic FIRs were
  ~1.6 KB and loaded fine. 608 B is comfortably below any plausible limit.
  No concern for FIR test.
- For bootflag (`AUTOEXEC.BIN`), ML loads arbitrary sizes from FAT; 608 B is
  trivial. The 8192 B guard in `build.sh` is conservative and fine.
- Note: `link.ld` defines `_bss_start`/`_bss_end` but `entry.S` never zeroes
  BSS. `task.c` has no static writable state, so currently harmless.
  **Minor: add a BSS zero loop before jumping if BSS is ever used.**

## 9. Does this require the bootflag? (item 9)

**No — test via FIR first, as the lead plans.**

- `build.sh` supports `OFFICIAL_DEC`/`K1`/`K2` to package `30D00107.FIR`.
- The entry's `b real_entry` at `0x00800000` + `.space 0xB8` lands
  `real_entry` at `0x008000BC`, matching the flasher's `LDR PC,=0x008000BC`
  convention (verified in `HARDWARE_MAP.md` §3). So the same image runs from
  both the FIR flasher path and the bootflag path. Good.
- **No bootflag write, no NVRAM, no persistent state in this test.** Approved.

## 10. Scope (item 10)

Scope is minimal and appropriate: LED heartbeat only (`0xC02200A0` bit 1,
confirmed `[EXEC]` address), no photography features, no framebuffer writes,
no bootflag write. Matches the "reversible validation before installation"
agreement. Approved.

---

## Recovery mechanisms on the 30D — confirmed vs. assumed

| Mechanism | 30D status | Evidence |
|---|---|---|
| `EnableBootDisk` / `DisableBootDisk` (`0xFF9373C8` / `0xFF9374AC`) | **Confirmed [RE]** routines exist and compute `r6 = 0xF8000004`, writing `0xFFFFFFFF`/`0` | Direct disassembly of 30D ROM |
| Reversibility of DisableBootDisk | **Not yet tested on 30D** (routine confirmed; effect unverified) | Assumed from sibling ML ports |
| Firmware re-flash via *Firmware update* menu | **Confirmed [EXEC]** (user re-flashed 1.0.6 on 2026-11-30) | User-performed |
| Battery removal | **Confirmed [EXEC]** (user did it; clean recovery) | User-performed |
| CF card removal disables AUTOEXEC.BIN boot | **Assumed from siblings** (5Dc/400D/350D), not tested on 30D. The 30D bootloader is expected to follow the same "bootflag checks for AUTOEXEC.BIN; absent → normal boot" logic, but this is `[DOC]`/sibling inference, not `[RE]` or `[EXEC]` on 30D. | Sibling ML ports |
| Re-flashing official Canon FIR restores normal boot | **Confirmed conceptually** (same channel as firmware update) | User-performed (1.0.6) |

**Skeptic note:** Do not tell the user "removing the card guarantees recovery"
as if it were 30D-tested. It is the standard ML recovery and is highly likely,
but it has not been demonstrated on this body. Battery removal and re-flash
are the 30D-confirmed recovery paths.

---

## Required fixes before hardware test (BLOCKING)

1. **Bug A** — `entry.S`: change `ldr r1, =0xE59FF000` to `ldr r1, =0xE51FF004`
   (thunk must load from `0xFF81132C`).
2. **Bug B** — `entry.S`: enable D-cache (and disable+invalidate both caches
   first) before writing fakes. Reorder per §3.
3. **Bug C** — `entry.S`: replace `mov pc, lr` in `sl_hook` with
   `add sp, sp, #4; ldmfd sp!, {pc}` (replicate Canon's epilogue; pop saved
   `lr`).

After these three fixes the candidate is **APPROVED for FIR-first test, no
bootflag**, subject to the non-blocking items (§8 lockdown, §6 relocation,
BSS zero) being tracked for M4.

## What would change this verdict

- If the lead can show the current binary already contains fixes A/B/C (e.g. a
  newer source revision), re-review the diff and flip to APPROVE.
- If a hardware test of the fixed build shows no LED, investigate §4 (later
  cache invalidate) and §6 (relocation) before blaming the approach.

---

*Evidence tags: all ROM facts `[RE]` (disassembled from `item1_MAIN_FIRMWARE.bin`
at the addresses cited). No `[EXEC]` claimed. Host/emulator success is not
evidence of camera compatibility (AGENTS.md rule).*
