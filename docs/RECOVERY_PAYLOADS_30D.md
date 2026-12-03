# EOS 30D offline qualification and recovery artifacts (`AUTOEXEC.BIN` + D-FLAGS-0)

**Status:** `[SRC]` `[RE]` `[EMU]` `[HOST]`. **Offline only. Not authorized for hardware execution. Not deployable.**
Both release gates (`release/fir/v0.1.0-alpha/GATE.json` and `release/autoload/v0.1.0-alpha/GATE.json`) remain `WITHHELD`.

This document specifies and records the offline verification of the four qualification and recovery artifacts required before any physical route-B step on the Canon EOS 30D (firmware 1.0.6), resolving the offline recovery-limitation blockers tracked in `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` (§5.2, §5.3, §7), `docs/NATIVE_STARTUP_REVIEW_30D.md` (§8), `RISK_REGISTER.md` (R-62, R-76), and `RESEARCH.md` §5.

## 1. Artifact inventory and reproducible hashes

Built in WSL Ubuntu 24.04 with `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`. Every image compiles deterministic named `.o` objects with `-ffile-prefix-map` and `-Wl,--build-id=none` and reproduces byte-identically for **both `.bin` and `.elf`** across two independent clean-exported source trees and output directories (`tools/recovery_payloads_check.py` RP1 + cross-path matrix):

| Artifact | Path | Gate | Flash writes | `.bin` size / SHA-256 | `.elf` size / SHA-256 | Static `.su` max | Dynamic DTCM stack peak |
|---|---|---|---|---|---|---|---|
| **Q1 D-FLAGS-0 card** | `tools/autoload_card.py build-dflags0` | Q1 (zero-write) | **0** | 64 MiB FAT16 image (empty root, unallocated FAT, `EOS_DEVELOP`/`BOOTDISK` VBR markers); 67,108,864 B, SHA-256 `22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669` (pinned in `tools/q1_readiness_check.py` QR1) | n/a | n/a | n/a |
| **Q3 Passthrough** | `payload/recovery/passthrough/` | Q3 (M1 before hardware) | **0** | 216 B (`e4142c40667e713e15821b28a3703508fba4b81684a649efd3d30cbe3a3f9b3b`) | 5,016 B (`c7a2bdb43f7901e5fd19485d77a2d99e3f2da132fe72326fc3ccf2ad1a0c6bdd`) | 0 B (asm) | 0 B |
| **M4 RAM-exec repair** | `payload/recovery/repair_ramexec/` | **M4** (withheld) | 1 erase + 8 halfword programs | 508 B (`82072183ac47e4e07607382a3f277dab35716c263d6dbf45fe02047d82791875`; was `36be4ad0…320f` before the §8 correction) | 5,604 B (`364de7d8ccac7277440b880f4bf753304d0f812030556555596006c2911aaaf3`; was `a19dc330…200c`) | 40 B (`recovery_main`) | **104 B** |
| **M4 Marker disarm** (2026-12-02, Q2 exit) | `payload/recovery/disarm_marker/` | **M4** (recovery only) | **0 erases**, 2 halfword programs | 500 B (`25799d5d4bb798c934b77e65a66295ca4c5cba87a4f2e76e65f26af985e35f8f`) | 5,596 B (`6259bca277b8f55ef52f9e787692fe7c22631cbfc40a6ac782792641d0cbf7b7`) | 24 B (`recovery_main`) | **56 B** |
| **M4 Erase-free clear** | `payload/recovery/clear_bootflag/` | **M4** (withheld) | **0 erases**, 2 halfword programs | 524 B (`73bd05a1e5f262f894df8e52fce7c730ea6d9619e69709a5640a5071b8fd83cc`) | 5,616 B (`c4591eae383529e1878f4b5ec271aaecff41796a7d094855edb651be6c810a1e`) | 24 B (`recovery_main`) | **56 B** |

All three `AUTOEXEC.BIN` binaries are linked at `0x00800000` (`payload/recovery/link_800000.ld`), have word-aligned lengths, carry `_start == 0x00800000` with entry word `0xEA00000E` (`b sl_entry`) at `0x00` and `b sl_entry` at `0x30`, have zero undefined external symbols (`nm -u` empty), and pass `tools/autoload_card.py verify` (32 checks).

