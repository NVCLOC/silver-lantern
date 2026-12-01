# VERIFICATION

Evidence ledger. Each row: claim, tag, how it was verified, and the artifact.

## Reverse-engineering `[RE]`

| Claim | How verified | Artifact |
|---|---|---|
| 30D 1.0.6 FIR decrypts with fw2 XOR keys; header CRC matches | `tools/fir_decrypt.py` + `fir_dissect.py`; computed CRC `0xE3F51364` == embedded | dissect output in `HARDWARE_MAP.md` §2 |
| ModelID `0x80000234`, VxWorks 5.5.1, ROM `0xFF810000` | header + ROM strings | §1–2 |
| 12-item FIR directory incl. `MAIN_FIRMWARE`, `FlavorLutParam`, `CrwParam` | `fir_dissect.py` | §2 |
| **20D ≡ 20Da (2005) 2.0.3 FIRs byte-identical** (NOT the 30D — a separate 2007 ROM) | SHA-256 of both extracted FIRs equal (`1d9e88e2…`); says nothing about full-field vs cropped readout | `RESEARCH.md` §3 |
| 30D ROM contains `LiveviewImagePass`/`SetLvFrameRateTime` handler `@0xFFA06068`/`[MC] LView Sw` (presence only; no full-field-preview evidence) | string + xref scan, handlers have valid ARM entries | `firmware/stubs/`, `HARDWARE_MAP.md` §4 |
| 206-entry event-procedure table incl. sensor AFE/CMOS/TG + EnableBootDisk | `tools/fw_analyze.py` BL-xref of `RegisterEventProcedure @0xFFB1195C` | `firmware/stubs/eos30d_106.eventprocs.txt` |
| Sensor/capture handlers are real code (not dangling labels) | first-word entry check — valid `STMFD` frame, APCS `mov ip,sp`+`STMFD`, or bare-leaf `STR lr,[sp,#-4]!`/reg-setup (leaf procs/thunks skip `STMFD`) | run log, `HARDWARE_MAP.md` §4 note |
| No card-autoload route in `MAIN_FIRMWARE`/flasher; bootflag set = whole-block copy, erase, program; Canon FIR erases only `0xF8010000`+ (main) and `0xF87F0000`+ (bootloader); board adj `0xF8002000` and ROM-manager regions in the first 64 KB | `tools/cf_startup_check.py` F1–F5: PASS; 4/4 negative controls rejected (2026-11-30) | `docs/CF_STARTUP_LOADING.md` |
| No mounted filesystem in the updater: the flasher installs only the tty driver, adds only `/null` and `/tyCo/0`, and has no catFs/ATA/FSU code and no CF controller constant. Main-firmware `FIO_*` = VxWorks open/read/lseek/close/stat over catFs `A:`, and its globals overlap the flasher `.bss` | `tools/cf_readonly_check.py` C1–C7: PASS; 6/6 negative controls rejected, each tripping only its own check (2026-12-01) | `docs/CF_READONLY_ACCESS.md` |
| ModelID/version strings are **not** in the loaded ROM; identity gate fingerprints code words | `0xFF810000`=`0xE3A00002` (reset stub); `0x80000234` word-aligned hits = 0 | Skeptic M0 below; `payload/src/stubs_30d_106.h` |

## Documentation `[DOC]`

| Claim | Source |
|---|---|
| 20Da Live View = FC1 5× (≈4% center) / FC2 10× (≈1%), mirror-up, shutter-open, ≤30 s, MF-only, non-capturing | `eos20da.pdf` (Canon 2005), read in full |
| 30D 1.0.6 is the last firmware; adds lens EXIF names over 1.0.5 | Canon/Softpedia release notes |

## Host tests `[HOST]`

Run `python -m pytest engine/tests` (or `engine/tests/run.py`). Status recorded in
`engine/tests/RESULTS.md` after each run. These validate **portable image math only** and
are explicitly **not** evidence of camera behaviour.

**Lifecycle model (2026-12-01, `[HOST]`, synthetic):** `python3 tools/test_lifecycle_model.py`
(WSL, Python 3, stdlib only) → 24 passed. It covers normal startup, SL init failure
(error, flash write, hang, corrupt image), install and uninstall interrupted at every step
(isolated 8 KB and shared 64 KB flag block), a double fault during journal replay, and
restoration after an official FIR. Negative controls fail as required: no boot marker
(hangs), no CRC check (hangs), no journal (255 of 272 / 262 steps end `canon-fault`), and
the flag page programmed first (255 of 392). Results and the unverified 30D recovery
assumptions U1–U12 are in `docs/LIFECYCLE_MODEL.md`. Self-review: mock storage only. Items
1–3 and 5 are recorded as U-assumptions, not claims. Item 6: the tests exercise a model,
so nothing here supports any tag above `[HOST]`.

## FIR build / payload `[HOST]`

| Claim | How verified | Artifact |
|---|---|---|
| Payload load address = `0x00800000` | official `flasher.bin` cstart (offset 0x54) does `ldr pc,=0x008000BC`, `SP=0x1900`; matches 5Dc precedent | `HARDWARE_MAP.md` §3, `tools/flasher.py` |
| FIR packer (decrypt/checksum/encrypt) byte-exact | round-trip: decrypt Canon's `30d00106.fir` → re-encrypt → **byte-identical**; stored checksum recomputes | `tools/fir_build.py` `roundtrip_ok()` |
| Built `30D00107.FIR` decrypts to a valid 30D FIR | ModelID `0x80000234`, version 1.0.7 (> 1.0.6 so the version gate accepts it), checksum OK, payload embedded byte-exact; 480 B, sha256 `dfb5dc6f…9dbf` | `build/30D00107.FIR` (git-ignored) |
| Payload writes only the CF lamp, calls no ROM, loops forever | store audit of `sl_diag.elf`: 6× `str [sp,#n]` (delay locals) + 6× `str [r4,#0xA0]`, `r4=0xC0220000`; nothing else written; IRQ/FIQ masked at entry (CPU only); ROM reads for fingerprint | payload disasm |
| LED `0xC02200A0` bit 1 = 30D CF access lamp | 30D ROM: RMW of bit 1 from `SRec_Cf`/`CFTestTask`/`ShootMain`/`SCap` (constructed-constant scan; see `HARDWARE_MAP`); payload now does the same RMW instead of full-word `0x46`/`0x44` | `HARDWARE_MAP.md` LED entry |

> These are `[HOST]`/`[RE]`. The FIR has **not** been accepted or run by the camera — camera
> acceptance (version-gate etc.) and the LED/fingerprint addresses are confirmed only by the
> pending supervised test (safe failure = "update file error" or no blink; nothing is written).

## Emulation `[EMU]`

| Claim | How verified | Artifact |
|---|---|---|
| Runtime boot (test A) reaches Canon's `usrInit` correctly | Unicorn (ARM946 model) runs `sl_rt.bin` from `0x800000` on the real 1.0.6 ROM: 21 IO writes, all Canon's own reset values; ROM DMA `.data` copy with cold-boot args; no RAM writes outside reserve/stack/.data; enters clone with r0=2. Clone vs ROM: 16/16 `bl` targets identical, only the 2 intended changes (pool end −64 KB, root=`sl_root`). Reset block: 48/48 instructions identical to ROM `0xFF81017C`. CP15 ops not modelled (skipped). | `tools/emu_boot.py` (scratchpad), `payload/runtime/` |

> `[EMU]` only covers up to the hand-off to Canon's `usrInit`. Whether a warm restart brings the
> camera up normally is confirmed only by test A on hardware.
## Camera execution `[EXEC]`

| Claim | How verified | Artifact |
|---|---|---|
| Custom code executes on a real EOS 30D (fw 1.0.6) via the Firmware-update menu | 2026-11-30, user-run: card held only `30D00107.FIR` (sha256 `dfb5dc6f…9dbf`); menu offered 1.0.6→1.0.7; no Canon update UI; LCD black/frozen; CF access lamp gave the **slow steady heartbeat** — the pattern our payload only reaches after the fingerprint check (4 ROM words match 1.0.6) | `build/30D00107.FIR`, `payload/` |
| `0xC02200A0` bit 1 = CF access lamp | the lamp blinked under bit-1 RMW from our payload → `[RE]` upgraded to `[EXEC]` | same test |
| Flasher load/entry at `0x00800000`; `msr cpsr_c` IRQ/FIQ masking OK in that context | the code ran from offset 0 and kept running | same test |

> Recovery confirmed by the user: after battery removal, the camera boots and shoots normally and
> still reports 1.0.6, so the test left nothing persistent. The user didn't see the 3 opening fast blinks. That
> doesn't weaken the result: the heartbeat is only reachable after phase 1, so the blinks ran but
> were probably too short or missed. The M2 Skeptic pass is **waived by the user** (token budget).
>
> **Scope (2026-11-30, per retroactive M2 Skeptic review):** `[EXEC]` here covers the *volatile
> diagnostic payload only*. It does **not** cover the resident runtime (warm restart), which has
> not achieved normal camera operation. LED attribution is inferred, not independently verified.
## CFW display PoC (2026-11-30) — offline only, pending hardware

