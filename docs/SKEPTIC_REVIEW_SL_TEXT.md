# Skeptic Review: SL text candidate (run-time text via the flasher's dialog callback), M1

**Reviewer:** Skeptic subagent (independent).
**Date:** 2026-11-30.
**Scope:** Offline only. I did not touch the camera, the CF card, flash or the bootflag. Subject:
`artifacts/candidates/sl_text/30D00107.FIR` (sha256 `f8f7a27b…fd31`), built from `payload/text/`
by `tools/sl_text_fir.py`, design in `docs/SL_TEXT.md`.

**Verdict: APPROVE WITH CONDITIONS for the physical test (FIR path only, no bootflag).**
The RE claims hold under independent disassembly. The compiled blob is correct for ARMv5TE and
for Canon's caller. Nothing in the candidate can reach a flash, NVRAM or bootflag write. The
memory-safety argument in the doc is weaker than it needs to be, but the flasher's own kernel
init gives the stronger evidence (F2). The emulation harness has a real blind spot (F4), but I
checked this blob by hand for that defect and it does not have it. Conditions C1–C3 (§9) are
doc and process fixes; none of them change the binary.

---

## 1. Reproduction (all match)

| Item | Claimed | Reproduced |
|---|---|---|
| Blob (WSL arm-none-eabi-gcc, `OUT=<scratch>`) | `77debf11…3ec4`, 784 B | `77debf11686ea1e9…02ce73c3`, 784 B |
| Candidate FIR (scratch build) | `f8f7a27b…fd31`, 1,068,304 B | identical; repo copy also hashes `f8f7a27b…fd31` |
| `sl_text_fir.py` self-check + emulation | pass | pass (3 flasher bytes changed, error path, lines at (20,20)/(20,70)/(20,120)) |
| `test_sl_text_fir.py` | 6/6 rejected | 6/6 rejected |
| Baseline `cfw_fir.py` after the uncommitted refactor | `92fdf14b…b9a1` | `92fdf14b…b9a1` (byte-identical) |
| `-fstack-usage` | 104 B to the text call | sl_draw 32 (tail-calls, frame gone), render 48 + line 56 = **104** |

## 2. RE claims (attack item 1): confirmed

- **Dispatch `0x88C33C`.** Stores `win → *0x2C50` (`0x88C350`) and `taskIdSelf()`
  (`0x8C26B4`) → `*0x2C54` (`0x88C374`). It calls `cb(r0=win, r1=[win+0x24], r2=x−win.x,
  r3=y−win.y, [sp]=w, [sp+4]=h)` with `mov lr,pc; ldr pc,[r7,#0x20]` at `0x88C424/28`.
  `r0` is overwritten at `0x88C42C` (`ldr r0,[r5]`), so **the return value is ignored**. After the
  call it uses **callee-saved `r5`** (`0x88C42C`) and restores `r4–r11` for its own caller (see F4).
- **Canon callback `0x8019F0`.** APCS frame (`push {fp,ip,lr,pc}; sub sp,#0x60` = 112 B). It calls
  `box(win,x,y,w,h,user)` (`0x801A9C`), `font(0xC)` (`0x801AA4`), and then 3× `text(*0x1C20,
  *0x1C24, x+0x14, y+{0x14,0x46,0x78}, buf, font, 0, 0)`. This matches `sl_draw`.
- **Guards.** `0x88BD24` and `0x88BDB0` both return `0xD` unless `*0x2C54 == taskIdSelf()` and
  `win == *0x2C50`. The text call's `win` is `*0x1C20`, not the callback's `r0`, and Canon does
  the same. `0x874DE0` is an unguarded font-table lookup.
- **Window create.** `0x801C10` loads `0x801C60`, which is passed as stack arg 5 to `0x88B6B8`.
  That routine stores it at `win+0x20` (`0x88B744`) and the user word at `win+0x24`
  (`0x88B754`). `*0x1C20` is set **after** create returns (`0x801C3C`). Any draw inside create
  would fail the guard for Canon's callback and ours alike.