## 2. Q1 D-FLAGS-0 zero-write card (`tools/autoload_card.py`)

`build-dflags0` constructs a standard 64 MiB MBR/FAT16 CF image carrying the EOS 30D VBR markers (`"EOS_DEVELOP"` at `0x2B`, `"BOOTDISK"` at `0x40`) with an **empty root directory** (no `AUTOEXEC.BIN`, no `.FIR`) and **zero allocated FAT data clusters**.

- `verify-dflags0` enforces 24 independent structural checks including `fat-unallocated` and `root-empty`.
- `check-dflags0-card --readback FILE --stage before|after-blank|after-stock` judges a raw read of the physical card (whole-card reads accepted). The boot region must be exact; the file system may gain only `SYSTEM~1` (host) and, after a stock boot, `DCIM`/`MISC`. `self-test-readback`: 7 positives, 10/10 controls (`docs/Q1_DFLAGS0_READINESS_30D.md` §7).
- `self-test-dflags0` rejects 9/9 card mutations (including `root-has-autoexec`, `root-has-fir`, `fat-cluster-allocated`, `fat-copy-mismatch`, and marker/MBR/VBR corruptions).
- Under Canon's real stage 1 + stage 2 (`tools/recovery_payloads_check.py` RP2):
  - Bootflag set `(0, -1, -1, -1)` + D-FLAGS-0 card -> modes `[1, 6]` -> silent UART menu, **0 flash writes, 0 CF writes, 0 LCD screens**.
  - Bootflag clear `(0, 0, -1, -1)` + D-FLAGS-0 card -> `MAIN` (`0xFF810000`), modes `[]`, **0 card reads, 0 flash writes**.
  - Bootflag set + unmarked card -> `MAIN`, modes `[1]`, **0 flash/CF writes** (confirming one-sided observability: stock boot is shared by flag-clear and unmarked-card).

## 3. Q3 Route-B passthrough (`payload/recovery/passthrough/passthrough.S`)

Minimal zero-write route-B `AUTOEXEC.BIN` isolating the bootloader handoff (`Q3` in `docs/NATIVE_STARTUP_REVIEW_30D.md` §8) without Silver Lantern's reserve, `usrInit` clone, or task:

1. Enters SVC mode with IRQ/FIQ masked (`cpsr_c = 0xD3`); leaves stage 1's `c1` (`0xC005107D`) and `c9` (`0x40000006`/`0x6`) untouched.
2. Replays mode 1's CF power-down (`0x101CA8`: `[0xC0220084] = 0`, `[0xC0220088] = 0x40`).
3. Fingerprints four EOS 30D 1.0.6 ROM words (`0xFF810000 = 0xE3A00002`, `0xFF810004 = 0xEA000012`, `0xFF810C0C = 0xE1A03000`, `0xFF810C60 = 0xFF810A10`). On any mismatch, lights the CF lamp (`[0xC02200A0] |= 2`) and halts (`b .`, IRQ/FIQ masked) without entering Canon ROM.
4. Branches directly to unmodified ROM `0xFF810000`.

Verified in RP3: mode 6 -> `0x00800000` -> `0xFF810000` -> ROM `usrInit` (`0xFF810B6C`) matches Canon's flag-set stock fallback identically (`c1`, `c9`, `cpsr & 0xFF`, `sp = 0x1900`, `r0 = 0xC0000000`, `.data` DMA hash, 4 IO writes in order, 0 CP15 writes, 0 cache coherence violations, 0 flash writes); 4/4 ROM-word mutations refuse with lamp ON; 3/3 payload controls rejected.

## 4. Resident stage-2 flash primitive ABI (`[RE]`)

Traced directly from this body's 64 KiB bootloader image (`SHA-256 8b0ec62d...1080e`, stage 2 copied to `0x100000..0x10C3D4`, `RESEARCH.md` §4v):