| Claim | How verified | Tag |
|---|---|---|
| Whole FIR loaded at `0x800000`; flasher code at `0x800030` | string xref deltas; `0x801638` header copy; emulated checksum control reproduces Canon's value | `[RE]`+`[EMU]` |
| Invalid data checksum → Canon's `InitializeGUI` → error dialog (3 static strings); no flash write reachable | caller/message-flow trace (`docs/CFW_DISPLAY_POC.md` §1) | `[RE]` |
| CFW FIR fails `0x801624`; Canon FIR passes (control) | Unicorn run of real flasher code, every build of `tools/cfw_fir.py` | `[EMU]` |
| Flasher font covers `C F W` | glyphs rendered offline from `HCanonGothic` | `[RE]` |
| Candidate `92fdf14b…b9a1` = Canon flasher + 55 changed string bytes only | `tools/cfw_fir.py` self-check | `[HOST]` |

Skeptic subagent not run (user directive: no subagents); lead self-review in `docs/CFW_DISPLAY_POC.md` §7.

## SL text: run-time text via the flasher GUI (2026-11-30): passed on hardware

| Claim | How verified | Tag |
|---|---|---|
| GUI redraw `0x88C33C` calls `cb(win, win->user, x, y, w, h)` from `win+0x20` and ignores its return value | disassembly (`docs/SL_TEXT.md` §3) | `[RE]` |
| Canon callback `0x8019F0` = box `0x88BD24` + font `0x874DE0(0xC)` + 3× text `0x88BDB0` at `(x+0x14, y+0x14+0x32·i)` | disassembly + emulated control (stubbed primitives reproduce Canon's strings and arguments) | `[RE]`+`[EMU]` |
| Candidate `f8f7a27b…fd31` = Canon flasher + the 4-byte callback word `0x801C60` → `0x904A00` + 784 B SL blob after the data index; FIR check still takes the error path | `tools/sl_text_fir.py` self-check | `[HOST]`+`[EMU]` |
| SL callback makes Canon's exact call pattern with run-time strings; counter advances across draws; partial redraw handled; confined to the blob + 3 primitives; writes only its stack and its own variables; sanitizer cuts and replaces bytes; glyphs and widths fit | Unicorn (ARM946 model), every build; `r4–r11` canaries with clobbering stubs (Canon's callback as control); 7 negative controls rejected (`tools/test_sl_text_fir.py`) | `[EMU]` |
| Loader copies the file into RAM through EOF | Canon's 1.0.6 data checksum covers bytes up to exactly the file size, and it passed during the official update on this body | `[RE]` |
| Flasher `.data`/`.bss`/heap/stacks stay below `0x200000`, clear of `0x904A00` | init disassembly `0x8000CC`, `0x800F5C`, `0x800BB8`, `0x8004E0` (Skeptic F2) | `[RE]` |
| Run-time MPU permissions over the image region | resolved for the GUI draw context: the blob's variable writes come before the text, and the text appeared on hardware (Skeptic F3) | `[EXEC]` |
| Baseline preserved: `tools/cfw_fir.py` still builds `92fdf14b…b9a1` after the refactor | rebuilt and hashed | `[HOST]` |

Not proven offline: pixel output (the primitives are stubbed in emulation) and the run-time MPU
state. The hardware pass under "Camera feature" below now covers both. Skeptic M1: see "Skeptic
reviews" below.

### SL menu (`payload/text/sl_menu.c`), 2026-11-30: offline only

| Claim | How verified | Tag |
|---|---|---|
| Three entries; UP/DOWN move the cursor and wrap both ways; SET selects; unknown buttons are ignored; the selection survives cursor moves; each line is drawn in its slot, ≤23 printable chars | `payload/text/test_menu.sh`: 10-step simulated-button host test of the real `sl_menu.c` (`sl_text_line` records, does not draw) | `[SRC]`+`[HOST]` |
| The test detects broken behaviour | 7 mutants of `sl_menu.c`, all rejected by the same test | `[HOST]` |
| Fits the blob unchanged: only `sl_str` and `sl_text_line` are external; no libgcc helper; no forbidden instruction | ARM compile with `build.sh`'s flags, `nm -u`, objdump scan; a `%` mutant shows `__aeabi_idivmod` (control for the guard) | `[SRC]` |
| Verified blob untouched | `build.sh` still produces `77debf11…73c3` with the menu files present | `[HOST]` |

Not covered: the menu has not run on the camera. Camera button input: see "SL input" below.

## SL input (2026-11-30): key log ran on hardware, freeze fix offline

| Claim | How verified | Tag |
|---|---|---|
| Quick Control Dial and SET reach SL code in the flasher dialog: CW `AA01` → DOWN, CCW `AAFF` → UP, SET `A600` → SET; 12 messages and 13 draws (`M0C`, `U03 D06 S03 B00`, `N0D`) | operator-run, FIR `3206788a…1990` (tag `sl-input-keylog-1`), read off the LCD | `[EXEC]` `[FEAT]` |
| Main Dial and MENU send no key message there | same run; no visible change | `[EXEC]` (negative) |
| The key log is not stable: intermittent freezes, recovered by battery pull; stock 1.0.6 and normal photography work afterwards | same run, operator report | observation |
| Cause: the key callback runs in the SIO3 interrupt (`0x8BBD98` → `0x8BA0DC` → `0x8B99B8`), and the GUI update and show it called take semaphores, which TakeSemaphore reports as an error in an interrupt | disassembly (`docs/SL_INPUT.md` §7) | `[RE]` |
| Fix: SL input runs only in Canon's message task (case-7 word `0x806280` → `sl_msg7`); the key callback stays Canon's | `tools/sl_input_fir.py`: ISR exclusion check; 1000 messages run from `sl_msg7` through Canon's real case 7, posts equal the standalone oracle, decode equals Canon's relay | `[EMU]` |
| The checks detect the defect | `tools/test_sl_input_fir.py`: 11/11 mutants rejected, including the key callback pointed at the blob; the real key-log FIR `3206788a…1990` is rejected ("SL code would run in the ISR") | `[EMU]` |

Not proven: that the message-task candidate `84d85890…4432` is free of freezes on the camera.

| Claim | How verified | Tag |
|---|---|---|
| The message task's stack is 4096 B: CreateTask with size 0 takes the kernel default `*0x111A8` = `0x1000`, and nothing else sets it | disassembly `0x801378`, `0x8CC994`, `0x8CC898`; xref: the setter's only wrapper `0x8C1B7C` has no references | `[RE]` |
| The stack is filled with `0xEE` at creation, and its bounds are at TCB+0x78/+0x7C; the task's TCB is `*(*0x1BE0 + 0x5C)` | disassembly `0x8E0200..0x8E0220`, `0x8E0654`, `0x8E06A8`, `0x8CCA34`, `0x801384` | `[RE]` |
| Interrupts do not use the task stack | IRQ entry `0x8D6A30` (IRQ stack, then `*0x12FA0`), preemption save into the TCB `0x8D6B74` | `[RE]` |
| SL frames on the message-task stack: 8 B on the show path, 136 B on the flush/draw path (not 144 B: `sl_msg` tail-calls flush) | `-fstack-usage` of the build and its disassembly | `[SRC]` |
| Headroom on the message task | **not established offline**: Canon's GUI update has a window-list recursion and about 120 run-time indirect calls. An exploratory walk gave a lower bound of 888 B below `sl_msg` | open, measured by the §10 candidate |
| The stack readout reports the never-used bytes of a task laid out as taskInit does, and `----` on any failed pointer check | `tools/sl_input_fir.py`: 9 emulated cases; `tools/test_sl_input_fir.py`: 3 readout mutants rejected | `[EMU]` |

| Claim | How verified | Tag |
|---|---|---|
| The message-task build runs on the 30D: the box is shown, the Quick Control Dial and SET are taken, and no freeze was reported | operator-run, FIR `d4c272eb…5411`, 2026-11-30 (report corrected the same day); final `M`/`N`/`F` not recorded | `[EXEC]` `[FEAT]` |
| The Main Dial gives no response there | same run, operator report; not pursued for now | `[EXEC]` (negative) |
| Freedom from freezes under the §10 soak | no soak result reported | open |
| Message-task stack headroom | **not confirmed**: no `F` value recorded; offline, this build's readout shows `F----` on Canon's real task layout (2026-12-01, below) | open (R-16) |
| Every key code `0xA0..0xBF` reaches the message task through Canon's dispatcher and key callback, as `{7, code, param}` | disassembly (`RESEARCH.md` §4a); `tools/sl_input_fir.py` runs Canon's dispatcher `0x8B99B8` and key callback on raw messages for all 32 key codes (posts `{7, code, param}`), with classes `0x9A`/`0xC0` as controls | `[RE]` `[EMU]` |
| The check detects a delivery break for one key code | `tools/test_sl_input_fir.py`: a dispatcher bound of `0xA9` instead of `0xBF` (SET works, dial does not) is rejected; it passed every earlier check | `[EMU]` |
| Canon's relay of key events reaches no handler on this path, and no CtrlSrv path sends to the MPU | disassembly: CtrlSrv default case, empty chain `*0x2950`; branch scan of MPU send callers | `[RE]` |

## Camera feature `[FEAT]`

