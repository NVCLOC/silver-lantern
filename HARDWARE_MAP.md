# HARDWARE_MAP — Canon EOS 30D (DIGIC II)

## Live View observation points (2026-12-12, `[RE]` `[EMU]`)

The 1.0.6 LiveviewImage task builds a base and two slot pointers at `0x1B648`,
`0x1B64C` and `0x1B650`. The LCD request holds the address at `0x1BAEC` and
dimensions at `0x1BAF8/0x1BAFC`. State `0x400` at `0x27160` can occur with no frame.
These are RAM observations. Actual LCD scanout and pixel packing remain unverified.
See the [ROM trace](RESEARCH.md) and [virtual hardware boundaries](docs/EMULATOR_30D.md).

## Physical observations update (2026-12-03)

See [Q1-Q6b physical verification](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md).
Canon EOS 30D 1.0.6 native CF startup and normal-context menu are recorded
on the development body. Q6b observed 2,160,404 B free application heap,
native display geometry and palette behavior, and physical dial/SET editing
in Canon MENU context.

Q8.4 uses the same 720 × 240 packed 4bpp overlay. Its palette service
`0xFFA1173C` copies 64 bytes to the live YUV table at `0x1B908`
before programming the display. See [RESEARCH.md](RESEARCH.md) for the
30D trace and [RISK_REGISTER.md](RISK_REGISTER.md) for physical qualification.

---


All firmware facts below are tagged `[RE]` (derived from the decrypted 30D 1.0.6 update,
`30d00106.fir`, which the user legally owns) or `[DOC]` (vendor documentation). Addresses
are facts; no Canon code is reproduced in this repository. Reproduce any address with
`tools/fw_analyze.py` against your own firmware dump.

## 1. Platform identity `[RE]`

| Property | Value | Source |
|---|---|---|
| SoC | Canon DIGIC II | `[DOC]` |
| CPU core | ARM (ARMv5TE; ML 5Dc/400plus build for `arm946e-s`) | `[DOC]`/reuse |
| OS | VxWorks 5.5.1 (string `VxWorks5.5.1` in ROM) | `[RE]` |
| ROM (code) base | `0xFF810000` (firmware entry; whole ROM `0xFF810000`–`0xFFFFFFFF`) | `[RE]` |
| Firmware versions | 1.0.4, 1.0.5, **1.0.6** (last; lens-name EXIF only over 1.0.5) | `[DOC]` |
| ModelID | `0x80000234` | `[RE]` (FIR header + `ModelID` item) |
| ModelName string | `Canon EOS 30D` | `[RE]` |
| ICU build date | `2007.08.27`, ICUVersion `18477` | `[RE]` |
| Sensor | 8.2 MP APS-C CMOS, native 3504×2336 | `[DOC]` |
| Rear LCD | 2.5" 230k; **same panel as 5D Classic** (ML note) | `[DOC]` |
| CF | Type I/II, FAT16/FAT32 | `[DOC]` |

## 2. FIR firmware container ("fw2" family) `[RE]`

Confirmed by decrypting and dissecting `30d00106.fir`:

- **Encryption:** stream XOR with two key tables `crypt1[512]`, `crypt2[513]` (the PAR 2007
  "30D Firmware Decrypter" tables, shared by 30D/400D/5D). First `0x20` bytes are
  plaintext header and are **not** XORed. Ported to `tools/fir_decrypt.py`.
- **Header (0x30 bytes):** `[0x00]=ModelID (0x80000234)`, `[0x10]=version string "1.0.6"`,
  `[0x20]=checksum`, `[0x28]=data_offset (0x1049B0)`. Header CRC verified: computed
  `0xE3F51364` == embedded. `tools/fir_dissect.py` reproduces this.
- **Body:** a flasher blob (`0x30`..`data_offset`) + a directory of 12 items:

  | item | type | name | note |
  |---|---|---|---|
  | 0 | 8 | `BIND_RESOURCE` | bound resource blob |
  | 1 | 3 | `MAIN_FIRMWARE` | 3.34 MB ARM image, loads at `0xFF810000` |
  | 2–5 | 4 | `ModelName`/`ModelID`/`FirmwareVersion`/`ICUVersion` | metadata (NOT mapped at runtime) |
  | 6 | 4 | `FileSizeTable` | size table |
  | 7 | 4 | `LensNameTbl` | lens EXIF names |
  | 8 | 4 | `AdjWbFix` | white-balance adjustment |
  | 9 | 4 | `CrwParam` | CR2/CRW develop params |
  | 10 | 4 | `FlavorLutParam` | **picture-style LUT params — relevant to Phase 3** |
  | 11 | 4 | `ColorAdjustDefaultAngel` | color-adjust defaults |

  The ModelID/version/name strings live only in items 2–5 (FIR metadata) and are **not**
  present in the loaded firmware, so the runtime identity gate fingerprints code words
  instead (see `payload/src/stubs_30d_106.h`).

