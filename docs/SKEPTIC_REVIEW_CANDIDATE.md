# Skeptic Review — Candidate Binary for Controlled Physical Test (DRAW=0)

Independent Skeptic pass, 2026-11-30. Scope: offline only; no hardware touched. Subject:
`artifacts/candidates/draw0/30D00107.FIR`. Companion test procedure:
`docs/PHYSICAL_TEST_DRAW0.md`. Companion M3 review: `docs/SKEPTIC_REVIEW_M3.md`.

## Candidate identity (verified)

| Field | Claimed | Verified | Method |
|---|---|---|---|
| Filename | `30D00107.FIR` | present | filesystem |
| SHA-256 | `361de5487b86634d6bdc19d4c44d7e5ab6002d0fb8a2e00025de9efa19a1cc2e` | `361DE548…19A1CC2E` | `Get-FileHash` |
| Size | 1662 B | 1662 B | `Get-Item` |
| ModelID | `0x80000234` | `0x80000234` | decrypt FIR header (first 0x20 bytes plaintext) |
| Version string | `1.0.7` | `1.0.7` | decrypt FIR header |
| Runtime image | 1614 B | 1614 B (`sl_rt.bin`, byte-identical to embedded payload) | decrypt + compare |
| Payload checksum | — | recomputes (`0xFFFD14D5`) | fir_build pipeline |
| Config | `SL_DRAW_BANDS=0` | macro present; draw path guarded | source + `m3_checks.py` |

The decrypted payload is byte-identical to `artifacts/candidates/draw0/sl_rt.bin`, and its first
word is `0xE3A01078` (`mov r1,#0x78`), the first instruction of `entry.S`. The FIR is a valid
re-encryption of the payload under the operator's own keys (round-trip pipeline already proven
byte-exact on Canon's FIR).

## 1. Compatibility checks

- **ModelID `0x80000234` (Canon EOS 30D): PASS.** Plaintext header field @0x00 of the decrypted
  FIR. Matches `HARDWARE_MAP.md` §1 and the operator's body.
- **Version gate `1.0.7` (target camera 1.0.6): PASS (design intent).** The bootloader accepts
  a FIR whose version string is >= installed; `1.0.7` is one patch above `1.0.6` so the
  *Firmware update* menu will offer it. This is the established 350D/5Dc custom-code channel and
  does not by itself flash or persist anything (see §4).
- **Payload load address `0x00800000`: PASS (design).** `entry.S` is linked at `SL_RESV_BASE`
  (`0x0017E000`) but is loaded by the Canon flasher at `0x00800000` and self-relocates via the
  position-independent copy loop (`adr r0,_start` → `ldr r1,=_start` … `ldr pc,=sl_boot_c`).
  Matches `HARDWARE_MAP.md` §3 ("FIR flasher / custom-payload load address = 0x00800000").