| Claim | How verified | Artifact |
|---|---|---|
| Custom text "CFW" shown on the 30D (fw 1.0.6) rear LCD | 2026-11-30, operator-run; card held only `30D00107.FIR` sha256 `92fdf14b…b9a1`; LCD showed Canon's dialog box reading "CFW", lines 2–3 blank, exactly as predicted offline | `docs/evidence/cfw_lcd_2026-11-30.jpg`, `docs/CFW_DISPLAY_POC.md` |

> Scope: Canon's unmodified flasher code drew the box; only its data was modified (text and a
> deliberately failing data index). This is a display-method `[FEAT]`, not an `[EXEC]` of our own
> instructions. Post-test recovery (normal boot, still 1.0.6) is pending the operator's report.

| Claim | How verified | Artifact |
|---|---|---|
| Silver Lantern code runs on the 30D and draws run-time text on the LCD: the flasher's dialog box showed the three lines of `docs/SL_TEXT.md` §2 (`SILVER LANTERN` / `ID 80000234 V 1.0.7` / `N…`) instead of Canon's strings | 2026-11-30, operator-run, pass reported by the operator; card held `30D00107.FIR` sha256 `f8f7a27b…fd31` (tag `sl-text-candidate-1`) | `docs/SL_TEXT.md` §5; photo pending |

> Scope: `[EXEC]` of our own instructions (`sl_draw` at `0x904A00`, reached through the patched
> callback word) and `[FEAT]` run-time text, inside Canon's flasher GUI only. It says nothing
> about the main firmware, the resident runtime or Live View. The evidence is the operator's
> report; the photo and the N/x/y/w/h values read from it are still to be added. Nothing was
> written to flash, NVRAM or the bootflag. Verified baseline: tag `sl-text-verified-1`, rebuilt
> from the tag to the same blob (`77debf11…73c3`) and FIR (`f8f7a27b…fd31`) hashes.

## Photographic quality `[PHOTO]` — none yet

---

## Skeptic reviews

### M0 — Phase 0/1 feasibility — DONE (2026-11-30)

Independent Skeptic review. It reproduced the FIR CRC (`e3f51364`==embedded), the
20D≡20Da SHA-256 (`1d9e88e2…`), the ModelID (`34 02 00 80`), and the LV/sensor/bootflag
strings + ARM entries. **Verdict: feasibility case sound; no camera-execution overclaims;
license clean. Defects were precision errors in three files — one load-bearing for brick
safety.** Findings and resolutions:

| # | Finding | Resolution |
|---|---|---|
| 1 | **Identity gate can never pass on a real 30D.** `0xFF810000`=reset stub `0xE3A00002`, not ModelID; `0x80000234` is nowhere word-aligned; "1.0.6"/"Canon EOS 30D" absent from loaded ROM (FIR metadata only). The broken check sits in `diag.c`'s anti-brick gate. | **FIXED.** Replaced with a 4-word code fingerprint (`stubs_30d_106.h` `SL_FP_*`), rewrote `rom_is_30d_106()`, removed the false `[RE]` comments. Still must be re-verified on a full ROM dump before any hardware run; fails safe. |
| 2 | `SetLvFrameRateTime @0xFFA060CC` is the **registrar**; real handler is `0xFFA06068`. The `0x32` (50) is an init-time default written by the registrar, not a handler action. | **FIXED** in `HARDWARE_MAP §4`, `VERIFICATION`, `stubs_30d_106.h`. |
| 3 | `ShutDown` address mismatch (`HARDWARE_MAP` `0xFFB1DEF0` vs table `0xFF81DD98`). | **FIXED**: cite `0xFF81DD98` (event proc), note the internal one, "trust the table". |
| 4 | Prologue claim too strong — 12/36 key procs aren't `STMFD`-first (leaf/thunk). | **FIXED** wording in `HARDWARE_MAP §4`, `VERIFICATION`. Conclusion ("real code") stands. |
| 5 | Registrar-vs-handler labeled inconsistently. | **FIXED** in `HARDWARE_MAP §4`. |
| 6 | Byte-identical fact should be scoped to 20D≡20Da (2005), not the 30D. | **FIXED** in `VERIFICATION`, already scoped in `RESEARCH §3`. |
| 7 | §2 FIR item table omitted item 0 `BIND_RESOURCE` / item 6 `FileSizeTable`. | **FIXED** (now lists items 0–11). |

Skeptic's own caveats (accepted, logged): it did not re-derive the XOR keys or disassemble
past prologues, so no handler is verified to *do what its name says* except `SetLvFrameRateTime`
(traced). Biggest residual risk: the identity fingerprint is verified only against the
extracted MAIN_FIRMWARE image, not a full ROM dump — **blocks the first `[EXEC]` run until
confirmed** (see `RISK_REGISTER` R-02).

### M1 — Diagnostic payload design — WAIVED BY USER (2026-11-30)

**Formal waiver (2026-11-30, M3):** The M1 full report was not carried into the session that
rebuilt the FIR. Only the LED-block finding is recorded as resolved. The remaining M1
findings (if any) are **explicitly waived in writing** by the user for token-budget reasons
and are not considered open blockers. Safety-critical properties (payload writes only
0xC02200A0 + stack, calls no ROM, writes nothing persistent) were re-verified by a store
audit of the final binary (see FIR table). No further M1 pass will be attempted unless a
new payload design change warrants it.
One pass ran (native subagent). The user then waived the rest of the M1 gate, including the
planned Opus 5.5 confirmation, and asked to go straight to the physical LED test.
- **Finding: "`0xC02200A0` is never used in 30D firmware; real LED block is `0xC02200E0–EC`."**
  → **Rebutted with evidence, payload still changed.** The address is used, but it's built with `mov`+`add`, which
  a literal-pool search can't see. A constructed-constant scan finds 4 refs: RMW of
  bit 1 from `SRec_Cf`/`CFTestTask`/`ShootMain`/`SCap` = CF access lamp (`HARDWARE_MAP`).
  The finding was still useful: the payload now mirrors Canon's bit-1 RMW, not the
  sibling full-word `0x46`/`0x44`.
- The full M1 report was not carried into the session that rebuilt the FIR, so any other findings in it
  are **unanswered**. The safety property the gate protects (payload writes only
  `0xC02200A0` + its own stack, calls no ROM, writes nothing persistent) was re-checked by a
  store audit of the final binary (`VERIFICATION` FIR table).

### Runtime test A (64 KB reserve), 2026-11-30: partial
- `[EXEC]` Canon kernel restart + our root hook + `CreateTask`/`msleep` work: the task gave its 3 lamp blinks.
- **Failed:** Canon's app layer never came up (LCD black, no shooting) and no capture files were written (FIO unavailable; the
  later blinks were the 2-blink failure signal). Leading hypothesis: VxWorks pool (~1.3 MB) exhausted by the 64 KB reserve.
- Test A2: reserve cut to 8 KB (`0x17E000`), otherwise identical (`[EMU]` re-verified). Card sha256 `68b96eea…e1b4`.
- **Test A2 result (8 KB reserve):** after a delay the LCD showed Canon's menu (GUI/display came up, unlike A),
  but it was frozen: no input, no capture files (FIO never available). So the pool size mattered somewhat, but a
  warm restart from the updater leaves the camera unable to finish normal startup. Leading hypothesis
  (unverified): the power/input sub-MCU is still in firmware-update mode. Next: see the decision in `ROADMAP`.

### M2 — Runtime integration (retroactive, 2026-11-30)

Independent Skeptic pass run after the fact, on the user's request to pause physical testing and
consolidate. Full report preserved in the session log; summary of findings:

**Confirmed observations**
- Volatile diagnostic payload ran on a real 30D (`[EXEC]`, scoped to diagnostic only).
- `0xC02200A0` bit 1 = CF access lamp blinked under our RMW.
- FIR delivery channel works; packer round-trips byte-exact.
- Identity gate was broken and fixed (M0).
- Warm restart does **not** restore normal operation: Test A (black LCD), Test A2 (menu visible but frozen, no input, no capture files). Recovery only by battery removal.
- Reserve size changes symptoms (64 KB → black LCD; 8 KB → frozen menu) but is not the sole cause.
- An earlier runtime build crashed the camera during an 86400-byte bitmap probe (now reduced to 64 bytes, uncommitted).

**Hypotheses (unverified — must not be treated as findings)**
- "VxWorks pool exhaustion" (no measurement; pool size itself unverified: RISK_REGISTER "~1.3 MB" vs HARDWARE_MAP heap `[0x200000,0x800000)`).
- "Power/input sub-MCU still in firmware-update mode" (no evidence; input task not started is equally plausible).
- Full-field Live View feasibility, identity-gate sufficiency, warm-reset transcription correctness, heartbeat attribution, and 30D-correctness of `0xF8000004`/`0xFFFF8AE0`/`0xFFFF89F0`.

**Defects found**
- Status contradictions: ROADMAP Phase 0 `[ ] First [EXEC]` unchecked vs PROJECT_STATE/VERIFICATION claiming `[EXEC]`; PROJECT_STATE Phase 2 "Not executed" vs actual (executed, failed to complete startup); PHYSICAL_VALIDATION stale (FIR "does not exist yet", LED protocol mismatched to `diag.c`).
- `bl_match` in `task.c` tests sibling-body (5D/400D) constants on 30D hardware; not interpretable as "bootloader matches."
- No image-size guard in `build.sh` (overflow would silently corrupt pool memory).
- Integrity gate checks only 3 `usrInit` words; shallow.
- `emu_boot.py` not committed; emulator claim not reproducible.
- M1/M2 Skeptic passes were waived; unanswered findings may exist.
- No RISK_REGISTER entries for the probe crash or the non-functional warm restart.
- The uncommitted `task.c` edit (crash incident) is not formally logged.

