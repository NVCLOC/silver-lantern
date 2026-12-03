# EOS 30D bootloader fact probe: the R-50/R-55 loading prerequisite (fw 1.0.6)

Prepared 2026-12-01 on `platform/normal-load-prereq-4d1a`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/normal-load-prereq-4d1a`, from `728d0aa`. Offline
only: no camera, CF card, flash, NVRAM, bootflag or MPU access, no deployment, no subagent. GUI,
input, photography engine and runtime sources are unchanged; the probe is a new client of the
existing SL text and SL input glue. Tags follow `PROJECT_STATE.md`.

## 1. Answer

Normal-operation loading (route B: bootflag, bootable card, `AUTOEXEC.BIN`) is blocked on
facts that only the 30D bootloader holds (B-R1, B2; R-55). The plan was to dump it to the card,
but the updater context has no card driver, so that step had no output channel (R-50).

This branch chooses the channel and builds the acquisition step:

- **Channel: on-screen fact pages** in Canon's own updater dialog, drawn by the SL text path and
  stepped with the Quick Control Dial and SET. Both paths ran on this body (`[EXEC]` `[FEAT]`,
  `docs/SL_TEXT.md`, `docs/SL_INPUT.md`).
- **Loading: the documented, recoverable route.** The probe is a `30D00107.FIR` started from
  Canon's *Firmware update* menu. Canon's flasher stays the session owner on its write-free
  error path, the same container as every hosted SL build. A battery pull returns the body to
  stock 1.0.6 (`[EXEC]`, `docs/CF_STARTUP_ASSESSMENT.md` E1–E4). There is no bootflag step, M4
  step, card write or MPU message.
- **Reads only Canon's own window.** The probe reads exactly `[0xF87F0000, 0xF8800000)`, the
  64 KB that Canon's flasher digests before it would rewrite the bootloader (§3). It does not
  rely on the sibling `0xFFFF0000` mirror.
- **Built and verified offline.** The FIR `cb04b836…fbc6` rebuilds byte-identical. All 32
  pages match an independent host model on five synthetic ROMs, and 10/10 mutated builds are
  rejected (§6).

**Update 2026-12-02 (`docs/BOOTLOADER_ASSESSMENT_30D.md`).** The full window was captured and assessed. B-R1 and B2 are closed `[RE]` `[EMU]`, F3–F8 are confirmed on the 30D's own code, and F9 is negative (the bootloader never forms `0x00810000`).

Status: B-R1, B2 and R-55 **stay open**. They close only when the probe runs on the camera,
which is an M1 physical test that needs the user's go-ahead (§7). R-50 is mitigated offline.
This is no `[EXEC]` claim and no loader claim. **The M1 review of `b32e147` returned GO** (§10).
The run itself still waits for the user's explicit authorization.

## 2. The exact missing facts, and where the probe shows them

The autoload artifact (`payload/autoload/`, `docs/AUTOLOAD_PATH.md`) was built to tolerate
some unknowns, so not every R-55 unknown blocks it. This table separates the facts it tolerates
from the facts only the bootloader can settle.

| # | Fact the route-B artifact depends on | Evidence today | Tolerated by construction? | Probe pages |
|---|---|---|---|---|
| F1 | A bootloader occupies `0xF87F0000`–`0xF87FFFFF` and is readable from the updater | Canon's flasher reads and digests exactly this window (`[RE]`, §3) | — | 00, 01 |
| F2 | Reset vector and run address (`0xFFFF0000` mirror or `0xF87F0000`) | mirror rule is `[SIBLING]`/GEN | — | 02–04; the `REF` base on 05/08/0B/0E |
| F3 | The bootloader has an `AUTOEXEC.BIN` path at all | `[SIBLING]` | **No.** Without it route B is dead | 05–07 |
| F4 | FAT16 VBR markers `EOS_DEVELOP` at `0x2B` and `BOOTDISK` at `0x40` | `[SIBLING]` | **No.** `tools/autoload_card.py` writes these offsets | 08–0D (windows show the compare offsets) |
| F5 | Load base `0x00800000` | `[SIBLING]` for `AUTOEXEC.BIN` | **Yes.** The image is position-independent and runs at six load bases (`tools/autoload_check.py`) | 06–07, 11–13 |
| F6 | Entry at offset 0 | `[SIBLING]` | **Yes.** Entry words at 0x00, 0x30 and 0x40 | 06–07 |
| F7 | The flag consumer reads `0xF8000004`, and its polarity | writer `[RE]`; consumer unknown | **No** | 1D–1F; 17–19 (`0xF0000004`, the main firmware's own idiom for that address, `[RE]` L12) |
| F8 | Update-marker reader `0xF8000000` (B-R1, Q7) | flasher writer `[RE]`; reader unknown | — | 1A–1C |
| F9 | Writer of the boot-glue RAM image `0x00810000` | `[RE]` reader only (`docs/LOADER_MECHANISMS_30D.md` §3.3) | — | 14–16 |
| F10 | **Positive anchor:** the loader that puts a `.FIR` at `0x00800000` and enters it at `+0x30` | `[EXEC]` on this body; the main firmware has no FIR reader (`[RE]` P4) | — | 0E–10. If this window shows the known FIR load, the method is confirmed on known behaviour |
| — | CRC-32 of the 64 KB | — | — | 00. Authenticates any later full dump of this body |

**Not covered, and still open after a probe run:** the fallback with the flag set and no
bootable card (I2), the CPU/RAM state and bootloader stack at the jump, the MPU handshake
(B-R2), and the sector-0/parameter backup (B-R3). Each needs either control-flow RE of the
whole image or a different read. The probe also follows only literal-pool references (`ldr
rX, [pc, #±imm]`). A string reached by `adr` or by a RAM-relocated pointer shows `R00` or `LDR
----`, and then a rebuilt window is needed (R-60).

## 3. 30D evidence the design rests on

- **The window is Canon's.** The flasher's type-5 item handler `0x8029D4` is called from the
  item driver at `0x8045E4`. Before it decides whether to rewrite the bootloader, it passes
  `0xF8000000 + 0x7F0000` and length `0x10000` to its digest routine `0x801D28`
  (`0x8029F4`–`0x802A00`). So Canon's own updater code reads these 64 KB as data in this
  VxWorks instance. `bootprobe_fir.window_fact` re-checks the four words on every run, and a
  moved-window copy is rejected. This also fixes the bootloader's size bound at 64 KB on this
  body: 8 × 8 KB sectors (`docs/CF_STARTUP_LOADING.md` §2.3).
- **The loader exists, and it can read cards.** After `StartFirmup` the main firmware resets by
  watchdog. It has no FIR reader and no literal in `0xFFFF0000+` (`[RE]` P2–P4,
  `tools/transition_audit.py`), yet every SL FIR ran from `0x00800000` (`[EXEC]`). So code
  outside the main firmware and outside the FIR reads a FAT file from the card into
  `0x00800000` and enters it. This is the 30D's own card loader. Whether the same loader also
  handles `AUTOEXEC.BIN` is exactly F3, which the probe tests.
- **Output and input paths are hardware-verified.** These are the dialog draw callback, the
  message-task case-7 hook and QCD/SET decoding (`sl_text.c` and `sl_input.c` compiled
  unchanged; `[EXEC]` `[FEAT]`). The Main Dial is silent in this mode (`docs/SL_INPUT.md` §11),
  so the probe uses only the QCD and SET.

## 4. Design

| Item | Value |
|---|---|
| Source | `payload/text/bootprobe.c` (client), `payload/text/build_bootprobe.sh` (`link_input.ld`, the input blob layout) |
| Container | `sl_input_fir.place`: dialog draw-callback word `0x801C60` and case-7 word `0x806280`; 6 flasher bytes; blob at `0x904A00` |
| Reads | only `[0xF87F0000, 0xF8800000)`, through `const volatile` pointers; nothing before the first key |
| Writes | its own `.bss` in the blob, and the stack |
| Canon calls | the five GUI primitives already used by SL text/input (box, font, text, show, flush) |
| When it reads | on the first SET or dial event, in Canon's message task, inside `sl_msg` before the redraw takes any GUI semaphore. The first draw runs in the main task before Canon's `{0x61,1}` MPU handshake (`docs/VOLATILE_COEXISTENCE.md` P5), so reading there would delay the handshake |
| Cost | 6.0–7.7 M instructions for the read (Unicorn count on the five ROMs); a later draw is 1,512, a key 85. Wall time on DIGIC II is not measured |
| Stack | draw chain 136 B down to Canon's text call, the same as the hardware-run key-log client. Read chain 104 B (`sl_msg` 8 + `sl_input_key` 16 + `sl_input_event` 8 + `scan` 56 + `find_ldr` 16) in the 4 KB message task. `-fstack-usage`, static frames |
| Size | blob 4,580 B; FIR 1,072,100 B |

### Page map (QCD clockwise = next, anticlockwise = previous, wraps; 32 pages `00`–`1F`)

| Page | Lines | Fact |
|---|---|---|
| 00 | `00 F87F0000-F87FFFFF` / `CRC cccccccc USED uuuuu` / `PROBE 1 PAGES 20` (before the first key, line 1 is `SET OR DIAL: READ ROM`) | F1, CRC-32 (zlib) of the 64 KB, bytes ≠ `0xFF` |
| 01 | `01 USED PER 2000 BLOCK` / four counts / four counts | F1, used bytes per 8 KB sector |
| 02–04 | `oooo wwwwwwww wwwwwwww` ×3 per page, offsets `0x00`–`0x44` | F2: vectors and their literal table |
| 05; 06–07 | `05 AUTOEXEC.BIN` / `AT oooo Nnn Rnn` / `REF vvvvvvvv LDR iiii`; then 12 words around `LDR` | F3, F5, F6 |
| 08; 09–0A | the same for `EOS_DEVELOP` | F4 (0x2B) |
| 0B; 0C–0D | the same for `BOOTDISK` | F4 (0x40) |
| 0E; 0F–10 | the same for `.FIR` | F10 anchor |
| 11; 12–13 | `11 KEY 00800000` / `Wnn wwww Inn iiii` / `USE uuuu`; then 12 words around `USE` | F5 |
| 14; 15–16 | the same for `00810000` | F9 |
| 17; 18–19 | the same for `F0000004` | F7 |
| 1A; 1B–1C | the same for `F8000000` | F8 |
| 1D; 1E–1F | the same for `F8000004` | F7 |

Definitions. Every offset is relative to `0xF87F0000`. Words are shown as the CPU reads them
(little-endian), and `-` marks an absent value.

- `AT`: the first occurrence. `N`: the number of occurrences, capped at `FF`.
- `R`: the number of literal words equal to the string's address under `0xF87F0000` or
  `0xFFFF0000`. `REF` is the first such word, and its high half names the base.
- `LDR`: the lowest `ldr rX, [pc, #±imm12]` within ±4 KB that loads that literal.
- `W`: literal words equal to the key. `I`: data-processing instructions whose immediate
  equals the key.
- `USE`: the lower of the `LDR` of the first literal and the first immediate.
- A window holds 12 words starting at `max(use − 0x10, 0)`, clamped to `0xFFD0`.

`model()` in `tools/bootprobe_fir.py` is the normative definition.

## 5. Safety, reversibility, recovery (AGENTS M1 and checklist item 5)

- **Nothing persistent can be written.** Canon's error path, which has no flash write
  (`docs/CFW_DISPLAY_POC.md` §1), is unchanged. The probe writes only its own variables and
  its stack, enforced in emulation on every page of every ROM. The ROM is mapped read-only
  there, and a `strb` mutant is rejected. A read of NOR flash in read-array mode has no side
  effect, and the probe never issues a flash command.
- **No MPU message, no card write, no bootflag.** Rule M holds: the blob neither calls nor
  holds the intercom addresses. The card is only read, by Canon's loader, to fetch the FIR.
- **No added delay before Canon's handshake.** Nothing is read until the operator's first
  key.
- **Worst cases.** If the protection unit is on and its map does not cover the window, the
  first key ends in a data abort and the dialog freezes. The M1 review traced the flasher's
  side (§10). The flasher never turns the PU on and never resets c1 on the `+0x30` entry. It
  only adds regions to an inherited map. So coverage depends on the card loader's entry
  state, and Canon's own reads on the same path support it. A freeze is recovered by a
  battery pull, as after the key-log freezes
  (`[EXEC]`, E4), and nothing was written. If the flash were not in read-array mode, the
  pages would show status data. That is harmless, and the CRC exposes it later.
- **`tools/transition_audit.py`.** It passes S, H, M and C and reports **F** for this FIR: the
  hosted-build proxy "no guest literal in flash space" flags the search keys `0xF0000004`,
  `0xF8000000` and `0xF8000004`. These are values compared against ROM words and never used
  as addresses. The read base is formed by immediates, so the proxy does not see it either.
  The evidence that no store reaches flash space is therefore the emulated write confinement,
  not the static proxy. The M1 reviewer must accept this explicitly (R-60). The keys are not
  disguised to pass the proxy. *Accepted by the M1 review (§10),* backed by an independent
  static taint audit of every store.

## 6. Offline verification (2026-12-01)

Environment: WSL Ubuntu, arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3, unicorn 2.1.4,
capstone 5.0.7. Inputs: `30d00106.fir` `1108426e…3722`, decrypted `2f6c14d6…591a5f`, and
`item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`. All are kept outside the repository.

```
bash payload/text/build_bootprobe.sh
python3 -I tools/bootprobe_fir.py <30d00106.fir> <30d106.dec> build/bootprobe/bootprobe.bin build/bootprobe/30D00107.FIR
python3 -I tools/transition_audit.py <30d00106.fir> <30d106.dec> <item1_MAIN_FIRMWARE.bin> build/bootprobe/30D00107.FIR
```

| Check | Result |
|---|---|
| `window_fact` (Canon's type-5 digest window) | ok; moved-window control rejected |
| `cfw_fir.selfcheck` | 6 flasher bytes changed (words `0x801C60`, `0x806280` only); the FIR check takes the error-dialog path |
| Canon relay control (`0x806420`) | QCD ±1/±3/−2, Main Dial and SET give the GUI events read in the disassembly |
| ROM A, sibling-shaped (vectors, strings, marker check, `AUTOEXEC` load, negative-offset `ldr`, both bases, flag idiom) | 32/32 pages == host model; hand-written facts appear where expected (`1000 E59F10F8 E284002B` = `add #0x2B`, `1010 … E2840040` = `#0x40`, `2000 E59F00F8 E3A01502` = `mov r1,#0x800000`, `REF F87F8A38 LDR 3100`) |
| ROM B, erased | 32/32; `USED 00000`, CRC == zlib |
| ROM C, random | 32/32 |
| ROM D, edges (string ending at `0x10000`, truncated string, reference without `ldr`, windows clamped at both ends) | 32/32 |
| ROM E, 16,384 × `.FIR` | 32/32; `NFF` cap, `USED 10000` |
| Before the first key | page 00 shows `SET OR DIAL: READ ROM`; **zero** ROM reads (the hook counts reads after the key, as a control) |
| Navigation | through Canon's real dispatcher and case 7: 31 × CW, wrap, CCW wrap, +3, −2, SET, Main Dial |
| Confinement | code only in the blob, Canon's case 7 and the stubbed primitives; writes only to the stack and the blob; no forbidden instruction; every glyph exists and every line fits the box |
| Controls (each must be rejected) | 10/10: reads the `0xFFFF0000` mirror; stores into the window; CRC polynomial; `ldr` U bit ignored; mirror base not tried; immediate rotation not doubled; dial DOWN ignored; scan never runs; case-7 hook not patched; Canon's draw callback kept |
| Reproducible build | two fresh output directories: blob `640954d4d914d971eec5d807f803e6112c8d29a7a0b1e0a091e33ba16614761a`, FIR `cb04b836f96191bf56aa3a750e0643654e7c06fba6f0a53d9e604ac41695fbc6`, both identical |
| `transition_audit.py` | facts P1–P10 and the audit controls pass; this FIR: hosted, 2 flasher words, **fails=F** (proxy on the search keys, §5); `RESULT: PASS` |

Every ROM here is synthetic. The checks show that the probe reports what it claims to report.
They show nothing about the 30D bootloader.

## 7. M1 hand-off (prepared, not executed)

This step needs the user's go-ahead. It writes nothing to the camera, but it is a physical
test, and AGENTS M1 applies. The FIR is not archived in `FIR_MANIFEST.md` and is not a
release.

1. Use a fully charged battery or the AC adapter. Copy `30D00107.FIR` (`cb04b836…fbc6`) to the
   root of a CF card that holds no other `.FIR`.
2. *MENU → Firmware update → OK*, as for the earlier SL FIRs. The dialog shows page 00 with
   `SET OR DIAL: READ ROM`.
3. Press **SET** once. Page 00 now shows the CRC and the used count.
4. Photograph each page. Turn the **Quick Control Dial** one detent clockwise for the next page,
   through `1F`; the dial wraps.
5. Turn the power switch off, or pull the battery if the dialog froze. Confirm that the camera
   boots 1.0.6 and takes a picture.

Reading the result (offline, afterwards):

- `USED 00000` or a dialog freeze: no readable bootloader in the window. Stop; record it under
  R-60.
- `AUTOEXEC.BIN AT ----`: no autoload file name in the 30D bootloader. Route B as built is
  unsupported, and the M4 flag write must not be pursued.
- Windows with `add rX, rY, #0x2B` / `#0x40` next to the marker loads: F4 is confirmed for the
  30D. Any other offsets: change `tools/autoload_card.py` before anything else.
- The `.FIR` window should show the known `0x00800000` load. If it does not, the windows are
  not where the loader is, and every other reading is weak.

## 8. What remains

- M1 review and the physical run (§7). Then B-R1/B2 RE from the photos. R-55 stays open until
  then.
- A full 64 KB image and the B-R3 parameter backup still need a card channel. Choose it after the
  probe: if F3 fails, route B needs no card writer.
- The gate in `release/autoload/v0.1.0-alpha/GATE.json` stays `WITHHELD`, and nothing here
  changes it. The FIR release stays WITHHELD (R-40).

## 9. Self-review (AGENTS.md checklist, M1 design)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The window, the loader's existence and the I/O paths are 30D `[RE]`/`[EXEC]` (§3). The flasher's protection-unit coverage of the window is inferred from Canon's own read, not traced (R-60) |
| 2 | Identities/addresses traced | **Pass.** `0x8045E4`, `0x8029D4` and `0x8029F4`–`0x802A00` are re-checked by `window_fact` on every run and noted in `RESEARCH.md` §4o. Every other address is unchanged from SL text/input |
| 3 | Related-model carry-over labelled | **Pass.** The sibling markers, the mirror and `0x00800000` are search targets, not assumptions. Nothing is read through the mirror |
| 4 | Performance measured or labelled | **Pass.** The instruction counts are measured in emulation. Wall time on DIGIC II is not measured and not claimed |
| 5 | Reversibility / brick safety | **Pass.** It is read-only and route-A, on Canon's write-free error path, with no MPU message. The worst case is a freeze recovered by a battery pull (§5) |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real blob runs on Canon's real dispatcher and case 7 under Unicorn, against an independent model. The ROMs are synthetic, so this is `[EMU]`/`[HOST]` only. Every positive check has a rejected control |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]` plus existing `[RE]`/`[EXEC]` citations; no new `[EXEC]`/`[FEAT]`/`[PHOTO]` |

## 10. M1 review of `b32e147` (2026-12-01)

**Verdict: GO for the physical run in §7, once the user gives an explicit go-ahead.**
Nothing in the review changed the probe, the FIR or any gate. The evidence and the self-review
checklist are in `VERIFICATION.md` ("M1 review of `b32e147`"). The checks are
`tools/bootprobe_m1_review.py`, which shares no code with `tools/bootprobe_fir.py`.

- **No persistent write is possible (A, static).**
  - Every one of the blob's 67 stores resolves to its own variables or its own stack.
  - Flash is dereferenced only at six loads, all through the window base. The search keys are
    only compared, so the `transition_audit.py` F is accepted.
  - The blob contains no CP15, PSR, SWI, coprocessor or swap instruction. It calls only the six
    `[EXEC]` SL text/input externals.
  - Five binary mutants are rejected.
  - From the source, every window offset is at most `0xFFFC`, even for a corrupt `page`.
- **Memory protection (B).**
  - The flasher never enables the PU on its own. Its `+0x30` entry never resets c1, so the
    `c1 = 0x78` routine `0x8001E8` is not on this path.
  - With an inherited PU, the flasher reads the live regions back and only adds regions.
  - With the PU off at entry (c1 reset value), it stays off and no protection fault is possible.
  - With the PU on at entry, coverage is the card loader's. Canon's own flasher reads the same
    8 MB flash bank before the dialog (`0xF8004002`). This is the B3 `[EMU]` trace of the path
    that every `[EXEC]` SL FIR run took to the dialog.
    It also digests exactly this window in its type-5 handler. Canon's own restart stub turns
    the PU off before it enters an image at `+0x30`.
  - If the loader's map excluded the window anyway, the result is the freeze in §7: a battery
    pull, with nothing written.
- **Reproducible.** Two more clean rebuilds gave blob `640954d4…614761a` and FIR
  `cb04b836…695fbc6`, identical to `b32e147`. `bootprobe_fir.py` passed with 10/10 controls,
  and `transition_audit.py` reported `RESULT: PASS`.
- **Residuals (R-60):**
  - the loader's PU state at entry;
  - only literal-pool references are followed;
  - flash is assumed to be in read-array mode;
  - wall time is unmeasured.

  None of them can write anything. They only decide whether the pages are informative.