- **Integrity gate words: PASS (offline).** `m3_checks.py` verified on `item1_MAIN_FIRMWARE.bin`:
  `0xFF810C0C == 0xE1A03000`, `0xFF810C18 == 0xE59F0040`, `0xFF810C60 == 0xFF810A10`, and
  the source's runtime gate (`boot.c` `sl_boot_c`) re-checks all three plus `_bss_end <=
  ROM_SYSMEMTOP` before doing anything. On mismatch it calls `refuse()` (fast double-blink
  forever, no firmware start, no writes). The candidate is built from that source.
- **Reserve-base consistency: PASS.** `rom30d.h` `SL_RESV_BASE = 0x0017E000` == `link.ld` base
  (`m3_checks.py` PASS).

## 2. Memory bounds

- **Image size vs 8 KB reserve: PASS.** 1614 B <= 8192 B. `build.sh` size guard (`text+data+bss`)
  enforces this and is present in the build script (verified by `m3_checks.py`).
- **Pool impact: PASS (bounded, unchanged from prior builds).** The reserve removes 8 KB from
  the VxWorks pool top: pool goes from `[0x2CE70, 0x180000)` (≈1.39 MB) to `[0x2CE70,
  0x17E000)` (≈1.38 MB), a 0.6% reduction. This is the same 8 KB reservation that produced
  the "frozen menu" symptom in Test A2, so no new pool pressure is introduced by this candidate.
- **No Canon heap allocation: PASS.** Source audit: no `malloc`/Canon allocator calls; all state is
  either in the reserved image (`usrinit_clone[62]` = 248 B BSS, zeroed by `sl_boot_c`) or on
  the task stack. `platform_malloc` is unimplemented and unused. The only RAM touched outside
  the reserve is the 30 s sleep and Canon's own stack at `0x1900`.
- **Stack pressure: improved vs DRAW=1.** With `SL_DRAW_BANDS=0` the `band()` routine and the
  `hist[256]` block are dead (not executed), so peak stack usage is lower than the DRAW=1 build
  that previously ran. `looks_like_bitmap` still uses `hist[16]` (64 B on stack). CreateTask
  stack argument is `0` (same as Canon's `CFTestTask` per the source comment — unverified, but
  unchanged from prior executed builds).

## 3. What the candidate does (and does NOT do)

**Does:**
- Warm-reset block + cold-boot `.data` copy + usrInit clone with two intended changes
  (reserve 8 KB; root routine = `sl_root`), exactly as in prior builds.
- `sl_root` runs Canon's `usrRoot` unchanged, waits 1 s, calls `ROM_CreateTask("SilverLantern",
  0x19, 0, sl_task, 0)`, and blinks 1 (success) or 2 (failure + fallback to root task).
- `sl_task`: 3 opening blinks; 30 s sleep; reads (only) `0xFFFF8AE0`, `0xFFFF89F0`,
  `0xF8000004`, and Canon's display shadow table `[0x0001B7D8, 0x0001BAC8)` (words only,
  pointers first); `plausible()` + `looks_like_bitmap()` 64-byte probe; status blinks
  (bl_match / flag / buf-found); then, because `SL_DRAW_BANDS == 0`, the `if (buf && SL_DRAW_BANDS)`
  branch is not taken, so **no band drawing occurs** and execution falls through to the
  10-iteration lamp-report loop (4 blinks, nplausible, bl_match, flag) regardless of whether a
  buffer was found. No framebuffer write occurs in any path.
- Writes **only** `LED_CF` (`0xC02200A0`, bit 1, read-modify-write) for signalling.

**Does NOT do:**
- No framebuffer writes (`SL_DRAW_BANDS=0`; `band()` never called; `hist[256]` block not
  executed). This is the single change under test (R-15 isolation).
- No bootflag write (`0xF8000004` is read only; `EnableBootDisk`/`DisableBootDisk` not called).
- No NVRAM access, no settings changes.
- No FIO: no `ROM_FIO_*` calls, no file creation/write, no `A:/...` paths. (The FIO wrappers
  in `rom30d.h` are unused by this build.)
- No ROM calls other than `ROM_DMA_COPY`, `ROM_USRROOT`, `ROM_CreateTask`, `ROM_msleep`.
  (`ROM_FIO_*` defined but uncalled.)
- No dynamic allocation, no Canon heap use.
- No persistent state of any kind.

**Note on the heuristic read:** even with `DRAW=0`, `looks_like_bitmap()` still performs the
64-byte read from a candidate pointer (bounded `PROBE = 64`, no bulk dereference). `plausible()`
restricts candidates to aligned addresses in `[0x00200000, 0x02000000]`, but does not prove the
address is RAM. This is a read-only, low-risk diagnostic probe; it is the mechanism that reports
"buf found / not found" and is needed for the isolation question. It is **not** disabled by this
build (see §6).

## 4. Recovery considerations

- **No persistent state is written** by this candidate: no flash, no bootflag, no NVRAM, no
  files. The FIR itself is consumed by the bootloader as a volatile payload; the bootloader
  runs our code and does not re-flash main firmware because the data section is empty
  (`data_off = 0x67E` = end of file).
- **Recovery = battery removal + card removal + power on.** Camera remains on 1.0.6. This
  matches the recovery already exercised in Tests A / A2.
- **Official Canon 1.0.6 FIR** remains available on the operator's machine for re-flash if ever
  needed (`artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir`); it must stay off the card
  during the test.
- **Stop criteria** are documented in `PHYSICAL_TEST_DRAW0.md` §"Stop criteria": unexpected LED
  pattern, failure to return to normal shooting after power cycle, battery < ~50%, error code,
  or unusual warmth. In every stop case: remove battery, remove card, report. Safe at any point
  because nothing is persistent.
- **Scope guard:** this candidate does **not** authorize bootflag/NVRAM work (R-01, M4) or any
  firmware flash. Those require a separate, explicit go-ahead.

## 5. Store audit (writes)

| Target | Where | Nature | Persistent? |
|---|---|---|---|
| `LED_CF` `0xC02200A0` bit 1 | `lamp()` in `boot.c`/`task.c` | read-modify-write, signalling only | No |
| `_bss_start.._bss_end` (incl. `usrinit_clone[62]`) | `sl_boot_c` | zero-init, reserved image | No (RAM, volatile) |
| Task stack locals (`hist[16]`, etc.) | `sl_task` / `looks_like_bitmap` | transient | No |
| Warm-reset MMIO (`0xC0200000` INTC, `0xC0400000` clocks, CP15) | `entry.S` | standard warm-reset sequence, transcribed from ROM | No |
| Everything else (flash, NVRAM, FIO, framebuffer, Canon heap) | — | **not touched** | — |

With `SL_DRAW_BANDS=0`, `band()` is never invoked, so no write reaches any candidate bitmap
buffer. The only RAM writes beyond the reserve/stack are the BSS zeroing of `usrinit_clone`.

## 6. Risks

1. **Heuristic 64-byte read (read-only, unverified memory) — residual, not blocking.**
   `looks_like_bitmap()` reads 64 bytes from a pointer sourced from Canon's display shadow
   table. `plausible()` filters range and alignment but not "is this actually RAM." A
   misidentified pointer could read MMIO or beyond physical RAM, with possible (read) side
   effects. Mitigations: read-only; bounded to 64 B (cannot run past a guard page); range
   restricted to `[0x00200000, 0x02000000]`; the same probe ran in Tests A/A2 without a
   probe-attributed crash. R-13 covers the large-probe crash; this small probe is the
   accepted replacement. If the DRAW=0 test still freezes, the next candidate should disable
   the probe entirely to rule out read-side effects.
2. **Shallow integrity gate (3 usrInit words) — residual, not blocking for 1.0.6.**
   Could allow execution on a slightly different firmware with wrong addresses. The gate
   fails safe (refuse) on mismatch. Acceptable for the operator's verified 1.0.6 body; should
   be strengthened before any 1.0.4/1.0.5 testing.
3. **Unverified sibling constants (`0xFFFF8AE0`/`0xFFFF89F0`) — diagnostic only.** These affect
   only the `bl_match` blink and the (now disabled) band 1 colour. Labelled in source as
   sibling comparison only; not a safety issue.
4. **Task stack size argument `0` — unverified, unchanged.** Same value Canon's `CFTestTask`
   uses per the source comment; no evidence either way. DRAW=0 lowers peak usage.
5. **Warm-reset CP15 transcription — not emulator-verified.** Emulator skips CP15 ops. The
   warm-reset block was exercised in Tests A/A2 (task ran), so early boot works; a late CP15
   error remains possible but is not introduced by this candidate.
6. **Version `1.0.7` acceptance.** Standard for this channel; does not persist a version bump
   because no main-firmware flash occurs. If the operator is concerned, the test is fully
   reversible (§4).

## 7. Verdict

**APPROVE** — no blockers identified for copying this candidate to the CF card for the
controlled DRAW=0 isolation test.

Rationale: every compatibility check that is verifiable offline passes (ModelID, version gate
design, load address, integrity words, reserve-base consistency); the memory footprint is 1614 B
against an 8 KB reserve with no heap allocation and reduced pool impact (0.6%); the one change
under test removes the most plausible unexamined contributor to the prior freeze (heuristic
framebuffer writes, R-15) while leaving the diagnostic reads intact; and recovery is clean and
non-persistent. The residual risks above are read-only, diagnostic, or pre-existing, and none
introduces a new failure mode relative to builds already executed on this body.

**Approval is scoped to:** copying `artifacts/candidates/draw0/30D00107.FIR` to a FAT-formatted
CF card as the *only* `.FIR`, running *Firmware update* on a verified 1.0.6 body with a
charged battery, recording the LED sequence and UI responsiveness, and recovering by battery
removal. It does **not** authorize bootflag/NVRAM work, any firmware flash, or declaring the
runtime functional. `[EXEC]` remains scoped to the volatile diagnostic payload only; a successful
DRAW=0 run that ends with a shooting camera is the next acceptance milestone (M4).