**What is NOT evidence**
- `[HOST]` film tests validate portable image math only.
- `[EMU]` up to usrInit hand-off does not imply warm-restart success, app startup, pool sufficiency, or input/display correctness (CP15 not modelled).
- LED blinks are observable output with no persistent artifact; attribution is inferred.
- `20D ≡ 20Da` says nothing about the 30D readout window.
- Presence of `LiveviewImagePass`/`SetLvFrameRateTime` does not imply full-field preview.
- Address lists are `[RE]` from scans/xrefs; only `0xC02200A0` is `[EXEC]`-validated.
- User recovery report is anecdotal.

**Verdict:** `[EXEC]` is supported only for the *volatile diagnostic payload*. The resident runtime is **not functional** (both warm-restart tests failed to bring the camera to normal operation). `[FEAT]`/`[PHOTO]` remain none. Bootflag/NVRAM work remains blocked (R-01, M4). Next acceptance milestone is a camera that **boots and shoots normally after our code runs** — not another LED blink.

### M3 — Runtime failure diagnosis (2026-11-30)

Independent Skeptic pass completed. Full report: `docs/SKEPTIC_REVIEW_M3.md`.

**Confirmed (Skeptic agrees):** boot-flag address [RE], usrInit integrity words, pool reconciliation (1.39 MB), display shadow table refs, emulator reproduces clone entry, warm restart failed, reserve size affects symptoms.

**Defects closed in this turn:** `m3_checks.py` tautological boot-flag check (now real checks + documented git-ignored dep); `bl_match` relabelled in `task.c` as sibling comparison only; R-15 added for heuristic buffer writes; `SL_DRAW_BANDS` build switch (DRAW=0/1) for the isolation test; `PHYSICAL_VALIDATION.md` LED protocol reconciled; CP15 non-coverage documented.

**Remaining for unconditional pass:** instrumented warm restart (CreateTask result, sl_task ran, buf found) via LED codes; `DRAW=0` isolation test on hardware; fingerprint version discrimination (no 1.0.4/1.0.5 available).

**Verdict:** conditional. Resident runtime still not functional. No bootflag/NVRAM work.

### M1: SL text candidate `f8f7a27b…fd31` (2026-11-30): APPROVE WITH CONDITIONS

Independent Skeptic (Opus 5.5). Full report: `docs/SKEPTIC_REVIEW_SL_TEXT.md`. It reproduced every
hash and confirmed every RE claim on its own disassembly. It found no path to a flash, NVRAM or
bootflag write.

| Finding | Answer |
|---|---|
| F1: the loader-through-EOF claim has better evidence than the doc gave | **Accepted.** The data-checksum argument is now in `SL_TEXT.md` §3, tagged `[RE]`. |
| F2: the memory-safety argument rested on the wrong evidence | **Accepted.** §3 now cites the flasher's `.data`/`.bss`/heap/stack init; the "4.7 MB, so free" argument is dropped. |
| F3: the run-time MPU state is unresolved; a read-only region would abort our first variable write | **Deferred as a risk.** It is a second cause for "empty box" in the §5 outcome table. Worst case is a hang, recoverable by battery pull, with nothing written. |
| F4: the harness did not check `r4–r11`, and its stubs did not clobber scratch registers (a mutant was accepted) | **Fixed now**, not deferred: canaries plus clobbering stubs, with Canon's callback as the control, and the mutant is a 7th negative control. This blob passes. The candidate hash is unchanged. |
| F5: the emulator ran a newer CPU than the camera's | **Fixed:** it now uses the `UC_CPU_ARM_946` model. |
| F6: limits of the emulation | **Accepted.** They are listed in §4. |
| F7: flash safety | **Pass.** The §5 wording is now "unreachable from our code and from Canon's error path". |
| F8: the candidate depended on uncommitted inputs | **Fixed:** committed and tagged `sl-text-candidate-1`; the candidate was re-verified from the tag. |
| F9: tag wording | **Fixed:** the M1 line, the §3 wording, and "N/x/y/w/h from the photo". |

## Self-review

### SL text hardware pass + SL menu (2026-11-30)

Lead self-review against the AGENTS.md checklist. No subagent was used, per the user's directive.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The run was on the operator's 30D, fw 1.0.6. It answers the MPU question (F3) for the GUI draw context only. |
| 2 | Addresses traced | **Pass.** Unchanged from the candidate (`docs/SL_TEXT.md` §3). The menu adds no addresses. |
| 3 | No carry-over from related models | **Pass.** |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** FIR-only test through Canon's error path, with nothing persistent written. The menu work touched no hardware. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The `[EXEC]`/`[FEAT]` claim rests on the hardware run. The menu test runs the real `sl_menu.c` but records `sl_text_line` calls instead of drawing them, so it supports `[HOST]` only. |
| 7 | Tags | **Pass, one open item.** The `[FEAT]` row cites the operator's report; the photo and the N/x/y/w/h values are still to be added. |

Regression and controls: the `tools/sl_text_fir.py` self-check and `tools/test_sl_text_fir.py`
(7/7 rejected) were re-run from the tag. `payload/text/test_menu.sh` passes, with 7/7 mutants
rejected. Reproducible build: from tag `sl-text-candidate-1` with arm-none-eabi-gcc 13.2.1 (WSL),
blob `77debf11…73c3` and FIR `f8f7a27b…fd31`, both identical to the tested files.

### SL input, offline (2026-11-30)

Lead self-review against the AGENTS.md checklist, for the input design (M1: a diagnostic
payload is designed, but not yet handed over for a physical test). No subagent was used.
Method and evidence: `docs/SL_INPUT.md`.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every input fact is from the 30D 1.0.6 flasher. The physical controls are the Quick Control Dial, the Main Dial, SET and MENU (AGENTS.md input model). UP/DOWN are logical events from dial rotation. Unproven on hardware: H1–H6 (`SL_INPUT.md` §4). |
| 2 | Addresses traced | **Pass.** The trace is in `RESEARCH.md` §4a and `HARDWARE_MAP.md`. The relay semantics are re-derived on every build by running Canon's `0x806420` in emulation. |
| 3 | No carry-over from related models | **Pass.** No other model's key codes are used. MENU stays unassigned rather than guessed (R-17). |
| 4 | Performance estimates | n/a. The stack figure is measured (`-fstack-usage`), for SL frames only. |
| 5 | Reversibility | **Pass.** FIR only, through Canon's error path. The two flasher words are the only changes; `sl_key` forwards to Canon first; there is no flash/NVRAM/bootflag path. Worst case is a hang from the redraw context (R-16), recovered by a battery pull. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The decoder runs as packaged ARM code against Canon's own relay code (the oracle), not against a model of it. Canon's GUI primitives are stubs, so the redraw is `[EMU]` call-pattern evidence only. `test_menu.sh` is `[HOST]`. |
| 7 | Tags | **Pass.** `[RE]` `[EMU]` `[HOST]` only. No `[EXEC]`/`[FEAT]` claim for input. |

Regression and controls (all through WSL Bash): `tools/sl_input_fir.py`: the oracle control
passes, 1000 messages match Canon's relay, and the call pattern and confinement hold.
`tools/test_sl_input_fir.py`: 8/8 mutants rejected. `payload/text/test_menu.sh`: 20 steps,
14/14 mutants rejected, ARM externals `sl_str sl_text_line`. The baselines are unchanged: SL text
`tools/test_sl_text_fir.py` rejects 7/7, the blob is `77debf11…73c3`, the FIR is
`f8f7a27b…fd31`, and CFW is `92fdf14b…b9a1`.

Reproducible build (arm-none-eabi-gcc 13.2.1, WSL; Python 3 with unicorn 2.1.4 and capstone
5.0.7): blob `build/input/sl_input.bin` is 1,088 B, sha256 `74905eef…db4cc`. FIR
`30D00107.FIR` is 1,068,608 B, sha256 `3206788a…1990`. Both are the same from a clean rebuild
on Windows Python and on WSL.

Open: R-16 (redraw context), R-17 (MENU code), H1–H6.

Handover for the physical test (2026-11-30, at `90e0793`): a clean rebuild into an empty directory
gave blob `74905eef…db4cc` and FIR `3206788a…1990`, byte-identical (`cmp`) to the candidate copy.
`sl_input_fir.py` passed, `test_sl_input_fir.py` rejected 8/8, and `test_menu.sh` passed. The FIR
was copied to `E:\30D00107.FIR`, and its hash on the card matches. It has not been run on the camera.

### SL input freeze fix, offline (2026-11-30)