| Address | First word | Role & calling convention |
|---|---|---|
| `0x101BAC` | `0xE3A00103` | `flash_write_enable(void)`: `[0xC0000000] \|= 0x01000000`; `[0xC0000010] = 0xD9C50000`. **Required** before unlock-bypass writes. |
| `0x101BD0` | `0xE3A01000` | `flash_write_disable(void)`: `[0xC0000010] = 0`. |
| `0x101740` | `0xE92D4010` | `flash_erase_sector(uint32_t addr)`: AMD/JEDEC sector erase (`0x555=AA, 0x2AA=55, 0x555=80, 0x555=AA, 0x2AA=55, addr=30`). |
| `0x1017CC` | `0xE3A0033E` | `flash_bypass_on(void)`: `0x555=AA, 0x2AA=55, 0x555=20`. |
| `0x1017BC` | `0xE3A020A0` | `flash_bypass_prog(uint32_t addr, uint32_t u16) -> int`: `strh 0xA0, [r0]; strh r1, [r0]; b 0x10162C`. |
| `0x1017F4` | `0xE3A0033E` | `flash_bypass_off(void)`: `[0xF8000000] = 0x90`, `[0xF8000000] = 0x00`. |
| `0x10162C` | `0xE92D41F0` | `flash_poll(uint32_t addr, uint32_t expected_u16) -> int`: polls DQ7 (`& 0x80`); if DQ5 (`& 0x20`) sets, re-reads DQ7 once and returns `0` (done) or `1` (DQ5 hardware timeout). No software timeout; UART spinner every `0x100000` polls. |
| `0x103A50` | `0xE92D41F0` | `FLAG_WRITE(int region, const void *buf) -> int`: region 0 (`0xF8000000`, 8 halfwords); brackets `0x101BAC`..`0x101BD0`, ignores erase status and `memcmp`s only 8 of 16 bytes (DF2). |
| `0x103B40` | `0xE52DE004` | `FLAG_READ(int region, void *buf)`: copies 16 bytes from `0xF8000000` (region 0). |

## 5. M4 RAM-exec tear repair (`payload/recovery/repair_ramexec/repair.c`)

Addresses the R-62 erase-phase tear state (`[0xF8000008] != 0xFFFFFFFF`), where stage 1 jumps to `0x00800000` ahead of update mode and Canon's own update path cannot recover (`dflags_check.py` DF3). Because stage 1 checks a marked card (`mode 1 -> mode 6`) before jumping to `0x00800000` whenever `[0xF8000008] != 0xFFFFFFFF`, this `AUTOEXEC.BIN` runs on the torn body:

1. Verifies all 9 resident stage-2 first instruction words above; refuses with **0 flash writes** (CF off, lamp ON, `b .`) on any mismatch.
2. Reads sector 0 via `FLAG_READ(0, cur)` and verifies `cur[2] != 0xFFFFFFFF` and `rd32(0xF8000008) == cur[2]`. Refuses with **0 flash writes** on healthy stock, flagged stock, or marker-armed flash.
3. Calls `FLAG_WRITE(0, {0, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF})`: update marker clear, RAM-exec flag clear, **bootflag kept set** (flagged stock). *Corrected 2026-12-02 (§8):* the `96176b6` image wrote `{0, 0, -1, -1}`, which closes the marked-card path together with the marker.
4. Verifies `rc == 0`, reads back **all 16 flag bytes directly** (closing Canon's DF2 8-byte verify gap), and verifies **all 8,176 trailing sector-0 bytes equal `0xFF`** (closing Canon's DF2 unchecked erase).
5. Powers down CF (`0x101CA8`), turns CF lamp **OFF** on verified repair or **ON steadily** on refusal/verification failure, and halts (`b .`, IRQ/FIQ masked).