- **Only use.** I scanned the whole flasher (`0x30..data_off`) for the literal `0x8019F0/1`,
  `b/bl` to `0x8019F0`, `add rd,pc,#` (adr) to it, and PC-relative loads of `0x801C60`. Result:
  exactly one literal (`0x801C60`), loaded once (`0x801C10`). `0x801BAC` has one caller
  (`0x801314`). **Confirmed.**
- **String lifetime.** `0x88BDB0 → 0x887164` renders under a GC lock taken and released inside
  the call (`0x88A1CC`/`0x88A218`). I found no store of the string pointer. Reusing one stack
  buffer per line is safe. Canon's own buffers die on return too.

## 3. Findings

### F1: The "loaded through EOF" claim has better evidence than the doc gives. Severity: Info (doc)

SL_TEXT §4 says the loader copying bytes beyond the data index is "inferred and not measured".
Stronger evidence exists. Canon's 1.0.6 data index is `[0xEA54D964, 0xC, 0x18, 0x1F8, 0x1E0,
0x37FCD5]`. The 0x801624 check sums `0x1E0+0x37FCD5+0x14` bytes from `index+4`, ending at
`0x1049B4+0x37FEC9 = 0x48487D`, which is **exactly the file size (4,737,149)**. The official
update passed this check on this body, so the loader delivered a correct, decrypted RAM image
**through the last byte of the file**, including whatever dirty D-cache state existed at handover.
The baseline test could not have shown this, because its index fails whatever the RAM holds.
Residual: a different file size could in principle be handled differently. Every observed size
from 392 B to 4.7 MB has been accepted.
**Action:** replace the "inferred" sentence with this argument. It stays `[RE]`.

### F2: The memory-safety argument rests on the wrong evidence. Severity: Low (doc; the claim itself holds)

The doc argues that the official FIR occupies `0x904A00` and the flasher reads data from there,
so the flasher doesn't put heap or stack there. That is a plausibility argument. It does not
exclude a fixed buffer placed after the data is consumed. The flasher's own init settles it:
- `.data`: DMA `0x900D40 → 0x1900`, length `0x5570−0x1900` (`0x8000CC..E4`).
- `.bss`: `bzero(0x5570, 0x15510−0x5570)` (`0x800F5C..70`).
- `kernelInit(usrRoot=0x80108C, rootStack 0x4000, poolStart=0x15510, poolEnd=sysMemTop(), intStack 0x800)`
  (`0x800BB8..C4`). `sysMemTop` (`0x8004E0`) = `sysPhysMemTop (0x8000000) − 0x7E00000` =
  **`0x200000`**. `0x1994`/`0x1998` are 0 in `.data` and are written only by these two functions.
- So the VxWorks heap, every task stack and the interrupt stack lie in `0x15510..0x200000`.
- No PC-relative literal in the flasher points into `0x900D41..0x4000000`. The highest is
  `0x900D40`, the `.data` source. No `.data` word is a pointer into that range either. Hits were
  pattern tables and floats.
- Not excluded: an address built by arithmetic (e.g. `mov #0x1000000` plus an offset) for a fixed
  VRAM or DMA buffer. I found no such use near `0x904A00`, but I did not trace every immediate.

**Action:** cite `0x800BB8`/`0x8004E0`/`0x800F5C` in SL_TEXT §3 and drop "4.7 MB, so free" as the
primary argument. The row can then carry `[RE]` without "inference".

### F3: Caches and MPU: coherence is fine; an unresolved MPU access risk applies only to our 16 B of variables. Severity: Low