Lead self-review against the AGENTS.md checklist, for the redesigned input candidate (M1: a
payload design before a physical test). No subagent was used, per the user's directive.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The key codes and the freeze come from the 30D hardware run. The interrupt context and the semaphore rules are read from the 30D 1.0.6 flasher. |
| 2 | Addresses traced | **Pass.** `SIO3_ISR` `0x8BBD98`, `0x8BA0DC`, nesting count `*0x5050`, TakeSemaphore `0x8C16AC`, message task `0x806210` and its case-7 word `0x806280`, owner marker `*0x2C54`. Trace in `RESEARCH.md` §4a and `docs/SL_INPUT.md` §7. |
| 3 | No carry-over from related models | **Pass.** No other model's data is used. |
| 4 | Performance estimates | n/a. Stack figures are `-fstack-usage` measurements of SL frames only. The message task's stack size is unknown (R-16). |
| 5 | Reversibility | **Pass.** FIR only, through Canon's error path. Two flasher words change, and the key-callback literal is now unchanged. There is no flash/NVRAM/bootflag path. Worst case: a hang, recovered by a battery pull, as on 2026-11-30. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** Each message runs through the packaged blob and on into Canon's real case-7 code. Canon's GUI and kernel are stubs, so semaphore behaviour and stack depth are not emulated. The fix's stability claim stays `[RE]`+`[EMU]` until it runs on the camera. |
| 7 | Tags | **Pass.** Hardware results carry `[EXEC]`/`[FEAT]` only for what the LCD showed. The fix is `[RE]` `[EMU]` `[HOST]`. |

Regression and controls (WSL Bash and Windows Python): `tools/sl_input_fir.py` passes.
`tools/test_sl_input_fir.py`: 11/11 mutants rejected, and the hardware key-log FIR is rejected.
`payload/text/test_menu.sh`: passes, 14/14 mutants rejected. SL text: `tools/test_sl_text_fir.py`
7/7 rejected, and the blob is still `77debf11…73c3`. The key-log baseline rebuilds to
`74905eef…db4cc` with the same toolchain.

Reproducible build (arm-none-eabi-gcc 13.2.1, WSL; Python 3 with unicorn 2.1.4 and capstone
5.0.7): blob `build/input/sl_input.bin` is 1,080 B, sha256 `1b6c28fd…88958`. FIR `30D00107.FIR`
is 1,068,600 B, sha256 `84d85890…94432`. A clean rebuild into an empty directory, packaged by
WSL Python, is byte-identical (`cmp`) to the Windows Python build. Not deployed: the CF card still
holds the key-log FIR.

Open: R-16 (hardware confirmation of the fix, message-task stack), R-17 (MENU), H5.

### SL input stack verification and measurement candidate, offline (2026-11-30)

Lead self-review against the AGENTS.md checklist (M1: a diagnostic payload before a physical
test). No subagent was used, per the user's directive.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Stack size, fill and TCB layout are read from the 30D 1.0.6 flasher. Whether the fill happens on the camera is checked on hardware by the readout itself: a value other than `----` that is stable across draws. |
| 2 | Addresses traced | **Pass.** `docs/SL_INPUT.md` §9 lists each instruction; `HARDWARE_MAP.md` and `RESEARCH.md` §4a are updated. |
| 3 | No carry-over from related models | **Pass, scoped.** The VxWorks names (`taskSpawn`, `taskInit`, `VX_NO_STACK_FILL`) are labels. The behaviour used (fill byte, option bit, offsets) is read from this flasher, not taken from VxWorks documentation. |
| 4 | Performance estimates | **Labelled.** 136 B is measured (gcc). Headroom is **not** established offline, and the 888 B figure is only a lower bound. The real figure comes from the readout. |
| 5 | Reversibility | **Pass.** The same two flasher words as `sl-input-task-1`. The readout only reads RAM, after validating each pointer. There is no flash/NVRAM/bootflag path. Worst case: a freeze, recovered by a battery pull. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The readout runs as packaged ARM code against an emulated task layout, so it is `[EMU]`. Its result on hardware is the evidence for headroom. |
| 7 | Tags | **Pass.** Nothing above `[RE]`/`[EMU]`/`[SRC]` for the stack until the test runs. |

**Outcome:** the stack capacity and the SL share are verified. Headroom cannot be confirmed offline,
so the candidate is built to measure it, with pass/fail limits set in advance
(`docs/SL_INPUT.md` §10). It is not deployed.

Regression and controls: `tools/sl_input_fir.py` passes, with 1000 messages and 9 readout cases.
`tools/test_sl_input_fir.py` rejects 14/14, and the hardware key-log FIR is rejected.
`payload/text/test_menu.sh` passes, 14/14. SL text: `tools/test_sl_text_fir.py` rejects 7/7, and
the blob is `77debf11…73c3`. Baselines rebuilt from their tags: `sl-input-keylog-1` gives
`74905eef…db4cc`, and `sl-input-task-1` (tagged here at `a924096`) gives `1b6c28fd…88958`.

Reproducible build (arm-none-eabi-gcc 13.2.1, WSL; Python 3, unicorn 2.1.4, capstone 5.0.7): blob
1,272 B, sha256 `ac54f16a…f6d54`. FIR 1,068,792 B, sha256 `d4c272eb…85411`. A clean rebuild in
an empty directory, packaged by WSL Python, is byte-identical (`cmp`) to the Windows Python build.

Handover for the physical test (2026-11-30, at `605f32a`): a clean rebuild into an empty directory
gave blob `ac54f16a…f6d54` and FIR `d4c272eb…85411`, byte-identical (`cmp`) to the candidate copy.
`sl_input_fir.py` passed (1000 messages, 9 readout cases), and `test_sl_input_fir.py` rejected all
negative controls. The FIR replaced the key-log FIR `3206788a…1990` at `E:\30D00107.FIR`; its hash
on the card matches, and it is the only FIR on the card. It has not been run on the camera.

### SL input message-task run on hardware, record corrected (2026-11-30)

