# Normal-startup loader mechanisms on the EOS 30D (fw 1.0.6)

Prepared 2026-12-01 on branch `research/loader-mechanisms-30d`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/loader-mechanisms-30d`, based on `master` at
`604b605`. Offline only: no camera, CF card, flash, NVRAM or MPU access, no deployment, no
subagents. Tags follow `PROJECT_STATE.md`. New facts L1-L13 are re-derived from Canon's
decrypted `MAIN_FIRMWARE` by `tools/loader_check.py` (13 checks, 12 mutation controls and
one logic control; §6).

**Question.** Which extension mechanisms at normal power-on are evidenced for the 30D
itself, as opposed to a sibling DIGIC II/VxWorks body or an ARM946 assumption? Which recorded
loader blockers can be closed offline?

## 1. Verdict

**No normal-boot architecture becomes supportable in this pass.** Four blockers move (H-1,
H-3, H-4, H-5), one candidate mechanism (the cache hook) loses its place in the critical path,
and one previously unknown alternate continuation point is recorded. The bootflag route remains
the only normal-boot candidate and still depends on the undumped bootloader (B-R1) and a
per-body backup (B-R3).

| Mechanism | What the 30D image evidences | Sibling / architecture only | Status |
|---|---|---|---|
| A. Menu-launched FIR, guest of Canon's update session | Whole path, `[EXEC]` on this body | - | Only supported delivery. Not normal boot |
| B. Bootflag + card image (`AUTOEXEC.BIN`) | Flag address, its two writers, sector geometry | Whether the bootloader loads/jumps a card image, the card markers, the no-card fallback, the load base | Blocked on B-R1; unchanged |
| C. Modified `MAIN_FIRMWARE` | - | - | Rejected on structure (B-R5) |
| D. Warm restart into Canon's application | Cold path and its replay, `[EMU]` | MPU session resume | Blocked (C1, R-14) |
| E. Cache hook at the first task | The hook site, the CP15 cache set, a Canon c9 lockdown sequence | Any way to install our instructions at a ROM address | Not an evidenced 30D mechanism; withdrawn from the critical path (§3.2) |
| F. Boot-glue continuation at `0x00810000` | The dispatcher and its test | Who writes `0x00810000`; the purpose | Observed, not usable without a loader (§3.3) |

Route A stays the delivery method. Nothing in this document authorises a persistent write;
the bootflag stays behind M4 and R-01/R-18.

## 2. The normal cold-start chain `[RE]`

Both the cold path and the first task were already partly documented. The complete chain is
now pinned, because every hook design depends on where in it the hook runs.

| Stage | Address | What it does | Evidence |
|---|---|---|---|
| Reset/cold entry | `0xFF810000` | `mov r0,#2`; branch to `0xFF810054`; at `0xFF810074`, `ldr pc,=0xFF81008C` | L1 |
| Canon cold start | `0xFF81008C` | `.data` copy and `usrInit` entry (unchanged, P8) | doc P8 |
| `usrInit` | `0xFF810B6C` | memory init, then `kernelInit(usrRoot=0xFF810A10, stack 0x4000, pool 0x2CE70, int stack 0xC00)` at `0xFF810C28` | L2 |
| `usrRoot` | `0xFF810A10` | library/driver init; at `0xFF810B40` calls `0xFF8104B0`, which tail-branches to `0xFF8112E4` | L3 |
| Pre-task setup | `0xFF8112E4` | initialises the VxWorks heap `[0x200000,0x800000)`, writes one MMIO register, then creates the first task | L4 |
| First task creation | `0xFF811328` | `CreateTask("Startup", prio 25, stack 0x2000, entry 0xFF810F9C)` | L5, L6 |
| `Startup` body | `0xFF810F9C` | installs the flash device at `0xF8000000` (`0xFF810FB8` -> `0xFFB28A5C`), then at `0xFF81109C` creates `ShootMain` and at `0xFF8110A8` `MainCtrl` | L7 |

