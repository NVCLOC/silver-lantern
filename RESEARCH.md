# RESEARCH — prior art, reuse, and the Live View question

## Current research boundary (2026-12-03)

The historical startup feasibility questions below are superseded in part by [the hardware-tested branch's research](https://github.com/NVCLOC/silver-lantern/blob/1758512/RESEARCH.md) and [physical verification ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md). Q1-Q6b established CF configuration, native startup, task residency and interactive menu operation on one EOS 30D. Q7 engine placement, CF capture interlock, photographic correctness and full physical recovery remain open. Keep the functional-alpha branch's separate R-78 variant and its corrected photography decoder distinct from the tested platform. Live View is still research only. Older experiments below are retained as historical evidence.

---


## 1. Reusable projects (surveyed, licensed, cloned)

| Project | Camera / OS | What we reuse | License |
|---|---|---|---|
| **Magic Lantern** `vxworks` branch, `platform/unmaintained/5DC.111` | 5D Classic, DIGIC II / VxWorks | Boot structure (`init.c`: cache-lock, `create_task_cmd_shell` hijack, `ml_init_task`), DryOS/VxWorks glue, `FIO_*`, `bmp_*`, menu/task model | GPLv2 |
| **Magic Lantern** `platform/40d` | 40D, VxWorks | `cache_hack` boot method (the canonical DIGIC II/VxWorks loader) | GPLv2 |
| **frantony/magic-lantern** `installer/5DC.111/build_scripts/eos_tools_v11` | DIGIC II | FIR decrypt/dissect/checksum tooling (`decrypt_fw1/fw2`, `dissect_fw2`, `assemble_fw`, `eos_fsum`) | GPLv2 / forum tools |
| **400plus** | 400D, VxWorks | VxWorks libc shims, menu/scripting patterns, intermediate-ISO & AutoISO ideas, firmware stub style | GPLv2 |
| **350D extra-features** (`sporadic-a`) | 350D, VxWorks | `bootflg2` BOOTDISK-flag enabler reference (read/write bootflag via bootloader routines, LED status protocol) | forum code |

See `THIRD_PARTY_LICENSES.md`. We adapt the DIGIC II/VxWorks runtime rather than porting a
newer DryOS Magic Lantern, per the mission directive — the 30D is VxWorks, like the 5Dc/40D.

## 2. Loader feasibility — answered

- The ML wiki / 30D forum thread (coutts, a1ex, 2012–2015) lays out the exact recipe:
  extract FIR → map firmware → adapt 40D `cache_hack` boot → hook first task → enable
  bootflag → dump ROM (`0xFF810000`–`0xFFFFFFFF`). We have completed **extract + map**;
  the thread shows **no one ever completed boot/exec on a 30D**. Multiple owners
  volunteered (2012–2015); webflunkie got as far as extracting the 1.0.6 FIR and starting
  static analysis, then the thread went cold.
- The **5Dc** (same SoC/OS) *did* reach demonstrated code execution (coutts, 2012: LED
  blink from a signed FIR, then cache-hook boot). That is our proof-of-concept that the
  DIGIC II/VxWorks loader class works; the 30D just has not had it applied.
- Distinction we hold firmly: **extraction ≠ analysis ≠ demonstrated execution.** We have
  the first two for the 30D, the third only for sibling cameras.

## 3. The Live View question — the decisive finding

**Question:** does the 30D have the 20Da's genuine sensor live view underneath?

**Evidence gathered:**

1. **20Da manual** `[DOC]` (`eos20da.pdf`, Canon 2005): Live View = two modes,
   **FC1 (5× magnification, ≈4 % of the image center on the LCD)** and **FC2 (10×, ≈1 %)**.
   Mechanism: mirror locks up, shutter opens, image shown on LCD *only while the shutter
   button is fully pressed*; **focus must be set within 30 s or noise rises**; manual focus
   only; you **cannot shoot** in FC1/FC2; it is a focus aid for astrophotography, not a
   composition preview. The host PC shows the camera as "EOS 20D".

2. **Firmware** `[RE]`: the 20D and 20Da 2.0.3 updates are **byte-identical**. The live-view
   engine (`LiveviewImagePass`, `SetLvFrameRateTime`, `[MC] LView Sw`) is present in **both**
   — and in the **30D 1.0.6** ROM as well. So the 20Da's live view is **not** a different
   firmware build; the same code ships on the plain 20D (where the FC menu is not exposed)
   and on the 30D.

3. **Forum consensus** (POTN/ML/CloudyNights) correctly says "the 20Da is a hardware-modified
   20D; the IR filter differs." That is true for the *astrophotography* purpose. But the
   **live-view code itself is firmware**, present on non-modified bodies. The gating of the
   FC menu is a configuration/strap/menu matter, not a missing code path.

**Conclusion (Phase 1):** a *genuine sensor live image* is reachable on the 30D through its
own ROM's `LiveviewImagePass` path — this is far stronger than "DIGIC II might be able to."
**But** the only readout mode Canon ever exercised is a **center-cropped 5×/10× magnified
focus view, time-limited (~30 s), manual-focus, non-capturing.** A **full-field 320×240
composition preview at ≥5 fps, sustained, without cycling the shutter** is **not
demonstrated** and is the open risk (R-07). Our plan:

- First `[EXEC]`: register a handler and call `SetLvFrameRateTime`/the LV start proc, confirm
  frames land in a RAM buffer, and measure the *actual* readout window (full field vs crop),
  frame rate, and thermal/time limit **before** claiming compositional Live View.
- If only cropped readout is available, investigate whether repeated reduced-area reads can
  be stitched, or whether a reduced-res full-frame mode exists in the TG tables
  (`SelectTgTable`), **before** declaring full-field LV infeasible.
- We will **not** silently substitute a simulated preview for Live View. If full-field proves
  impossible, the limitation will be documented with the specific readout-mode evidence.

## 4. Low-light reality check `[RE]`/`[DOC]`

- The 30D's top native setting behaves as ISO 1600 with +1 stop **digital** gain
  (`EnableDigitalGain`/`SetDefIso` path), matching the long-standing forum observation.
  Real extra analog sensitivity is unlikely; extended ISO ≥3200 must be honest *digital*
  push + calibrated denoise, labelled as such in UI and EXIF (mission §10).
- The ROM exposes `SelectAfeGainIso`/`SetAfeGain` — we will characterize whether any
  additional *analog* AFE gain step exists via controlled RAW tests before promising it.

## 4a. Button input in the flasher (trace) `[RE]`

Traced 2026-11-30 on the decrypted 1.0.6 flasher (Capstone, ARM): SIO3 interrupt `0x36`
(`SIO3_ISR` `0x8BBD98`, registered at `0x8BBC9C`) → byte handler `0x8BA0DC` → MPU dispatcher `0x8B99B8`
(class routing at `0x8B9ACC..0x8B9AE8`) → key slot `0x4534` (setter `0x8B9CE0`, registered at
`0x801318`) → Canon `0x805D7C` (posts message 7) → message task jump table `0x806444`
(codes `0xA0..0xAC`; only `0xA6`, `0xA9`, `0xAA` handled) → CtrlSrv `0x870084` → handler chain
`*0x2950` walked by `0x86FC34`. Event meaning: confirm-dialog handler `0x804898` (`0x80B`/`0x80D`
move the selection), popup widgets `0x87FD18`/`0x884D48` (`0x812` with `0x818`/`0x81D`). The
relay semantics are re-checked on every build by running `0x806420` in Unicorn
(`tools/sl_input_fir.py`). No related-model data is used; MENU's code is left unknown. Details:
`docs/SL_INPUT.md`.

Context: the key callback runs **in the SIO3 interrupt** (the kernel's interrupt entry
`0x8DD130` counts nesting in `*0x5050`). TakeSemaphore `0x8C16AC` and GetSelfTaskHandle
`0x8C26B4` report "call from interrupt handler" there, and the GUI update takes
`*0x9268`/`*0x926C`/`*0x9278` and show takes `*0x2C4C`. A redraw from the callback (the
hardware-tested key log) violates this. That is the identified cause of its intermittent
freezes. SL input therefore hooks the message task's case-7 jump-table word `0x806280`
(task context). Trace: `docs/SL_INPUT.md` §7.

Message-task stack: 4096 B, `0xEE`-filled, with its bounds in the TCB (traced in
`docs/SL_INPUT.md` §9). Canon's GUI update could not be bounded statically: it recurses over the
window list and makes about 120 indirect calls that depend on run-time state. It is measured
on hardware through the fill instead.

Key delivery, traced for every code (2026-11-30): the dispatcher
`0x8B99B8` passes every class `0xA0..0xBF` to the key callback without a branch on the code
(`0x8B9ACC..0x8B9AE8`); `0x805D7C` posts `{7, code, param}` for any code; the message task
branches on the type only (`0x806258`). CtrlSrv runs (boot `0x801234` → `0x8708C8`, task
`0x870258`); its hook `*0x6A0C` = `0x870E24` returns 1, and `0x80B`/`0x80D`/`0x812` all take
the default case into `0x86FC34`. The MPU send routines (`0x8B9B84..0x8B9C64` → `0x8B9EB8`) are
called only from `0x8013B8`, `0x803320..0x8038B8` and `0x805F3C..0x806410`. The verifier
emulates the dispatcher and callback for all 32 key codes (`docs/SL_INPUT.md` §3).

## 4b. CF loading at normal startup `[RE]`

Reviewed 2026-11-30 (`docs/CF_STARTUP_LOADING.md`, checked by `tools/cf_startup_check.py`).
Without an internal flash/NVRAM change there is no route to autoload from the card: the main
firmware and flasher name no `AUTOEXEC`/`BOOTDISK`/`EOS_DEVELOP`, and the card files the
firmware opens are data. The only trigger is the bootflag, and `EnableBootDisk` copies its flash
block to RAM, erases it and programs it back (power-loss window; erased = enabled). Canon's
flasher erases the main firmware from `0xF8010000`. It rewrites the flag's block to set and clear
its update marker, keeping the flag, so an official FIR does not clear the flag. *Corrected
2026-12-01, §4d:* 1.0.6 does not erase the bootloader. The first 64 KB of flash also holds
board adjustment data (`0xF8002000`) and ROM-manager regions (`0xF8004000`, `0xF8008000`).
Working route: the Firmware-update menu each session (nothing persistent).

## 4b'. CF read-only file access, normal firmware vs updater `[RE]`

Reviewed 2026-12-01 (`docs/CF_READONLY_ACCESS.md`, checked by `tools/cf_readonly_check.py`).

**Main firmware:** `FIO_OpenFile 0xFFAAEBA4` calls `open(path, flags, 0644)`, `FIO_ReadFile 0xFFAAEBDC`
calls `read`, `0xFFAAEBE8` calls `lseek 0xFFB46B90` (`FIOSEEK`/`FIOWHERE`), `FIO_CloseFile 0xFFAAEC00`
calls `close`, and `FIO_GetFileSize 0xFFAAEC18` calls `stat`. All are VxWorks 5.5.1 ioLib. Under
them is device `"%c:"` = `A:` on Canon's catFs FAT driver. `catFsInit 0xFFAD2B84` calls
`iosDrvInstall`, and `catFsDevCreate 0xFFAD2DCC` calls `iosDevAdd`. Below that are a cacheLRU6
block cache and the ATA driver on CF controller `0xC0608040/44/48` with windows
`0xC0600000/2000/4000/6000`. The FSU card manager mounts the card.

**Flasher:** it links the same ioLib (open `0x8EEECC`, read `0x8EEA44`, lseek `0x8EE900`, close
`0x8EEB38`), but `iosDrvInstall 0x8EE260` has one caller (ttyDrv) and `iosDevAdd 0x8EE0A4` has two
(`/null`, `/tyCo/0`). No catFs/ATA/FSU code and no CF controller constant appear. So there is
no FS in the updater. The ROM FS globals (`0xD240`, `0xD2FC`, …) lie in the flasher `.bss`
`0x5570..0x15510`, so the ROM path cannot be borrowed. The bootloader's own CF reader is
undumped.

## 4c. Coexistence with Canon photography after a FIR launch `[RE]` `[EMU]`

Reviewed 2026-11-30 (`docs/VOLATILE_COEXISTENCE.md`, checked by `tools/transition_audit.py`).
The Firmware-update menu does not load the FIR itself: it sends `{0x61,0}` to the MPU, and on the
MPU's reply saves settings and resets the main CPU by watchdog. Canon's flasher then reports
`{0x61,1}` and handles the MPU's `TERMINATE` by sending `COM_CMD_SHUT_DOWN`. It never returns to
the main firmware. All our warm-restart and resident payloads replaced the flasher and started
the main firmware inside this open session, which is the established cause of their failures.
SL can coexist with photography only sequentially: an SL session, then the power switch. The
intercom that would be needed to probe an MPU resume also writes the MPU's ROM and EEPROM.

## 4d. Recovery of an unbootable main firmware `[RE]`

Assessed 2026-12-01 (`docs/FIRMWARE_RECOVERY_ASSESSMENT.md`, checked by
`tools/recovery_check.py`). **Not established.** Canon's flasher arms an update marker
(`0xF8000000 := 0xFFFFFFFF`) before writing and clears it only after every item succeeds. It
dispatches items by type: 3 main firmware, 4 resource, 5 bootloader, 8 bind resource, 9–12 MPU/LPU
ROM, EEPROM and patch over the intercom. `30d00104.fir`, `30d00105.fir` and `30d00106.fir` all
carry only types 8, 3 and 4, so no public Canon 30D update contains the bootloader. An
interrupted official update therefore leaves the bootloader and the MPU intact, and the flasher
needs nothing from the main firmware. What is missing is the bootloader's reaction at power-on
(it is not in any public 30D FIR) and the MPU's acknowledgement, which the flasher waits for with
no timeout. Recovery of a modified image that installs cleanly but does not boot has no known
mechanism. The public 30D research, artifact provenance and the read-only acquisition plan are in
`docs/30D_STARTUP_RECOVERY_EVIDENCE.md`.

## 4e. Normal-boot architecture feasibility `[RE]`

Assessed 2026-12-01 (`docs/NORMAL_BOOT_FEASIBILITY.md`). The R9–R11 checks were added to
`tools/recovery_check.py`, and the lifecycle model is `tools/lifecycle_check.py`.

**Flash geometry is built in code** (`Install_mbm29dl64df`: flasher `0x8D2928`, main
`0xFFB28A5C`, both installed at `0xF8000000`). The table is 8 × 8 KB, 126 × 64 KB, 8 × 8 KB. So
the marker and the bootflag share sector 0 alone. Board adjustment is in sector 1.

**The ROM manager has two stores** (`0x8D00D4`):
- `UserSetting` at `0xF8004000`–`0xF800FFFF`;
- `ProductParameter` at `0xF8630000`–`0xF87EFFFF`.

Official type-4 items are written into `ProductParameter` (`0x802DBC` → `0x8D0968`).

`30d00104.fir`, `30d00105.fir` and `30d00106.fir` all have no bootloader item. The 20D FIRs do
not decrypt with the 30D keys. Public documentation on bootloader update mode exists only for
other generations (`[COMMUNITY]`).

Lifecycle check: route A is the only candidate that recovers on `[EXEC]` edges, and it is not a
normal-boot mode. The bootflag route passes only if recovery is assumed. A modified main image
has a dead end at any evidence level. **No supported normal-boot architecture today.**

## 4f. Display surface and input for the 30D adapter `[RE]` `[EMU]`

Traced 2026-12-01 for the Platform Contract v0.2 adapter (`runtime/sl_30d.c`). The adapter
uses no new addresses; it uses the flasher GUI context fields and the MPU key class already
traced above.

- **Display surface.** GUI_CTX carries width `+0x08`, height `+0x0C`, stride `+0x04`,
  buffer base `+0x10` and a lock `+0x14`; it is valid only inside a draw callback, and the
  guarded primitives require the GUI task and current window (`docs/handover/NATIVE_DISPLAY.md`
  §3.2, §6.1, §6.5). The fast fill path addresses `buf + (x>>1) + y*(stride>>1)` and writes
  packed 4bpp nibbles, 2 pixels per byte, preserving the other nibble at odd edges (§6.2).
  The low fill path clips through `0x88A5E4`; the adapter instead validates the rect before
  writing. All of this is real flasher code under Unicorn with mutation controls
  (`tools/verify_native_display.py`, 26 checks, §9). The nibble-to-visible-colour mapping is
  **not** proven (§6.3), so the adapter's RGB888-to-luma-nibble conversion is a documented
  convention (R-26).
- **Input.** The MPU dispatcher `0x8B99B8` forwards every class `0xA0..0xBF` to one key
  callback; Canon's relay handles `0xA9`/`0xAA` as dials and `0xA6` as SET (`RESEARCH.md` §4a,
  `docs/SL_INPUT.md` §1). On hardware the rear Quick Control Dial is `0xAA` (CW `01`, CCW
  `FF`), SET is `0xA6`, and the Main Dial and MENU send nothing in this context
  (`docs/SL_INPUT.md` §6, §11). The adapter reuses `payload/text/sl_input.c`, whose decoding
  is checked against Canon's own relay for all 32 key codes, and advertises only UP/DOWN/SET.