- The **20D and 20Da 2.0.3 updates (`20d00203.fir`, `20da0203.fir`) are byte-identical**
  (same SHA-256) — one image serves both bodies. `[RE]` This is the single most important
  Phase 1 fact (see below). These use the older "fw1" container (keys shared; the 30D fw2
  keys also decrypt them in practice because the tables overlap — see `tools/fir_decrypt.py`).

## 3. Loader / boot path `[RE]` + reuse

- **Boot method to adapt:** 40D `cache_hack` (`platform/40d`) — hook the first task creation
  to insert our init task, then hand control to Canon firmware.
  The ML **5Dc** port (`platform/unmaintained/5DC.111/init.c`) is the closest *working
  template* (DIGIC II/VxWorks): it patches `create_task_cmd_shell` via `cache_fake`,
  reserves 512 KB of RAM, and starts `ml_init_task`.
  *Pinned 2026-12-01 `[RE]` (`docs/LOADER_MECHANISMS_30D.md` §2):* the 30D has no shell task —
  no `tShell`/`usrShell`/`cmdExec`/`Shell` string exists in the image. The first (and only
  `usrRoot`) task is **`Startup`**, created by
  `CreateTask("Startup", prio 0x19, stack 0x2000, entry 0xFF810F9C)` at **`0xFF811328`**. The
  hook runs in the root task after the heap exists and before the `Startup` task's
  flash/ROM-manager install; no Canon driver or service installed by `Startup` can be assumed. A `bl` from the site reaches `0x00800000`
  through the 32-bit wrap, so the transfer needs no trampoline.
  *Not closed:* the 30D has Canon's c9 lockdown sequence (`0xFF81017C`), but only in the
  uncalled warm-reset block, and no evidenced way to make a fetch at a ROM address return new
  instructions (D4). The cache hook is withdrawn from the 30D normal-boot critical path.
- **FIR flasher / custom-payload load address = `0x00800000`.** `[RE]` The FIR "flasher" runs
  via the in-camera *Firmware update* menu; its `cstart` (flasher offset `0x54`) sets up DIGIC II
  MMIO (`0xC0400000`, `0xC0000000` watchdog/clock), loads `SP = 0x00001900`, then does an
  absolute `LDR PC,=0x008000BC` — i.e. the flasher image is linked/loaded at **`0x00800000`**.
  The whole FIR file sits at `0x00800000` and code runs at `+0x30` (`docs/CFW_DISPLAY_POC.md` §6).
  So a custom diagnostic FIR = the official 1.0.6 header (`0x30` bytes, ModelID `0x80000234`) +
  our payload linked at `0x00800000` in place of the flasher, re-checksummed (`eos_fsum`) and
  re-encrypted. **The `0x00800000` base is FIR-only; it does not evidence the `AUTOEXEC.BIN`
  load base** (`docs/LOADER_MECHANISMS_30D.md` §3.1). **Verify by round-tripping the official
  FIR before building a custom one.**
- **FIR loading mechanism verified on the actual camera (2026-11-30):** the operator's 30D
  accepted Canon's signed 1.0.6 FIR through *Firmware update* and rebooted to 1.0.6. This
  proves the delivery channel our code will use works on this body — but it was **Canon's**
  FIR, **not** our code, so it is **not** an `[EXEC]` of custom code.
- **Persistent boot:** 350D/5Dc **bootflag** enabler toggles the camera's BOOTDISK flag so
  it boots `AUTOEXEC.BIN` from a bootable CF card without a signed FIR each time. The 30D
  ROM contains the matching Canon event procedures:
  - `EnableBootDisk` `@0xFF9373C8` `[RE]`
  - `DisableBootDisk` `@0xFF9374AC` `[RE]`
  `[RE]` 2026-12-01: these two are the **only** sites in the image that build `0xF8000004`
  (`mov #0xF0000004` + `add #0x08000000`); the literal appears nowhere and no other code reads
  the flag. The consumer is outside the image.
  These are the reversible levers; **we will not call them until a volatile diagnostic FIR
  has run and reported the card/flag state** (see `RISK_REGISTER.md` R-01).
- **Boot-glue continuation at `0x00810000` `[RE]`:** the VxWorks boot glue `0xFFB4301C`
  tail-calls `0xFF810408`, which compares the words at `0x00810000`/`0x00810008` with the
  ROM's first word and `"Copy"` and continues at `0xFF810004` on a match, else at
  `0x00810000`. No code in the image writes `0x810000` or the `"Copy"` word; purpose unknown.
  Recorded, not proposed as a hook (`docs/LOADER_MECHANISMS_30D.md` §3.3).