What follows from this, for any hook at `0xFF811328`:

- It runs in the **root task**, after the kernel and heap exist, but **before** the `Startup`
  task begins. Nothing `Startup` installs — the flash device, the ROM manager, and the tasks it
  creates — can be assumed present. Calling a Canon driver or service from the hook body is out
  of contract.
- `usrRoot` returns immediately after `CreateTask`; the `Startup` task then runs at priority
  25. A guest task created at priority 25 is queued beside it, not after it. A hook that must
  run after Canon's drivers are up has to use a lower priority (higher number) or wait on a
  signal it cannot yet have; a hook that must run first should run in the hook body itself.
- The hook site is reachable by a single `bl`. From `0xFF811330`, `0x00800000` is
  `0x00FEECD0` bytes away, inside the signed 24-bit word offset once the 32-bit address space
  wraps (L10). The intuitive "ROM at `0xFF81xxxx`, RAM at `0x00xxxxxx`, 4 GB apart" reading is
  wrong; no trampoline is needed for the branch itself.
- Being reachable does not mean the instruction can be changed. A branch in a design document
  and a store that alters what the CPU fetches are different claims (§3.2).

`Startup` is the only task created by `usrRoot`, and `0xFF810F9C` is never called directly
(L6). It is a single bring-up task, not a shell.

## 3. Mechanism by mechanism

### 3.1 Bootflag and card image (route B)

New in this pass:

- The immediate `0xF0000004` is used in exactly three sites. Two add `0x08000000` to make the
  flag `0xF8000004` (`0xFF9373CC` in `EnableBootDisk` `0xFF9373C8`, `0xFF9374B0` in
  `DisableBootDisk` `0xFF9374AC`). The third, `0xFF810448`, adds `0x0F800000` and `0x10000` to
  build `0xFF810004`, not the flag. L11.
- The literal `0xF8000004` appears nowhere. No site that puts `0xF8000000` in a register
  follows it, within the next 12 instructions, with an in-place `add/orr #4` or a load/store
  of `[reg,#4]` (L12). The flag is not enumerated, compared or printed anywhere else.
- The two boot-disk procedures have no `bl` caller; they are event procedures reached by name.
  No 30D code reads the flag by any of those address forms.

*2026-12-02:* the consumer is in the bootloader, not in the main firmware: stage 1 reads `0xF8000004` with `cmn #1` at `0xFFFF01E4` (`docs/BOOTLOADER_ASSESSMENT_30D.md` §4). So within the main firmware the flag is a **write-only word for two service routines**. The
consumer that makes it mean "start from the card" is not in the image. That is precisely B-R1,
and nothing here closes it.

Two address distinctions that the record must keep:

- `0x00800000` (plus a `0x30` header) is the **FIR** load layout, observed on this body
  (`docs/CFW_DISPLAY_POC.md` §6). It says nothing about where a bootloader places
  `AUTOEXEC.BIN`. `payload/resident/link.ld` links at `0x00800000` on a sibling precedent only.
- `0x00810000` is a third address that appears in the boot glue (§3.3). It is not the FIR base
  and not the heap top (`0x800000`), although it is 64 KB above the latter.

### 3.2 Cache hook (route E)

The earlier design (`docs/CACHE_HOOK_DESIGN.md`) claimed a cache-lock procedure using CP15 c9
without a 30D source. The image settles what exists:

- **The c9 lockdown instructions exist**, but only in the warm-reset/low-power block at
  `0xFF81017C` (L9): `0x78` is written to `c1` (no cache/MPU enable bit set), drain write
  buffer, invalidate I-cache (`c7,c5,0`), invalidate D-cache (`c7,c6,0`), then write
  `0x40000006` to `c9,c1,0` and OR `6` into `c9,c1,1`. That block has no `bl` caller and no
  literal reference (P8), and its neighbours are DRAM self-refresh writes. Canon locks what is
  already cached before a low-power transition; it does not install new instructions.