- **Storage.** The updater context has no filesystem (R-23, §4b'), so the adapter advertises
  no file capability and refuses every file call. `has_cf` reflects the physical slot only.

The adapter itself is `[SRC]`; its tests are `[HOST]` against an emulated body
(`docs/PLATFORM_ADAPTER_30D.md`). No result here is camera evidence.

## 4g. Bootloader facts from the physical 30D `[EXEC]` `[RE]`

The menu-launched fact probe read the 64 KiB window at `0xF87F0000` on 2026-12-01.
The vectors show the bootloader's linked base is `0xFFFF0000` and the reset vector targets
`0xFFFF0044`. The `0x0234` window shows a branch to `0x00800000`. Its caller and the
payload source are still unknown. The `0x2BA0` match for `0x00810000` is the immediate
operand of an `mvn`, so it does not identify the writer of the RAM boot-glue image.
The three autoload strings are present. The probe found no matching aligned absolute pointers
to them, so their callers and the card marker offsets need a complete ROM image. See the
bootloader fact probe entry in `VERIFICATION.md` for the photo locations and decoded words.

## 4h. Normal-operation coexistence on EOS 30D 1.0.6 [RE] [EMU]

`4c8408f` showed the post-ack MainCtrl dispatch site, synchronous power
handler and capture trigger going through ROM. Following the decoded key
into CtrlSrv exposed a caller-settable RAM observer after the acknowledgement.
Canon's GUI creates and removes windows through task-callable ROM services.
Canon's capture object has a non-destructive getter that copies the flag bits
with IRQs masked. MainCtrl and ShootMain already publish shutdown state.
`docs/R78_COEXISTENCE_30D.md` ties each interface to its image addresses
and emulator checks.

R-78 uses the CtrlSrv observer only for activation. Canon's factory callback
result passes every command through the usual hold and stock dispatch checks.
The task owns one short-lived window, keeps no CF work, samples capture and
shutdown state, and requires no capture waiter or synchronous teardown hook.
See R-78 for the remaining hardware evidence.

## 5. Other research threads

- Pin the 30D cache-patch site and flasher load base (needs a ROM dump + QEMU or hardware).
- Decode `FlavorLutParam` / `CrwParam` formats — may let us ride Canon's own Picture Style
  LUT hardware for Phase 3 instead of a pure software pipeline.
- Confirm RAM budget on the 30D (less than the 5Dc's; affects full-res tiling in Phase 5).