- **CF access lamp:** `0xC02200A0`, **bit 1** (`orr #2` on / `bic #2` off, read-modify-write)
  `[EXEC, 30D 1.0.6 — blinked on hardware 2026-11-30]` — ROM `0xFFACD70C` (on) / `0xFFACD6D0` (off), called from `SRec_Cf`,
  `CFTestTask`, `ShootMain` and the `SCap.c` capture-error path. The firmware builds the
  address with `mov`+`add`, so a literal-pool search finds no reference (that is why the
  M1 Skeptic reported it unused). Sibling `0x46`/`0x44` values differ only in bit 1.
  `EdLedOn/Off` (`0xFFB0E690/678`) write `0xC0210014` — a factory debug line, not the lamp.
  *Hold protocol, 2026-12-02 `[RE]` `[EMU]` (`docs/NATIVE_STARTUP_REVIEW_30D.md` D4):* both
  routines take `r0` = hold and keep a hold word at RAM `0xD254` (literals `0xFFACD734`,
  `0xFFACD708`; first words `mov r2, #0xA0` / `mov r1, #0xA0`). "Off" with hold 0 leaves the
  lamp lit while a holder has set the word (test at `0xFFACD6F4`). Wrappers: `0xFFACD7E8`
  (off, 0), `0xFFACD7F8` (on, 0), `0xFFAD121C`/`0xFFAD1228` (the caller's `r0`). Which
  callers pass 1 is not traced. Once Canon runs, SL drives the lamp only through these
  routines with hold 0. Before Canon runs, the bit is SL's alone.

## 4. Sensor / imaging pipeline event procedures `[RE]`

The 30D ROM exposes a `RegisterEventProcedure` table (206 named procs; full list in
`firmware/stubs/eos30d_106.eventprocs.txt`). The ones that matter:

**Live View / readout**
- `SetLvFrameRateTime` handler `@0xFFA06068`; its registrar `@0xFFA060CC` writes a default
  frame-interval `0x32` (50) at init and calls `RegisterEventProcedure`. (The registrar, not
  the handler, writes the `0x32` default — don't call `0xFFA060CC` expecting a frame-rate set;
  it re-registers.) Proof the LV engine is wired, not dead strings. `[RE]`
- `LiveviewImagePass` register `@0xFFA083D4`, `LiveviewImage` register `@0xFFA06124`,
  `DummyLiveviewPass` `@0xFFA0BBC4`. Engine source path in ROM:
  `../../xENGINE/Pass/LiveviewPass/LiveviewImagePass.c`. `[RE]`
- `[MC] LView Sw :%d(%d)` logger `@0xFF822188` — a master-controller LV switch handler. `[RE]`

**Sensor analog chain (Phase 1/6 — real gain, not digital)**
- AFE gain: `SetAfeGain @0xFFB0C370`, `GetAfeGain @0xFFB0C3D0`, `SelectAfeGainIso @0xFFB0C300`,
  `SelectAfeGainCh @0xFFB0C338`, `Save/Load/PrintAfeGain`. `[RE]`
- CMOS params: `SetCmosParam @0xFFB0C574`, `SelectCmosParamIso @0xFFB0C504`,
  `SelectCmosParamCDS @0xFFB0C53C`. `[RE]`
- Timing generator: `SelectTgTable @0xFFB0B4D8`, `SetTgTableData @0xFFB0C988`,
  `ChangeTgAdTiming @0xFFB0B798`. `[RE]`
- Digital gain (the ISO-3200 "push"): `EnableDigitalGain @0xFFA0FF0C`,
  `DisableDigitalGain @0xFFA0FF24`, `SetDefIso @0xFFA10A50`. `[RE]` This is the lever behind
  Walter Schulz's forum note that "30D ISO 3200 is 1600 pushed up."
- Defect/shading: `GetCmosNumberOfDefectsHard/Firm`, `EnableVShading @0xFFA0C430`,
  `GetHShading @0xFFA0DF60`, `DetectDefTestImage`, `DefectsTestImage`. `[RE]`

**Capture / develop (Phase 5/8)**
- `CaptureTestImage @0xFF812DA4`, `DevelopTestImage @0xFF813B0C`,
  `YuvDevelopTestImage @0xFF813BA8`, `GetCrawBuf @0xFF813E14`, `GetYuvImage @0xFF813AC8`,
  `WriteTestImage @0xFF813018`, `SubtractTestImage @0xFF813334` (native frame subtraction —
  useful for dark-frame / multi-exposure). `[RE]`
- `EnableDevelop @0xFF818B60`, `DisableDevelop @0xFF818B7C`. `[RE]`

**LCD / display (Phase 7)**
- `SetLcdBright/Pos/Con/Sdac`, `TransferNormalScreen @0xFF930B24` (+ UpsideDown/Mirror/Rotate
  variants). YUV422 LV/HD buffer pointers follow the 5Dc layout family. `[RE]`
- Flasher update dialog as shown on the 30D LCD `[EXEC]` (bootcap run, 2026-12-02, filmed): text
  drawn with the flasher's 20-row HCanonGothic records appears with **each glyph row shown twice**
  (ink ~36 box units tall for 16 inked rows), while the line pitch (50) and column pitch (22) of
  the 560×200 box are as drawn. White text on a pale-yellow box (about RGB 222,222,211 on
  227,216,147). Measured from video; the cause (scan-out vs. draw path) is not traced.

**System services (Phase 2)**
- `RegisterEventProcedure @0xFFB1195C` (the hub all of the above hang off),
  `DebugMsg`-style logger `@0xFFB1F4C0`, `ShutDown @0xFF81DD98` (event proc; an internal
  `ShutDown @0xFFB1DEF0` also exists), `AutoShutDown @0xFFB1E018`,
  transient-memory API (`AddTransMemory @0xFF9E483C`, `GetTransMemory @0xFF9E4884`). `[RE]`
  Where this file and the auto-generated `firmware/stubs/eos30d_106.eventprocs.txt` differ,
  trust the table.

> All sensor/capture handlers above were confirmed to begin with a valid ARM entry — an
> `STMFD SP!,{…}` frame, an APCS `mov ip,sp; STMFD {…,fp,ip,lr,pc}` frame, or a bare-leaf
> `STR lr,[sp,#-4]!` / register-setup entry (leaf event procs and thunks don't use STMFD).
> They are real code entry points, not dangling labels. Verified by `tools/fw_analyze.py`.

## 5. Known unknowns (must be pinned on hardware before relying on them)

- ~~Exact 30D flasher RAM load address~~ **FOUND: `0x00800000`** (§3). The first-task hook site
  is **FOUND: `0xFF811328`** (`CreateTask("Startup", ...)`, §3). The `create_task_cmd_shell`
  name has no 30D counterpart (no shell task); the 5Dc `0xFF811218` value is not assumed equal.
  Still open: an instruction-side install path for a hook (D4). ~~The `AUTOEXEC.BIN` load
  base/entry~~ **FOUND 2026-12-02 `[RE]` `[EMU]`:** `0x00800000`, offset 0 (§ Bootloader below).
- The RAM map / free region for the extension (5Dc reserves 512 KB; 30D has less total RAM).
- Whether `SetLvFrameRateTime` + `LiveviewImagePass` can be driven to deliver **full-field**
  (not 5×/10× crop) frames to a RAM buffer. This is the Phase 1 gate.

## Internal flash map (1.0.6) `[RE]`

There is one flash device at `0xF8000000`, 8 MB. Both the flasher and the main firmware build
its sector table in code (`Install_mbm29dl64df`): 8 × 8 KB, then 126 × 64 KB, then 8 × 8 KB.

| Range | Contents |
|---|---|
| `0xF8000000`–`0xF8001FFF` (sector 0) | update marker `+0`, bootflag `+4`, RAM-exec flag `+8`, word `+0xC` (forced to `-1` by update mode). Every update-mode entry erases the sector and programs back only these 16 bytes (2026-12-02, § Bootloader) |
| `0xF8002000`–`0xF8003FFF` | board adjustment data |
| `0xF8004000`–`0xF800FFFF` | ROM-manager `UserSetting` (two banks) |
| `0xF8010000`–`0xF85EFFFF` | main firmware (94 × 64 KB) |
| `0xF85F0000`–`0xF861FFFF` | bind resource |
| `0xF8620000`–`0xF862FFFF` | not attributed |
| `0xF8630000`–`0xF87EFFFF` | ROM-manager `ProductParameter` (two banks; FIR type-4 items) |
| `0xF87F0000`–`0xF87FFFFF` | bootloader (8 × 8 KB). `[RE]` Canon's flasher digests exactly this 64 KB before a type-5 rewrite (`0x8029D4`, called at `0x8045E4`; `0x8029F4`–`0x802A00`); the read-only probe reads only this window (`docs/BOOTLOADER_PROBE_30D.md`) |

Checked by `tools/recovery_check.py` R9–R11 (`docs/NORMAL_BOOT_FEASIBILITY.md` §2).

Flasher write path `[RE]` `[EMU]` (2026-12-02, `RESEARCH.md` §4y):
- The flasher installs the MTD (`0x8D2928(0xF8000000)` at `0x80117C`) before its FIR check, so
  the device exists on the error-dialog path.
- `0x8022A8(addr, value)` rewrites the block holding `addr` through it: copy, store, erase,
  program.
- The write gate is `[0xC0000000]` bit 24 (left set by stage 2) together with
  `[0xC0000010] = 0xD9C50000`, which the FIR entry writes at `0x800098`.
- The fitted part is not identified. `mbm29dl64df` is the part Canon's driver is written for.
The bootloader fact probe read `0xF87F0000`–`0xF87FFFFF` on the physical 30D `[EXEC]`.
The reset vector points to `0xFFFF0044` at the linked address `[RE]` from the displayed words.
See `VERIFICATION.md` for the CRC and the capture record.

## Bootloader (window `0xF87F0000`, runs at `0xFFFF0000`) `[RE]` `[EMU]` (2026-12-02)

Read from this body (`docs/BOOTLOADER_CAPTURE_30D.md` §10) and assessed in
`docs/BOOTLOADER_ASSESSMENT_30D.md`. Every row is re-derived by `tools/bootloader_check.py`
(BL1–BL12); traces are in `RESEARCH.md` §4q.

| Item | Value |
|---|---|
| Identity | `Boot loader Ver 0.51`, `[K234-DD2 FROM-8M SDRAM-256M]`, `<K234 Board> SystemCLK 108MHz`; SHA-256 `8b0ec62d…1080e` |
| `0xFF800000`–`0xFFFFFFFF` | the 8 MB flash seen again: window `0xF87F0000` runs at `0xFFFF0000`; main firmware `0xF8010000` runs at `0xFF810000` |
| Stage 1 | ROM `0xFFFF0000`–`0xFFFF26EF`; stacks in DTCM `0x40000000`–`0x40000FFF`; UART `0xC0800000` |
| Stage 2 | RAM `0x100000`–`0x10C3D4`, bss to `0x141BB0`; modes 0 (UART menu), 1 (card check), 5 (update), 6 (`AUTOEXEC.BIN`) |
| Decision inputs | `0xC0410008` bit 0 (WDT reset) → update mode; `0xC0220080` bit 0 (factory strap); `0xF8000004` (bootflag), `0xF8000008` (RAM flag), `0xF8000000` (marker), each "set" only at `0xFFFFFFFF` |
| Card boot | FAT12/16 VBR `EOS_DEVELOP` `0x2B`, `BOOTDISK` `0x40`; FAT32 `0x47`/`0x5C`; `AUTOEXEC.BIN` written via `0x10800000`, entered at `0x00800000`; no ID or checksum |
| FIR load | ModelID `0x80000234` vs board ID `[0xF8002014]` (erased = `0x234`); checksum; decrypted at `0x10800000`, entered at `0x10800030`; highest name first |
| Flag writer | `0x103A50`: `(0)` erases `0xF8000000` and programs 8 halfwords; `(1)` erases `0xF8002000` (board adjustment) and programs 64. Only `(0)` is reached automatically, from update mode. *2026-12-02 (`tools/dflags_check.py`):* AMD/JEDEC command set (unlock `0x555`/`0x2AA`, `0x80`/`0x30` erase, `0x20` bypass, `0xA0` program, `0x90`/`0x00` bypass reset). The erase status is not read. The verify compares only the first 8 bytes (`0x103ACC`). Mode 5 ignores the result |
| PU at reset (`0xFFFF1E04`) | regions 0 `0`/4 GB, 1 `0`/1 GB, 2 `0xF8000000`/128 MB, 3 `0xC0000000`/512 MB, 4 `0xFF800000`/8 MB, 5 `0`/128 MB; only regions 4 and 5 cached; all full access; I+D caches on; ITCM 4 KB at 0 (vectors), DTCM 4 KB at `0x40000000` |
| Handoff to a loaded image | `r0 = 0`, `lr = 0x10BBE4` (return → UART menu), SVC, IRQ/FIQ off, vectors at 0, I/D caches invalidated, RAM `0x1000`–`0xFFFFF` zeroed |
| Handoff c1 | `0xC005107D` (PU, I/D caches, DTCM, ITCM; V = 0), composed from stage 1's c1 writes. The main firmware receives it unchanged on a stock boot; its cold path does no CP15 operation, and it never sets up the PU itself (`tools/loader_contract_check.py` LC1–LC3, R-63). The reconciled route-B entry keeps it (LC4, 2026-12-02). With the flag set and no marked card, mode 1 changes no CP15 state, so the main firmware gets the same value (LC6) |
| MPU | no SIO3 (`0xC0820300`) access; SIO channels 0/1 only (LCD panel) |
The bootloader fact probe read `0xF87F0000`–`0xF87FFFFF` on the physical 30D `[EXEC]`.
The reset vector points to `0xFFFF0044` at the linked address `[RE]` from the displayed words.
See `VERIFICATION.md` for the CRC and the capture record.

## Flasher key input (flasher RAM, 1.0.6) `[RE]` + `[EMU]`
- Runs in the SIO3 interrupt: `SIO3_ISR` `0x8BBD98` (interrupt `0x36`) → byte handler
  `0x8BA0DC` → MPU dispatcher `0x8B99B8`. No semaphores in this context (`*0x5050` = nesting).
- MPU dispatcher `0x8B99B8`: class byte `msg[1]` `0xA0..0xBF` → key callback `*0x4534`
  as `cb(code, param, 0)`. Setter `0x8B9CE0`; Canon's callback `0x805D7C` (literal `0x80156C`,
  registered at `0x801318` on the error path) posts message `{7, code, param}` to `*0x1BDC`.
- Message task `0x806210` (created at `0x801378` on the error path; type jump table `0x806264`,
  case-7 word `0x806280`), case 7 `0x806420`: `0xA9`/`0xAA` (dials; param signed detents) →
  CtrlSrv `0x870084` events `0x80B` (param > 0x7F, ×256−param) / `0x80D` (×param);
  `0xA6` → `0x812` (SET). Other codes dropped. MENU code: not in the flasher.
- CtrlSrv handler chain `*0x2950` (push `0x86F854`); the error dialog has none. CtrlSrv task
  `0x870258` is created at boot (`0x801234` → `0x8708C8`, priority `0x19`); pre-dispatch hook
  `*0x6A0C` = `0x870E24` (returns 1); special events `0x81F..0x82C` (`0x8704A0`).
- Redraw (task context only): `0x88BAB0(win)` show + invalidate (sem `*0x2C4C`), `0x88F6D0()`
  GUI update (sems `*0x9268`, `*0x926C`, `*0x9278`). See `docs/SL_INPUT.md`.
- Message task stack: 4096 B (kernel default `*0x111A8` = `0x1000`, set by `0x8CC898`). Canon
  task object `*0x1BE0` → VxWorks TCB at +0x5C; TCB+0x78 `pStackBase` (= TCB), +0x7C
  `pStackLimit`; filled with `0xEE` at creation (`0x8E0220`). Interrupts run on `*0x12FA0`, and
  preemption saves into the TCB, so neither uses the task stack.
- Keys on hardware (2026-11-30): Quick Control Dial `0xAA` (CW `01`, CCW `FF`), SET `0xA6`.
  Main Dial and MENU send nothing to this callback in the flasher dialog. The message-task
  run (2026-11-30) gave the same result: Quick Control Dial and SET work, the Main Dial does
  not.

## Normal-operation key input (main firmware, 1.0.6) `[RE]` + `[EMU]`
- Path: MPU dispatcher `0xFFA6684C` → key callback `0xFF81DA68` (slot `0xB9A4`, registered
  `0xFF81D9EC`/`0xFF81D9F8`) → `{2, class, param}` in a 101-slot ring at `0xFA20` →
  `MainMessQueue` `*0x2AF20` (100) → MainCtrl `0xFF81B470` (priority 21), type 2 →
  `0xFF823010` → `0xFF822E84` (class switch `0xA2..0xB7`, table `0xFF822EBC`) →
  `0xFF81B8A4` (GUI key table `0xFF81B904`, `0xA0..0xB8`) → event sink `0xFF82A954`
  (`{1, event, 0, 0}` to GUI queue `*0x2A000`) → `0xFF8252C8` (event table `0xFF825368`)
  → `0xFF90F0F4(command)` → `0xFF8249E8` → `0xFF825930(mode)`.
- Named by Canon's own map: `0xA0` MENU (event 4 → command `0x80F` → MENU mode 2), `0xA1`
  INFO (event 6 → `0x829` → mode 4), `0xA4` PLAY (event `0x0A` → `0x10000000` → mode 1),
  `0xA6` SET (event 2 → command `0x812`). Strings: `[GUI] request MENU/INFO/PLAY mode`
  (`0xFF824850`/`0xFF824868`/`0xFF824880`).
- Dials: `0xA9`/`0xAA`, param `01..7F` = next ×param, `80..FF` = previous ×(256−param);
  rear Quick Control Dial is `0xAA` on hardware, the second dial is `0xA9` (Main Dial by
  elimination, not directly observed here). `0xA3` param `0..9` → events `0x30..0x39`
  (10-position selector; physical control not established). `0xA7`/`0xA8` are press/release
  buttons (`0x20/21`, `0x22/23`); `0xB0`/`0xB5` guard event `0x3F`; `0xB8` event `0x3E`.
- JUMP is `0xA2`: MainCtrl `0xFF822FCC` sends MPU `0x72`, then the GUI map handler
  `0xFF81B9C4` posts event 8 (one per message, parameter ignored, guarded by the word at
  `0x1C64`) → command `0x810` → Canon's playback command switch `0xFF82D6A8` opens its jump
  dialog (`0xFF854920`, `[GUI] StartPlJumpNApp`). Only `0xA2` posts event 8 and only event
  8 sends `0x810` (emulated, `tools/normal_input_check.py` F5/E5). It is Silver Lantern's
  open/close key outside playback (`sl_cx_jump`).
- `0xA5`, `0xAB`, `0xAC`, `0xAE`, `0xAF`, `0xB6`, `0xB7` are handled by MainCtrl
  before the GUI map (status bits / MPU sends); `0xAD`, `0xB1..0xB4`, `0xB9..0xBF` fall to
  the default and produce no GUI event. MENU is known here but still unknown in the updater
  (R-17): the two contexts are different. Details and validation: `docs/NORMAL_INPUT_30D.md`.

## Firmware-update session (ICU ↔ MPU) `[RE]` + `[EMU]`
Canon names the main CPU "ICU" and the control microcontroller "MPU" (flasher `0x8061E8`).
Checked by `tools/transition_audit.py` (P1–P10); details in `docs/VOLATILE_COEXISTENCE.md` §2.
- Intercom send: main `0xFFA66A18 → 0xFFB08EF8`, flasher `0x8B9B84 → 0x8B9EB8`; packet
  `[len+2, class, data…]`. Receive dispatch: main `0xFFA6684C`, flasher `0x8B99B8`.
- Main firmware MPU command table `0xFF823E98` (classes `0x50–0x62`); `0x61` → `0xFF8244D0`
  (settings save `0xFF820AE0`, sends `0x75`, then `SelfReset 0xFFB289A0`, watchdog `0xC0410000`).
- `StartFirmup` `0xFF81E144` sends `{0x61, 0}`. Flasher: `{0x61,1}` on the error path (`0x8013AC`,
  ack on `*0x1C2C`), `{0x61,2}`/`{0x61,3}` around a real update (`0x806330..0x8063B4`).
- Flasher MPU command handler `0x805EBC` (slot `0x4530`): `0x52` SHUT_DOWN (MPU→ICU, msg 6),
  `0x5B` CANCEL_TERMINATE, `0x5C` TERMINATE (msg 5); `0x61` acks. Message-task case 5
  (`0x8063CC`) sends `COM_CMD_SHUT_DOWN` `0x52` ICU→MPU.
- Flasher message queue `*0x1BDC`: `CreateMessageQueue 0x8C01A8(0x801284, 0x28)` (40 entries);
  object `+0` type 4, `+0x18` waiting count, `+0x1C` capacity; post `0x8C0C4C` (full → `0xD`),
  receive `0x8C0568`, count accessor `0x8C0DB4`. The `TERMINATE`/`SHUT_DOWN` posters
  `0x805C14`/`0x805CC8` assert (`0x8D286C`) if the post fails. The flasher never addresses the
  watchdog block `0xC0410000` (`RESEARCH.md` §4p).
- Intercom classes `0xC6` (MPU/LPU ROM) and `0xCB` (EEPROM) are used by the flasher's update writes.
- `[0x180000, 0x200000)` is not free: `0xFF811158` passes `0x180000`, `0x40000`, `0x1C0000` to
  `0xFFB1F238`, which allocates its control block from the application heap. Canon heap
  `[0x200000, 0x800000)` (`0xFF8112E4`). See "Normal-operation memory ownership" below.

## Normal-operation memory ownership `[RE]`
Re-derived from the 1.0.6 image on every run by `tools/memory_map_check.py` (9 facts, 17
negative controls), with the constants in `runtime/sl_30d_memmap.h`. Full derivation,
allocator semantics and consequences: `docs/MEMORY_ARCHITECTURE.md`.

| Range | Size | Owner |
|---|---|---|
| `[0x00001900, 0x0000EEF0)` | `0xD5F0` | RAM image `.data` (cold-boot copy from `0xFFB58FD0`) |
| `[0x0000EEF0, 0x0002CE70)` | `0x1DF80` | RAM image `.bss` (zeroed by `usrInit`, ends at the pool start) |
| `[0x0002CE70, 0x00180000)` | `0x153190` | VxWorks system partition (`kernelInit`, `sysMemTop()` = `0x180000`) |
| `[0x00180000, 0x001C0000)` | `0x40000` | App-init buffer A (`0xFFB1F238`) |
| `[0x001C0000, 0x00200000)` | `0x40000` | App-init buffer B (same call) |
| `[0x00200000, 0x00800000)` | `0x600000` | Canon application heap (`../Memory/Memory.c`) |
| `0x00800000`+ | — | not attributed for normal operation |

- Canon heap interface: create `0xFFB17E84(start,end)` -> `0xFFB18174`, id at `0xDFA8`;
  allocate `0xFFB17F1C` -> `0xFFB18524` (returns 0 when full, no assert); free `0xFFB17F38`
  -> `0xFFB186AC` (**asserts** on a foreign/misaligned block); realloc `0xFFB17EF8` ->
  `0xFFB182E8`; logged `AllocateMemory` `0xFFB1E6B0`. 353/278/704 call sites.
- It is live from init and subdivided: FileCache carves `0x25800` and `0x15400` sub-heaps via
  `AllocateMemory` (`0xFF940250`-`0xFF94028C`), as do PackHeap and SharedBuffer.
- **No region is spare.** The heap's size is a range, not capacity; occupancy at the shooting
  screen is unmeasured (R-28).

## Runtime boot (FIR → restart Canon firmware with our task) `[RE]` + `[EMU]`
> Superseded as an approach (2026-11-30): this restart runs inside the open update session and
> cannot reach normal operation (`docs/VOLATILE_COEXISTENCE.md` §3). Kept as a record.
- Warm-reset block `0xFF81017C–0xFF810244` (caches/MPU off, INTC `0xC0200000` all-masked,
  clocks) → cold-boot `.data` copy `0xFF8100BC(0xFFB58FD0→0x1900, 0xD5F0 B)` →
  `usrInit 0xFF810B6C(2)` → `kernelInit(usrRoot 0xFF810A10, 0x4000, 0x2CE70, sysMemTop())`.
  *Corrected 2026-12-02 (`[EMU]`, `tools/loader_contract_check.py` LC2):* Canon's own cold path
  passes `0xC0000000` to `usrInit`. The `mov r0, #2` at `0xFF810000` is overwritten at
  `0xFF810054`/`0xFF810060`. Only the unreferenced block `0xFF81017C` passes 2. The value's only
  reader (`0xFF8105A8`, bit 1) behaves the same on route B, because mode 6 zeroes `0x1000`.
- `sysMemTop()` = `0x180000` (`.data 0x1994`=0 → 128 MB default − `0x7E80000`). Canon heap
  `[0x200000,0x800000)` (`0xFF8112E4`). `0x800000+` was recorded as image buffers with an
  uncached alias at `0x10800000`; that was **not** re-derived by the 2026-12-01 memory work and
  is treated as unattributed in `docs/MEMORY_ARCHITECTURE.md`.
- `usrRoot` returns after `0xFF8104B0 → 0xFF8112E4` (Canon app init), so a root wrapper can
  run code after it with no ROM patch.
- Runtime reserves `[0x170000,0x180000)` by passing `memPoolEnd = sysMemTop() − 64 KB`.
  *Corrected 2026-12-01:* `payload/runtime/boot.c` actually removes **8 KB** and
  `link.ld` links at `0x0017E000`, while `entry.S` says `0x00170000`. The three figures are
  unreconciled. Any such reserve takes memory from Canon's kernel pool and belongs only to
  this retired path; it is not a normal-operation grant (`docs/MEMORY_ARCHITECTURE.md` §3.3).
- Services: `CreateTask 0xFFB171C0(name, prio 1..32, stack, entry, arg)` → the task object,
  or odd 3/5 on failure; Canon's callers test bit 0 (`RESEARCH.md` §4t, 2026-12-02);
  `msleep 0xFFB21D50(ms)` → `taskDelay 0xFFB363C0`; Canon FIO wrappers (as `CFTestTask`):
  remove `0xFFAAEBC4`, create `0xFFAAEBB4`, write `0xFFAAEBF4`, close `0xFFAAEC00`, open
  `0xFFAAEBA4`, read `0xFFAAEBDC`; paths `A:/NAME.EXT`.
- Display: `[BmpDDev]`/`[DispCon]` drivers at `0xFFA11xxx–0xFFA13xxx`; DispCon register block
  `0xC0F14000+` (table at RAM `0x8B44`). Bitmap overlay buffer address **not yet known**:
  it's set at runtime, so it'll be found from test A's RAM capture. No blind writes.
- Normal-operation GUI `[RE]`: GUI magic `*0x5C18`, flag `*0x5C2C`, context pointer `*0x5C34`,
  current window `*0x5C58`, GUI task `*0x5C5C`, colour magic `*0x5C78`. `gui_redraw
  0xFF9309BC`, `box_fill 0xFF9303A4`, fast fill `0xFF926CB0`, `clip_set 0xFF928A3C`.
  The 4-bit pixel indexes a 16-entry YUV palette at RAM `0x1B908`, programmed by
  `SetYUVPaletteToDisplayDevice 0xFFA1173C` / `SetRGBPaletteToDisplayDevice 0xFFA119B0`
  (`docs/handover/NATIVE_GUI_NORMAL.md`).

### R-78 task-context interfaces (30D 1.0.6) [RE][EMU]

- CtrlSrv prefilter `*0x13C4C`, setter `0xFF90FB80`, factory callback
  `0xFF90FE94`; command hold byte `0x597C`.
- IDLE mode `*0x1E90`, background window `*0x1EA0`; create `0xFF92FD38`,
  show `0xFF930130`, delete `0xFF92F0DC`. LCD request and logical on words
  `0x8E78` and `0x8D68`.
- Capture flag handle `0x286E0` and read-only bits getter `0xFFB151B8`.
  MainCtrl shutdown phase bits `0x4040` at `0x27160`; ShootMain shutdown
  request `0x2CA20`. See `docs/R78_COEXISTENCE_30D.md` for origins,
  caller contexts and residual limits.