- **The maintenance routines exist** at `0xFFB2FE40`+: I-cache invalidate all at
  `0xFFB2FEE0`, D-cache clean+invalidate at `0xFFB2FE60`, clean-by-MVA and drain-write-buffer.
  They invalidate or clean; none of them writes instructions.
- **The end-to-end gap is unchanged** (D4): on a Harvard-cache ARM9, a data-side store cannot
  change what the instruction side fetches. A store to `0xFF811328` either hits NOR flash
  (R-21) or a D-cache line that no instruction fetch reads.

So the primitives are real 30D code, but the mechanism - getting our instruction into the
path of a fetch at a ROM address - is not evidenced. The cache hook should not carry the
normal-boot design. It stays as a sibling/architecture template and as a research question,
not as the planned loader.

### 3.3 The boot glue's second continuation point `[RE]`

One new code path is worth recording because it is the only startup-time code found that can
continue at a RAM address:

- `0xFF810408` builds `0x00810000` (the only site that forms it, L13), reads the word at
  `0x00810000` and compares it with `0xE3A00002` (the ROM's own first word), and reads
  `0x00810008`, comparing it with `0x79706F43` ("Copy", the start of the ARM copyright banner).
- On a match it calls `0xFF810004` (flash). Otherwise it calls `0x00810000` (RAM).
- It is reached from the VxWorks boot glue `0xFFB4301C` (tail branch at `0xFFB4308C`), which
  first runs a list of init routines and an optional hook, then enters Canon's startup with the
  boot type.

What this means is limited but useful: the 30D boot glue is written to continue at either the
flash entry or a RAM image at `0x00810000`, selected by a two-word header check. No code in the
image writes `0x00810000` or the "Copy" word, and the bootloader is not available, so the
purpose and the writer are unknown. It is **not** presented as a usable extension point. It is
recorded (a) so the address is not confused with `0x00800000`, and (b) as a cheap extra target
for the read-only dump in §5.

## 4. Blocker resolution

| # | Blocker | Before | Now | What remains |
|---|---|---|---|---|
| H-1 | 30D hook site for the first task | "`create_task_cmd_shell` unpinned; 5Dc `0xFF811218` is a template" | **Closed `[RE]`.** The first task is `Startup`, created at `0xFF811328`; its arguments are pinned (L5) | None for the site. The 5Dc address is still not verified here |
| H-2 | Is there a 30D shell task to hijack by name? | Assumed, from the 5Dc function name | **Resolved: no.** The image contains no `tShell`/`usrShell`/`cmdExec`/`Shell`/`shell`/`spawn` string (L8). `Startup` is the only task `usrRoot` creates | Any 5Dc-to-30D function equivalence is an inference from boot position, not an address match |
| H-3 | Branch reach from the hook to a RAM payload | Treated as a possible constraint | **Closed:** `bl` at `0xFF811328` reaches `0x00800000` (`0x00FEECD0`) and the other RAM candidates through the 32-bit wrap (L10). `0x02000000` does not | The transfer is not the problem; changing the fetched instruction is (§3.2) |
| H-4 | Is CP15 c9 lockdown available on the 30D? | "Standard c9 lockdown", no source | **Primitive closed `[RE]`:** Canon's own sequence at `0xFF81017C`, with `c9,c1,0/1` and `0x40000006` (L9) | **Injection open:** no evidenced way to load our instructions or make a fetch read them (D4). Do not claim the hook |
| H-5 | Bootflag address and consumer | Address `[RE]`; consumer unknown | Address **re-confirmed**: only two routines build it, no other reference (L11, L12) | Consumer (bootloader behaviour, B-R1) still open |
| H-6 | Load base for a normal-boot payload | Conflated with the FIR base | **Separated:** `0x00800000`+`0x30` is FIR-only and `[EXEC]`; `AUTOEXEC.BIN`'s base and entry are unknown | Needs the bootloader dump or a read-only observation |
| H-7 | The MPU update session blocks a resident runtime | All handovers assumed blocked | **Scoped, not closed.** The established cause (C1) is starting Canon's application inside an update session. A bootloader-started normal boot never opens that session. Whether a flagged boot changes MPU state is unknown | No change to B-R2. Do not claim route B is unblocked |

## 5. What changes, and what would close the rest

1. **Drop the cache hook from the 30D normal-boot design.** Keep `docs/CACHE_HOOK_DESIGN.md` as
   the sibling-template record, corrected to cite the real 30D c9 block and to say what it does
   and does not prove.
2. **The design to evaluate is the bootloader transfer itself**, not code injection after the
   fact: bootloader -> our image at whatever base it uses -> replay Canon's cold start
   (`0xFF81008C`, `.data` copy, `usrInit` `0xFF810B6C`) -> create SL at a lower priority
   (higher number) than `Startup` -> let `Startup` bring Canon up. That is the shape
   `payload/runtime` already implements; outside an update session its known failure cause
   does not apply. It is still unproven, and everything above `[RE]`/`[EMU]` is withheld until
   it runs.
3. **The next evidence step is still the read-only dump FIR** (`CF_STARTUP_LOADING.md` §7, M1
   review first). Add to its target list: the bootloader `0xFFFF0000`-`0xFFFFFFFF`, sector 0
   and sector 1, both ROM-manager stores, the run-time block list at `*0xE0B8`, and the
   `0x00810000` header plus the `"Copy"` word. One read-only pass would turn H-5/H-6, B-R1 and
   B-R3 from unknown into `[RE]`, and would settle §3.3.
4. **No persistent step follows from this document.** The flag stays behind M4, an AC adapter
   or full battery, and an off-camera backup.

## 6. Reproduce

```
python3 tools/loader_check.py artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin
```

WSL Python 3.12.3, 2026-12-01, input sha256 `0eb3bf7f...88e3` (the extracted
`MAIN_FIRMWARE` item; the 4.7 MB `30d106.dec` has a 48-byte FIR header and is not mapped at
`0xFF810000`):

- Positive: **PASS**, L1-L13.
- Mutation controls **12/12 rejected**, each tripping exactly its target: `CreateTask`
  target, task-name byte, heap base, injected `tShell`, injected c9 word, flash install base,
  extra `0xF0000004` writer, `usrRoot` literal, `Startup` entry word, `0x00810000` shift, and
  the flag alias in both forms (`add #4` and `ldr [#4]`).
- Logic control: the branch helper accepts `0x800000` and rejects `0x02000000` (the 32-bit
  wrap is modelled, not a signed-only range).

Limits: static analysis of one image. The bootloader, MPU firmware and run-time block list are
not available, nothing is emulated, and the CP15 register field meanings beyond the cited
instruction sequence follow the ARM946E-S manual, not this dump.

## 7. Self-review

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every L-fact is read from the 1.0.6 main image. `AUTOEXEC.BIN` behaviour, the bootloader's load base, and the MPU's state on a flagged boot are labelled unknown |
| 2 | Addresses traced | **Pass.** Each address in §2-§3 is re-derived by `tools/loader_check.py`; the c9 and CP15 opcodes are asserted as words |
| 3 | No carry-over from related models | **Pass.** The 5Dc `create_task_cmd_shell` and the `0x00800000` resident base are explicitly demoted to sibling templates; no 5Dc address is used as a 30D value |
| 4 | Performance estimates | **None made.** The priority/queue note is a scheduling statement from the VxWorks model, not a timing measurement |
| 5 | Reversibility / brick safety | **Pass.** No flash, NVRAM, bootflag or camera write; the document proposes only a read-only dump, behind an M1 review |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The checks run on Canon's real decrypted image. No test validates a mock |
| 7 | Tags | **Pass.** `[RE]` only for image facts; the route-B design consequence is marked a design hypothesis |