- At `0x8001E8..0x8001FC` the flasher writes `c1 = 0x78` (MPU, D-cache and I-cache **off**),
  drains the write buffer and **invalidates the I- and D-caches** before running any C code. No
  code writes into the blob afterwards (we have no self-modifying code), so I/D coherence of the
  appended code is not an issue. The blob's bytes are as delivered by the loader (F1).
  *Erratum (2026-12-01, M1 review of `b32e147`):* `0x8001E8` is unreferenced, and the loader's
  `+0x30` entry (`0x800030 → 0x8000BC → usrInit`) does not run it. The c1/cache state at entry
  is the card loader's (`RESEARCH.md` §4o). The coherence conclusion rests on the `[EXEC]` SL
  FIR runs, not on this routine.
- Fetch permission: `0x8010E0` executes `bl 0x900178`, so code above `0x900000` already runs.
  The ARM946 MPU has no XN bit.
- **Open:** VxWorks cacheLib (`0x8FE9D8` region set, `0x8D9684` MPU enable via `0x8FE938`/`0x8FEC00`)
  can enable the MPU with run-time regions, which I did not resolve. If the image region were
  mapped **read-only**, the first data write of the blob (`str r0,[r3,#8]` → `font` at
  `0x904A44`) would abort **after** the box fill. The visible result would be "empty yellow box",
  which §5 currently attributes only to the text guard. A data abort suspends the GUI task: a hang,
  recoverable by battery pull, with nothing written.

**Action (C2):** add "data abort on the blob's own variables (MPU read-only)" as a second cause
for the empty-box outcome. Optional but cheap: keep `org_x/org_y/font` in locals and pass them to
`sl_text_line`, so the first static write (`draws++`) comes **after** line 0 is drawn. Then "box +
SILVER LANTERN only" would identify this cause. That changes the binary and needs a rebuild and a
re-hash.

### F4: The harness does not check callee-saved registers and its stubs preserve scratch registers. Severity: Medium (test validity; not a defect in this blob)

`callback()` asserts that `pc == STOP` and `sp` is restored. It never checks `r4–r11`. The
primitive stubs return without touching `r1–r3`, `ip` or flags, while real Canon code clobbers
them. Demonstration (scratch script, not committed): I patched `sl_text_render`'s epilogue to
`add sp,sp,#0x2C; ldr pc,[sp],#4`, which restores `sp` but leaves `r4–r7` holding x/y/w/h.
**`verify()` accepted it** ("MUTANT ACCEPTED"). On hardware the dispatcher would then do
`ldr r0,[r5]` with `r5 = 0x230` (`0x88C42C`) and crash.
This blob is not affected. In the objdump, `sl_draw` saves and restores `r4–r8` before the tail
call, `sl_text_render` saves `r4–r7`, `sl_text_line` saves `r4,r5`, and `r9–r11` are never
touched. After each `blx` only callee-saved registers or fresh loads are used.
**Action (C3, before the next blob, not blocking this one):**
(a) seed `r4–r11` with canaries before `emu_start` and assert them on return;
(b) have each stub set `r1–r3, ip` to garbage and flip NZCV before returning;
(c) add a negative control for (a), e.g. the mutant above.

### F5: The emulator runs a newer CPU than the camera's. Severity: Low

`Uc(UC_ARCH_ARM, UC_MODE_ARM)` uses Unicorn's default core, which accepts ARMv6/v7 encodings
(`movw/movt`, `uxtb`, `rev`, `ldrex`…) that are UNDEFINED on the ARM946E-S. `FORBIDDEN` is a
denylist that doesn't cover them. This blob is clean: the objdump contains only v5T instructions
(`push/pop/ldm/stm`, `blx reg`, `clz`, `mla`, conditional moves, `ldrb/strb` writeback, no
`ldrd/strd`). `-march=armv5t` makes GCC emit only these.
**Action:** `mu.ctl_set_cpu_model(UC_CPU_ARM_946)` (it exists in the installed unicorn 2.1.4),
or replace the denylist with an allowlist.

### F6: What the emulation does not prove. Severity: Info