Lead self-review against the AGENTS.md checklist (M2/M3: an `[EXEC]`/`[FEAT]` claim from the
operator's run). No subagent was used, per the user's directive.

**Correction.** Commit `a4b8a5c` recorded, from the first report, that the rear dial gave no
response, and diagnosed that case. The operator corrected the report: the rear Quick Control
Dial worked correctly, the Main Dial (next to the shutter button) was unresponsive, and SET and
the display worked. The dial diagnosis, the power-switch hypothesis, R-19 and the retest steps
built on them are withdrawn. The verifier's interrupt-side check and its mutant stay; they test
Canon's dispatcher path for every key code and do not depend on the report.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Dial and SET input in task context are observed on the 30D. The Main Dial result repeats the key log. |
| 2 | Addresses traced | **Pass.** Unchanged hooks (`0x801C60`, `0x806280`); key path traced in `RESEARCH.md` §4a. |
| 3 | No carry-over from related models | **Pass.** No other model is used. |
| 4 | Performance estimates | **Open.** Stack headroom is not confirmed: no `F` value was recorded (R-16). |
| 5 | Reversibility | **Pass.** Two flasher words; no flash, NVRAM or bootflag path. The run ended without a reported freeze. |
| 6 | Real behaviour, not mocks | **Pass.** The claim rests on the operator's run of the packaged FIR. |
| 7 | Tags | **Pass.** `[EXEC]` `[FEAT]` for Quick Control Dial and SET in the message-task build; soak stability and headroom stay open. |

Regression and controls (unchanged since `a4b8a5c`): `tools/sl_input_fir.py` passes (32 key codes
× 2 params through Canon's dispatcher, 2 class controls, 1000 messages, 9 readout cases).
`tools/test_sl_input_fir.py` rejects 15/15. `payload/text/test_menu.sh` passes.

Build (arm-none-eabi-gcc 13.2.1, WSL; Python 3, unicorn 2.1.4, capstone 5.0.7): a clean rebuild
gives blob `ac54f16a…f6d54` (1,272 B) and FIR `d4c272eb…85411` (1,068,792 B), byte-identical
(`cmp`) to the candidate copy and to the FIR that ran.

### SL input stack readout corrected, offline (2026-12-01)

Lead self-review against the AGENTS.md checklist (M1: a diagnostic payload before any physical
test). No subagent was used. Nothing was deployed; no hardware was touched.

| Claim | How verified | Tag |
|---|---|---|
| Canon's message task has the task name `"tNONAME_TA"` at the bottom of its 0x1000-byte stack (`pName` TCB+0x34 = base − 0x1000) and `pStackLimit` = base − 0x1000 + 12 | `canon_msg_task` in `tools/sl_input_fir.py`: Canon's flasher boots to `usrRoot` `0x80108C`, then `memInit` `0x8ED0F8`, task-module init `0x8C1A50` and `CreateTask` `0x8C1F28` run as the error path calls it; `taskStackAllot` `0x8E0498` | `[EMU]` `[RE]` |
| The deployed readout (`605f32a`, blob `ac54f16a…f6d54`, FIR `d4c272eb…5411`) cannot measure that task: it shows `F----` | the corrected verifier on the `605f32a` blob, rebuilt byte-identical from `master`: `stack readout, Canon's task (0xFCC never used): b'LAST DOWN N02 F----'` | `[EMU]` |
| The corrected readout reports the never-used bytes of Canon's real task (`F0FCC` in emulation) and of 4 valid layout variants, and `F----` for 8 invalid ones | `tools/sl_input_fir.py` passes: Canon's task + 13 layout cases (including the deep-byte case) | `[EMU]` |
| Input behaviour is unchanged from `605f32a` | the same verifier passes the input checks (32 key codes through Canon's dispatcher, 1000 messages decode == Canon's relay, case 7 = show + flush + Canon's relay, confinement); `sl_input.o` and `sl_text.o` are byte-identical to the `605f32a` build, `sl_input_event` is identical, `sl_text_render` differs only in the inlined stack check (+11 instructions = +44 B) and literal-pool offsets | `[HOST]` `[EMU]` |
| Stack headroom on the camera | **unverified**: the corrected candidate has not run | open (R-16) |

Negative controls: `tools/test_sl_input_fir.py` accepts the unmodified build and rejects 17/17
mutants, each with its expected reason. The handover's "18" counted the acceptance check with
the 17 mutants; there is no 18th mutant. The 17 are the 13 kept from the previous record
(15/15, minus the two readout mutants that were rewritten) and four readout mutants: TCB/base
check removed, name/size check removed, name bound 16 B instead of 12, and limit = base − 0x1000
(the `605f32a` check). The last one is the deployed bug as a mutant.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The layout comes from the 30D 1.0.6 flasher's own `CreateTask` in emulation (MMIO as RAM, `.data` copy done directly); it is not yet observed on the camera. |
| 2 | Addresses traced | **Pass.** `0x8000BC`, `0x8000FC`, `0x80108C`, `0x8ED0F8`, `0x8C1A50`, `0x8C1F28`, `0x8E0498`, TCB+0x34/+0x78/+0x7C; `docs/SL_INPUT.md` §9. |
| 3 | No carry-over from related models | **Pass.** No other model is used. |
| 4 | Performance estimates | **Open.** Headroom is unverified; the candidate exists to measure it. |
| 5 | Reversibility | **Pass.** The same two flasher words as `605f32a`; the scan only reads; no flash, NVRAM or bootflag path. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** Canon's real kernel code builds the task; Canon's real dispatcher and case 7 run the input path. Emulation only. |
| 7 | Tags | **Pass.** `[HOST]` `[EMU]` only. No `[EXEC]`/`[FEAT]` for this build. |

Reproducible build (arm-none-eabi-gcc 13.2.1 20231009, WSL; Python 3, unicorn 2.1.4):
`bash payload/text/build_input.sh` gives blob 1,316 B, sha256
`3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321`;
`tools/sl_input_fir.py <30d00106.fir> <30d106.dec> build/input/sl_input.bin <out>` gives FIR
1,068,836 B, sha256 `951ec3d69e4f9db8a2987276d780925b74c83369af10de31a8b15a28a3ba02f6`
(self-check: 6 flasher bytes changed, words `0x801C60` and `0x806280` only). The `605f32a`
sources from `master` rebuild to `ac54f16a23af720c7df373179ba7d0c663d36a0fed5d51db53d33e80641f6d54`.
Candidate copy: `artifacts/candidates/sl_input_stack_fix/` (git-ignored). The deployed
`artifacts/candidates/sl_input_stack/30D00107.FIR` is unchanged (`d4c272eb…85411`).

## Volatile coexistence and the failed runtime transitions (2026-11-30): offline

Method and evidence: `docs/VOLATILE_COEXISTENCE.md`. Checked by `tools/transition_audit.py`.

| Claim | How verified | Tag |
|---|---|---|
| The firmware-update menu sends intercom `{0x61, 0}` to the MPU (`StartFirmup` `0xFF81E144`); the MPU's `0x61` reply runs the power-off settings save `0xFF820AE0` and `SelfReset` `0xFFB289A0`, a watchdog reset (`0xC0410000`) | P1–P3: instruction words and branch targets; one negative control each | `[RE]` |
| The main firmware has no literal into the bootloader region; the FIR is loaded after the reset by code outside our images | P4: literal scan, 0 hits; control | `[RE]` |
| Canon's flasher error path sends `{0x61, 1}` and waits for the MPU's ack; MPU `TERMINATE` (`0x5C`) leads to `COM_CMD_SHUT_DOWN` (`0x52`) to the MPU; the flasher never refers to the main firmware's boot path | P5–P7; P9 runs `0x805EBC` and the message task's dispatch in Unicorn (kernel calls stubbed); controls | `[RE]` `[EMU]` |
| Canon's cold path to `usrInit` has no CP15 operation; `0xFF81017C` has no caller | P8; control | `[RE]` |
| The intercom programs MPU/LPU ROM (`0xC6`) and EEPROM (`0xCB`) | P10; control | `[RE]` |
| Cause of the failed warm restarts A, A2, S-DRAW0: they replaced the flasher and started the main firmware inside the open update session | the protocol above, plus the audit of DRAW=0 `361de548…`: rule S, and rule H (enters `0xFF8100BC` after 2007 emulated steps). A and A2 binaries were not preserved; their `entry.S`/`boot.c` path is the same | `[RE]` `[EMU]`; MPU behaviour inferred |
| The resident build `e6a382d8…` stores to `0xFF81018C`, `0xFF810190`, `0xFF811328`, `0xFF81132C`, and enters `0xFF810000` with `c1 = 0x1004` | emulated from `0x800030` with CP15 `c1` tracked | `[EMU]` |
| Every preserved FIR gets the verdict its hardware record implies: replacements fail S (and H when they enter Canon's boot); hosted builds pass S, H, F, M | `transition_audit.py`, 11 FIRs, verdicts asserted by hash | `[EMU]` |

Not proven: how the MPU behaves in the session (its firmware is not available), and that the
power switch ends a hosted SL session without a battery pull (predicted by P6/P9; not recorded on
hardware).

### Self-review: volatile coexistence investigation (2026-11-30)

Lead self-review against the AGENTS.md checklist. No subagent was used, per the user's directive.
No hardware was touched; nothing was deployed.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every protocol fact is read from the 30D 1.0.6 main firmware and flasher. The MPU's side is inferred from the ICU code and the hardware record, and is labelled as such. |
| 2 | Addresses traced | **Pass.** P1–P10 cite each address; the checker re-derives them. `HARDWARE_MAP.md` and `RESEARCH.md` §4c are updated. |
| 3 | No carry-over from related models | **Pass.** No sibling address is used. D4 (a data store cannot change instruction fetch) is general ARM9 cache behaviour, tagged `[DOC]` and not load-bearing. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Offline only. The architecture writes nothing persistent, and rules F and M forbid flash-space stores and MPU messages from SL (R-20, R-21). No MPU experiment is proposed. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The audit runs the real historical binaries, the ones that ran on the camera, and Canon's real handler code (P9). Stubs: MMIO as memory, CP15 other than `c1` skipped, kernel calls in P9. |
| 7 | Tags | **Pass.** `[RE]` and `[EMU]` only. No new `[EXEC]`/`[FEAT]`. |

Regression and controls (WSL, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7):
`tools/transition_audit.py <30d00106.fir> <30d106.dec> <item1_MAIN_FIRMWARE.bin> <11 FIRs>` gives
`RESULT: PASS`: P1–P10 ok; 10/10 fact controls rejected (the P6 mutation is also caught by P9,
a declared overlap); 10/10 synthetic audit controls give their expected verdicts; 11/11 historical
FIRs match. `tools/m3_checks.py`: all passed. No payload source changed, so the SL baselines
(`77debf11…73c3`, `ac54f16a…f6d54`) are untouched. Nothing is built, so there is no build hash.

Open: the hardware observation in `docs/VOLATILE_COEXISTENCE.md` §8 (power-switch exit), and
concurrent coexistence, which is blocked (R-14, R-20).

## Firmware recovery assessment (2026-12-01): offline

Method and evidence: `docs/FIRMWARE_RECOVERY_ASSESSMENT.md`. Checked by `tools/recovery_check.py`
on the decrypted `30d00106.fir` (sha256 `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f`).

| Claim | How verified | Tag |
|---|---|---|
| A valid update arms the marker `0xF8000000 := 0xFFFFFFFF` after the MPU acks `{0x61,2}` and before any item is written; it clears it to `0` only on success | R1: instruction sequence `0x806330..0x8063A4`; 2 controls | `[RE]` |
| The marker write `0x8022A8` copies the containing block to RAM, erases it and programs it back, so the bootflag's block is rewritten twice per update | R2; control | `[RE]` |
| Items are dispatched by type: 3 main fw, 4 resource, 5 bootloader (only if its digest differs), 8 bind resource (`0xF85F0000`, 3 × 64 KB), 9–12 intercom writers (`0xC6`/`0xC8`/`0xCB`) | R3–R5: jump table `0x804460` and handlers; 2 controls | `[RE]` |
| The MPU-ack waits (`0x8013C8`, `0x80634C`) have no timeout | R6: `TakeSemaphore` arms no timer for 0; control | `[RE]` |
| `30d00106.fir` carries item types 8, 3 and 4 only: no bootloader, MPU/LPU ROM, EEPROM or patch item | R8: item directory; 2 controls (retagged item) | `[RE]` |
| The flasher holds no literal into the main firmware or the bootloader | literal-pool scan of the flasher code; the one hit, `0xFFE00000`, is a float mask | `[RE]` (not in the checker) |
| Re-flashing 1.0.6 from the menu completes on this body | operator, 2026-11-30 (Canon's code) | `[EXEC]` |

Not proven: that the bootloader loads a FIR when the marker is armed or the main image is
invalid; that the MPU acknowledges a session the main firmware did not open; the erase-block size
at `0xF8000000`; the `WriteResource` target. Verdict: recovery of an unbootable main firmware is
**not established** (R-22).

### Self-review: firmware recovery assessment (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used. No hardware was touched,
nothing was deployed, no firmware was changed.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every new fact is read from the 30D 1.0.6 flasher and item directory. The bootloader's reaction to the marker is labelled inference, as are the MPU's behaviour and the ≤ 8 KB sector argument. |
| 2 | Addresses traced | **Pass.** R1–R8 cite each address and are re-derived by the checker. Corrections are made in `CF_STARTUP_LOADING.md` §2.4/§3, `RECOVERY.md`, `CACHE_HOOK_DESIGN.md` §5, `RESEARCH.md` §4b/§4d and R-18. |
| 3 | No carry-over from related models | **Pass.** No sibling address or behaviour is used as evidence. The "update mode on interrupted update" behaviour is not claimed for the 30D. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Offline only. Every proposed next step is a read-only dump behind an M1 review. Writes, intercom probes and deliberate update interruption stay behind M4 (R-01, R-18, R-20, R-22). |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The checker runs on Canon's real image. It is static: nothing is emulated, and no hardware run is claimed beyond the operator's 2026-11-30 re-flash. |
| 7 | Tags | **Pass.** `[RE]` for new facts. The only `[EXEC]` cited predates this work. |

Regression and controls (WSL, Python 3.12.3, capstone 5.0.7): `tools/recovery_check.py` gives
`positive: PASS` and rejects 8/8 negative controls. `tools/cf_startup_check.py` gives
`positive: PASS` and rejects 4/4. No payload source changed and nothing is built, so there is no
build hash. `tools/transition_audit.py` was not re-run: none of its inputs changed.

### Self-review: CF read-only access investigation (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used. No camera access, no
card or flash writes, no firmware change, nothing deployed.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every fact is read from the 30D 1.0.6 main firmware and flasher. The CF controller block comes from the ROM's own ATA driver. |
| 2 | Addresses traced | **Pass.** `docs/CF_READONLY_ACCESS.md` cites each address, and `RESEARCH.md` §4b' records the trace. The checker re-derives C1–C7. |
| 3 | No carry-over from related models | **Pass.** No sibling address is used. VxWorks ioLib semantics (`FIOSEEK`=7, `FIOWHERE`=8, `FIONREAD`=1) are read from the 30D `lseek` body, not assumed. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Offline only. Nothing is proposed for hardware. The SL-owned reader (B2) is named as needing M1 review. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The checker runs on the real Canon images. The negative result is structural (no driver, device or controller code), so it needs no execution. No `[EXEC]` claim is made. |
| 7 | Tags | **Pass.** `[RE]` only. |

Regression and controls (WSL, Python 3.12.3, capstone 5.0.7): inputs `item1_MAIN_FIRMWARE.bin`
SHA-256 `0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3` and `flasher.bin`
SHA-256 `71c4b3ad013e7b9f4180995fcfd0c62f48cb3701dae556e94277636fb6a51eb3`.
`python3 -I tools/cf_readonly_check.py <dir>` gives `positive: PASS`, 6/6 negative controls
rejected, exit 0. `tools/cf_startup_check.py` is unchanged. Nothing is built, so there is no
build hash.

Open: R-23 (blockers B1, B2, B4 and B5 in `docs/CF_READONLY_ACCESS.md` §5).

## Master consolidation integration (2026-12-01, integration/master-consolidation)

**Scope.** Isolated integration worktree from `master` (25775d7) at
`C:\Users\Ari\.t3\worktrees\silver-lantern\integration-master-consolidation`, branch
`integration/master-consolidation`. No camera access, no deployment, no subagents.

**Consolidated branches (selective, not blind merge):**
- `branding/silver-lantern-icon` (V3 branding assets)
- `research/native-display-verify` (accepted platform research: native display docs/tooling)
- `diag/stack-readout-fix` (stack diagnostic correction)
- `research/firmware-recovery-assessment` (accepted platform research)
- `research/cf-readonly-fs` (accepted platform research; R-22/R-23 duplicate ID reconciled)
- `gui/span-backend` (native GUI/span backend, simulator, parity evidence)
- `photo/lj92-scratch-header` (bounded RAW decode, LJ92 incremental/scratch-header corrections,
  CR2/rawdev/jpeg/config engine base)
- `fix/jpeg-raw-dest-safety` (JPEG reliability: begin/data/dest safety on canonical JPEG path)
- `photography/streaming-spatial-film` (selective: film.c/h spatial streaming, test_film_stream.c)
- `photo/film-row-adapter` (selective: film_jpeg.c/h, test_film_jpeg.c, docs note)

**Canonical ownership / safety preserved:**
- Canonical JPEG ownership kept in `engine/src/jpeg.c|h` (`sl_jpeg_begin/rows/row/end/free`,
  `sl_jpeg_data`, `sl_jpeg_peak_memory`); added `sl_jpeg_ok()` as compatibility query for
  film adapter without changing canonical ownership. `[SRC]`
- Destination/output safety preserved via merged `fix/jpeg-raw-dest-safety` JPEG reliability
  changes. `[SRC]` `[HOST]`
- Linear color precision/bounded-memory behavior preserved by using existing Q16/fixed-point
  film pipeline and streaming row/MCU paths; no full-frame RGB buffer introduced in adapter. `[SRC]`

**Host verification (`[HOST]`, WSL Linux, 2026-12-01):**
- Engine clean regressions (`make clean && make -j4 test` in `engine/`): `tests/run` 157 passed, 0
  failed; `tests/test_jpeg_stream` 654 passed, 0 failed; `tests/test_film_stream` 317 passed, 0
  failed; `tests/test_film_jpeg` 154 passed, 0 failed. Total 1282 passed, 0 failed.
- GUI screenshot parity (`python3 gui/check_parity.py`): 23 ok, 0 diff, 0 missing. Script fixed
  for Pillow 10+ (`get_flattened_data` -> `tobytes`).
- ARM compilation (`make cross` in `engine/`): completed, `scan_jpeg_file stack OK: 592`.

**Applicable emulator/check scripts (`[RE]`/`[EMU]`/`[HOST]` as applicable, WSL Python 3.12.3):**
- `tools/cf_startup_check.py <fw_dl/30d106>`: positive PASS, 4/4 negative controls rejected.
- `tools/cf_readonly_check.py <fw_dl/30d106>`: positive PASS, 6/6 negative controls rejected.
- `tools/recovery_check.py <fw_dl/30d106.dec>`: positive PASS, 8/8 negative controls rejected.
- `tools/m3_checks.py`: All M3 checks passed.
- `tools/transition_audit.py <30d00106.fir> <30d106.dec> <item1_MAIN_FIRMWARE.bin> <candidates>`:
  RESULT PASS; facts/controls/synthetic controls pass; historical FIR verdicts as expected.
- `tools/test_sl_text_fir.py` with rebuilt blob `77debf11686e...ce73c3` (matches verified
  baseline): 7/7 negative controls rejected.
- `tools/test_sl_input_fir.py` with rebuilt blob `3daa0dbb19ac...dc321` (current corrected
  stack-readout source): 17/17 negative controls rejected.

**Genuine RAW fixture tests:** not run. No `.CR2` fixture found in accessible project/artifact
paths; engine RAW/CR2 cases remained skipped (`SL_TEST_CR2`/env not set). Tracked as unresolved.

**Unresolved / tracked work (not silently discarded):**
- `test/lj92-restart-stuffing-boundary` LJ92 restart/FF00 stuffing buffer-boundary regression
  tests: **reconciled and merged** in this follow-up integration (see "LJ92/research/lifecycle
  reconciliation" below).
- `audit/lj92-fixtures-939efc8` audit/fixture notes: **merged** in this follow-up integration.
- `audit/bounded-raw-56f4d91` audit notes remain on their branch (not requested by this task).
- Branch-specific doc/test deltas remain for `photo/film-row-adapter` and
  `photography/streaming-spatial-film` beyond selectively integrated source/tests.
- RISK_REGISTER duplicate ID reconciliation performed for CF-readonly/recovery collision (R-23
  assigned to CF-readonly; recovery-blockers flasher-verification risk renumbered to R-24);
  full cross-branch risk/doc reconciliation still needed before declaring documentation closed.

### Self-review: Master consolidation integration (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No new hardware claim made. Platform check scripts re-run on canonical 30D 1.0.6 artifacts; no `[EXEC]`/`[FEAT]` claim added. |
| 2 | Addresses/registers traced | **Pass.** No new firmware address claims introduced; merged platform research/check scripts retained with their existing traces. |
| 3 | Related-model carry-over labeled | **Pass.** No new related-model carry-over introduced. |
| 4 | Performance estimates backed/labeled | **Pass, scoped.** No new perf claim; ARM cross stack check reported only observed `scan_jpeg_file stack OK: 592`. |
| 5 | Reversibility/brick safety | **Pass.** No flash/bootflag/NVRAM writes, no camera deploy. Integration is host-side in isolated worktree. |
| 6 | Tests exercise real behavior; mocks labeled | **Pass, scoped.** Engine tests/GUI parity/ARM cross/check scripts ran on real files/binaries. Genuine RAW CR2 fixtures unavailable so those cases skipped and explicitly tracked. |
| 7 | Evidence tags match evidence | **Pass.** Results recorded as `[HOST]`/`[RE]`/`[EMU]`/`[SRC]` as applicable; no new `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

**Build/toolchain:** arm-none-eabi-gcc 13.2.1 (WSL) for payload blob rebuilds; gcc (WSL) for
engine host tests; Python 3.12.3 (WSL) for check scripts. Rebuilt payload blobs:
`sl_text.bin` SHA-256 `77debf11686ea1e939ec489e97eeebbc4b72a79e97ae7c150fa71b7c02ce73c3`;
`sl_input.bin` SHA-256 `3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321`.

## Independent recovery blockers B-R1–B-R6 (2026-12-01): offline

Method and evidence: `docs/RECOVERY_ARCHITECTURE.md`. Checked by `tools/recovery_check.py` on
the decrypted `30d00106.fir` (sha256 `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f`)
and `30d00105.fir` (encrypted `69f58f4ee3924512139090a0054f8b95114a3885a900b502edf355d717087faf`,
decrypted `ac3067d3e2a98031bc9ca8c214d452c609d1b387c4f57261f5be444ef7a24c73`).

| Claim | How verified | Tag |
|---|---|---|
| 1.0.5 carries item types 8/3/4 only, and its flasher is byte-identical to 1.0.6's | R1–R8 on 1.0.5; byte compare of the flasher | `[RE]` |
| Both FIRs' header checksum (`~bytesum`, whole file without `0x20..0x23`) and data checksum hold | `integrity()`; control: one byte flipped | `[RE]` |
| The flasher checks the data checksum first; a bad file sends `{0x61,1}` and returns before any write | R9; 2 controls. Hardware: CFW error-path run 2026-11-30 | `[RE]` + earlier `[EXEC]` |
| Flash geometry is a static table at `0xF8000000`: 8 × 8 KB, 126 × 64 KB, 8 × 8 KB, built identically by the flasher and the main firmware | R10; 2 controls | `[RE]` (code model, part not read) |
| Stores: `UserSetting` `0xF8004000–0xF800FFFF`; `ProductParameter` `0xF8630000–0xF87EFFFF`; type-4 resources are written into `ProductParameter` | R11; 2 controls | `[RE]` |
| The main-firmware handler ignores erase/program status and returns 0, so the marker is cleared without verification | R12; control | `[RE]` |
| The main firmware's direct flash-erase sites are bootflag on/off, board adjustment and the ROM manager only (no marker write) | R13 (direct BLs); control | `[RE]`, scoped |
| The session starts with `{0x61,1}` and an untimed wait, then the dialog and the ModelID check | R14; control | `[RE]` |
| Magic Lantern names `0xF8000000` the `MAIN_FIRMWARE` flag on DIGIC IV/V | `src/installer.c` read 2026-12-01 | sibling only, not 30D evidence |

Not proven: anything the bootloader does; the MPU's answer in a session the main firmware did
not open; the fitted flash part; per-body content of the stores. Verdict: recovery of a cleanly
written but unbootable main image is **not established**, and it cannot be established from
available artifacts (R-22, R-24). P08 stays BLOCKED.

### Self-review: recovery blockers (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used. No camera was accessed,
nothing was written to a camera, card, flash, NVRAM or MPU, and no safeguard was changed.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Geometry, stores and checks are read from the 30D flasher and main firmware. The flash part is Canon's code model, labelled as such. The `0xFFFF0000` alias and the bootloader's FIR loader are labelled inference. |
| 2 | Addresses traced | **Pass.** R9–R14 cite addresses and are re-derived by the checker. Corrections: assessment §4 region pairing, `CF_STARTUP_LOADING.md` §2.2/§2.3, R-18, `RECOVERY.md` Q1/Q8. |
| 3 | No carry-over from related models | **Pass.** The Magic Lantern flag name (DIGIC IV/V) and the 5D Mark II/70D reports are labelled sibling, and none supports a 30D claim. The 20D FIRs were not decrypted. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Offline only. Next steps E1/E2 are one read-only dump behind M1. E4/E5 stay behind M4 and are not authorized. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** Checks run on Canon's real images; static only. The one hardware result cited (CFW error path) predates this work. |
| 7 | Tags | **Pass.** `[RE]` for new facts; sibling evidence untagged and labelled. |

Regression and controls (WSL, Python 3.12.3, capstone 5.0.7): `tools/recovery_check.py` on
1.0.6 and 1.0.5 gives `positive: PASS` for both and rejects **18/18** negative controls.
`tools/cf_startup_check.py` gives `positive: PASS` and rejects 4/4. No payload source changed
and nothing is built, so there is no build hash.

## LJ92/research/lifecycle reconciliation (2026-12-01, integration/lj92-reconcile)

**Scope.** Worktree from `origin/master` (09d1983) at
`C:\Users\Ari\.t3\worktrees\silver-lantern\integration-lj92-reconcile`. No camera access, no
deployment, no subagents.

**Integrated branches:**
- `test/lj92-restart-stuffing-boundary` (reconciled into current `engine/tests/run.c`; conflict
  resolved by keeping both `test_lj92_incremental_parse()` and
  `test_lj92_restart_and_stuffing_boundaries()`).
- `audit/lj92-fixtures-939efc8` (fixture/retrieval notes).
- `platform/persistent-cfw` (synthetic lifecycle model; R-18 conflict merged with existing
  correction and lifecycle mitigation note).
- `research/firmware-recovery-blockers` (recovery architecture/checker; RISK_REGISTER conflict
  resolved; duplicate R-23 renumbered to R-24 for flasher-verification risk, preserving CF
  file-access R-23).

**Doc/risk reconciliation:**
- RISK_REGISTER IDs are unique R-01..R-24 with no duplicate definitions.
- R-23 refs in recovery docs updated to R-24 where they meant flasher verification.
- VERIFICATION conflicts merged preserving both CF-readonly and recovery-blockers records.

**Host verification (`[HOST]`, WSL Linux, 2026-12-01):**
- Engine clean regressions (`make clean && make -j4 test`, `engine/`): `tests/run` 197 passed, 0
  failed; `tests/test_jpeg_stream` 654 passed, 0 failed; `tests/test_film_stream` 317 passed, 0
  failed; `tests/test_film_jpeg` 154 passed, 0 failed. Total 1322 passed, 0 failed.
- With genuine CR2 (`SL_TEST_CR2=/mnt/c/Users/Ari/AppData/Local/Temp/opencode/darmok_cr2/IMG_0001.CR2`):
  `tests/run` 230 passed, 0 failed (CR2-dependent cases ran; 14-bit fixture still skipped:
  `SL_TEST_CR2_14BIT` not set). `[HOST]` (genuine 30D CR2 fixture).

**Tool/check regressions (`[HOST]`/`[RE]`/`[EMU]` as applicable, WSL Python 3.12.3):**
- `tools/m3_checks.py`: All M3 checks passed (ROM checks skipped: MAIN_FIRMWARE.bin not present).
- `tools/cf_startup_check.py <fw_dl/30d106>`: positive PASS, 4/4 negative controls rejected.
- `tools/cf_readonly_check.py <fw_dl/30d106>`: positive PASS, 6/6 negative controls rejected.
- `tools/recovery_check.py <fw_dl/30d106.dec>`: positive PASS, negative controls rejected.
- `tools/test_lifecycle_model.py`: 24 tests, OK.
- `tools/test_sl_text_fir.py` with rebuilt blob `77debf11686ea1e939ec489e97eeebbc4b72a79e97ae7c150fa71b7c02ce73c3`: 7/7 negative controls rejected.
- `tools/test_sl_input_fir.py` with rebuilt blob `3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321`: 17/17 negative controls rejected.
- `tools/transition_audit.py` (30d00106.fir, 30d106.dec, item1_MAIN_FIRMWARE.bin, 11 candidate FIRs): RESULT PASS; facts/controls/synthetic controls pass; historical FIR verdicts as expected.

**Genuine CR2 fixtures:** retrieved via native Windows `scp.exe` from
`ari@darmok:/DATA/CannonRAW/` to `C:\Users\Ari\AppData\Local\Temp\opencode\darmok_cr2\`
(1347 files). Not committed (private photographs; outside repo).

### Self-review: LJ92/research/lifecycle reconciliation (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No new hardware claim. Genuine CR2 is a 30D fixture used only for host decode/regression; no camera behavior claim added. |
| 2 | Addresses/registers traced | **Pass.** No new firmware address claims introduced; merged research docs retain existing traces. |
| 3 | Related-model carry-over labeled | **Pass.** No new related-model carry-over introduced. |
| 4 | Performance estimates backed/labeled | **Pass.** No new performance claim. |
| 5 | Reversibility/brick safety | **Pass.** No flash/bootflag/NVRAM/MPU writes, no camera deploy. SCP retrieval read-only. |
| 6 | Tests exercise real behavior; mocks labeled | **Pass.** Engine tests ran on real compiled binaries; CR2-dependent cases ran with genuine 30D CR2. Tool checkers ran on canonical artifacts and rejected negative controls. |
| 7 | Evidence tags match evidence | **Pass.** Results recorded as `[HOST]`/`[RE]`/`[EMU]`/`[SRC]` as applicable; no new `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

**Build/toolchain:** gcc (WSL) for engine; arm-none-eabi-gcc 13.2.1 (WSL) for payload blobs;
Python 3.12.3 (WSL) for check scripts; native Windows `scp.exe` for CR2 retrieval.