**Return to pristine stock is a second, erase-free step.** After a verified repair the operator
powers on without a card and checks that Canon reaches its shooting screen (`FLAGGED_STOCK`:
stage 2's card check runs first, then `0xFF810000`). Only then is `clear_bootflag` (§6) run
from a marked card. It programs `[0xF8000004] := 0` with 0 erases. If the card-less power-on
does not reach Canon, the bootflag is still set, so a marked card can still run code. Recovering
a torn main firmware from there needs a further image that is **not built** (for example, one
that re-arms the update marker for Canon's FIR). It also remains subject to B-R2.

Verified in RP4 against the controller-gated AMD/JEDEC NOR flash model:
- Repairs 4/4 RAM-exec tear word patterns to flagged stock `{0, -1, -1, -1}` (11 ops, 8 KiB erased). Under Canon's real stage 1, the next card-less power-on reaches `MAIN` after the card check (`FLAGGED_STOCK`) and a marked card reaches `CARD_BOOT`. `clear_bootflag` then takes each repaired sector to `{0, 0, -1, -1}` (`STOCK`) with 0 erases.
- The 4 RAM-exec tears that Canon's own update-mode launch rewrite (real `FLAG_WRITE`, DF3) leaves on a **marker-armed** body are repaired to the same flagged-stock words. The marked-card path stays open (§8).
- 5/5 refusal states perform **0 flash bus writes** (lamp ON).
- 3/3 failure injections caught (lamp ON), including a silent stuck-0 bit in word 2 (`leave_dirty=8, silent={8: 0xFFFF}`) where Canon's `FLAG_WRITE` falsely returns `0`, and incomplete erase residue at offset `0x10`.
- Power-loss tear enumeration across all 11 flash ops produces only `{FLAGGED_STOCK, RAM_EXEC, STOCK, UPDATE}` (no new dead-end state; marked card reaches `CARD_BOOT` whenever `w1 == -1` or `w2 != -1`).
- Dynamic DTCM stack watermark: **104 B** (40 B static `recovery_main` + Canon `FLAG_WRITE` frames).
- 5/5 source-mutation negative controls rejected (`repair_skip_ramexec_guard`, `repair_skip_16byte_verify`, `repair_skip_erase_verify`, `repair_skip_stage2_sig`, `repair_clears_bootflag`). `repair_clears_bootflag` rebuilds byte-for-byte to the `96176b6` image (`36be4ad0…320f`).

## 6. M4 Erase-free bootflag clear (`payload/recovery/clear_bootflag/clear.c`)

Addresses R-62 and R-76 item (6) by clearing the bootflag word `[0xF8000004]` (`0xFFFFFFFF -> 0x00000000`) using **1 -> 0 NOR halfword programming only (0 sector erases)**:

1. Verifies 8 resident stage-2 instruction words; refuses with **0 flash writes** on mismatch.
2. Requires exact flagged-stock precondition: marker clear (`w0 != 0xFFFFFFFF`), bootflag set (`w1 == 0xFFFFFFFF`), RAM-exec clear (`w2 == 0xFFFFFFFF`). Refuses with **0 flash writes** on clear, marker-armed, or RAM-exec states.
3. Executes `FLASH_EN()` -> `BYPASS_ON()` -> `BYPASS_PROG(0xF8000004, 0)` -> `BYPASS_PROG(0xF8000006, 0)` (skipped if halfword 0 fails) -> `BYPASS_OFF()` -> `wr16(0xF8000000, 0x00F0)` read-array reset on DQ5 failure -> `FLASH_DIS()`.
4. Verifies both return codes `== 0`, `[0xF8000004] == 0`, and words `0`, `2`, `3` unchanged; powers down CF and signals OFF (verified) vs ON (refusal/failure).

Clearing the flag closes the marked-card path, which is the last code-execution path that does not depend on the main firmware. Run it only after a card-less power-on in the current flash state has reached Canon's shooting screen.

Verified in RP5 against the controller-gated AMD/JEDEC NOR flash model:
- **0 erases**, exact 4 flash ops (`bypass on`, `program +4 -> 0`, `program +6 -> 0`, `bypass off`); bytes `16..8191` and words `0/2/3` preserved byte-for-byte.
- Works even when the flash write-enable gate (`[0xC0000000]` bit 24 / `[0xC0000010]`) is cleared prior to entry, proving explicit `0x101BAC` invocation.
- Next power-on **with a marked card** boots `STOCK` (`MAIN`, modes `[]`, **0 card reads**).
- 4/4 refusal states perform **0 flash bus writes** (lamp ON).
- 3/3 failure detections (halfword 0/1 silent misses + halfword 0 DQ5 timeout aborting halfword 1 and issuing `0x00F0` reset) finish with flash write-enable cleared, bypass closed, and lamp ON.
- **Exhaustive power-loss cuts (ops 0..3) and partial 1 -> 0 halfword bit clears (`0xFFFF`, `0xFFFE`, `0x7FFF`, `0x0001`, `0x0000`)**: plain-card outcomes are strictly `{FLAGGED_STOCK, STOCK}`, marked-card outcomes strictly `{CARD_BOOT, STOCK}` — **0 `RAM_EXEC`, 0 `SECTOR0_TORN`**.
- Dynamic DTCM stack watermark: **56 B** (24 B static `recovery_main`).
- 5/5 source-mutation negative controls rejected (`clear_skip_flag_guard`, `clear_skip_flash_en`, `clear_skip_bypass_off`, `clear_skip_stage2_sig`, `clear_skip_verify`).

## 7. Reproduction and physical boundary

```sh
python3 -I tools/recovery_payloads_check.py \
    /path/to/30D_F87F0000_64K.bin \
    --main /path/to/item1_MAIN_FIRMWARE.bin
python3 -I tools/lifecycle_check.py
python3 tools/autoload_card.py self-test-dflags0
```

`tools/lifecycle_check.py` reconciles both M4 recovery images at evidence level `PREDICTED` (not `EXEC`). `RAMEXEC_REPAIR` moves from `UNKNOWN` to `PREDICTED` and now exits to `FLAGGED_OFF` (§8). `CLEARING_ERASEFREE` adds an erase-free reversal edge on routes A and B; its torn set is `["FLAGGED_OFF", "STOCK"]` (`0` erase windows). All `EXEC`-only verdicts remain unchanged: `recoverable(EXEC only) = False`, `supported = False`, and no normal-boot architecture is supported until physical qualification.

**Physical boundary:** `passthrough` requires an M1 review before Q3 hardware execution. `repair_ramexec` and `clear_bootflag` write flash persistently, so they are M4 items. They **must not** be written to a CF card or run on a camera without all of the following:
- explicit user authorization;
- AC power or a verified full battery;
- the staged qualification order in `docs/NATIVE_STARTUP_REVIEW_30D.md` §8: Q1 D-FLAGS-0 -> Q2 M4 enabler with prepared recovery cards -> Q3 passthrough -> Q4 runtime -> Q5 live R-78.

After a repair, `clear_bootflag` is run only after a card-less power-on has reached Canon's shooting screen (§5).

## 8. Independent qualification review (2026-12-02, `review/r78-offline-qual-11aa`)

The `96176b6` results were reproduced unchanged: RP1–RP5 and 12/12 controls, with the same BIN and ELF hashes. The review then challenged the recovery model.

**Defect corrected: the RAM-exec repair closed every non-main exit.**
- An erase-phase tear leaves the flag words indeterminate (DF3, NOR pre-program then erase, `[DOC]`), so the repair cannot read the pre-tear update marker.
- Canon's flasher arms the marker before writing and clears it only after every item succeeds (`RESEARCH.md` §4d, `[RE]`). A RAM-exec tear on a marker-armed body is therefore Canon's own update-mode launch rewrite (BL6, DF1) failing on a body whose main firmware may be torn: an official update interrupted, then a power loss in the next launch.
- Under Canon's real stage 1, the `96176b6` target `{0, 0, -1, -1}` sends every power-on, with or without a marked card, straight to `0xFF810000`: 0 card reads and no update mode. With a torn main firmware that is a dead end at every evidence level.
- The corrected target `{0, -1, -1, -1}` keeps the card path. RP4 now generates those tears with Canon's `FLAG_WRITE` from marker-armed pre-states, repairs them, and requires `CARD_BOOT` with a marked card. The paired control `repair_clears_bootflag` (the `96176b6` image, byte-identical) is rejected. Pristine stock is the erase-free second step (§5).
- In the common case (a healthy main firmware) the result is unchanged except for that erase-free step, which adds no erase window.

**What is firmware-derived and what is modelled.**

| Element | Evidence | Basis |
|---|---|---|
| Stage-1 decision (flags, card check order, exact `== -1` tests) | `[RE]` `[EMU]` | Canon stage 1 executed (BL3); partial programmed values are decision-equivalent to `0` because every test is an exact compare with `-1` |
| Stage-2 modes 1/6, `FLAG_READ`/`FLAG_WRITE`, unlock-bypass primitives | `[RE]` `[EMU]` | Canon stage 2 executed from this body's window |
| No watchdog during the halt | `[RE]` | Stage 1/2 reference `0xC0410000` once (literal `0xFFFF0510`, read of `[+8]` bit 0 at `0xFFFF01B4`); nothing arms it, so `b .` cannot become a WDT reset into update mode |
| Flash uncached for the verify reads | `[RE]` `[EMU]` | BL12 PU map: region 2 `0xF8000000` uncached |
| NOR command semantics, DQ5 recovery inside unlock bypass, tear values | `[DOC]` modelled | Part not identified. Operations complete at once. Erase tears are enumerated by decision class. In the model, bypass reset is accepted after a DQ5 failure; on a real part the later `0x00F0` and `FLASH_DIS` bound the effect, and the image halts either way |
| CF card I/O | modelled | The file read is stubbed and writes the payload directly |
| TCM | modelled | c9 writes NOP'd; DTCM is plain RAM at `0x40000000` (stack peaks measured there) |
| CF lamp GPIO `0xC02200A0` bit 1 in stage-2 context, after CF power-down | `[EXEC]` only in the FIR/main-firmware context (`payload/runtime/rom30d.h`) | Not yet observed after stage 2's mode 6; observe at the first route-B run (Q3) |

**Verdict.** No offline-verifiable defect remains in the four artifacts after the correction above.
The questions that only supervised hardware can answer:
1. **Q1:** a blank LCD with the D-FLAGS-0 card (flag set) versus a stock boot (flag clear). The precondition is a card-less stock boot immediately before Q1; it excludes the RAM-exec and marker-armed states, which also give a blank or update screen.
2. **Q3:** after stage 2's mode 6 and the CF power-down, the lamp bit is visible. The halt `b .` stays halted with no watchdog reset, and a battery pull leaves the camera to boot normally.
3. **M4 (only on authorization):**
   - the NOR part's identity and its response to unlock-bypass programming of `0xFFFF` and `0x0000`;
   - DQ5 and `0x00F0` behaviour inside bypass mode;
   - the erase and program durations, which give the size of the tear window;
   - the `[0xC0000000]` bit 24 / `[0xC0000010] = 0xD9C50000` write gate (`[RE]` from stage 2, never driven on this body).
4. **B-R2:** the MPU's acknowledgement in bootloader-entered update mode. It only matters for the `UPDATE` tear class and for Canon's FIR recovery.

## 9. Erased-sector marker disarm (`payload/recovery/disarm_marker/disarm.c`, 2026-12-02)

This is the exit for the one Q2 enabler tear that a marked card can reach but `repair_ramexec`
refuses: power lost after the enabler's erase of sector 0 and before its first program, or
inside the erase with words 0–2 left erased (`docs/Q2_BOOTFLAG_ENABLER_30D.md` §6). Sector 0
then reads marker `-1`, bootflag `-1`, RAM-exec `-1`:
- a card-less power-on enters update mode;
- with a marked card, stage 1 checks the card first, because the flag is `-1`.

`disarm_marker` is a copy of `clear_bootflag` with two changes:
- the precondition is all three words `-1`;
- the two `1 → 0` halfword programs go to `0xF8000000`/`0xF8000002`.

It makes 0 erases. The result is flagged stock `{0, -1, -1, w3}`, the state the enabler was
writing.

RP6 (`tools/recovery_payloads_check.py`, `[EMU]`):
- **Positive:** through stage 1 with the marked card, modes `[1, 6]`, 4 operations (bypass on,
  2 programs, bypass off), rest preserved, lamp OFF. Card-less then gives `FLAGGED_STOCK`;
  marked gives `CARD_BOOT`.
- **Refusals:** 6/6 with 0 writes: flagged stock, stock, marker only, both RAM-exec states, a
  wrong stage 2.
- **Detection:** 3/3 silent and DQ5 detections.
- **Tears:** every cut and partial value gives card-less `UPDATE` (unchanged; run it again) or
  `FLAGGED_STOCK`. A marked card always gives `CARD_BOOT`, with 0 `RAM_EXEC`.
- **Controls:** 4/4 (guard removed, wrong word, no `FLASH_EN`, no verify).

`tools/bootflag_fir.py` EN7 runs it end to end on the enabler's own erased-sector tear. Use it
only after a Q2 session. After an interrupted official update, the armed marker is Canon's way
back, so use Canon's FIR.