The Canon control (`0x8019F0` run against the same stubs reproducing Canon's three strings and
positions) is meaningful. It proves that the harness reads the real calling convention (stack args
5–8, old-APCS 4-byte-aligned `sp`). It does not prove:
(i) that the primitives draw, because they are stubs;
(ii) that the guard conditions hold, which follows from the dispatch RE (§2), not from emulation;
(iii) that the blob is in RAM, because emulation maps the image directly, so the blob's presence
is guaranteed by construction (F1 covers this);
(iv) real register clobbering (F4);
(v) the MPU state (F3).
The ID line reads the live header at `0x800000..0x800016`, so on hardware it is a weak probe of
real RAM. Its expected value is circular in emulation. The doc's own "does not prove" paragraph
covers (i) and (iii). **Action:** none beyond F1/F4.

### F7: Flash safety: no path found. Severity: Info (pass)

- The flasher differs from Canon's only in the 4-byte word at `0x801C60`. The selfcheck enforces
  this over `0x30..data_off`, and I re-ran it. The error path and the message flow are unchanged
  from the hardware-verified baseline (`CFW_DISPLAY_POC.md` §1: writes only via message 2, posted
  only from the confirm dialog's OK on the valid branch).
- The blob calls only `0x88BD24`, `0x874DE0` and `0x88BDB0` (literal pool `0x904A68..70`,
  `0x904B30`), plus internal `bl`. It has no `svc`, no coprocessor access, and writes only its
  stack and `0x904D00..0x904D0F`.
- Residual: if the blob were absent or corrupt (contradicted by F1), the callback would jump into
  stale RAM, with undefined behaviour. §5 says "the write path is unchanged and unreachable", which
  is true of our intended code only. Canon's flash write also needs the controller's command
  sequence at `0xF8000000`. The probability is negligible, but not zero.
**Action (C2):** reword §5 to "unreachable from our code and from Canon's error path".

### F8: Uncommitted inputs. Severity: Low (process)

The candidate depends on untracked `payload/text/`, `tools/sl_text_fir.py`, `tools/test_sl_text_fir.py`
and the **uncommitted** `cfw_fir.py` refactor. The refactor also loosened `selfcheck`: it went
from `len(img) == data_off+0x18` to "index bytes are zero". The tail is then constrained only by
`verify()`, which is acceptable because `verify()` always runs in `sl_text_fir.py`.
**Action (C1):** commit and tag the exact tree that produces `f8f7a27b…fd31` before the card is
written, so a hardware result maps to a commit.

### F9: Tag discipline. Severity: Low

- `SL_TEXT.md` header: "The Skeptic pass (M1) is logged in `VERIFICATION.md`". This was written
  before the pass existed. Log this review there and answer F1–F8.
- §3 "0x904A00… `[RE]` inference": upgrade it per F2.
- §3 says the flasher reads its data section "after GUI init". The check at `0x801624` runs
  **before** `InitializeGUI` (invalid → `0x8012E0`). The conclusion still holds, but fix the wording.
- §5 "Pass → `[EXEC]` of SL code and `[FEAT]` run-time text" is correctly conditional. N, x, y, w, h
  must come from the photo, not from the emulated prediction.
- `PROJECT_STATE.md`/`VERIFICATION.md` correctly say offline only (`[SRC] [HOST] [EMU]`). No
  overclaim found.

## 4. Conditions for handing the candidate to the operator

- **C1:** commit and tag the producing tree, then re-verify `f8f7a27b…fd31` from the tag (F8).
- **C2:** SL_TEXT.md edits: the F1 evidence, the F2 evidence and wording, the second empty-box
  cause (F3), the "unreachable" wording (F7), and the F9 fixes. Doc only, so the hash doesn't change.
- **C3:** not blocking this candidate. Add the F4 register checks (and F5's CPU model) before any
  further blob is approved.

Not authorized by this review: any bootflag, NVRAM or flash step (M4).
