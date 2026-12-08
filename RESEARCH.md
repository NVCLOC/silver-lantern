# RESEARCH â€” prior art, reuse, and the Live View question

## Current research boundary (2026-12-03)

The historical startup feasibility questions below are superseded in part by [the hardware-tested branch's research](https://github.com/NVCLOC/silver-lantern/blob/1758512/RESEARCH.md) and [physical verification ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md). Q1-Q6b established CF configuration, native startup, task residency and interactive menu operation on one EOS 30D. Q7 engine placement, CF capture interlock, photographic correctness and full physical recovery remain open. Keep the functional-alpha branch's separate R-78 variant and its corrected photography decoder distinct from the tested platform. Live View is still research only. Older experiments below are retained as historical evidence.

### Q8.4 palette and Bayer binning (2026-12-07)

The Canon 1.0.6 palette entry at `0xFFA1173C` calls `0xFFA148E0`,
then copies 64 bytes with `0xFFB4CA08` at `0xFFA11774` to the table
address loaded from `0xFFA11950`. Q8.4 uses the 4bpp context already
qualified for the monochrome menu and Q8.3 Lab. A direct RGB photo plane
in this menu context still needs 30D evidence.

The pinned two-cursor CR2 source rounds the active crop to even offsets
and extents. The Q8.4 fast path reads every lossless RAW sample and gathers
one R, two G and one B from each RGGB quad. It uses the same black level,
as-shot gains, camera matrix and tone table as the full path. A red/blue
phase mutant exercises the comparison with a downsampled full render.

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
newer DryOS Magic Lantern, per the mission directive â€” the 30D is VxWorks, like the 5Dc/40D.

## 2. Loader feasibility â€” answered

- The ML wiki / 30D forum thread (coutts, a1ex, 2012â€“2015) lays out the exact recipe:
  extract FIR â†’ map firmware â†’ adapt 40D `cache_hack` boot â†’ hook first task â†’ enable
  bootflag â†’ dump ROM (`0xFF810000`â€“`0xFFFFFFFF`). We have completed **extract + map**;
  the thread shows **no one ever completed boot/exec on a 30D**. Multiple owners
  volunteered (2012â€“2015); webflunkie got as far as extracting the 1.0.6 FIR and starting
  static analysis, then the thread went cold.
- The **5Dc** (same SoC/OS) *did* reach demonstrated code execution (coutts, 2012: LED
  blink from a signed FIR, then cache-hook boot). That is our proof-of-concept that the
  DIGIC II/VxWorks loader class works; the 30D just has not had it applied.
- Distinction we hold firmly: **extraction â‰  analysis â‰  demonstrated execution.** We have
  the first two for the 30D, the third only for sibling cameras.

## 3. The Live View question â€” the decisive finding

**Question:** does the 30D have the 20Da's genuine sensor live view underneath?

**Evidence gathered:**

1. **20Da manual** `[DOC]` (`eos20da.pdf`, Canon 2005): Live View = two modes,
   **FC1 (5Ã— magnification, â‰ˆ4 % of the image center on the LCD)** and **FC2 (10Ã—, â‰ˆ1 %)**.
   Mechanism: mirror locks up, shutter opens, image shown on LCD *only while the shutter
   button is fully pressed*; **focus must be set within 30 s or noise rises**; manual focus
   only; you **cannot shoot** in FC1/FC2; it is a focus aid for astrophotography, not a
   composition preview. The host PC shows the camera as "EOS 20D".

2. **Firmware** `[RE]`: the 20D and 20Da 2.0.3 updates are **byte-identical**. The live-view
   engine (`LiveviewImagePass`, `SetLvFrameRateTime`, `[MC] LView Sw`) is present in **both**
   â€” and in the **30D 1.0.6** ROM as well. So the 20Da's live view is **not** a different
   firmware build; the same code ships on the plain 20D (where the FC menu is not exposed)
   and on the 30D.

3. **Forum consensus** (POTN/ML/CloudyNights) correctly says "the 20Da is a hardware-modified
   20D; the IR filter differs." That is true for the *astrophotography* purpose. But the
   **live-view code itself is firmware**, present on non-modified bodies. The gating of the
   FC menu is a configuration/strap/menu matter, not a missing code path.

**Conclusion (Phase 1):** a *genuine sensor live image* is reachable on the 30D through its
own ROM's `LiveviewImagePass` path â€” this is far stronger than "DIGIC II might be able to."
**But** the only readout mode Canon ever exercised is a **center-cropped 5Ã—/10Ã— magnified
focus view, time-limited (~30 s), manual-focus, non-capturing.** A **full-field 320Ã—240
composition preview at â‰¥5 fps, sustained, without cycling the shutter** is **not
demonstrated** and is the open risk (R-07). Our plan:

- First `[EXEC]`: register a handler and call `SetLvFrameRateTime`/the LV start proc, confirm
  frames land in a RAM buffer, and measure the *actual* readout window (full field vs crop),
  frame rate, and thermal/time limit **before** claiming compositional Live View.
- If only cropped readout is available, investigate whether repeated reduced-area reads can
  be stitched, or whether a reduced-res full-frame mode exists in the TG tables
  (`SelectTgTable`), **before** declaring full-field LV infeasible.
- We will **not** silently substitute a simulated preview for Live View. If full-field proves
  impossible, the limitation will be documented with the specific readout-mode evidence.
- *2026-12-07:* the staged plan and ROM anchors (image plane, Live View engine, TG tables)
  are in `docs/LIVE_VIEW_PLAN_30D.md`; `tools/lv_scan.py` regenerates the map.

## 4. Low-light reality check `[RE]`/`[DOC]`

- The 30D's top native setting behaves as ISO 1600 with +1 stop **digital** gain
  (`EnableDigitalGain`/`SetDefIso` path), matching the long-standing forum observation.
  Real extra analog sensitivity is unlikely; extended ISO â‰¥3200 must be honest *digital*
  push + calibrated denoise, labelled as such in UI and EXIF (mission Â§10).
- The ROM exposes `SelectAfeGainIso`/`SetAfeGain` â€” we will characterize whether any
  additional *analog* AFE gain step exists via controlled RAW tests before promising it.

## 4a. Button input in the flasher (trace) `[RE]`

Traced 2026-11-30 on the decrypted 1.0.6 flasher (Capstone, ARM): SIO3 interrupt `0x36`
(`SIO3_ISR` `0x8BBD98`, registered at `0x8BBC9C`) â†’ byte handler `0x8BA0DC` â†’ MPU dispatcher `0x8B99B8`
(class routing at `0x8B9ACC..0x8B9AE8`) â†’ key slot `0x4534` (setter `0x8B9CE0`, registered at
`0x801318`) â†’ Canon `0x805D7C` (posts message 7) â†’ message task jump table `0x806444`
(codes `0xA0..0xAC`; only `0xA6`, `0xA9`, `0xAA` handled) â†’ CtrlSrv `0x870084` â†’ handler chain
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
(task context). Trace: `docs/SL_INPUT.md` Â§7.

Message-task stack: 4096 B, `0xEE`-filled, with its bounds in the TCB (traced in
`docs/SL_INPUT.md` Â§9). Canon's GUI update could not be bounded statically: it recurses over the
window list and makes about 120 indirect calls that depend on run-time state. It is measured
on hardware through the fill instead.

Key delivery, traced for every code (2026-11-30): the dispatcher
`0x8B99B8` passes every class `0xA0..0xBF` to the key callback without a branch on the code
(`0x8B9ACC..0x8B9AE8`); `0x805D7C` posts `{7, code, param}` for any code; the message task
branches on the type only (`0x806258`). CtrlSrv runs (boot `0x801234` â†’ `0x8708C8`, task
`0x870258`); its hook `*0x6A0C` = `0x870E24` returns 1, and `0x80B`/`0x80D`/`0x812` all take
the default case into `0x86FC34`. The MPU send routines (`0x8B9B84..0x8B9C64` â†’ `0x8B9EB8`) are
called only from `0x8013B8`, `0x803320..0x8038B8` and `0x805F3C..0x806410`. The verifier
emulates the dispatcher and callback for all 32 key codes (`docs/SL_INPUT.md` Â§3).

## 4b. CF loading at normal startup `[RE]`

Reviewed 2026-11-30 (`docs/CF_STARTUP_LOADING.md`, checked by `tools/cf_startup_check.py`).
Without an internal flash/NVRAM change there is no route to autoload from the card: the main
firmware and flasher name no `AUTOEXEC`/`BOOTDISK`/`EOS_DEVELOP`, and the card files the
firmware opens are data. The only trigger is the bootflag, and `EnableBootDisk` copies its flash
block to RAM, erases it and programs it back (power-loss window; erased = enabled). Canon's
flasher erases the main firmware from `0xF8010000`. It rewrites the flag's block to set and clear
its update marker, keeping the flag, so an official FIR does not clear the flag. *Corrected
2026-12-01, Â§4d:* 1.0.6 does not erase the bootloader. The first 64 KB of flash also holds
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
no FS in the updater. The ROM FS globals (`0xD240`, `0xD2FC`, â€¦) lie in the flasher `.bss`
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
dispatches items by type: 3 main firmware, 4 resource, 5 bootloader, 8 bind resource, 9â€“12 MPU/LPU
ROM, EEPROM and patch over the intercom. `30d00104.fir`, `30d00105.fir` and `30d00106.fir` all
carry only types 8, 3 and 4, so no public Canon 30D update contains the bootloader. An
interrupted official update therefore leaves the bootloader and the MPU intact, and the flasher
needs nothing from the main firmware. What is missing is the bootloader's reaction at power-on
(it is not in any public 30D FIR) and the MPU's acknowledgement, which the flasher waits for with
no timeout. Recovery of a modified image that installs cleanly but does not boot has no known
mechanism. The public 30D research, artifact provenance and the read-only acquisition plan are in
`docs/30D_STARTUP_RECOVERY_EVIDENCE.md`.

*Continued 2026-12-01 (`docs/RECOVERY_ARCHITECTURE.md`, R9â€“R15):* 1.0.5 is the only other
official 30D FIR. It has no bootloader item, and its flasher is byte-identical to 1.0.6's, so
the bootloader is in no official package. Flash geometry is a static table: 8 Ã— 8 KB, 126 Ã— 64 KB
and 8 Ã— 8 KB at `0xF8000000`. The marker block is therefore 8 KB, and board adjustment data is
not in it. Type-4 resources are written into the `ProductParameter` store
(`0xF8630000â€“0xF87EFFFF`); `UserSetting` is `0xF8004000â€“0xF800FFFF`. The flasher checks the FIR
data checksum and the ModelID before writing. It clears the marker without checking erase or
program status. The main firmware never writes the marker, so the menu enters update mode by
a non-flash request (`{0x61,0}`). Magic Lantern names the marker `MAIN_FIRMWARE` on DIGIC IV/V
(sibling evidence only). Recovery of a cleanly written, unbootable image is not established
and cannot be from available artifacts.

## 4e. Normal-boot architecture feasibility `[RE]`

Assessed 2026-12-01 (`docs/NORMAL_BOOT_FEASIBILITY.md`). The R9â€“R11 checks were added to
`tools/recovery_check.py`, and the lifecycle model is `tools/lifecycle_check.py`.

**Flash geometry is built in code** (`Install_mbm29dl64df`: flasher `0x8D2928`, main
`0xFFB28A5C`, both installed at `0xF8000000`). The table is 8 Ã— 8 KB, 126 Ã— 64 KB, 8 Ã— 8 KB. So
the marker and the bootflag share sector 0 alone. Board adjustment is in sector 1.

**The ROM manager has two stores** (`0x8D00D4`):
- `UserSetting` at `0xF8004000`â€“`0xF800FFFF`;
- `ProductParameter` at `0xF8630000`â€“`0xF87EFFFF`.

Official type-4 items are written into `ProductParameter` (`0x802DBC` â†’ `0x8D0968`).

`30d00104.fir`, `30d00105.fir` and `30d00106.fir` all have no bootloader item. The 20D FIRs do
not decrypt with the 30D keys. Public documentation on bootloader update mode exists only for
other generations (`[COMMUNITY]`).

Lifecycle check: route A is the only candidate that recovers on `[EXEC]` edges, and it is not a
normal-boot mode. The bootflag route passes only if recovery is assumed. A modified main image
has a dead end at any evidence level. **No supported normal-boot architecture today.**

## 4g. CF startup compatibility, independent assessment `[RE]` `[DOC]`

Assessed 2026-12-01 (`docs/CF_STARTUP_ASSESSMENT.md`), from `604b605`, offline. The evidence
matrix sorts the claims into three groups:

- **14 established:** `[EXEC]`, checker-backed `[RE]`, or Canon `[DOC]`.
- **6 inferred:** `[SIBLING]` or `[COMMUNITY]` only.
- **9 unknown.**

The only CF startup route that is established is the menu-launched FIR. No Canon document
describes a card autoload. All five offline checkers reproduce.

New gap (G1, R-28): the planned read-only bootloader dump "to the card" has no output channel,
because the flasher has no CF driver or FAT (R-23). Prerequisites N1â€“N8 are in the doc's Â§6.

## 4f. Display surface and input for the 30D adapter `[RE]` `[EMU]`

Traced 2026-12-01 for the Platform Contract v0.2 adapter (`runtime/sl_30d.c`). The adapter
uses no new addresses; it uses the flasher GUI context fields and the MPU key class already
traced above.

- **Display surface.** GUI_CTX carries width `+0x08`, height `+0x0C`, stride `+0x04`,
  buffer base `+0x10` and a lock `+0x14`; it is valid only inside a draw callback, and the
  guarded primitives require the GUI task and current window (`docs/handover/NATIVE_DISPLAY.md`
  Â§3.2, Â§6.1, Â§6.5). The fast fill path addresses `buf + (x>>1) + y*(stride>>1)` and writes
  packed 4bpp nibbles, 2 pixels per byte, preserving the other nibble at odd edges (Â§6.2).
  The low fill path clips through `0x88A5E4`; the adapter instead validates the rect before
  writing. All of this is real flasher code under Unicorn with mutation controls
  (`tools/verify_native_display.py`, 26 checks, Â§9). The nibble-to-visible-colour mapping is
  **not** proven (Â§6.3), so the adapter's RGB888-to-luma-nibble conversion is a documented
  convention (R-26).
- **Input.** The MPU dispatcher `0x8B99B8` forwards every class `0xA0..0xBF` to one key
  callback; Canon's relay handles `0xA9`/`0xAA` as dials and `0xA6` as SET (`RESEARCH.md` Â§4a,
  `docs/SL_INPUT.md` Â§1). On hardware the rear Quick Control Dial is `0xAA` (CW `01`, CCW
  `FF`), SET is `0xA6`, and the Main Dial and MENU send nothing in this context
  (`docs/SL_INPUT.md` Â§6, Â§11). The adapter reuses `payload/text/sl_input.c`, whose decoding
  is checked against Canon's own relay for all 32 key codes, and advertises only UP/DOWN/SET.
- **Storage.** The updater context has no filesystem (R-23, Â§4b'), so the adapter advertises
  no file capability and refuses every file call. `has_cf` reflects the physical slot only.
  In normal operation the evidenced FIO shape is available; the adapter serves it through
  `sl_fio` when the service supplies it (Â§4g).

The adapter itself is `[SRC]`; its tests are `[HOST]` against an emulated body
(`docs/PLATFORM_ADAPTER_30D.md`). No result here is camera evidence.

## 4g. Normal-operation memory ownership and allocator interfaces `[RE]` `[SRC]` `[HOST]`

Question: where can a resident extension put code and data while Canon's shooting application
runs, and what must it call to allocate? Method: decode the 1.0.6 image on every run with
`tools/memory_map_check.py` (9 facts, 17 one-word negative controls) and check
`runtime/sl_30d_memmap.h` against it. Full derivation: `docs/MEMORY_ARCHITECTURE.md`.

- **The map is contiguous and every byte has an owner.** `.data` `[0x1900,0xEEF0)` and `.bss`
  `[0xEEF0,0x2CE70)`; the VxWorks system partition `[0x2CE70,0x180000)` (pool end is
  `sysMemTop()` = `0x180000`, and the boot `.data` word at `0x1994` is 0, so the default path
  boots); two app-init buffers `[0x180000,0x1C0000)` and `[0x1C0000,0x200000)` given to
  `0xFFB1F238`; the Canon application heap `[0x200000,0x800000)`. Nothing above `0x800000` is
  attributed: the FIR load address is a bootloader/flasher fact, not normal-operation memory.
- **Two allocator families.** The pool is VxWorks 5.5.1's system partition (the ROM carries
  `VxWorks5.5.1` and the `memPartAlloc`/`memPartFree`/`memPartRealloc`/`memPartShow` strings).
  The 6 MB region is Canon's own `../Memory/Memory.c`: create `0xFFB17E84` ->
  `0xFFB18174` (id at `0xDFA8`), allocate `0xFFB17F1C` -> `0xFFB18524` (first-fit, 12-byte
  header, 4-byte alignment, **returns 0 when full**), free `0xFFB17F38` -> `0xFFB186AC`
  (**asserts** on a foreign or misaligned block, lines 0x207/0x210), realloc `0xFFB17EF8` ->
  `0xFFB182E8`, logged `AllocateMemory` `0xFFB1E6B0`. The list walk is bracketed by
  `intCpuLock`/`intCpuUnlock` (`0xFFB2CF80`/`0xFFB2CF94`), so it cannot sleep.
- **The heap is in use from init and subdivided.** `0xFF811158` -> `0xFFB1F238` allocates a
  `0x5C` control block before the shooting screen; FileCache allocates `0x25800` and `0x15400`
  byte sub-heaps through `AllocateMemory`; PackHeap and SharedBuffer do the same.
  Counts: 353 direct alloc call sites, 278 `AllocateMemory`, 10 partition creations, 704 frees.
- **No region is spare, and no grant exists.** The 8 KB `[0x17E000,0x180000)` "reserve" is a
  `kernelInit memPoolEnd` patch on the retired warm-restart path (and is documented elsewhere
  as 64 KB at `[0x170000,0x180000)`); it takes memory from Canon's pool rather than being
  granted. In normal operation there is no loader and no granted range.
- **The runtime's requirement is ~200 KiB of arenas, not 64 KB.** Session 9,664 B plus a job
  arena that scales with width. At the 3596-sample CR2 width: 167,856 B PPM, 195,456 B CR2
  (the `sl_cr2src` share is 27,600 B), so the peak is 205,120 B; at the largest image the
  runtime accepts (8192) it is 430,224 B. Add 5,136 B of static `.bss`, a stack (worst frame
  920 B, total unmeasured) and 105,390 B of ARM text before `--gc-sections`.
- **Offline validation found a real allocator defect.** The adapter's free-range search moved
  the candidate only past grants that contained its start, so a request larger than a hole was
  placed across the following grant (two live arenas aliasing). `a_arena_init` now re-tests the
  whole range; the churn invariant is the regression. Budget boundary: exactly 177,520 B is
  admitted for a 3596-wide PPM job and 177,519 B is refused with every byte returned.

## 4h. Normal-operation GUI services `[RE]` `[EMU]`

Traced 2026-12-01 in Canon's 1.0.6 `MAIN_FIRMWARE` (`docs/handover/NATIVE_GUI_NORMAL.md`,
checked by `tools/verify_native_gui.py`, 19 checks and 11/11 controls).

- **Same library, different globals.** The main firmware's GUI core is the flasher's code
  linked at another base. Globals: magic `*0x5C18`, flag `*0x5C2C`, ctx pointer `*0x5C34`,
  current window `*0x5C58`, GUI task `*0x5C5C`, colour magic `*0x5C78`. `gui_redraw`
  `0xFF9309BC` sets window/task, clips, calls `win->draw(win,user,x-win.x,y-win.y,w,h)` at
  `win+0x20`, then clears both globals to 7 and restores the clip. `box_fill` `0xFF9303A4`
  refuses with `0xD` unless task and window match; the fast fill is `0xFF926CB0`.
- **Lifetime.** The `GUI_CTX` and the draw window exist only inside the callback. A guest
  must re-check ownership per row because `GuiMainTask` (priority 24) preempts a guest task.
- **Palette.** The 4-bit pixel is an index, not luma: the fast fill uses `colour&0xF` to read
  the 64-byte table at `0x1B908`. Canon programs that table with
  `SetYUVPaletteToDisplayDevice 0xFFA1173C` or `SetRGBPaletteToDisplayDevice 0xFFA119B0`
  (16 Ã— 4 B `{flag,Y,U,V}` / `{flag,R,G,B}`). The conversion is BT.601 and was exercised
  under Unicorn. The default table is Canon runtime data, not in the image, so the adapter
  takes the live palette from its service and maps RGB to the nearest entry; it does not
  assume a grey ramp.
- **Ownership.** The guest owns its window, not the screen. It clips to the window, keeps no
  framebuffer pointer, releases the lock on every path, and leaves a partial frame to
  Canon's next `gui_redraw` rather than restoring stock pixels itself.
- **Shared pixel path, no new address.** The callback-side GUI adapter
  (`runtime/sl_gui_d30.c`, `docs/GUI_DISPLAY_30D.md`) and the contract adapter now use one
  RGB888 â†’ packed-4bpp module (`runtime/sl_30d_pixel.c`): nearest live-palette entry by
  2R + 5G + 1B, even x low nibble, odd x high nibble. It introduces no new firmware address;
  the callback installation and window lifecycle are not traced and are not implemented.

## 4i. File interface for the normal-operation CF adapter `[RE]` `[SRC]`

Traced 2026-12-01 for `runtime/sl_fio.c` (`docs/PLATFORM_ADAPTER_CF.md`). No new address is
used; the shape is the `FIO_*` set already traced in Â§4b'.

- **Calls.** `FIO_OpenFile(path, 0)` for a read-only open, `FIO_CreateFile` for a
  create/truncate write open, `FIO_ReadFile`, `FIO_WriteFile`, `FIO_SeekFile` (used as seek
  and as tell), `FIO_CloseFile`, `FIO_GetFileSize` for existence/size, and `FIO_RemoveFile`.
  The contract's `read_at` is `lseek(SET) + read + lseek(SET, saved)` because the evidence
  contains no `pread`. `file_sync` stays unsupported: the evidence has no sync wrapper.
- **Return conventions.** fd/bytes/0 or âˆ’1. The contract needs `SL_ERR_NOT_FOUND`,
  `SL_ERR_NO_SPACE`, `SL_ERR_EXISTS` and `SL_ERR_IO` to be distinguishable, which a bare âˆ’1
  cannot carry. The service boundary therefore adds an SL status beside each call â€” an SL
  design decision, not a Canon fact. Deriving that status on a real body (errno or `DrvMgr`
  state) is untraced (R-30).
- **Concurrency.** The wrappers take no lock (Â§2.1). The adapter keeps one Canon fd per SL
  handle and never shares one, so no two callers can interleave a position. Whether a foreign
  task's `FIO_*` call is safe while Canon's `FR_*`/`FW_*` jobs run (blocker B5) is still
  untraced.
- **Arbitration.** `runtime/sl_store.c` adds SL-side serialisation against Canon's capture
  path: a capture signal blocks every card call, writes are queued whole (4 KB) and drained
  in order. That is an SL design, not a Canon fact: nothing in the image shows `SRec_Cf` (25)
  yielding to or locking with a guest (R-29), and the hook that would raise the signal is
  untraced (R-32). It is tested in simulation only; the policy still withholds storage.
- **Scope.** SL names are flat and mapped under a service-supplied root. A bare `A:/` root is
  refused, so SL code cannot address Canon's own card files; the directory's existence and
  the card's case/length rules are the service body's responsibility and are untraced.
- **Offsets.** The evidenced `lseek` is 32-bit, so the adapter refuses offsets above
  `0x7FFFFFFF` even though FAT32 allows larger files.

The adapter and its emulated card are `[SRC]`/`[HOST]`; no camera call has been made.

The [standalone CF policy](docs/CF_STORAGE_POLICY_30D.md) uses this evidence
to define a separate backend contract. R-78's sample of `CaptureEventFlag`
at `0x286E0` is display eligibility evidence. It cannot establish an empty
stock write queue, safe shutdown ordering or exclusion throughout a FIO call.
The policy has no binding to the ROM wrappers or observer.

## 4j. Guest-policy paths audited against the main image `[RE]`

Traced 2026-12-01 for `docs/COEXISTENCE_ARCHITECTURE.md`, checked on every run by
`tools/coexist_check.py` (K8â€“K10; 11 facts, 19 controls).

- **Power switch.** `MainCtrl`'s type-1 message loop (`0xFF822C10`) calls the class dispatcher
  `0xFF822920` for MPU classes `0x50..0x62`. The second dispatcher (`0xFF823F74`) copies the
  15-word table at `0xFF823E98` and indexes it by `class - 0x50`; class `0x5C` is
  `0xFF824340`. That function is a normal `push {r4,r5,lr}` / `pop {r4,r5,pc}` body, and its
  direct calls are `0xFF81CDD0`, `0xFF823128`, `0xFF81F17C`, `0xFF81F16C`, `0xFF81EE78`,
  `0xFF821238`, `0xFF811630`, `0xFF811780` and `0xFF82103C`; none of them is `SleepTask` or
  `msgQReceive`. It therefore runs to completion in `MainCtrl` (priority 21), and SL at 30
  cannot clean up between the switch and the cut. The policy's cleanup entry
  (`sl_cx_power_off`) is called from that handler before it returns.
- **Capture.** `SCap_Power` (`CreateTask` at `0xFF816A2C`, priority 19, entry `0xFF8164B0`)
  loops on `CaptureEventFlag` (`0x286E0`) with bits 1 and `0xE`. The flag is created at
  `0xFF816A04` and set by `0xFF816B98` (bits 1 and 2). The shutter is polled at
  `0xFF822100`: `0xC0220098` bit `0x200`, then `SleepTask(10)`, then `0xFF816B98`. The
  `0xA0..0xBF` key callback (`0xFF81DA68`) does not reach that poll. The poll is the only
  capture trigger found; that it is the shutter switch is inferred from function, not from a
  wiring trace. So "shutter key always passes" is not a property of `MainCtrl`'s key dispatch;
  capture priority has to come from a `SHOOT_BEGIN` notification on the capture path, and a
  half press cannot imply a shot.
- **Storage.** `SRec_Cf` (priority 25) writes the card; no shared file/card lock between it and
  a guest is visible. Concurrent storage is withheld (R-29), as in the updater context (R-23).

## 4k. Normal-operation button input (trace) `[RE]` `[EMU]`

Traced 2026-12-01 on the 1.0.6 main firmware, because the updater path above sees only the
keys Canon's flasher relay forwards. Normal operation has a full map: MPU dispatcher
`0xFFA6684C` â†’ callback `0xFF81DA68` â†’ `{2, class, param}` ring `0xFA20` â†’ `MainMessQueue`
`*0x2AF20` â†’ MainCtrl `0xFF81B470` (priority 21), type 2 â†’ `0xFF823010` â†’ `0xFF822E84`
(class switch `0xA2..0xB7`, table `0xFF822EBC`) â†’ `0xFF81B8A4` (GUI table `0xFF81B904`) â†’
event sink `0xFF82A954` â†’ GUI queue `*0x2A000` â†’ `0xFF8252C8` (event table `0xFF825368`)
â†’ command `0xFF90F0F4` â†’ `0xFF8249E8` â†’ mode `0xFF825930`.

Canon's own strings name four controls: `0xA0` â†’ event 4 â†’ command `0x80F` â†’ MENU mode 2
(`[GUI] request MENU mode`), `0xA1` â†’ event 6 â†’ `0x829` â†’ INFO mode 4, `0xA4` â†’ event
`0x0A` â†’ `0x10000000` â†’ PLAY mode 1, and `0xA6` â†’ event 2 (SET). `0xA9`/`0xAA` are dials
(next/previous by detent count), `0xA3` is a 10-position selector (events `0x30..0x39`),
`0xA7`/`0xA8` are press/release buttons (`0x20/21`, `0x22/23`), and `0xB0`/`0xB5`/`0xB8` are
guarded single buttons. `0xA5`, `0xAB`, `0xAC`, `0xAE`, `0xAF`, `0xB6`, `0xB7` are
intercepted as status/MPU signals before the GUI map; `0xAD`, `0xB1..0xB4`, `0xB9..0xBF`
produce no GUI event. Physical labels beyond MENU/INFO/PLAY/SET and the dials are not
established; `0xA9` is the Main Dial only by elimination.

`tools/normal_input_check.py` re-derives every table and runs the real callback, type-2
dispatch, event handler and command handler under Unicorn (64 class/parameter cases, 16
event â†’ command, 6 command â†’ mode; 7/7 one-word controls rejected). `runtime/test_input_30d.c`
drives the real coexist policy and GUI model from raw classes. Details:
`docs/NORMAL_INPUT_30D.md`. No normal-operation hardware key log exists, so this stays
`[RE]`/`[EMU]`; MENU is still unknown in the updater (R-17), and a resident context still
needs its loader (R-14, R-20).

**JUMP is `0xA2` (traced 2026-12-01, `input/jump-toggle-7a31`).** The image carries Canon's
playback jump UI (`[GUI] StartPlJumpNApp` at `0xFF854908`, `Jump 10 images`/`Jump 100
images`/`Jump shot date`). Its only starter with argument 1 in the playback command switch
`0xFF82D6A8` is the `0x810` case (`0xFF82D6C0` `mov r1, #0x810` â†’ `0xFF82D7FC` â†’
`0xFF82D86C` `bl 0xFF854920`, in single-image playback). Emulating `0xFF8252C8` for events
`0x00..0x61` gives `0x810` only for event 8; emulating the callback and MainCtrl for every
class `0xA0..0xBF` (params 0 and 1) gives event 8 only for `0xA2`. `0xA2` takes MainCtrl's
`0xFF822FCC` (MPU `0x72` send, then `bl 0xFF81B8A4` at `0xFF822FE8`) and the GUI-map handler
`0xFF81B9C4`, which posts event 8 once per message whatever the parameter, guarded by the
word at `0x1C64`. So the earlier "status/MPU signal" reading of `0xA2` was incomplete: it is
both. `tools/normal_input_check.py` F5/E5 pin the chain with two controls (9/9). Not
hardware-logged (R-59).

## 4l. Normal-startup loader mechanisms and blockers `[RE]`

Reviewed 2026-12-01 (`docs/LOADER_MECHANISMS_30D.md`, checked by `tools/loader_check.py`,
13 checks + 12 mutation controls + 1 logic control).

**Boot chain.** `0xFF810000` -> `0xFF81008C` (cold start) -> `usrInit 0xFF810B6C` ->
`kernelInit(usrRoot 0xFF810A10, stack 0x4000)` -> `usrRoot` -> `0xFF8112E4` (heap
`[0x200000,0x800000)`) -> `CreateTask("Startup", prio 25, stack 0x2000, entry 0xFF810F9C)` at
`0xFF811328`. `Startup` then installs the flash at `0xF8000000` and creates `ShootMain` and
`MainCtrl`. The hook therefore runs in the root task before `Startup` installs the flash device
and creates Canon's main tasks.

**Blocker closures.** The 30D has no VxWorks shell task; `Startup` is the only `usrRoot` task,
so the 5Dc `create_task_cmd_shell` hijack has no name-identifiable 30D counterpart. A `bl` at
`0xFF811328` reaches `0x00800000` through the 32-bit wrap, so branch reach is not a constraint.
Canon's c9 lockdown sequence *does* exist, at `0xFF81017C` in the uncalled warm-reset block; it
locks what is already cached before self-refresh and gives no way to install new instructions.
The bootflag address is built only by `EnableBootDisk`/`DisableBootDisk`; no other code reads
it. A previously unrecorded dispatcher at `0xFF810408` can continue at `0xFF810004` or a
`0x00810000` image selected by a two-word header check (`0x00810000`, `+8`); no writer of that
image exists in the image.

**Consequences.** The cache hook is withdrawn from the 30D normal-boot critical path. As a
mechanism it was never evidenced; as a primitive it needs an instruction-side install path that
nothing in the image provides. Route B (bootloader transfer + replay Canon's cold start) stays
the only normal-boot candidate, still behind B-R1/B-R3 and M4. The `0x00800000`+`0x30` base is
FIR-only and does not evidence the `AUTOEXEC.BIN` base.

## 4m. Normal-startup lifecycle against Canon's real code `[SRC]` `[EMU]`

Reviewed 2026-12-01 (`docs/NORMAL_STARTUP_ALPHA.md`, checked by
`tools/startup_lifecycle_emu.py`; payload `payload/startup/`). This adds an execution-level
check of Canon's 1.0.6 code instead of relying only on a scheduler model:

- The payload's cold-start replay runs at the FIR-observed layout (`0x00800000` + `0x30`),
  copies Canon's `.data`, clones `usrInit` with its two documented changes, and reaches
  `kernelInit` with `memPoolEnd = 0x0017E000` (8 KB reserve).
- Canon's real `usrRoot` reaches `0xFF810B40 -> 0xFF8104B0 -> 0xFF8112E4`, and its own
  instructions call `CreateTask("Startup", 25, 0x2000, 0xFF810F9C)`.
- The payload creates `SilverLantern` at priority 30 with a 4 KB stack. Canon's real
  `CreateTask` accepts it and rejects priority 0/33 and entry 0.
- Canon's real `Startup` body reaches its wrappers and its own instructions call
  `CreateTask("ShootMain", 21, ...)` and `CreateTask("MainCtrl", 21, 0x4000, ...)`, with the
  same trace before and after the payload ran.
- The real coexistence policy's first step is `WAIT_CANON`, with zero platform calls and a
  100 ms delay. The payload makes zero writes to ROM or flash.
- 14 checks; 7/7 controls rejected (SL priority 20, Startup priority 24, corrupted root
  literal, missing reserve, wrong SL name, missing Canon first task, broken payload entry).

This does **not** change the loader verdict. The only normal-boot candidate that could
become supportable is route B
(bootflag + bootloader + `AUTOEXEC.BIN`), and the bootloader is not in any image the project
holds (`docs/CF_STARTUP_LOADING.md`, `docs/NORMAL_BOOT_FEASIBILITY.md`). The cache-fake hook
is a sibling mechanism whose only 30D run crashed undiagnosed (`docs/SKEPTIC_REVIEW_RESIDENT.md`,
`docs/RUNTIME_FAILURE_DIAGNOSIS.md` Â§9a2), so it is not an evidenced install path. The
normal-context adapter, the readiness/key-filter wiring and the runtime's 105 KB text against
the 8 KB reserve remain open (R-23, R-24, R-26). Everything here is `[EMU]`; no `[EXEC]`.

## 4n. Route-B autoload artifact `[SRC]` `[HOST]` `[EMU]`

Built 2026-12-01 (`payload/autoload/`, `tools/autoload_card.py`, `tools/autoload_check.py`;
`docs/AUTOLOAD_PATH.md`). This is the normal-boot form of the startup payload, not another
updater FIR:

- The image is linked at `0x0017E000`, loaded at the sibling `AUTOEXEC.BIN` base
  `0x00800000`, and copies itself with memmove semantics. Entry points at 0x00/0x30/0x40 make
  it tolerant of the observed entry conventions.
- The real image and Canon's real 1.0.6 startup path execute at six load bases
  (`0x00800000`, `0x00100000`, `0x0017C000`, `0x0017DE00`, `0x0017E000`, `0x00180000`): 14 checks each,
  including Canon's `Startup`, SL at priority 30, the unchanged shooting task trace and zero
  ROM/flash writes.
- Six payload mutations and two ROM mutations are rejected at every base.
- The host-built card is an MBR/FAT16 image with `EOS_DEVELOP` at 0x2B and `BOOTDISK` at 0x40
  in the VBR and a byte-exact root `AUTOEXEC.BIN`: 32 checks, 14/14 mutations rejected.
- The loading gate remains `WITHHELD`: the seven required route-B prerequisites are not
  `[EXEC]`, and 7/7 gate controls hold, including a synthetic all-`[EXEC]` route that passes.

This closes no blocker. The `0x00800000` base and marker offsets are `[SIBLING]`; the 30D
bootloader (B-R1/B2), the M4 flag write, B-R3, R-22 and the normal-context adapter/RAM remain
open. No `[EXEC]`.

## 4o. Bootloader fact probe: the R-50 channel `[RE]` `[SRC]` `[HOST]` `[EMU]`

Built 2026-12-01 (`payload/text/bootprobe.c`, `tools/bootprobe_fir.py`;
`docs/BOOTLOADER_PROBE_30D.md`). Traces used, all from the 1.0.6 images:

- Canon's flasher type-5 item handler `0x8029D4` (called by the item driver at `0x8045E4`)
  digests `0xF8000000 + 0x7F0000`, length `0x10000`, through `0x801D28` before deciding to
  rewrite the bootloader (`0x8029F4`â€“`0x802A00`). The probe reads exactly that window, so it
  needs neither the sibling `0xFFFF0000` mirror rule nor a new access pattern.
- The flasher configures the ARM946 protection unit through VxWorks-style region setters
  (`0x8D96AC` writes c6 regions 0â€“7; `0x8FE9D8`/`0x8FEACC` build them). **Traced in the M1
  review (2026-12-01, `tools/bootprobe_m1_review.py` B, every address asserted on each run):**
  - The flasher never enables the PU on its own. The enable routine `0x8D9684` (`c1 |= 1`) is
    called only from stateSet, gated on the "PU already on" flag `0x11234` (`0x8FE938`), and
    from `vmEnable(TRUE)` (`0x8FEC00`).
  - The only `vmEnable` call passes FALSE (`0x8005B4`). It is in the restart stub
    `0x800580`â€“`0x8005D0`, which flushes, clears PU+I/D cache (`0x8D9698`) and jumps to
    `+0x30`/`+0x34`.
  - The masked setter `0x8D6C7C` runs only with bit 0 already set (`0x8FFE2C`). Of the seven
    `c1` writes, `0x8D9354`, `0x8D945C` and `0x8D9698` only clear bits.
  - The `c1 = 0x78` / cache-invalidate routine `0x8001E8` and the shadow setter `0x8D6CA4`
    have no branch, no literal and no fall-through. The loader's `+0x30` entry
    (`0x800030 â†’ 0x800084 â†’ 0x8000BC â†’ usrInit 0x800F98`) never touches c1, so the PU state
    at entry is the card loader's. This corrects the premise of `docs/SKEPTIC_REVIEW_SL_TEXT.md`
    F3. Its coherence conclusion stands on the `[EXEC]` SL FIR runs, not on `0x8001E8`.
  - `[EMU]`: with `c1 = 0x78` at entry, `usrMmuInit` writes neither c1 nor c6 and `0x11234 = 0`.
    With an inherited `c1 = 0x79`, the flasher reads the live c6 regions back (`0x8D96DC`,
    also used by `globalMapInit` `0x8E6DC8`), fills the first free region (`0x8FE95C`) and
    re-enables. It extends the inherited map; it never establishes one. `sysPhysMemDesc`
    holds the window (`[0xF8000000, 0xF8800000)`, state 5) but `globalMapInit` ignores it.
  - Task `tStartup` (step `0x801180`) reads flash `0xF8004002` at `0x8CD918` before the FIR
    check `0x8012C4` and the error dialog `0x801314`.
- After `StartFirmup` the main firmware resets by watchdog and has no FIR reader (P2â€“P4), yet
  every SL FIR ran from `0x00800000` (`[EXEC]`). So the 30D's card loader lives outside the main
  firmware and the FIR. That is the `.FIR` anchor on the probe's pages 0Eâ€“10.

The probe shows on 32 QCD-stepped pages: a CRC-32 and the used bytes of the window, the vectors,
the four route-B strings with their literal references and code windows, and five keys
(`0x00800000`, `0x00810000`, `0xF0000004`, `0xF8000000`, `0xF8000004`) with their first
uses. It reads nothing before the first key, so Canon's `{0x61,1}` handshake is not delayed.
Offline only: the ROMs are synthetic, and nothing here is evidence about the 30D bootloader.

## 4g. Bootloader facts from the physical 30D `[EXEC]` `[RE]`

The menu-launched fact probe read the 64 KiB window at `0xF87F0000` on 2026-12-01.
The vectors show the bootloader's linked base is `0xFFFF0000` and the reset vector targets
`0xFFFF0044`. The `0x0234` window shows a branch to `0x00800000`. Its caller and the
payload source are still unknown. The `0x2BA0` match for `0x00810000` is the immediate
operand of an `mvn`, so it does not identify the writer of the RAM boot-glue image.
The three autoload strings are present. The probe found no matching aligned absolute pointers
to them, so their callers and the card marker offsets need a complete ROM image. See the
bootloader fact probe entry in `VERIFICATION.md` for the photo locations and decoded words.

## 4p. The flasher's message task during a capture burst (R-61 review) `[RE]` `[EMU]`

Traced 2026-12-02 for the review of `7369929` (`docs/BOOTLOADER_CAPTURE_30D.md` Â§9), from the
decrypted 1.0.6 FIR. Items marked D are asserted on every run of `tools/bootcap_m1_review.py`.

- **Queue (D).** The error path makes the message task's queue with `CreateMessageQueue
  0x8C01A8(0x801284, 0x28)` and stores it at `0x1BDC` (`0x801348`â€“`0x80135C`, again at
  `0x8014F4`). The object is 0x34 bytes: `+0` type 4, `+4` name, `+0x8`/`+0x10` list heads,
  `+0x18` waiting-message count, `+0x1C` capacity, `+0x20` buffer, `+0x24`/`+0x28` write/read
  index (`0x8C023C`â€“`0x8C02A8`). `PostMessageQueue 0x8C0C4C` returns `0xD` when count ==
  capacity (`0x8C0CAC`), otherwise stores and counts up (`0x8C0CD8`â€“`0x8C0CE0`), and hands the
  message on at once if a receiver waits. `ReceiveMessageQueue 0x8C0568` counts down
  (`0x8C0614`â€“`0x8C0624`). Canon's own accessor `0x8C0DB4` checks type 4 and returns `+0x18`.
  `[EMU]`: Canon's create/post/accessor on the booted flasher kernel agree with this layout.
- **Who posts to it on the error path.** Startup `0x805944` (message 1, once, from
  `0x801558`); the MPU key callback `0x805D7C` (message 7); the MPU command handler `0x805EBC`
  (slot `0x4530`, SIO3 interrupt): `TERMINATE 0x5C` â†’ `0x805C14` (message 5) and `SHUT_DOWN
  0x52` â†’ `0x805CC8` (message 6). Both call `assert 0x8D286C` if the post fails (lines `0x73A`,
  `0x740`+). The handler acknowledges the MPU in the interrupt (`0x805F98` â†’ `0x8B9BC8` â†’
  `0x8B9EB8`). The other posters (`0x8059F8`, `0x805AAC`, `0x805B60`) are called only from the
  update item driver (`0x804964`, `0x804970`, `0x804BB8`, `0x804CA4`). No periodic poster.
- **Message-task cases.** 5 (`0x8063CC`) sends `COM_CMD_SHUT_DOWN 0x52` through `0x8B9B84`;
  6 (`0x8063F0`) runs the shutdown sequence, `0x88F8F4` and `0x8B9BC8`, and ends the task. The
  flasher's ICUâ†’MPU sends (`0x8B9B84`) are only at `0x8013B8` and in cases 1, 2 and 5.
- **Watchdog.** The main firmware's SelfReset `0xFFB289A0` clears bit 0 of `0xC0410008`, writes
  `0x70` to `0xC0410000` and sets its bit 0. Over the flasher (`0x800000`â€“`0x9049B0`) there is
  no literal in `0xC0410000`â€“`0xC0410FFF` and no `#0x410000` operand on a `0xC0000000` base (the
  three `add rX, rX, #0x410000` at `0x8E2560`, `0x8E29CC`, `0x8E3028` build errno values for
  `0x8F1804`). The flasher's `0xC0400000` uses (`0x800084`, `0x800278`â€“`0x8002A4`,
  `0x8D3008`â€“`0x8D3184`) are clock-controller words `+0`/`+4`/`+8`. No flasher code services a
  watchdog.
- **Flush.** The static call graph of `0x88F6D0` (direct calls, depth 6) contains no queue post.
  Its waits are the GUI mutexes `*0x9268`, `*0x926C`, `*0x9278` (given back on every exit),
  and, when bit 0 of `*(*0x108E0)` (`0xC0220038`) is clear, a GPIO sequence on `0xC0220104`â€“
  `0x10C` with a wait on `*0x4648`, which the timer callback `0x8BBA4C` gives (`0x8BDDA8`
  schedules it). The present path then runs in the caller.
- **Tasks.** `CreateTask 0x8C1F28` callers: Startup (`0x801140`, `0x19`), the message task
  (`0x801378`/`0x801524`, `0x19`), PowerMgr (`0x8D2DB8`, `0x20`, entry `0x8D2F30`) and the spawn
  wrapper `0x8CBFE8` (entry `0x8CC2F8`). With CtrlSrv (`0x870258`, `0x19`), none of PowerMgr,
  `0x8CC2F8` or CtrlSrv reaches GUI/display code (`0x88B000`â€“`0x891000`, `0x8A1000`â€“`0x8A2400`,
  `0x8BA800`â€“`0x8BC000`) by direct calls. This is a reachability heuristic; indirect calls are
  not followed.

## 4q. The 30D bootloader, traced from this body's image `[RE]` `[EMU]` (2026-12-02)

Source: the 64 KB window read on the camera (`docs/BOOTLOADER_CAPTURE_30D.md` Â§10, SHA-256
`8b0ec62dâ€¦1080e`). Every address below is re-derived by `tools/bootloader_check.py` (check in
brackets). The assessment is `docs/BOOTLOADER_ASSESSMENT_30D.md`.

- **Layout [BL2].**
  - Reset `0xFFFF0000` â†’ `0xFFFF0044`.
  - Stage 2 is copied by `0xFFFF0F9C` from ROM `+0x26F0` to `0x100000`â€“`0x10C3D4`, with bss
    to `0x141BB0`, and called with the mode in `r0`.
  - Banners at window `+0x3D4`/`+0x424`/`+0x448`: `<K234 Board>`, `Boot loader Ver 0.51`,
    `[K234-DD2 FROM-8M SDRAM-256M]`.
- **Reset set-up [BL12].** `0xFFFF0158` calls the PU set-up `0xFFFF1E04`:
  - c6 regions 0â€“5: `0x3F`, `0x3B`, `0xF8000035`, `0xC0000039`, `0xFF80002D`, `0x35`;
  - c2 = c3 = c2.1 = `0x30` (regions 4 and 5 cacheable/bufferable);
  - c5 = `0xFFF`;
  - c1 \|= `0xC001107D`.

  Then `0xFFFF015C`â€“`0xFFFF01B0` sets ITCM `c9,c1,1 = 6`, copies 16 vector words to 0,
  clears V, sets DTCM `c9,c1,0 = 0x40000006` and enables the DTCM.
- **Decision [BL3].** In order:
  1. `0xFFFF01B4`: `[0xC0410008] & 1` â†’ `0xFFFF0258` (`System reset by WDT`, modes 5 then 0,
     then the menu `0xFFFF02F0`).
  2. `0xFFFF01C8`: `[0xC0220080] & 1` â†’ factory program `0xFFFF15C8`.
  3. `0xFFFF01E0`: `[0xF8000004] == -1` â†’ IO init `0xFFFF0B4C` and mode 1.
  4. `0xFFFF01FC`: `[0xF8000008] != -1` â†’ the same.
  5. `0xFFFF020C`: `[0xF8000000] == -1` â†’ mode 5; else `mov pc, #0xFF810000` (`0xFFFF0220`).

  After mode 1, `r10 == 0` â†’ mode 6 (`0xFFFF0294`). Otherwise `0xFFFF0224` re-tests the RAM
  flag: `!= -1` â†’ `mov pc, #0x800000` (`0xFFFF0238`); else the marker test.
- **Stage 2 dispatcher `0x100000` [BL7].** Mode 1 (`0x100034`): CF power `0x101BE0`, then
  `BOOTDISK(1)` `0x101CC4`. Mode 5 (`0x1000D8`), mode 6 (`0x10027C`). Mode 0 and failures go
  to `FROMUTILITY` `0x1004B0` (UART). Modes 2â€“4 and 7â€“10 are not passed by stage 1.
- **Flag sector [BL6, BL7].**
  - `FLAG_READ` `0x103B40`, `FLAG_WRITE` `0x103A50`: `r0 = 0` covers `0xF8000000` (8
    halfwords); `r0 = 1` covers `0xF8002000` (64 halfwords).
  - The write sequence is: pre-call `0x101BAC`, sector erase `0x101740`, bypass on
    `0x1017CC`, program `0x1017BC` per halfword, bypass off `0x1017F4`, `0x101BD0`, then a
    verify compare.
  - Mode 5 runs `FLAG_READ(0)`, `str -1 â†’ +0xC`, `FLAG_WRITE(0)` at `0x1000E0`â€“`0x1000F8`,
    unconditionally.
- **Card check [BL4].** In `BOOTDISK` `0x101CC4`, the `EOS_DEVELOP` compare is at
  `0x101E48`. The marker offsets are FAT12/16 `0x2B`/`0x40` and FAT32 `0x47`/`0x5C`.
  Messages: `CF LOAD OK.`, `CF is not a startup disk.`, `CF LOAD NG. <<< ERRORNO=%x >>>`.
- **Loader `0x101FD8` (check_only, name, &entry) [BL5].**
  - A `.FIR` name ends in `F`,`I`,`R` (`0x102060`).
  - The board ID is `[0xF8002014]`; erased â†’ `0x234` (`0x102094`), then `| 0x80000000`, then
    compared with FIR word 0 (`0x1020A0`).
  - Decrypt `0x10139C(0x10800020, â€¦)`. Entry: FIR `0x10800030`, `AUTOEXEC.BIN` `0x00800000`.
  - RAM `0x1000`â€“`0xFFFFF` is zeroed. Whole-file reads go through `0x102160`, header reads
    through `0x10233C`.
- **Update mode [BL6].** `0x102408` builds the FIR directory (names `0x10700000`, flags
  `0x10780000`, count `0x10BD78`). Names are tried highest first (`0x100168`â€“`0x1001A8`); the
  ID-only load is at `0x1001D8`, the full load at `0x100214`. Screens go through
  `0x104064(0/1/2)`.
- **Jump [BL6, BL11].**
  - `0x10133C` prints `Now jump to %s!!`, then `0x10BBAC` runs: vectors copied to 0,
    `0x10BB78` clears V, `0x10BA4C` invalidates the I-cache, `0x10BA6C` invalidates the D-cache
    (no clean), `0x10BAD8`.
  - Then `0x10BBF8` executes `mov pc, r1` with `lr = 0x10BBE4`. On return, `0x10BB90` sets V
    and the message `Now returned from %s!!` is printed.
  - Mode 6 passes `"AUTOEXEC.BIN"` (`0x1003C8`).
- **Writes [BL7].** 21 write sinks. Stage 1 and modes 0, 1 and 6 reach none of them. Mode 5
  reaches only `FLAG_WRITE(0)`. Every `fopen` is mode 1, so the `fclose` write-back `0x108778`
  stays off. The 18 indirect calls reach only sprintf's callbacks `0x10AC74`/`0x10AC88`/
  `0x10AC90`. The menus `0xFFFF02F0` and `0x1004B0` read the UART before any write.
- **No MPU traffic [BL8].** SIO set-up `0x103014` is called for channels 0/1 only, and no
  constant falls in SIO3 `0xC0820300`â€“`0x3FF`.
- **Main firmware agreement [BL9].** `EnableBootDisk` `0xFF9373C8` stores `-1` and
  `DisableBootDisk` `0xFF9374AC` stores `0` at `0xF8000004`.
- **Not in this image.** The constant `0x00810000` (F9). Canon's FAT reader drives the CF
  controller's DMA (`0xC0500000`, `0xC0608000`), which is not emulated.

## 4r. D-FLAGS review, R-62 tears, and the runtime's entry state `[RE]` `[EMU]` (2026-12-02)

Review: `docs/DFLAGS_REVIEW_30D.md`. Checks named in brackets: `tools/dflags_check.py` (DF),
`tools/loader_contract_check.py` (LC). Bootloader addresses are on this body's image; main-firmware
addresses on 1.0.6 `item1_MAIN_FIRMWARE.bin` (`0eb3bf7fâ€¦88e3`). VxWorks names are inferred from
behaviour.

- **Flag write, bootloader [DF1, DF2].**
  - Mode 5 runs `0x1000E0` `FLAG_READ(0)`, then `0x1000EC` `str -1 â†’ +0xC`, then `0x1000F8`
    `FLAG_WRITE(0)`. The return value is unused at `0x1000FC`.
  - `FLAG_WRITE`: the count is set at `0x103A70` (`moveq r8, #8`, for `r0 = 0`). The erase is
    called at `0x103A7C` and its status is not read. The verify length at `0x103ACC` is
    `mov r2, r8` (8 bytes).
  - Commands: unlock `0x555`/`0x2AA`, then `0x80`/`0x30` sector erase, `0x20` bypass, `0xA0`
    program, `0x90`/`0x00` bypass reset.
- **Stage-1 order that makes the RAM-exec tear unrecoverable [DF3].** The card check runs, then
  the RAM-flag re-test `beq` at `0xFFFF0230`, then the RAM jump `0xFFFF0234`/`0x238`, and only
  after those the marker test `0xFFFF020C`. Update mode copies word 2 (a launch from
  `[+8] = 0` keeps 0).
- **Loader callers [DF6].** `0x101FD8` is called from `0x1001D8` (mode 5 ID check), `0x100214`
  (mode 5 load), `0x10029C` (mode 6, `"AUTOEXEC.BIN"` via `add r1, pc` at `0x100294`) and
  `0x10105C` (a mode stage 1 never passes).
- **Main-firmware cold path [LC2].** `0xFF810000` `mov r0, #2` â†’ `0xFF810054` (`r0 = 0xC0400000`,
  `[+8] = 0x430005`), then `0xFF810060` (`r0 = 0xC0000000`, `[+0x10] = 0xD9C50000`), then
  `sp = 0x1900`, `fp = 0`, then `0xFF81008C` (`r4 = r0`; DMA copy `0xFF8100BC(0xFFB58FD0,
  0x1900, 0x357C)`), then `usrInit 0xFF810B6C(r4 = 0xC0000000)`.
  - The DMA routine's only CP15 operation is `0xFF810138` `mcr p15, 0, r0, c15, c8, 2`
    (wait for interrupt).
  - `usrInit` stores the start type at `0x2AB20` (`0xFF810B94`; also `0xFF810EA8`). Its only
    reader is `0xFF8105A8` (`tst #2`; empty or `0xFF` bootline at `0x1000` â†’ `0xFF8105E4`).
- **The block `entry.S` transcribes.** `0xFF81017C`â€“`0xFF810254` has no branch or literal
  reference [LC2]. `sysToMonitor` `0xFF810408`:
  - calls `[vmLibInfo 0xEA40 + 0x14]` with `r0 = 0` (`0xFF810430` â†’ `0xFF810468`);
  - jumps to `0xFF810004` (formed at `0xFF810448`â€“`0xFF810450` when `[0xFF810000] = 0xE3A00002`
    and `[0xFF810008] = "Copy"`), otherwise `0xFF810000`.
- **mmuLib / cacheLib [LC3].**
  - `c1` writers (7): `0xFF810180` (`0x78`); `0xFFB2D244` (RMW `0xFFB2D228`, installed at
    `[0xE298]` by `0xFFB57024`); `0xFFB2D274` (`0xFFB2D250`, unreferenced); `0xFFB2FE84`
    (`bic 4`); `0xFFB2FF58` (`bic 0x1000`); `0xFFB30178` (`0xFFB3016C`: `orr #1`, the only PU
    setter); `0xFFB3018C` (`0xFFB30180`: `bic 5`, `bic 0x1000`).
  - `[0xE294] = 0xFFB2D214`, which is `mrc p15, 0, r0, c1, c0, 0; mov pc, lr` (the .data
    initial value, re-stored by `0xFFB57040`).
  - `mmuLibInit` `0xFFB56F5C`: runs once (`[0xEED0]`) and needs page size `0x1000`. It copies
    the mmu table `0xEDA0` â†’ `0x26C00`, then `0xFFB56FD8` calls `[0xE294]` and stores `c1 & 1`
    in `0x25334` (.bss).
  - Restore `0xFFB56BB0`â€“`0xFFB56BC8`: if `[0x25334]` â†’ `0xFFB3016C([0xEEBC])`. The disable
    side is at `0xFFB569E0`â€“`0xFFB56A10`.
  - `vmArchEnable` `0xFFB56E28` (`.data 0xEDAC` â†’ `0x26C0C`): TRUE â†’ `0xFFB56E78` `[0xE298]`
    and `0xFFB56E90` `0xFFB3016C`; FALSE â†’ `0xFFB56EC0` `0xFFB30180`. It stores the argument in
    `0x25334` (`0xFFB56EE8`).
  - `vmEnable` `0xFFB3E858` tail-calls `[0x26C0C]`. It is installed at `vmLibInfo+0x14` by
    `0xFFB3EC74` (literal `0xFFB3ECBC`). The only reader is `0xFF810458`.
  - `cacheEnable` `0xFFB58060` (literal `0xFFB582F8`): sets the shadow `0xEEBC` (`|0xC` data,
    `|0x1000` instruction). Then `0xFFB580BC` calls the PU test `0xFFB57B94` (`[0xE294]() & 1`);
    if it is zero, it skips to `0xFFB580EC`. Otherwise it sets `cacheDataEnabled 0xECCC = 1`,
    calls `0xFFB4AAE4`, and writes c1 through `[0xE298]` at `0xFFB580E8`.
- **Runtime at its `usrInit` clone [LC4].** `c1 = 0x78`, c9 regions `0x40000006`/`6`. The MMIO
  writes are the ROM's two, plus `0xC020000C`â€“`0xC020010C` (17 Ã— `-1`), plus `0xC0400004 |= 2`.
  `r0 = 2`, `sp = 0x18F8`. The clone is at `0x17F040`: 16 branches retargeted, changes at
  `0xFF810C0C` and `0xFF810C60`.
- **DTCM-window literals in the main image.** There are 23 (19 Ã— `0x40000000`, plus
  `0x40000BF0` at `0xFF8DBD9C`, `0x40000B00` at `0xFF8DBDC0`, `0x40000F0F` at `0xFF8EF94C` and
  `0x400000E0` at `0xFF90A1F4`). Their users were not traced.

## 4s. CF boot configuration reassessment: reconciled entry, fallback, R-62 exposure `[RE]` `[EMU]` (2026-12-02)

Branch `research/cf-boot-config-reassess`, from `cf7a033`. Full write-up in
`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md`. Everything here is offline.

**Stage 2's jump routine.** `0x10BBAC`, whose only caller is `0x10135C`. LC1 checks every
call and word.
- It copies 16 vector words from `[0x10BC04]` = `0xFFFF0000` to address 0.
- It then calls:
  - `0x10BB78`: clear V (`c1 &= ~0x2000`);
  - `0x10BA4C`: invalidate the I-cache (`c7, c5, 0`);
  - `0x10BA6C`: invalidate the D-cache with no clean (`c7, c6, 0`);
  - `0x10BAD8`: `c7, c10, 1` on address 0.
- It enters through `0x10BBF8` (`mov pc, r1`).
- On a return, `0x10BBE8` calls `0x10BB90`, which sets V. Nothing else calls it.

**Stage 2's cache library.** `c7` operations exist only here.

| Routine | Operation |
|---|---|
| `0x10BA60` | I line invalidate (`c7, c5, 1`) |
| `0x10BA80` | D line invalidate (`c7, c6, 1`) |
| `0x10BA8C` | D line clean (`c7, c10, 1`) |
| `0x10BA98` | clean and invalidate by index (`c7, c14, 2`): segment in bits 31:30, index `0`â€“`0xFE0` in steps of `0x20` |
| `0x10BACC` | line clean and invalidate (`c7, c14, 1`) |
| `0x10BAEC` | WFI (`c7, c0, 4`) |

Each address form does `bic #0x1F`, so lines are 32 bytes.

**The main image's c7 operations.** A scan over every `mcr p15, 0, Rd, c7, â€¦`:
- the library at `0xFFB2FE60`â€“`0xFFB2FF60`, with line clean `0xFFB2FE90`, drain `0xFFB2FE78`,
  and I-invalidate `0xFFB2FEE0`/`0xFFB2FF60`;
- `0xFFB299C0`;
- the unreferenced block's drain, I- and D-invalidate at `0xFF810188`â€“`0xFF810190`.

**Mode 1's end.** `0x101CA8` forms `0xC0220000` arithmetically and writes `[+0x84] = 0` and
`[+0x88] = 0x40`. Its callers are `0x100050`, `0x100224`, `0x100260` and `0x101098`.

**Stage 2's MMIO literals.**
- In `0xC020xxxx`/`0xC022xxxx`:
  - `0xC0201000` at `0x103C10`: the IRQ dispatcher `0x103BC8` reads the IRQ number there.
  - `0xC0203000` and `0xC022F000` at `0x107474`â€“`0x107478`: the CF driver's pool. `0x1073E4`
    writes `[0xC0203054] = 4`.
- The main image holds `0xC0203054` at `0xFFB63BFC`.
- Emulated modes 1 and 6, with CF and FAT stubbed, write only `0xC02200A0` (lamp `0x46`/`0x44`),
  `0xC0220084` and `0xC0220088` (LC6).

**Flash primitives that stay resident while an `AUTOEXEC.BIN` runs.**
- `0x1017CC` unlock-bypass on: `0xF8000AAA = 0xAA`, `0xF8000554 = 0x55`, `0xF8000AAA = 0x20`.
- `0x1017BC` bypass program: `[r0] = 0xA0`, then `[r0] = r1`, then the poll at `0x10162C`.
- `0x1017F4` bypass reset: `0x90`, `0`.
- Their use by an erase-free flag clear is a design only. The calling context, timing and the
  poll's exit are not traced.

**The reconciled runtime at its `usrInit` clone (LC4).**
- `c1 = 0xC005107D`, c9 `0x40000006`/`6`.
- MMIO: the ROM's two writes, in order. `r0 = 0xC0000000`, `sp = 0x18F8`.
- The clone is at `0x17EFE0`: 16 branches retargeted, with changes at `0xFF810C0C` and
  `0xFF810C60`.
- LC5: 135 lines cleaned, 2 I-invalidates, and the DMA target `[0x1900, 0xEEF0)` free of lines.

## 4t. Native startup runtime against Canon's stock environment `[RE]` `[EMU]` (2026-12-02)

Branch `review/native-startup-stock-env-6a2f`, from `f7e872d`. Full write-up in
`docs/NATIVE_STARTUP_REVIEW_30D.md` (defects D1â€“D5). Everything here is offline. Each address
below was re-read from the 1.0.6 main image or this body's bootloader window, and the image's
integrity gate or an emulated check re-reads it on every run.

**`CreateTask` `0xFFB171C0` results.** Failure returns odd codes: `0xFFB171F8` `mov r0, #3`
(bad priority or entry), `0xFFB1725C` `moveq r0, #5` (no 0x68-byte task object, after
`0xFFB17258` `subs r5, r0, #0`) and `0xFFB17320` `mov r0, #5` (not started). Success returns
the task object: `0xFFB17380` `mov r0, r5`. A scan of every `bl 0xFFB171C0` finds 7 callers that
test bit 0 of the result (`tst`/`ands rN, #1` within three words). `rc == 0` is never success.

**The root task.** `kernelInit` creates `tRootTask` (name literal `0xFFB31620`) through
`bl 0xFFB37DC8` at `0xFFB3B22C`, with `r2 = r8 = 0` (`0xFFB3B158` `mov r8, #0`) as its priority
and `r3 = 6` as its options. SL's `sl_root` runs as that task, above every Canon task.

**CF-lamp routines.** Both write bit 1 of `0xC02200A0` and take `r0` = hold.
- On `0xFFACD70C` (first word `mov r2, #0xA0`, `0xE3A020A0`); off `0xFFACD6D0`
  (`mov r1, #0xA0`, `0xE3A010A0`). Their literals `0xFFACD734` and `0xFFACD708` both name the
  hold word `0xD254`.
- With hold 1, "on" sets the hold word and "off" clears it. "Off" with hold 0 clears bit 1 only
  while the word is 0 (test `cmp r2, #0` at `0xFFACD6F4`).
- Wrappers: `0xFFACD7E8` (off, `mov r0, #0`) and `0xFFACD7F8` (on, `mov r0, #0`);
  `0xFFAD121C` and `0xFFAD1228` pass the caller's `r0`. Which callers pass 1 is not traced.

**Mode 1's exit against mode 6's entry.** Stage 2's mode 1 ends at `0x101CA8`
(`[0xC0220084] = 0`, `[0xC0220088] = 0x40`) before stage 1 jumps to `0xFF810000`. Mode 6 calls
`CF_POWER` `0x101BE0` (`0x46`, `0x48`) and jumps to the image without `0x101CA8`. Executed with
`CF_POWER` live (CF controller and FAT stubbed), stage 2 writes 5 registers. After the fix both
paths hold `[0x84] = 0`, `[0x88] = 0x40`, `[0xA0] = 0x44`, `[0xA4] = 0x44` and
`[0xC0400008] = 0x430005` at `usrInit` (LC7).

**Hook points the coexistence policy assumes.**
- Key filter: Canon's key callback `0xFF81DA68` (slot `0xB9A4`, RAM) runs in the MPU/SIO
  interrupt and tail-calls `0xFF81B5E4`. MainCtrl's MPU `0x72` send is `0xFF822FCC`â€“`0xFF822FE0`
  (`mov r0, #0x72`; `bl 0xFFA66A18`). The point after it is `0xFF822FE8` `bl 0xFF81B8A4`, whose
  class dispatch is a ROM jump table (`0xFF81B8FC` `ldrls pc, [pc, r3, lsl #2]`). The traced
  instructions from the send to the dispatch load no code pointer from RAM. The rest of the path
  is not traced.
- Power switch: the `0x5C` handler `0xFF824340` (`push {r4, r5, lr}`) runs in MainCtrl.
- Heap: `0xFFB17F1C` (returns `NULL` on failure).
These are the reachability classes of `docs/NATIVE_STARTUP_REVIEW_30D.md` Â§7 (R-78).

### 4u. R-78 normal-context coexistence on 30D 1.0.6 [RE][SRC][EMU]

The task-level CtrlSrv dispatch at `0xFF90F424` reads callback slot `0x13C4C`.
The stock installer at `0xFF90FB80` writes that slot. The observer preserves the
factory result (1), including Canon's command hold check, after the stock MPU
acknowledgement and JUMP event-to-command conversion. The IDLE path supplies
native show/delete (`0xFF930130`/`0xFF92F0DC`) and a background-window identity
(`0x1EA0`, callback `0xFF825D18`). Canon's general window constructor at
`0xFF92FD38` holds the window lock (`0xFF930AE0` checking `0x5C5C` != `GetTaskSelf`
`0xFFB1794C` then taking `[0x5C54]` via `0xFFB16944`, released via `0xFFB16B44`)
but allocates its 48-byte (`0x30`) record via `AllocateMemory` (`0xFFB1E6B0`),
which calls Canon's fatal handler `0xFFB1E270` on exhaustion while `0xFF92FDB0`
writes the record without a NULL check. `0xFFB1E6B0` itself wraps the underlying
application-heap allocator `0xFFB17F1C` (`SL_MM_FN_ALLOC` â†’ `0xFFB18524` over
partition `[0xDFA8]`), which returns `0` cleanly at `0xFFB18640` on exhaustion or
invalid partition and pairs directly with `DeleteWindow`'s free call
`0xFFB17F38` (`SL_MM_FN_FREE` â†’ `0xFFB186AC`). For the single supported shooting
stack shape (`HEAD == TAIL == background`, `layer == 0`, `deleting == 0`,
`previous == next == 0`), the guest locks the window list via `0xFF930AE0`,
allocates 48 bytes from `0xFFB17F1C`, rechecks stock eligibility and frees via
`0xFFB17F38` if cancelled, initializes the exact 48-byte stock layout with a
monotonic `user` request token, links ahead of `background`, and releases via
`0xFFB16B44`. The kernel event-flag getter `0xFFB151B8` samples Canon's capture
bits without a second waiter. The storage-free panel polls the shutdown state and
does not call into MainCtrl's shutdown handler. The full ABI and ROM traces are
in `docs/R78_COEXISTENCE_30D.md`.

### 4v. R-78 concurrency/stack traces & stage-2 NOR flash primitive ABI `[RE]` `[EMU]` (2026-12-02)

Traced from the pinned EOS 30D 1.0.6 `MAIN_FIRMWARE` (`0eb3bf7f...88e3`) and this body's
64 KiB bootloader window (`8b0ec62d...1080e`, stage 2 copied from ROM+`0x26F0` to RAM
`0x100000..0x10C3D4`):

**Window-manager lock & TOCTOU semantics (`MAIN_FIRMWARE`).**
- `DeleteWindow` (`0xFF92F0DC`) takes `LOCK_WINDOWS` (`0xFF930AE0` â†’ `[0x5C54]`), checks
  only `record->tag == [0x5C50]` (no callback, user-token, or list-membership check),
  sets `draw = 0xFF930E18` (`mov pc, lr`; *corrected 2026-12-02*: not `0xFF92F1BC`, which is
  the identical `mov pc, lr` the guest installs) and `deleting = 1`, invokes Canon's
  repaint helper `0xFF92F8CC(win, win->prev, x, y, w, h)` while holding the lock, unlinks,
  gives `[0x5C54]` via `0xFFB16B44`, zeroes `tag`, and calls `SL_MM_FN_FREE (0xFFB17F38)`.
  Calling `DeleteWindow` after a separate `owns_linked_window()` check therefore has a
  recycled-address TOCTOU hazard; `runtime/sl_r78_30d.c` eliminates it by performing
  ownership verification (`manager_alive`, `capture_idle`, `guest_window_matches`,
  doubly-linked consistency), repaint (`0xFF92F8CC`), and IRQ-masked unlink under a single
  `LOCK_WINDOWS` acquisition (`destroy_panel`), and similarly combines allocation,
  IRQ-masked publication, and initial repaint (`0xFF92F8CC`) under one `LOCK_WINDOWS`
  acquisition (`open_panel`, replacing `create_panel` + `ShowWindow 0xFF930130`).

**Canon 1.0.6 normal-operation task stack sizes (`CreateTask` callers).**
- `tRootTask` (`usrRoot`): 16,384 B (`0x4000`, prio 0)
- `Startup` (`0xFF811328`): 8,192 B (`0x2000`, prio 25)
- `MainCtrl` (`0xFF81B3A8`): 16,384 B (`0x4000`, prio 21)
- `CtrlSrv` (`0xFF90F978` via wrapper `0xFFB1E3B0`): 16,384 B (`0x4000`)
- `GuiMainTask` (`0xFF82ADE8`): 8,192 B (`0x2000`, prio 24)
- `SilverLantern` (`sl_task`): 4,096 B (`0x1000`, prio 30; 4,084 B usable above VxWorks 12 B task-name slot)

**Bootloader stage-2 NOR flash primitive ABI (`30D_F87F0000_64K.bin`, closing Â§5 thread).**
- `0x101BAC` (`w0 = 0xE3A00103`): `flash_write_enable(void)` â€” sets `[0xC0000000] |= 0x01000000`
  and `[0xC0000010] = 0xD9C50000`. Must be called before `0x1017CC`/`0x1017BC`!
- `0x101BD0` (`w0 = 0xE3A01000`): `flash_write_disable(void)` â€” writes `[0xC0000010] = 0`.
- `0x101740` (`w0 = 0xE92D4010`): `flash_erase_sector(uint32_t addr)` â€” AMD/JEDEC sector erase.
- `0x1017CC` (`w0 = 0xE3A0033E`): `flash_bypass_on(void)` â€” `0x555=AA`, `0x2AA=55`, `0x555=20`.
- `0x1017BC` (`w0 = 0xE3A020A0`): `flash_bypass_prog(uint32_t addr, uint32_t u16) -> int` â€”
  `strh 0xA0, [r0]; strh r1, [r0]; b 0x10162C`.
- `0x1017F4` (`w0 = 0xE3A0033E`): `flash_bypass_off(void)` â€” `[0xF8000000] = 0x90`, `0x00`.
- `0x10162C` (`w0 = 0xE92D41F0`): `flash_poll(uint32_t addr, uint32_t expected_u16) -> int` â€”
  polls DQ7 (`& 0x80`); if DQ5 (`& 0x20`) sets, re-reads DQ7 once and returns `0` (complete)
  or `1` (DQ5 hardware timeout). No software timeout; emits a UART spinner every `0x100000`
  polls via `0x107700`.
- `0x103A50` (`w0 = 0xE92D41F0`, `FLAG_WRITE`) brackets `0x101BAC`..`0x101BD0` around
  erase + bypass + 8x `0x1017BC` + `0x1017F4`; `0x103B40` (`w0 = 0xE52DE004`, `FLAG_READ`)
  copies 16 bytes from `0xF8000000`.
- Stage 2 mode 6 loads `AUTOEXEC.BIN` via the DIGIC II uncached SDRAM alias `0x10800000`
  (`BL12`) and enters `0x00800000` with its DTCM stack at `sp = 0x40000E28` (`recovery_payloads_check.py`).
- Full specification and NOR tear verification: `docs/RECOVERY_PAYLOADS_30D.md`.

### 4w. Independent qualification review of `96176b6` `[RE]` `[EMU]` (2026-12-02)

Read from the same pinned images. Branch `review/r78-offline-qual-11aa`. Details are in
`docs/R78_COEXISTENCE_30D.md` and `docs/RECOVERY_PAYLOADS_30D.md` Â§8.

**Window manager (`MAIN_FIRMWARE`).**
- *Lock entry.* `LOCK_WINDOWS` `0xFF930AE0` returns `0xD` without taking the lock when the caller
  is the current draw task (`[0x5C5C] == GetTaskSelf()`). Otherwise it calls `0xFFB16944([0x5C54], 0)`
  and returns 0, or `0x17` if the take fails.
- *Repaint.* `0xFF92F8CC(win, prev, x, y, w, h)`, called with `prev == 0`, treats a
  non-deleting window that covers the rect as opaque: it skips the windows below
  (`0xFF92F760` recursion). It then walks `->prev` upward
  and, for each intersecting window, calls `0xFF9309BC` in the caller's task.
- *Per-window draw.* `0xFF9309BC` stores `[0x5C58] = win` and `[0x5C5C] = GetTaskSelf()`. It
  calls `0xFF928A3C`, which acquires the context `[0x5C34]`, sets the clip and releases it. It
  calls `win->draw(win, user, x, y, w, h)` and then `0xFF928AE0`, which acquires, resets the clip
  and releases. Finally it writes 7 to both words.
- *Consequences.* Draw callbacks run synchronously under the caller's window lock, with no
  context semaphore held. The guest's `draw_panel` runs in `sl_task` during `open_panel`.
  Emulation shows entry from `0xFF930AAC` at 156 B of `sl_task` stack.
- *Create and show.* `CreateWindow` `0xFF92FD38` allocates with the fatal `AllocateMemory`
  `0xFFB1E6B0` under the lock. It fills the same 12 words as the guest, with `visible = 0`, and
  inserts above the first window whose layer is not 1. `ShowWindow` `0xFF930130` sets
  `visible = 1` and calls `0xFF92F8CC(win, win->prev, â€¦)` under the lock.
- *Verdict.* `open_panel` and `destroy_panel` reproduce these sequences with stricter ownership
  checks. Lock order is window â†’ heap â†’ context in both Canon and the guest.

**Bootloader watchdog.** `0xC0410000` occurs once in the 64 KiB window, as the literal at
`0xFFFF0510`. Its only user is stage 1's WDT-reset test at `0xFFFF01B4` (`[+8] & 1`). Neither
stage 1 nor stage 2 arms the watchdog. A recovery image halted in `b .` therefore stays halted
rather than resetting into update mode and its sector-0 rewrite. Not yet observed on the body.

**RAM-exec repair target (defect, corrected).**
- An erase-phase tear leaves words 0â€“2 indeterminate (DF3). Canon's flasher keeps the marker
  armed while main firmware is written (Â§4d), so the repair cannot tell a healthy body from one
  whose official update was interrupted.
- The `96176b6` target `{0, 0, -1, -1}` reaches `0xFF810000` on every power-on with 0 card reads
  (BL3). RP4 reproduces this with Canon's `FLAG_WRITE` tears from marker-armed pre-states.
- The corrected target `{0, -1, -1, -1}` keeps the card check, and `clear_bootflag` (0 erases)
  then reaches stock.

### 4x. The UART menus where a flag-set, image-less card power-on waits (Q1) `[RE]` `[EMU]` (2026-12-02)

Traced from this body's 64 KiB window (`8b0ec62dâ€¦1080e`). Emulated by
`tools/q1_readiness_check.py` QR3â€“QR5. Record: `docs/Q1_DFLAGS0_READINESS_30D.md` Â§6.

| Address | Fact |
|---|---|
| `0x1004B0` | `FROMUTILITY MENU Ver 0.51` loop; menu text at `0x1005D0`â€“`0x100824` (`0.`â€“`5.`, `7.`â€“`9.`, `A.`â€“`D.`, `Z.`; `invalid input`) |
| `0x10056C` | `bl 0x107558(sp+0xC0, 0x80)`: line read. `0x107558` takes bytes from `0x107508` (RX-ready poll `[0xC0800014]` bit 0, data `[0xC0800004]`) until CR or LF; BS (`0x08`) deletes |
| `0x100570`â€“`0x10057C` | `ldrb r0,[sp,#0xC1]; cmp r0,#0; addne â€¦; bne 0x10108C`: a line longer than one character is not dispatched |
| `0x100588`â€“`0x1005C4` | dispatch: `A`/`a` â†’ `0x101024`; `0`â€“`9` jump table at `0x1005A4` (`6` â†’ invalid); `B`â€“`D`/`b`â€“`d` â†’ `0x10096C`; `Z`/`z` â†’ `0x100874` |
| `0x10096C` â†’ `0x1011D8` | flag commands: `FLAG_READ(0)`, then the prompt `Is flg written(Y=ONâ€¦/N=OFFâ€¦)? :` (`0x100BCC` for `B`/`D`: ON = `-1`; `0x100C04` for `C`: ON = `0`), then a line read. `B`: `Y`/`y` stores `-1` (`0x1009B8`), `N`/`n` stores `0`. `C`: `Y`/`y` stores `0` into RAM-exec (`0x100A1C`, the R-62 dead end), `N`/`n` stores `-1`. Any other answer keeps the value read. `0x100AAC` then calls `FLAG_WRITE(0)` (sector-0 erase and program) in every case |
| `0x100B44` | `3`: `You chose the Erase all sectors.`, prompt `May I erase(Y/N)? :` (`0x100C50`); only `Y`/`y` reaches `0x101BAC` (write enable) and `0x1016D0` (chip erase) |
| `0x1010C4` | `9`: CF power, then a `Y`/`y` prompt, then `BOOTDISK(0)` (`0x101CC4`): writes the markers to the VBR |
| `0x100874` | `Z`: reads `BIND.BIN`, `BRDCHECK.BIN`, `FLASH.BIN` (`0x102160`) and erases or programs only once a read succeeds |
| `0xFFFF02F0` | stage 1 `COMMAND MENU` (reached by `0`): `0xFFFF1F70` reads a word into `0x40000024`. `0xFFFF1140` upper-cases it through the 128-entry table at `0xFFFF135D` (bytes â‰¥ `0x80` index past it into code and literals). `0xFFFF1270` then matches it as a prefix of `WRITE` (`0xFFFF1518`), `READ` (`0xFFFF1478`), `FACTADJ` (`0xFFFF15C8`), `FROMUTILITY` and `TORNADO` (`0xFFFF124C`: `mov pc, 0xFF800000` unless `[0x4000001C] = 1`), in that order. Next it compares the name at the start of each 64 KiB flash block, `0xFFFE0000` down to `0xFF800000`; a match calls `block + 0x10`. In 1.0.6, blocks `0xFFA30000` and `0xFFAB0000` start with `C` and `X` |

- Strings: the window holds no `SYSTEM`, `DCIM`, `MISC` or `EOS_DIGITAL`. The read-back rule's
  allowed root entries cannot come from the bootloader.
- Menu items (`0x100608`â€“`0x1007DC`):
  - `0` exit;
  - `1` ROM display;
  - `2` sector erase;
  - `3` all sectors;
  - `4` TORNADO/command area;
  - `5` program area `0xF8010000`â€“`0xF862FFFF`;
  - `7` write from CF;
  - `8` write from DRAM;
  - `9` VBR markers;
  - `A` exec from CF;
  - `B`/`C`/`D` boot, RAM-exec and update flags;
  - `Z` bind/brdchk/flash `.bin`.
- Emulated (QR4, modelled UART, Canon's code otherwise unmodified, 1.0.6 main firmware in the
  program area):
  - No single input line (510) makes a flash bus write or a card write, reaches a
    `bootloader_check.sinks` site, or leaves the menu.
  - A rejected line leaves the prompt state identical, apart from the line buffer. Only `1`
    changes it.
  - Two lines:
    - `B`/`C`/`D` (either case) write sector 0 after **any** second line (255/255). The
      shortest write-capable input is 3 bytes.
    - `3`/`4`/`5`/`9` write only after `Y`/`y`.
    - `0` leaves the menu after 127 of the 255 second lines: `F` to factory, `T` to TORNADO,
      `C`/`X` to block calls (either case), and 119 of the 128 bytes â‰¥ `0x80`.
    - `1`, `2`, `7`, `8` and `0`/`W`, `0`/`R` wait for a third line (not enumerated).
  - A line also ends unterminated at 127 bytes. Counts are in
    `docs/Q1_DFLAGS0_READINESS_30D.md` Â§9.

### 4y. The Q2 enabler: Canon's MTD path and block RMW in the flasher `[RE]` `[EMU]` (2026-12-02)

Read from Canon's 1.0.6 flasher. `tools/bootflag_fir.py` EN2 re-reads all of it on every run,
with a control. Design and results: `docs/Q2_BOOTFLAG_ENABLER_30D.md`.

- **Entry and write gate.** `0x800030` sets `r0 = 2` and branches to `0x800084`, which stores
  `0x00430005` to `[0xC0400008]` (literals `0x8000B0`/`0x8000B4`) and the flash key `0xD9C50000` (literal `0x8000B8`) to
  `[0xC0000010]` (`0x800090`â€“`0x800098`). Stage 2's `FLASH_EN` leaves bit 24 of `[0xC0000000]`
  set, so the gate is open for the flasher's whole session.
- **MTD on the error path.** `0x801150` (the root task body) calls `0x8D2928(0xF8000000)` at
  `0x80117C`; the driver's name string `mbm29dl64df` sits at `0x8D2903`. From `0x801180` to the
  FIR check (`0x801248` â†’ `0x8012B4` â†’ `0x801624`) there are only unconditional calls and moves.
  The MTD is therefore installed whenever the error dialog is reached. The heap is
  `0x8C2BEC(0x1000000, 0x8000000)` at `0x801104`; the RMW buffer is used through the uncached
  alias `|0x10000000`.
- **Block RMW `0x8022A8(addr, value)`.** It runs:
  - `0x8CD080(addr)`: the device handle; 0 means none.
  - `0x8CCF50(dev, &base, &table)`: the base and the `{offset, size}` table, walked until the
    block holds `addr`. For `0xF8000000` the table starts `{0, 0x2000}, {0x2000, 0x2000}, â€¦`.
  - `0x8D2AB4`: allocates the block size; rc 5 on failure.
  - `0x8F4778`: copies the block.
  - Stores the word (`0x802390`).
  - `0x8CCDE0`: erase; on success, `0x8CCCDC`: program.
  - `0x8D2AE0`: free; returns rc.

  Under the NOR model, Canon's driver erases once and programs all 4096 halfwords in address
  order. It returns `0x1B` on a DQ5 timeout or a failed program, and stops at the first
  failure (`[EMU]`).
- **Canon's own use.** Message-task case 2 does the following:
  - `0x806330` sends `{0x61,2}`;
  - `0x806360` calls `0x8022A8(0xF8000000, -1)` (arms the marker);
  - `0x8042C8` runs the update;
  - on success, `0x806390` calls `0x8022A8(0xF8000000, 0)`;
  - `0x806398` sends `{0x61,3}`.

  The enabler makes the same call on word 1 from the same task, without the MPU bracket (R-80).
- **Stack.** On the message task's own 4 KB stack, as created by Canon's `CreateTask`, the
  write peaks at 332 B. The blob adds 40 B over Canon's case-2 call depth (`[EMU]`).

### 4z. Q5 JUMP-panel no-open root cause: `0x8E78`, `CaptureEventFlag`, and IDLE rear-LCD power `[RE]` `[EMU]` (2026-12-03)

Traced from `item1_MAIN_FIRMWARE.bin` (`0eb3bf7fâ€¦88e3`) after the Q5 hardware run (`r78.bin`
`e345096câ€¦cec9`) booted cleanly and ran all stock functions (including MENU JUMP) without ever
opening the Silver Lantern status panel:

1. **Inverted `0x8E78` polarity (`[DISPPOW] DisableTurnOnDisplay` / `EnableTurnOnDisplay`):**
   - `0xFF8496F4` logs `"[DISPPOW] DisableTurnOnDisplay"`, calls `0xFFA14C14` (`[0x8E78] = 1`),
     clears bits 2 and 0 (`4`, `1`) and sets bit 1 (`2`) on `TurnDisplayEventFlag` (`[0x1175C]`),
     forcing the rear LCD off during capture.
   - `0xFF849740` logs `"[DISPPOW] EnableTurnOnDisplay"`, calls `0xFFA14C30` (`[0x8E78] = 0`),
     clears bit 1 (`2`) and sets bit 2 (`4`) on `[0x1175C]`, re-enabling the rear LCD.
   - Q5 checked `WORD(0x8E78) == 1 && WORD(0x8D68) == 1`, which are mutually exclusive in normal
     operation. Q5b checks `WORD(0x8E78) == 0` (`LCD_DISABLED == 0`).
2. **Inverted `CaptureEventFlag` (`0x286E0`) polarity (`SCap_Power` `0xFF8164B0`):**
   - `0xFF816A08` creates `CaptureEventFlag` with initial bits `0x10C` (bits 3|2 idle, bits 1|0 clear).
   - `SCap_Power` (`0xFF8164B0`) calls `WaitEventFlag(0x01)` (bit 0 = capture start â†’ sensor ON
     via `0xFFB0ECEC`), then `WaitEventFlag(0x0E)` (bits 3|2|1 = capture finished â†’ sensor OFF
     via `0xFFB0ED0C`).
   - `0xFF816B70` (called via `0xFF81168C` on MPU `0x82`, exposure start) clears bit 1 and sets
     bit 0 (`0x10D` = **capture active**).
   - `0xFF816B98` (capture end at `0xFF81230C`/`0xFF822164`/`0xFF822488`) clears bit 0 and sets
     bit 1 (`0x10E` = **capture idle**).
   - Q5 required `(bits & 0x0F) == 0x0D` (active capture only). Q5b checks `(bits & 0x0D) == 0x0C`,
     matching both cold-boot idle (`0x10C`) and post-capture idle (`0x10E`) while rejecting active
     capture (`0x10D`) and active workers (bits 2/3 cleared).
3. **Rear LCD asleep in IDLE shooting mode (`GUI_MODE == 0`):**
   - `start IDLE mode` (`0xFF824D64`) and `changeMode(0)` (`0xFF825A24`) call `RequestTurnOffDisplay`
     (`0xFF8497E4`, first word `0xE92D4010`: clears bit 0, sets bit 1 on `[0x1175C]` â†’ `TurnDisplayTask`
     at `0xFF8498A4` runs `0xFFA14200` â†’ `[0x8D68] = 0`).
   - `start MENU mode` (`0xFF824DAC`) and `start INFO mode` (`0xFF824DE8`) call `RequestTurnOnDisplay`
     (`0xFF8497BC`, first word `0xE92D4010`: clears bit 1, sets bit 0 on `[0x1175C]` â†’ `TurnDisplayTask`
     waits on `0x25 = 0x20|0x04|0x01` â†’ runs `TurnOnDisplay_impl` `0xFFA13FDC` â†’ `[0x8D68] = 1`).
   - Verified `0x5C74` (`GUI_SUSPENDED`) and `0x5C6C` (blit-suspend checked by `REPAINT_HELPER` at
     `0xFF92F9E8` before calling `[0x5C64]` to flush backbuffer `[0x5C34]` to frontbuffer `[0x5C30]`):
     `changeMode` sets both to `1` on mode exit (`0xFF8259B0`/`0xFF8259B4`), and `IDLEHandler`
     `GOT_TOP_OF_CONTROL` (`0xFF824BAC`) clears both back to `0` (`0xFF824BDC` `0xFF9307F8`,
     `0xFF824BE0` `0xFF93075C`), so `REPAINT_HELPER` blits to the visible LCD once `LCD_ON == 1`.
   - Q5b allows IDLE observer install and JUMP while `LCD_ON == 0 && LCD_DISABLED == 0`, wakes the
     rear LCD from `sl_task` via `0xFF8497BC` with a 15-poll (1.5 s) timeout before `open_panel()`,
     still requires `LCD_ON == 1 && LCD_DISABLED == 0` in `open_panel()` and `may_draw()`, and
     returns the LCD to sleep via `0xFF8497E4` only on clean IDLE close (never after MENU/INFO/PLAY/capture).

### 4aa. Q5b no-open root cause: half-height window space, 720Ã—240 surfaces, palette opacity `[RE]` `[EMU]` (2026-12-03)

The Q5b card (`r78_q5b.bin` `25ffc146â€¦6e8b`) also booted stock on the camera without the
panel (user report, 2026-12-03). Re-traced from `item1_MAIN_FIRMWARE.bin` (`0eb3bf7fâ€¦88e3`);
every finding below is executed by Canon's own code in `tools/r78_check.py`
(`canon_gui_geometry`).

1. **`[0x5C2C]` is 1 for the whole session.** Its only store is `0xFF929220` inside the
   setter `0xFF92921C` (`str r0, [0x5C2C]; mov pc, lr`). The setter's only caller is GUI
   init: `0xFF8250A0` `mov r0, #1` â€¦ `0xFF8250B4` `bl 0xFF92921C` (`0xEB041058`). Q5b's
   `eligible_stack()` refused any non-zero value, so on the camera the observer was never
   installed and JUMP stayed Canon's.
2. **Window space is 720Ã—480 over 720Ã—240 surfaces.**
   - Display device `0xFFA11C90`: `0xFFA11CC8` `mov r3, #0x2D0` (720) and `0xFFA11CCC`
     `mov r2, #0xF0` (240) are stored as width/stride/rows; the buffer is
     `0xFFB28BE8(0x15184)` and is cleared for `0x15184` bytes.
   - `0xFFB28BE8` returns `(p | 0x10000000) + 0x40`, the uncached SDRAM alias.
   - Front surface `0xFF925E7C`: context `+4 = 720`, `+8 = 720`, `+0xC = 240`,
     `+0x10 = buffer`, stored at `[0x5C1C]` (and `[0x5C20]`/`[0x5C24]` = 720/240), then
     `0xFFA11D38(buffer)` publishes it as the scan-out pointer `[0x1B900]`
     (`0xFFA11D7C`, the only writer). GUI init `0xFF92EDD4` sets `[0x5C30]` from
     `0xFF928760` (`= [0x5C1C]`).
   - `0xFF92870C` reads the front context's width and rows and doubles the rows when
     `[0x5C2C]` is set; GUI init passes the result (720, 480) to `0xFF925F88`, which builds
     the back context `[0x5C34]`: `+4 = w + 1 = 721`, `+8 = 720`, `+0xC = (480 + 1) >> 1 = 240`,
     a buffer of `240 * ((721) >> 1) = 86,400` bytes (360 per row) from `0xFFB28BE8`.
   - Canon's IDLE background (`0xFF8251F0`) is `CreateWindow(0, 0, 720, 240 << [0x5C2C])`,
     i.e. 720Ã—480. Canon's fill `0xFF926070` maps window space to buffer rows with
     `y' = y >> 1`, `h' = (h + (y & 1)) >> 1` (`0xFF926098`â€“`0xFF9260A8`).
   - Q5b required a 320/320/240 context and wrote 160-byte rows, so even with item 1 fixed
     its `draw_panel` would have refused every draw.
3. **The palette flag byte is an opacity level.** The encoder `0xFFA112F8` compares the
   flag: `<= 0x3F` takes a separate path (`0xFFA11328` `cmp r4, #0x3F`, code `0xFC0000`,
   transparent), then `<= 0x9F`, `<= 0xCF`, `<= 0xEF` and `> 0xEF` select levels 0â€“3. Q5b
   accepted flag 0 entries as ink, so it could paint with a transparent index.
4. **Prefilter and redraw state.** The CtrlSrv prefilter slot `0x13C4C` is called for every
   dequeued message (`0xFF90F428`â€“`0xFF90F438`, `r0 = [msg]`, `r1 = [msg + 8]`); the setter
   `0xFF90FB80` has no Canon callers and `0xFF90FC4C`â€“`0xFF90FC7C` only installs the factory
   `0xFF90FE94`. `[0x5C74]`/`[0x5C6C]` are set by `changeMode` and cleared by
   `GOT_TOP_OF_CONTROL` (Â§4z); boot `.data` starts them at 0, so they are expected to be 0 on
   the stable shooting screen. This is the one item Q5c reports rather than assumes.

Q5c (`runtime/sl_r78_30d.c`) accepts `[0x5C2C] <= 1` and uses it as the window/buffer
shift, requires the Canon 721/720/240 back context, paints 360-byte rows, places the panel at
window (72, 192, 576, 44) = buffer rows 96â€“117, and picks ink from top-level opaque entries.
It also draws a three-line diagnostic strip into the scan-out buffer while the LCD is lit
(`docs/Q5C_LIVE_DIAGNOSTIC_30D.md`), so the next hardware run reports the guard state
instead of failing silently. Two of the facts above (`0xFF8250B4`, `0xFFA11CC8`) join the
ROM fingerprint (20 words).

### 4ab. Q6 interactive menu: CtrlSrv controller stack, offset-128 YUV palette encoding, and live app-heap free RAM (2026-12-03, `[RE]` `[EMU]`)

Following the Q5c physical run (`IMG_6061`â€“`IMG_6063`, `[EXEC]` `[FEAT]`), three additional
30D 1.0.6 ROM mechanisms were traced on `item1_MAIN_FIRMWARE.bin` (`0eb3bf7fâ€¦88e3`) for Q6:

1. **Why Q5c rendered neon green after INFO mode (`0xFFA114AC` â†’ `0xFFA112F8`, `R-26`):**
   - `0xFFA114D0` loads literal `0x1B908` (`LIVE_YUV_PALETTE`, 16 Ã— 4-byte entries `{alpha, Y, U, V}`).
   - `0xFFA114F4`â€“`0xFFA11510` reads `U = byte[2]` and `V = byte[3]` as **unsigned offset-128**
     bytes and subtracts `0x80` (`sub r2, r2, #0x80`; `sub r3, r3, #0x80`), sign-extending to
     `int8_t` before calling encoder `0xFFA112F8(alpha, Y, U_signed, V_signed)`.
   - Neutral greys/black/white therefore have `U â‰ˆ 0x80, V â‰ˆ 0x80` (`|U-0x80| + |V-0x80| <= 24`),
     whereas an entry with `U = 0x00, V = 0x00` encodes `U = -128, V = -128` (**bright neon green**).
     Because Q5c picked only the lowest `Y` without filtering chroma, INFO mode's low-Y green/zero-UV
     entry beat neutral charcoal. Q6's `visible_inks()` prioritizes top-level (`> 0xEF`) neutral
     entries (`|U-0x80| + |V-0x80| <= 24`), falling back cleanly only if fewer than two exist.
2. **Modal `CtrlSrv` controller stack (`0xFF90ECA4`, `[0x5958]`, `[0x5950]`):**
   - `0xFF90ECA4` (`DISPATCH_CTRL`, word 0 `0xE92D47F0`) walks the singly-linked controller list
     headed at `[0x5958]` (`CTRL_HEAD`; 16-byte nodes `{handler, priv, next, gen}`, current node
     at `[0x5954]`, generation at `[0x595C]`) under recursive semaphore `[0x5950]` (`TAKE_RECURSIVE`
     `0xFFB162E0`, `GIVE_RECURSIVE` `0xFFB16408`).
   - A controller callback `int handler(priv, cmd, a1, a2)` that returns **`0`** consumes the
     command and stops the walk (so Canon's `IDLEHandler` at `0xFF8249E8` never sees it); returning
     **`1`** (`0xFF90ED68: cmp r0, #1`) passes it through to the next controller.
   - `MainCtrl` key dispatch (`0xFF81B968`â€“`0xFF81BA88`): dials `0xA9`/`0xAA` (`0x82B`/`0x82C`),
     `MENU` (`0x80F`), `INFO.` (`0x829`), `JUMP` (`0x810`), and `PLAY` (`0x10000000`) are emitted
     unconditionally in IDLE; `SET` (`0xA6`, `0xFF81BA44`) emits `0x812` only when `[0x1C7C]` is 2
     or 5, and `0x10000034` (`ev 0x3A`) in IDLE when `[0x265E0] <= 6 && [0x265E0 + 0x94] == 2`
     (C.Fn-01 `SET button func = Change quality`).
3. **Live Canon app-heap free-bytes readout (`[0xDFA8] + 0x20`, `R-28`):**
   - `0xFFB17F1C` reads the active app-heap partition pointer from `[0xDFA8]`; its live free byte
     count sits at offset `+0x20`. Q6's `SYS` tab displays `HEAP <8-hex> KB:<4-hex>` read-only.
4. **ARMv5TE ARM/Thumb ROM boundary (`payload/r78/build.sh`):**
   - Pure-C UI and validation helpers compile as ARMv5TE Thumb (`-mthumb-interwork -Wl,--use-blx`)
     to keep the 4-tab menu inside the 8 KiB reserve (`7,968 B / 8,192 B` in Q6; `8,136 B / 8,192 B`
     in Q6b), while every Canon entry point and every ROM-calling wrapper stays ARM with
     `no-optimize-sibling-calls` so Canon ROM routines (including `mov pc, lr` leaf returns)
     never observe a Thumb `lr`. Enforced by an automated disassembly gate in `payload/r78/build.sh`
     + control `arm_rom_boundary_gate`.
5. **Q6 hardware feedback â†’ Q6b `MENU`+`DELETE` entry and half-shutter `0x286C0` (`[EXEC]` + `[RE]`):**
   - On Q6 hardware (`27bc552`), the 4-tab UI, INFO tab switching (`0x829`), `MENU` clean close
     (`0x80F`), and `PLAY` handoff (`0x10000000`) all worked, while wheel/dial, `SET`, and
     half-shutter did not act in shooting IDLE (`GUI_MODE == 0`).
   - **MPU dial/SET ownership (`0xFF81CB20` â†’ `0xFF93557C`):** `0xFF81CB20` (`[0x1E9C]` GUI mode
     callback) sets `[0x1C7C] = 0` in IDLE (`GUI_MODE == 0`) and `[0x1C7C] = 2` in `MENU`
     (`GUI_MODE == 2`) / `PLAY` (`GUI_MODE == 1`) while reporting `GUI_MODE` to the MPU via
     `0xFF93557C`. In IDLE, the MPU retains both dials for exposure and `0xFF81BA44` drops `SET`;
     in Canon `MENU` (`GUI_MODE == 2`), Canon itself unlocks dials (`0x82B`/`0x82C`), `SET`
     (`0x812`), and `DELETE` (`0xA5` â†’ `0x10000001`, `0xFF81BA28`).
   - **Canon `MENU` ignores `DELETE` (`0xFF850C60` â†’ `0xFF85123C`):** `0xFF850C60` (`cmp r4, #0x10000001`)
     branches to `0xFF85123C: mov r0, #0; b 0xFF8514B8` â€” a pure no-op inside Canon Menu. Q6b
     therefore triggers on `DELETE` (`0x10000001`) in `GUI_MODE == 2` (leaving `JUMP` to Canon's
     Menu tabs and `DELETE` to Canon's Playback photo-delete) while preserving `JUMP` in IDLE,
     with zero custom MPU messages (`R-20` clean).
   - **Half-shutter `SW1` (`0x286C0`):** `MainCtrl` type-2 handlers `0xFF822F30` (`0xAB`),
     `0xFF822F14` (`0xAF`), and `0xFF822F54` (`0xAE`) set bits `0..2` (`0x07`) of `WORD(0x286C0)`
     without changing `CaptureEventFlag` (`0x286E0`). Q6b gates `stock_allows_panel()` on
     `(WORD(0x286C0) & 7u) == 0` so half-shutter dismisses the menu immediately in both modes.

### 4ac. Q7 card session: Canon's own CF permit, the recorder's park points, FIO/dirLib and cache primitives (2026-12-03, `[RE]` `[EMU]`)

All addresses are EOS 30D 1.0.6 (`item1_MAIN_FIRMWARE.bin` `0eb3bf7fâ€¦88e3`). They are traced in the
ROM and fingerprinted at run time by the resident (`ROM_ADDR`, 39 words) and the module
(`MODULE_ROM_WORDS`, 20 words). Nothing here is carried over from another model.

1. **Canon's CF permit is bit 0 of `RecordCfEventFlag`.** `[0x280E0]` is created by
   `CreateEventFlag` `0xFFB149D0` with initial bits `1`. Object layout from the creator: type `5` at `+0`,
   bits at `+8`, waiter ring head at `+0xC`. `CfProtectOn` `0xFF81A8C0` clears bit 0 with ClearEventFlag
   `0xFFB15168`, and `CfProtectOff` `0xFF81A8A4` sets it with SetEventFlag `0xFFB14FA4`. The only
   direct caller of `CfProtectOn` is Canon's protect handler `0xFF812570`. That handler also calls
   `CancelWriteOperation` `0xFF81A5B8`, increments the byte generation counter `[0x1BEC]` (`0xFF812590`),
   and posts `0xFFFFFF00|gen` to `[0x29AC0]`. The only other reference is a factory event-procedure
   table entry (`0xFF81D96C`/`0xFF81D970`, name `"CfProtectOn"`, next to `"ExitDTMode"` and
   `"StartTestTask"`). So any Canon protection reached in normal operation moves `[0x1BEC]`.
2. **`SRec_Cf` (priority 25, `0xFF818EB0`) has exactly two park points.**
   - **Park point 1:** it waits in `ReceiveMessageQueue` `0xFFB15800` on `[0x27700]`. The queue is
     type `4`, its receiver ring head is at `+0x10`, and its message count is at `+0x18`.
   - **Park point 2:** for a job, it AND-waits on mask `3` of `RecordCfEventFlag` at `0xFF818F78`.
     A control message (`msg & ~0xFF == 0xFFFFFF00`) waits on mask `1` at `0xFF818F00` instead. The job
     wait is followed by `"[SRC] Start CF Record"`, ClockSaver `0xFFB27068`, `SyncWriteDcfFile`
     (`bl` at `0xFF819080`), and the completion event.
   - **Wait records:** they come from `AttachTask` `0xFFB17B64` and are hashed by task id at `0x273DC`
     (`0xFFB15300`). The ring node is `rec+0x28` (next `+0`, prev `+4`, mask `+8`), inserted at the head
     by `0xFFB1452C`. The only other flag waiter is `0xFF819214` (mask 8, USB). So a flag waiter with
     `mask & 1` is `SRec_Cf`.
   - **Consequence:** `CfProtectOn` before the gate keeps a job out of `SyncWriteDcfFile`. After the
     gate it does not stop a write already in progress.
3. **The resident's card session** (`card_lock`/`card_session_held`/`card_unlock` in
   `runtime/sl_r78_30d.c`):
   - **Lock preconditions:** bit 0 set, capture idle (`0x286E0`), no half-shutter (`0x286C0 & 7`),
     not powering off.
   - **Lock:** snapshot `[0x1BEC]`, then `CfProtectOn`. Then, with IRQs locked, prove that `SRec_Cf` is
     parked: either the queue count is 0 with a receiver linked, or a flag waiter has `mask & 1` while
     bit 0 is clear. Also prove that the generation is unchanged. On failure the resident calls
     `CfProtectOff` only if the generation is unchanged.
   - **Per-call check:** before every card call and every developed row, the module calls `check()`.
     It returns `GO`, `CANCEL` (menu closed, MENU/JUMP/DELETE/PLAY, half-shutter, capture: cleanup
     allowed) or `LOST` (generation moved, recorder unparked, or power-off: no further card call).
   - **Unlock:** `CfProtectOff` only while the generation is unchanged, so Canon's own protection
     (card door) is never released by Silver Lantern.
   - **Why the proof holds:** the camera is a uniprocessor and `SRec_Cf` (25) outranks `sl_task`
     (30). When `sl_task` runs, `SRec_Cf` is blocked: at one of the two park points (safe), or
     elsewhere, such as inside the write (refused).
4. **Task priorities** (CreateTask `0xFFB171C0` and CtrlSrv init `0xFF90F938(0x19)`):
   - **Above `sl_task` (30):** CtrlSrv 25, GuiMainTask 24, tGraphics 24, SRec_Cf 25,
     WDTResetCounterTask 25, the SCap tasks 19, and MainCtrl and ShootMain 21. MENU input and repaints
     therefore preempt a develop job.
   - **Below it:** `PowerMgr` is 32. A develop job therefore sleeps one tick (`msleep(10)`,
     `0xFFB21D50`) every 8 rows inside `check()`.
5. **Card I/O primitives** used by `ENGINE.BIN`, each fingerprinted:
   - **FIO wrappers:** `FIO_OpenFile` `0xFFAAEBA4` â†’ `open` `0xFFB4715C` with mode `0x1A4`;
     `FIO_CreateFile` `0xFFAAEBB4` â†’ `creat` `0xFFB4716C`; `FIO_RemoveFile` `0xFFAAEBC4` â†’ `0xFFB46F08`;
     `FIO_ReadFile` `0xFFAAEBDC` â†’ `read` `0xFFB46CD4`; `FIO_SeekFile` `0xFFAAEBE8` â†’ `lseek` `0xFFB46B90`;
     `FIO_WriteFile` `0xFFAAEBF4` â†’ `write` `0xFFB46C5C`; `FIO_CloseFile` `0xFFAAEC00` â†’ `close`
     `0xFFB46DC8`; `FIO_GetFileSize` `0xFFAAEC18` â†’ `stat` `0xFFB4A268`, size at `+0x14`.
   - **dirLib:** `opendir` `0xFFB4A324`; `readdir` `0xFFB4A2F8` (`ioctl(fd, FIOREADDIR=0x25, dir)`,
     returns `DIR+8`, `d_name` at `+0`); `closedir` `0xFFB4A2C0`.
   - **App heap:** `0xFFB17F1C`/`0xFFB17F38` on `[0xDFA8]`, free bytes at `+0x20`. The app heap
     returns `NULL` through `0xFFB18640` when no block fits.
6. **ARM946E-S cache routines:**
   - **Whole-cache operations:** `0xFFB2FEF4` cleans and invalidates the whole D-cache with IRQs
     masked, then drains. `0xFFB2FE98` cleans the whole D-cache and drains. `0xFFB2FEDC` invalidates
     the I-cache.
   - **Routines not to use:** `0xFFB2FE40` and `0xFFB2FF44` disable the caches.
   - **How the resident uses them:** it reads `ENGINE.BIN` through the uncached alias `|0x10000000`
     into a 32-byte-aligned block, then cleans and invalidates the D-cache. It verifies SHA-256,
     relocates, and zeroes BSS, then cleans the D-cache and invalidates the I-cache before the first
     call. The module's 4 KiB bounce buffer is 32-byte-isolated and used only through the uncached
     alias.
7. **Evidence (`[EMU]`):**
   - **`tools/q7_rom_check.py`** creates the flag and queue with Canon's own creators and runs the
     real `SRec_Cf` body under a priority scheduler with Canon's Receive, Post, Wait and Set code.
     Against the built resident it shows four results. A job posted under the lock stops at the gate,
     and only the unlock lets it reach `SyncWriteDcfFile`. A lock attempted mid-write is refused and
     bit 0 is restored. A write that starts between the precheck and `CfProtectOn` is caught by the
     re-check. After Canon's protect handler has run, the unlock leaves Canon's bit 0 alone. Each of
     the 6 scenarios has a resident source mutant that it rejects.
   - **`tools/r78_check.py develop_session`** runs `DEV` â†’ `SET` through Canon's CtrlSrv, then the
     module's ROM-table I/O through Canon's FIO and dirLib wrappers. Every card call asserts that
     bit 0 is clear.
   - **Not shown:** this is not evidence about the camera's actual timing or its DMA behaviour. That
     needs `[EXEC]`.

### 4ad. Q7 first physical run: the cancel between rows 128 and 192, the Q7b diagnostic, and the in-panel preview (2026-12-03, `[RE]` `[EMU]` `[HOST]`)

Addresses are EOS 30D 1.0.6 (`item1_MAIN_FIRMWARE.bin` `0eb3bf7fâ€¦88e3`). The run itself is an
operator report about a failed develop; it is recorded in `VERIFICATION.md` and gives no `[EXEC]`,
`[FEAT]` or `[PHOTO]` claim for develop.

1. **What the report proves from the code (`[SRC]`).**
   - **The status is a cancel.** `ERR 0107` is `Q7_E_CANCEL`. `ENGINE.BIN` returns it only after
     `check()` answered neither `GO` nor `LOST`. `LOST` (generation moved, `SRec_Cf` unparked, or
     power-off) would have given `0108` and no cleanup. So at that check the card session was still
     held. The cleanup removed the partial `A:/SL/S2756_00.JPG` as designed, which matches the card the
     operator read back (no JPEG, no partial file, both CR2s unchanged).
   - **Where it happened.** The progress display is hexadecimal. `q7_check_body` repaints when
     `progress >= dev_prog + 64`, so `ROW:0080` is row 128, and the next repaint would have shown row
     192 (`0x00C0`). The failed check is therefore at a row in 129..192, or at the first check after
     the row-192 repaint. A draw that is blocked during that repaint sets `S.blocked_draw = dev_req`,
     and the next check then fails `panel_active()`.
   - **What the menu close means.** The resident closes the panel when the request is even, when it is
     `S.dismissed`, or when it is `S.blocked_draw`. All four cancel conditions end with the panel
     closed at the next tick. A closed panel alone does not tell them apart.
2. **What the harnesses exclude (`[HOST]`, qemu-arm, the exact Q7 `ENGINE.BIN`).** An instrumented
   copy of the runner logged every card call per row. It ran on the two private EOS 30D fixture CR2s
   placed under the operator's names (`DCIM/101CANON/_MG_2755.CR2`, `_MG_2756.CR2`). The operator's
   own files stay on the camera card. The I/O pattern is uniform from row 128 to row 192. Every 16
   rows has 42 CR2 reads, five 1,024 B JPEG writes (at rows 143, 159, 175 and 191), and 95 checks,
   the same as rows 0â€“127. No card event is special to that window. Silver Lantern's own I/O does not change there. Two harmless findings: the pre-pass (progress 0) never sleeps, and the 10 ms sleep every 8
   rows is not needed by any Canon task (item 3). Neither changes the cancel.
3. **New ROM facts (`[RE]`).**
   - **No starvation.** Every Canon task in normal operation has priority â‰¤ `0x1D`, which outranks
     `sl_task` (30). The only lower one, `PowerMgr` (`0x20`), is the idle loop (self-refresh and
     wait-for-interrupt). A job that runs for minutes delays only idle.
   - **No long GUI timer.** No `SetTimer` (`0xFFB1ED50`) caller arms a GUI timer long enough to fire
     inside the window.
   - **Canon's own CtrlSrv command sources.** GUI event handler `0xFF8252C8` (jump table
     `0xFF825368`), CtrlSrv poster `CMD_SEND` `0xFF90F0F4`, and event sink `0xFF82A954`. Any command
     that reaches the resident's prefilter while the panel is up, and is not one of the eight menu
     commands that the menu controller consumes, advances `S.ui.request`. That cancels the job with
     `Q7_WHY_REQUEST`. Which internal command (if any) does this on the camera is not determined
     offline.
   - **Auto power off is not disabled during a develop.** `DisableAutoPowerOff` `0xFF823364`
     increments a nesting count at `[0x1E70]`. On the first level it clears bit 2 of `[0x1E6C]` and
     sends MPU message `0x72`. Its 8 callers (`0xFF81C16C` â€¦ `0xFF820590`) are Canon's own long
     operations (the `ReqGuiLock` path). Silver Lantern does not call it, so Canon's auto-power-off
     timer keeps running while a develop runs with no key pressed. What the camera does when it
     expires with the panel up is not traced to the end. An actual power-off would give `LOST`
     (`0108`) and a reboot, which would clear `ERR 0107`. The operator saw `0107` after reopening, so a
     completed power-off is excluded. An auto-power-off step that posts a GUI command before
     shutting down is not excluded.
   - **Canon's millisecond clock.** `GetCurrentTime` (`0xFFB1EBFC`) reads `[0xE014 + 8]` = `[0xE01C]`
     (`ldr r3, [r6, #8]` at `0xFFB1EC24`, literal `0xE014` at `0xFFB1EC38`). The timer callback
     advances it at `0xFFB1F080` (`str ip, [r4, #8]`), with the `1e9` constant built at
     `0xFFB1F154`â€“`0xFFB1F15C`. The value is valid while `[0xE014] == 0`. `ENGINE.BIN` reads it for
     the diagnostic times and fingerprints those 3 words (`MODULE_ROM_WORDS`, now 23).
4. **Ranked hypotheses (inferred, not proven).** Each one has a distinct signature in the Q7b
   record:

   | Rank | Hypothesis (Canon-driven unless stated) | Q7b signature |
   |---|---|---|
   | 1 | A Canon-internal CtrlSrv command reaches the prefilter | `D:1xxx0107` (REQUEST), `Q` = `V`+1, `K` = the command, `N` high half â‰¥ 1 |
   | 2 | The row-192 repaint is refused (LCD state, palette, or the drawing context) | `D:2â€¦` (PANEL) with flag `BLOCKED` (bit 27); `LCD_ON`/`NO_INK` show which |
   | 3 | A Canon GUI-state change (`[0x1E90]`, `[0x5C2C]`, LCD, half-shutter bits) | `D:4â€¦` (STOCK); `G:` holds `[0x1BEC]`/`[0x5C2C]`/`[0x286C0]`/`[0x1E90]` |
   | 4 | An auto-power-off step before shutdown | `T:` (ms to the event) near the APO setting (60,000 for 1 min), usually together with REQUEST |
   | 5 | Capture state (`0x286E0`) | `D:8â€¦` (CAPTURE), `C:` the flag bits |
   | â€” | Silver Lantern bug (window lost without a Canon cause) | `D:2â€¦` with `NO_WINDOW`/`DISMISSED` but `LCD_ON`, inks, and no command |

5. **The Q7b diagnostic (`[SRC]` `[EMU]` `[HOST]`).**
   - **Resident change:** `q7_check_body` now returns every failed condition as `Q7_WHY_*` bits
     (`0x10` REQUEST, `0x20` PANEL, `0x40` STOCK, `0x80` CAPTURE) on top of `Q7_CANCEL`. The cancel
     semantics are unchanged: any non-zero bit still cancels.
   - **Record:** at the first non-`GO` check, the module copies 14 words into `S.ui.sys[]`, which is
     resident BSS and survives module reloads. The words are the why bits and flags, the status, times
     from the Canon clock, the rows, request/dev_req/last command, command and draw counts, and the
     Canon GUI, capture, main-state, window-head and own-window words.
   - **Display:** the record is on the DEV tab (`D T R` / `E P Q` / `V K N` / `G C S`) and the SYS tab
     (`H W`).
   - **Card log:** the next job (develop or VIEW) writes the previous record as one line, `Q7D1` + 14
     hex words, to an exclusive `A:/SL/Q7DIAGkk.TXT`. It does this inside its own card session,
     before its own work. The record is never written during the failing job, because that job has
     just lost its permission to touch the card.
6. **In-panel preview, two options compared.**
   - **(i) VIEW in the panel (chosen).** During develop, every final sRGB row is box-averaged into
     a 288Ã—170 BT.601 luma preview (48,960 B module BSS). The preview is written beside the JPEG as
     `A:/SL/Snnnn_kk.THM`: a 16-byte header (`SLT1`, size, BCD name), then the samples. DEV â†’
     `VIEW LAST` shows the preview from memory if this menu session developed it, otherwise it loads
     the newest `.THM`. It is ordered-dithered (4Ã—4 Bayer, per nibble) across every distinct neutral
     top-level palette ink. 576 buffer pixels at the panel's â‰ˆ0.444 pixel aspect make 170 rows a 3:2
     image. Cost: +56,736 B of module memory (`Q7_STORAGE` 54,280 â†’ 111,016 B), no new Canon call, and reads only
     inside the card session.
   - **(ii) DCF-named files in `DCIM` (rejected).** Canon tracks DCF file numbers and keeps a
     playback file cache (`RemoveFileCacheTask`, `mcReGenerateFileID`). A file that Canon did not
     create would need Canon to rescan before playback shows it. It would also move the next DCF
     number, and it would collide with a shot that is taken while the job runs. The JPEG has no EXIF
     thumbnail for Canon's playback index either. Writing into `DCIM` risks Canon's numbering and
     cache state for no gain over (i).

### 4ae. Q7b hardware diagnostic and `0x10000006` RTC minute-rollover clock tick (Q7c) (2026-12-03, `[RE]` `[EMU]`)

Addresses are EOS 30D 1.0.6 (`item1_MAIN_FIRMWARE.bin` `0eb3bf7fâ€¦88e3`). Two Q7b physical runs
implicated a CtrlSrv command advancing `S.ui.request` (`Q7_WHY_REQUEST`, `ERR 0107`) while LCD,
window, GUI mode, shutter, capture, and card session were all healthy:

- **Run 1 (operator-transcribed):** `K=00000006 V=9 Q=A N=00010000 T=00007E86` (32,390 ms; pre-pass
  `P=00007D8C` = 32,140 ms; row 3) `E=00007E90 R=00030003 G=00010002 C=0000010E S=00000100`.
- **Run 2 (exact card record `A:/SL/Q7DIAG00.TXT`):**
  `Q7D1 10010107 0000C026 00AD00AD 0000C044 00007F08 00000004 00000003 10000006 00030002 00010002 0000010C 00000100 0060CA90 0060CA90`.
  - `HEAD = 0x10010107`: only `Q7_WHY_REQUEST` (bit 28) + `Q7D_LCD_ON` (bit 16) + `Q7_E_CANCEL` (`0x0107`);
    zero panel/stock/capture/loss flags.
  - `T_EVENT = 0xC026` (49,190 ms; pre-pass `0x7F08` = 32,520 ms; row 173 = `0xAD`), `Q = 4 = V + 1`,
    `LAST_CMD = 0x10000006`, `GUI = 0x00010002` (`[0x1BEC]=0`, `[0x5C2C]=1`, `[0x286C0]=0`,
    `[0x1E90]=2`), `CAPTURE = 0x10C`, `MAIN_STATE = 0x100`, `HEAD_WIN == OWN_WIN == 0x0060CA90`.

**ROM trace of `0x10000006` (re-executed in Unicorn by `tools/r78_check.py clock_tick_coexistence`):**

1. **Origin â€” Canon's 1-second Menu/Info RTC minute-rollover timer.**
   - Entering Canon Menu (`GUI_MODE == 2`) calls `StartMenuMode` (`0xFF82ED64`â€“`0xFF82ED88`), which
     reads `*(uint32_t *)0xFF8339C4(7, 0)` (calls `GetRTC 0xFFB284B4` â†’ `LocalTime 0xFFB286A8` â†’
     `FormatDateTime 0xFF832974` case 7 at `0xFF832CBC` â†’ returns `&tm_min` at `0x11424`), caches
     `tm_min` in `[0x11390]`, and arms `SetTimerAfter(1000 ms, 0xFF82EF54)` (`0xFFB1ED50`), saving
     the timer handle in `[0x2190]`. `StopMenuMode` (`0xFF82EE18`) cancels `[0x2190]`. (INFO mode
     runs an identical timer `0xFF82E500`, cache `[0x1138C]`, handle `[0x11388]`, `0xFF82E43C`â€“`0xFF82E4F8`.)
   - Every 1,000 ms, `0xFF82EF54` re-reads `tm_min` via `0xFF8339C4(7, 0)` and compares against
     `[0x11390]`. When the wall-clock minute changes (every 60 s, at a random offset 0..59 s from
     develop start, explaining 32.4 s in Run 1 and 49.2 s in Run 2), it calls `0xFF82AFEC`
     (`../GUI/GuiAPI.c`), updates `[0x11390]`, and unconditionally re-arms `SetTimerAfter(1000 ms)`
     with zero `CtrlSrv` acknowledgement or handshake.
   - `0xFF82AFEC` posts `{5, 3, 0, 0}` to `GuiMainTask` queue `[0x2A000]`. `GuiMainTask`
     (`0xFF8246D8` case 5 â†’ `0xFF824774` `bl 0xFF825C18(3, 0)` â†’ `0xFF825C48` case 3 â†’ `0xFF825C98`
     `mov r0, #0x10000006`) calls `CMD_SEND` (`0xFF90F0F4`) with `(0x10000006, GetCurrentTime(), 0, 3)`.
2. **All consumers in the 1.0.6 ROM.** Exhaustive scan of immediate and literal `0x10000006` finds
   exactly four `CtrlSrv` handlers: `0xFF850C54` â†’ `0xFF851E70` and `0xFF84EFC8` â†’ `0xFF850700`
   (Canon Menu `MnMainApp`), plus `0xFF8392D8` â†’ `0xFF83931C` and `0xFF839884` â†’ `0xFF8398C8`
   (`InfoAutoApp.c` / `InfoApp`). Every one solely formats Date/Time (`0xFF8261DC`/`0xFF83015C`/
   `0xFF8339C4`), updates one dialog text widget (`0xFF82F104`/`0xFF82EFF4`), and redraws its dialog
   (`0xFF912354`/`0xFF911834`/`0xFF9123B8`). `IDLEHandler` (`0xFF8249E8`) ignores `0x10000006`.
   It has zero effect on capture, shutter, power, shutdown, or CF state.
3. **`0x00000006` never enters `CtrlSrv`.** Exhaustive audit of `[0x128F4]` (CtrlSrv queue),
   `0xFF90FD54` (single caller `0xFF90F0F4`), and all 8 callers of `0xFF90F0F4` shows every posted
   command lies in `0x803..0x82C` or `0x10000000..0x1000004A`. Run 1's `K=00000006` was a visual
   transcription misread of `10000006` (or the 4-digit bottom-bar `K:0006`). Silver Lantern must
   therefore match exact `0x10000006` only, never `0x00000006` or low-byte `0x06`.
4. **No other periodic timer runs in Canon Menu.** Auditing all 23 GUI `SetTimerAfter` callers
   (`0xFF8257E4`..`0xFF866368`) confirms `0xFF82EF54` is the sole periodic timer active while
   Canon's Menu is open.
5. **Coexistence fix (Q7c).**
   - `runtime/sl_r78_30d.c` (`observe_body`): `if (command == CMD_CLOCK_TICK) return 1;` preserves
     `S.ui.request` across both active panels and pending open requests, while still forwarding
     `0x10000006` to Canon whenever Silver Lantern is closed or unlinked so Canon's visible Menu/Info
     clock updates normally.
   - `payload/q7/ui.c` (`q7_menu_cmd`): `if (cmd == CMD_CLOCK_TICK) return 0;` consumes `0x10000006`
     while Silver Lantern's modal panel covers Canon's Menu (no `menu_dirty`, no concurrent hidden-dialog
     redraw from `0xFF851E70`/`0xFF850700` mid-develop).
   - `payload/q7/main.c` (`MODULE_ROM_WORDS`, now 26 words): pins `0xFF825C98` (`0xE3A00261`),
     `0xFF82EF7C` (`0xEBFFF01A`), and `0xFF850C54` (`0xE3540261`).
   - All stock capture, half-shutter, shutdown, CF-protect, and non-`0x10000006` command guards stay
     untouched. Auto power off remains untouched (avoiding custom MPU `0x72` per R-20); long develops
     should be tested with Canon's Auto power off set above the develop duration (e.g. 4 min or Off).

### 4af. Q8 colour: why Q7c rendered flat, the 30D matrix, a Canon-matched base tone (2026-12-03, `[HOST]` `[EMU]`)

The Q7c physical develop of `_MG_2758.CR2` (4 m 34 s, valid 3504Ã—2334 JPEG) looked flat and
muted. Traced stage by stage against two references for the same RAW: dcraw neutral
(`-w -o 1 -g 2.4 12.92 -W`, no auto-brightening) and Canon's own in-camera rendering (the
CR2's IFD0 JPEG, `dcraw -e`, 1728Ã—1152, the camera's Picture Style for that exposure).
Four EOS 30D CR2s were used (`_MG_2755`, `_MG_2756`, `_MG_2758`, `IMG_8676`; private, never
in Git). The root causes, in order of weight:

1. **No tone curve.** Q7 encoded linear light with the plain IEC 61966-2-1 curve. Canon's
   rendering sits about 1.25 EV brighter in the midtones with a toe and a highlight
   shoulder. On `IMG_8676`, Q7c's L* spread was 12.3 against Canon's 21.3, and its L* p1
   was 20.8 against 5.4 ("milky" blacks).
2. **Identity colour matrix.** `sl_cr2src` leaves `opts.ccm` as identity, so camera RGB was
   written as sRGB. Mean chroma on `IMG_8676` was 5.2 against Canon's 12.3.
3. **White 4095 and black 128.** The 30D clips at 3,168â€“3,690 (it varies with ISO), so the
   brightest stops never reached code 255 and clipped highlights could turn magenta.
4. **Zero-index menu preset.** The options live in zeroed resident BSS, so an untouched menu
   developed HILIGHT SOFT and CONTR âˆ’2, the flattest combination. The Q7c run's preset is
   unconfirmed, but this is its default.
5. The stock choice **does** reach the renderer: the 14 Q7c renders are byte-distinct. They
   all inherited the flat base, though, and the pushed B&W stocks blew out because
   `push_pull` applied as exposure gain.

**Fix (`payload/q7/render.c`, `tools/q8_base_tone.py`):**
- **Camera matrix.** dcraw's EOS 30D `rgb_cam`, fitted by least squares from `dcraw -o 0` vs
  `-o 1` linear output (rms 1e-5, identical to 1e-4 across the three scenes). It is stored in
  Q16 with each row normalised to exactly 1.0, so white stays white:
  `{121228, âˆ’65286, 9594; âˆ’2510, 87648, âˆ’19602; 3690, âˆ’22997, 84843}`.
  A coefficient set recalled from memory differed by up to 0.024 and was discarded.
- **Raw range.** Black 128 and white 3,100, which is below the lowest measured clip.
- **Base tone.** A 4,096-entry table, `q8_base16`, built by `tools/q8_base_tone.py` (its
  `--check` mode regenerates and compares). The input is dcraw scene-linear luminance
  (black 127, saturation 4,095). The output is the median Canon embedded-JPEG sRGB code of
  the same blocks: about 124 k blocks at 1/8 scale over the four CR2s, as 30 knots.
  - The codes are smoothed with a three-point running mean and fitted with PCHIP in log-x,
    using a linear toe below the first knot.
  - A designed shoulder, (0.55, 240) and (0.749, 255), takes the curve to 255 at the
    developer's clip. Canon has no data there.
- **Stock tone.** The stock's own contrast, shadow lift, highlight softness and `push_pull`
  become a mid-grey-anchored curve in the encoded domain: a power S-curve about
  sRGB(0.18), a matte floor of 0.15 Ã— lift, and `t + (h âˆ’ 0.5)Â·tÂ·(1 âˆ’ t)` above mid-grey.
  It is folded into the same 12-bit row table. `push_pull` adds contrast instead of exposure.
  The film stage keeps the stock's white balance, matrix, saturation, hue and spatial effects.
- **Neutral defaults.** The menu's first open sets HILIGHT STD and CONTR 0 once per boot
  (`Q8_OPTS_SET`).

**Measured** with `tools/q8_color_check.py`, which runs the exact `ENGINE.BIN` under qemu-arm:

| Scene | STD vs Canon (Î”E00) | L* p1/p50/p99 (STD vs Canon) | L* spread (STD vs Canon) | Chroma (STD vs Canon) |
|---|---|---|---|---|
| `_MG_2758` | 2.29 | 0.4/18.8/90.4 vs 0.5/19.0/90.2 | 28.4 vs 28.3 | â€” |
| `_MG_2756` | 4.12 | 0.0/2.2/66.1 vs 0.0/2.4/68.6 | 16.3 vs 16.5 | 7.7 vs 5.8 |
| `IMG_8676` | 3.94 | 5.9/64.6/82.7 vs 5.4/65.8/83.2 | 21.2 vs 21.3 | 12.6 vs 12.3 |

The Q7c build is the negative control. It is rejected with 10 failures, among them L* spread
21.3 vs 28.3 on `_MG_2758` and Î”E00 10.7 on `IMG_8676`.

**Stock distinctness.** All 14 renders are byte-distinct, and every colour stock is at least
1.0 Î”E00 (perceptible) from STD. Distinct (â‰¥ 2.0 Î”E00 on every scene):
- EKTAR, GOLD, VELVIA, CINE800T and UMAX400.
- TRI-X, HP5+, DELTA32 and TMAX32 are distinct from the colour stocks.

Subtle (1.0â€“2.0 Î”E00 on at least one scene, visible side by side):
- PROVIA, SUPERIA and PORT160.
- PORTRA, on `IMG_8676` only.

The four B&W stocks are near-duplicates of each other (0.2â€“0.9 Î”E00) with grain OFF. They
differ in grain and in push contrast.

**IFD2 source for the preview.** The 30D CR2's IFD2 is 384Ã—256 uncompressed 8-bit RGB
(`StripByteCounts` 294,912, `Compression` tagged 6 although the strip is raw) in
camera-native RGB, with no WB or matrix and one curve shared by R, G and B within 2%.
- **Curve.** The inverse curve was regressed against the 2Ã—2-binned RAW and normalised to
  the 3,100 white. Code â†’ linear: 4 â†’ 0.0061, 8 â†’ 0.0120, 16 â†’ 0.0225, 32 â†’ 0.0442,
  64 â†’ 0.0865, 96 â†’ 0.136, 128 â†’ 0.216, 144 â†’ 0.274, 160 â†’ 0.358, 176 â†’ 0.46, 192 â†’ 0.566.
  Above 192 it is âˆ code^2.48.
- **Frame means.** IFD2-derived camera means track the RAW to within 3% per channel on
  `_MG_2758` and `IMG_8676`. On the very dark `_MG_2756` they are within 10% (R), 3% (G) and
  8% (B).
- **Registration.** IFD2 covers the half-res active area from origin (40, 8) with a 4.56
  cell, which is the JPEG frame.

### 4ag. Q8 Develop Lab and DCIM export: playback photo, overlay palette, DCF catalog (2026-12-03, `[RE]` `[EMU]` `[HOST]`)

**Playback photo.**
- **Current image ID.** It is `WORD(0x4198)`, read by getter `0xFF84144C`
  (`ldr r3, =0x4198; ldr r0, [r3]; mov pc, lr`), which has 27 callers.
- **Folder and file numbers.** `0xFFAA0994` is `GetDirNumFromDcfID` (log string
  `0xFFA9F150`) and `0xFFAA092C` is `GetFileNumFromDcfID` (`0xFFA9F134`).
  - Each takes the ID in r0, logs through `0xFFB1F4C0`, builds a message (0x1A / 0x19) with
    `0xFFB1FB00`, and dispatches it synchronously through `0xFFAA1118` under the DCF
    manager.
  - Both assert through `0xFFB286F4` when the manager object `[0xD198]` is NULL. The module
    checks `[0xD198] != 0` and that the ID is neither 0 nor âˆ’1 before calling, then
    validates folder 100â€“999 and file 1â€“9999.
  - All six entry/literal words are pinned in `MODULE_ROM_WORDS`.
- **JUMP in single-image playback is Canon's.** JUMP (`0x810`) starts Canon's Jump UI in
  single-image playback (`0xFF82D6C0` â†’ `StartPlJumpNApp`, Â§4k), so taking JUMP in PLAY
  would remove a Canon feature.
- **Panel validator.** The resident's panel validator accepts GUI modes 0 and 2 only, and
  needs the shooting background.
- **Q8 entry, therefore:** the lab resolves the photo playback **last showed**. The operator
  views a photo in playback, leaves playback, and opens the lab with MENU â†’ Trash; with JUMP
  from IDLE the panel is read-only (Q6b). A real in-playback entry stays open (R-89).

**Overlay palette.**
- The palette routine is `SetYUVPaletteToDisplayDevice` `0xFFA1173C`
  (`push {r4-r11, lr}; mov r1, #5`; E9/E10 in `tools/verify_native_gui.py`). It copies 16 Ã—
  `{flag, Y, U, V}` to `0x1B908`, using BT.601 full range with U and V offset by 128, then
  projects them to RGB at `0x1B948` under semaphore `[0x1BB2C]`.
- The lab saves the 64 live bytes and programs 14 image colours plus black and white, with
  Canon's own highest opacity flag (â‰¥ 0xF0).
- It restores the saved bytes only if the live table is still the lab's own. All of this
  happens on `sl_task` inside the job, so every exit restores it before the resident
  destroys the panel: SET, MENU/JUMP, half-shutter, capture, loss and errors.

**DCF catalog and naming (what playback indexes).**
- **Scan filter.** `fpEntryScan` (`0xFFA9D310`, logs "dcf ignore" / "ext ignore" / "add")
  adds a directory entry to Canon's catalog only after two tests: a DCF-name test (a virtual
  method 0x3A on the catalog object `[0x2471C]` via `0xFFABBE1C` â†’ `0xFFABCDC0`) and an
  extension test against the list at `catalog + 0x100` (`0xFFA9DABC`). The exact name rule
  behind the virtual call is not resolved.
- **Writes Canon makes.** Canon itself writes through `CreateNextDcfFile` (`0xFFA9E718`
  string), which takes the **next** number. `FC_ReScanFile` (`0xFFA9B7D0` string) re-scans
  a single file into the catalog.
- **SL does not call either.** It writes the export with plain FIO and relies on Canon's
  next card scan to index it. Whether that scan happens at power-on, card-door or playback
  entry is not proven (R-90).

**Export numbering (Canon's next capture number).** One pass over `DCIM/<folder>` marks
every DCF-named object's number (any 4-character prefix, any extension) and the folder's
highest number. The export is `IMG_nnnn.JPG`, where nnnn is the highest free number below
the source CR2, else the highest free number between the source and the folder's highest.
With neither free, it is `NO FREE DCF NUMBER`. The folder's highest number never rises.
Two ways Canon's next number could still move are not proven on this body (R-90):
- if Canon counts files rather than taking max + 1;
- if a per-folder file limit makes Canon open a new folder.

**Copy, not rename.** No FIO rename wrapper was found among the 1.0.6 `FIO_*` strings. The
lab therefore:
1. develops to `A:/SL/Snnnn_kk.JPG` (the proven Q7 path);
2. copies it into DCIM through the uncached bounce buffer, polling the session before every
   chunk;
3. verifies the size.

A full card or a cancel removes the partial DCIM file and keeps the `A:/SL` JPEG. A lost
session makes zero further card calls, so a partial DCIM file can remain (R-91). Q8's JPEG
is JFIF 4:2:0 with no Exif. Canon's own files are Exif 4:2:2, and the playback decoder
handles them through `jpgExifReadAttributeProlog` etc. (`0xFFA996F0`...). Whether Canon
playback opens a JFIF 4:2:0 file is unproven (R-90).

### 4ah. Q8.1: the actual Q7c `S2759_00.JPG` against its own CR2; Exif orientation; duplicate numbers (2026-12-04, `[EXEC]` `[EMU]` `[HOST]`)

**Identity of the evidence.** The physical card was mounted **read-only** on PioneerPad (`/dev/sdb1`, `ro`) and read over SSH. Only these files were copied, to private storage outside Git: `DCIM/101CANON/_MG_2759.CR2`, `SL/S2759_00.JPG`, `S2759_00.THM`, `Q7DIAG05.TXT`, `ENGINE.BIN` and `AUTOEXEC.BIN`. The hashes matched on both ends:
- `_MG_2759.CR2` `00a7c003â€¦a892`, 7,173,678 B, `Canon EOS 30D`, ISO 100, 1/60 s, f/1.4, 50 mm, IFD0 Orientation **8** (portrait).
- `S2759_00.JPG` `2d84abf2â€¦7c64`, 692,682 B, 3504Ã—2334. It is byte-identical to the operator's local copy.
- `ENGINE.BIN` `82c491c4â€¦5d4e` and `AUTOEXEC.BIN` `804215b5â€¦8229`. These are exactly the staged Q7c pair.
- `Q7DIAG05.TXT`: rows 0x91D (2,333), `E` = 0x639C0 = **408 s (6 min 48 s)**, `P` = 0x7EE0 = 32.5 s.

**Which preset Q7c used (proven by exact reproduction).** The card's `ENGINE.BIN` was run on the card's `_MG_2759.CR2` under qemu-arm across the film-option space. Option string `100000000` reproduces `S2759_00.JPG` **byte for byte**: **PORTRA, grain OFF, HILIGHT SOFT, CONTR âˆ’2**. Those are index 0 for highlight and contrast, the zero-BSS defaults that Â§4af identified as the flattest combination. The operator picked the stock but never moved HILIGHT or CONTR.

**Same-photo comparison.** Mean CIEDE2000 against Canon's in-camera rendering of this frame (the CR2's embedded JPEG), on a common 576Ã—384 grid:

| Render of `_MG_2759` | Î”E00 vs Canon | L* p1 / p50 / p99 | L* spread | Mean chroma |
|---|---|---|---|---|
| Canon in-camera JPEG | 0 | 1.3 / 37.4 / 87.0 | 31.4 | 7.6 |
| **Q7c card `S2759_00.JPG`** (PORTRA, SOFT, âˆ’2) | **14.84** | 18.1 / 53.2 / 73.9 | 16.3 | 3.5 |
| Q7c, PORTRA STD 0 (preset only fixed) | 11.47 | 13.4 / 47.5 / 76.1 | 19.0 | 4.3 |
| Q7c, STD STD 0 | 8.78 | 3.9 / 32.6 / 71.3 | 22.2 | 4.7 |
| Q8, the identical PORTRA SOFT âˆ’2 | 6.16 | 6.3 / 40.8 / 84.5 | 26.9 | 8.9 |
| **Q8, PORTRA STD 0** | **5.33** | 3.7 / 38.0 / 87.7 | 30.3 | 9.9 |
| **Q8, STD** | **4.23** | 1.1 / 36.6 / 85.4 | 31.3 | 9.3 |

What the table shows:
- **The preset alone explains only part of the flatness.** Moving Q7c from SOFT/âˆ’2 to STD/0 takes it from 14.8 to 11.5.
- **The base pipeline is the dominant cause.** At the same PORTRA STD 0, going from Q7c to Q8 takes it from 11.5 to 5.3. That base is the missing camera matrix, the white at 4095, and the plain sRGB curve with no tone curve (Â§4af).
- **Per-channel means show white balance was already close.** R/G and B/G are 1.022/0.994 for Q7c, 1.038/0.956 for Q8 STD and 1.038/0.954 for Canon. Chroma halved because the identity matrix was used, not because of white balance.
- **Q8 STD now matches Canon.** Its black, midtone and white points (1.1/36.6/85.4 vs 1.3/37.4/87.0) and its contrast (31.3 vs 31.4) all line up. Its chroma is about 20% higher than Canon's (9.3 vs 7.6); this is recorded in R-87.

`tools/q8_color_check.py` now includes `_MG_2759`. Q8 STD measures 4.15 Î”E00 there, and all 13 stocks are â‰¥ 2.0 Î”E00 from STD (DISTINCT).

**Orientation (new defect, fixed).** `_MG_2759` is a portrait frame: IFD0 Orientation is 8. Canon's own JPEG is stored unrotated and carries the tag. Q7/Q8 wrote JFIF with no Exif, so viewers and Canon playback show the frame sideways. Q8.1's develop sink (`payload/q7/develop.c` `exif_sink`) now writes a 146-byte Exif APP1 immediately after SOI, built from the frozen parser's `meta.orientation`. The shared `engine/src/jpeg.c` is unchanged. The segment holds:
- IFD0: Make `Canon`, Model `Canon EOS 30D`, Orientation, and a pointer to the Exif IFD;
- Exif IFD: ExifVersion `0221`, ColorSpace 1 (sRGB), PixelX/YDimension.

The DCIM copy is byte-identical, so it carries the same Exif. `q8_lab_check` E1 decodes both files and checks that Orientation equals the CR2's own IFD0 0x0112 (8 for `_MG_2759`, 1 for `IMG_8676`). The `ORIENT1` mutant must fail E1. Q8.1 still writes 4:2:0 JFIF-plus-Exif, not Canon's Exif 4:2:2 with an IFD1 thumbnail, so R-90 stays open. *(Q8.2, Â§4ai: the exports are now Exif-only 4:2:2 like Canon's; there is still no IFD1 thumbnail.)*

**Repeated numbers.** The playback DCF ID gives only a folder number and a file number.
- **Across folders, it is exact.** `100CANON/IMG_8676.CR2` and `101CANON/_MG_8676.CR2` resolve by folder (L10).
- **Within one folder, it is ambiguous.** Two CR2s can share a number, for example `IMG_nnnn` (sRGB) beside `_MG_nnnn` (Adobe RGB) copied in from a PC. The ID cannot tell them apart. Q8 used to take the first one in readdir order. Q8.1 refuses with `0x112` `DUPLICATE CR2 NUMBER ddd-ffff` and writes nothing (L11; the `TAKE_FIRST` mutant must fail). A RAW+JPEG pair with the same number still resolves to its single CR2 (L1).

**Entry from inside playback: still not achievable in the resident (R-89).** Re-checked against the Q8.1 resident:
- **Budget.** Load + BSS is 8,168 B of the 8,192 B reserve (24 B spare). The PLAY-mode key filter, the playback window check and a return-to-photo handoff all need resident code.
- **Keys.** In single-image PLAY, Canon owns JUMP (Jump UI, Â§4k) and Trash (erase); `r78_check` asserts both stay stock.
- **Panel validator.** `stock_allows_panel` accepts only GUI modes 0 and 2 with the shooting background.

The supported flow is unchanged:
1. View the photo in PLAY.
2. Leave playback and open the lab with MENU â†’ Trash. The lab reads `[0x4198]`, the photo playback last showed.
3. After MENU, PLAY should return to that same photo; camera step 8 checks this.

The export takes a free number below the source, so it never becomes playback's "last" image.

A real in-PLAY entry needs three things:
- a playback key that Canon leaves unused;
- moving resident logic into the module to free budget;
- a new M1 review.

### 4ai. Q8.2: Canon-layout DCIM JPEGs, DEVELOP LATEST to DCIM, distinct stocks, playback rotation (2026-12-04, `[RE]` `[EMU]` `[HOST]`)

**What Canon's own JPEG looks like on this body.** The JPEG embedded in `_MG_2759.CR2` was written by this camera's firmware. Its marker order is `SOI, APP1 Exif, DQT, SOF0, DHTâ€¦`, with no JFIF APP0. SOF0 is 1728Ã—1152 with component 1 sampled `0x21` and components 2/3 `0x11`, which is **4:2:2 (H2V1)**. Q8.1 wrote `SOI, APP1 Exif, APP0 JFIF, â€¦` with luma `0x22` (4:2:0). Playback has a refusal path: the ROM string "Incompatible JPEG format" (file `0x8c44c`) and the decoder's `DecodeJpegPass Error01..08` (`0xFFA41448â€¦`, referenced from `0xFFA41460`, `0xFFA4166C`, `0xFFA42608`, `0xFFA42854` and `0xFFA430E0`). The function at `0xFFA4244C` maps a format field ([..+0x1c] = 0/1/2) to bytes per pixel, so the decoder is format-aware. Which formats it rejects is not traced. Q8.2 removes the difference instead of relying on the decoder.
- **`engine/src/jpeg.c`: an opt-in 4:2:2 sink mode.** `SL_JPEG_H2V1`, with `sl_jpeg_footprint_ex` and `sl_jpeg_begin_sink_ex`. Chroma is averaged over horizontal pairs only, Cb/Cr bands hold 16 rows, and each 16Ã—8 MCU is `Y Y Cb Cr`. The band is 35Â·W bytes instead of 27Â·W. Flags 0 is byte-for-byte the old encoder; the golden test and every existing engine test still pass. New `test_jpeg_stream` cases cover:
  - 9 sizes from 1Ã—1 to 255Ã—257;
  - row-chunking byte identity;
  - SOF `0x21`, and decoding by PIL at the right size;
  - PSNR no worse than 4:2:0 on the same image;
  - refusal of a 4:2:0-sized buffer.

  The control: one-row red/blue stripes keep their chroma in 4:2:2 (mean |Râˆ’B| error 1.1), and the 4:2:0 encode loses it (190.0).
- **`payload/q7/develop.c`.** The develop encodes 4:2:2, and `exif_sink` drops the encoder's JFIF APP0 (DCF files are Exif-only). Every A:/SL JPEG and DCIM copy is therefore `SOI, APP1 Exif, DQT, DQT, SOF0(0x21,0x11,0x11), DHTâ€¦`, the same layout as Canon's. `q8_lab_check` E1 checks both files; the `420` mutant must fail it. Still different from Canon: no IFD1 thumbnail and no MakerNote, so whether Canon's own index screen shows a thumbnail remains a camera test (R-90).

**DEVELOP LATEST also exports.** `latest_job` (`main.c`) runs the unchanged `develop_job`, re-scans the folder's DCF numbers (`scan_folder`) and calls the lab's `export_dcim`. Every rule of the lab copy carries over: highest free number below the source, never above the folder's highest number, never overwriting, verified size, removal on failure, zero card calls after a loss. Two CR2s sharing the newest number refuse the lab (L11), but do not stop this export: the newest-CR2 scan has already chosen one by name. New checks:
- `q8_lab_check` D1: `IMG_8676.CR2` â†’ `S8676_00.JPG` plus `IMG_8675.JPG`, byte-identical; the folder's highest number stays 8680; the copy is Exif-first 4:2:2. The `NO_LATEST_EXPORT` mutant must fail it.
- D2: numbers contiguous from 0001 â†’ `0x110` NO FREE DCF NUMBER, with the A:/SL JPEG kept.
- D3: card full â†’ `0x111`, no partial file.
- `q7_photo_check` now requires every successful DEVELOP LATEST to leave exactly one new DCIM JPEG equal to its A:/SL output, and no DCIM change from a failed job. Its HDR fixtures moved from `IMG_0001..0003` to `IMG_0101..0103`, because a bracket numbered from 0001 has no free number below it. That case is D2.

**Distinct stocks.** In Q8.1 the shared `engine/profiles` differed mostly in grain, and the menu's GRAIN value replaces the stock grain. Near-duplicates on `_MG_2759`: DELTA32|TMAX32 0.24 Î”E00, TRI-X|TMAX32 0.62, PORTRA|PORT160 0.94, GOLD|UMAX400 1.24. The profiles are shared with the runtime, simulator and arm_alpha, so Q8.2 adds a camera-side layer in `develop.c` (`LOOKS[]`, `q8_look_apply`) instead of editing them. Per stock it adds:
- WB gains (for B&W stocks, a filter before the luma: TRI-X mild yellow, DELTA32 yellow, TMAX32 red);
- saturation, contrast, shadow lift and highlight softness;
- per-channel sRGB curves: a fade (raised black) plus a quadratic shadow and highlight tint. Examples: PORTRA warm highlights and cool lifted shadows; CINE800T teal shadows and orange highlights; SUPERIA green-cyan shadows; VELVIA dense magenta-blue shadows; TMAX32 crushed blacks and bright whites.

The curves run in `film_row` (after NR, before the film stage) and in the lab preview at the same point (`lab.c`), so the preview and the final develop still agree (A1). Lab-preview measurement on four scenes (`IMG_8676`, `_MG_2756`, `_MG_2758`, `_MG_2759`): the closest pair is now STD|PORT160 at 3.37 mean Î”E00, then TRI-X|TMAX32 3.59, TRI-X|HP5+ 3.94 and PORTRA|PORT160 4.31. In Q8.1 the closest was 0.24. `q8_color_check` C6 gates the full develops (results in `VERIFICATION.md` Q8.2): every pair must average â‰¥ 3.0 Î”E00 over the scenes and reach â‰¥ 1.5 on each one. The `NO_LOOK` mutant must fail C6. These looks are designed renditions, not measurements of the film stocks.

**Playback auto-rotate with live tilt: what the firmware has.** Requested: "tilt the camera to portrait and it use portrait when there's portrait photos in the playback menu."
- **What exists.** The capture path records the frame's orientation: `_MG_2759` IFD0 Orientation is 8. Q8.1/Q8.2 exports carry it. The playback rotation code is traced only as far as strings and their references:
  - `auto_rotate` (`0xFF935144`, ref `0xFFB5D3A8`);
  - `ExifOrientation [%d]` / `Changed ExifOrientation [%d]` / `RotateOption 1/2 [%d]` (refs `0xFF9B3E08`, `0xFF9B3E34`, `0xFF9B3DB8`);
  - the `PB IM` rotation routines;
  - `[GRAP] SetOrientationJpegFileData` (`0xFF8295B4`, called from `0xFF82C31C/C340/C358` with constant arguments `(6|r6|0xC, 0x12)`; it posts to the queue at `[0x10334]` and waits on event flag `0x180` at `[0x10338]`).

  Everything else matching rotate, orient or angle belongs to Direct Print (`Dp_*`).
- **What is not found.** No string or routine names a posture, tilt or gravity sensor. The sensor value that capture writes into the CR2 has not been traced to its source (GPIO, MPU message or property), so there is no known live readout to poll during playback.
- **What it would take.** Live-tilt playback needs that source found, preferably by a read-only on-camera trace. It also needs a hook on Canon's playback redraw, and the resident has 24 B spare (Â§4ah) with Canon owning playback. That means resident restructuring and a new M1 review. Writing Canon's `auto_rotate` setting from code would persist it, which counts as an M4-class persistent change. None of this is done.
- **What the camera already offers (Canon's manual, `[DOC]`, not tested on this body).** The 30D's Auto rotate menu has three settings: On (camera and computer), On (computer only) and Off. With On (camera and computer), playback turns portrait frames upright and therefore small. That is why the review right after a shot (never rotated) looks right when the camera is held vertically, and playback does not. With **On (computer only)**, playback shows every frame unrotated at full size. Held vertically, a portrait frame then fills the screen upright, and the Exif tag still rotates it on a computer. Canon's own JPEGs and the Q8.2 exports carry the same Orientation tag, so both behave the same way under either setting. The operator changes this setting in Canon's menu; the payload never writes it.

### 4aj â€” Virtual circuit bending for the Develop Lab (Q8.3)

Melted Electronics documents manipulating color-difference signals separately
from luma and sync. Virtual Camera Bender documents a software signal-chain
approach to still-image glitch. Q8.3 is a creative simulation of these fault
families. The actual circuitry behind the reference image is unknown.
[Melted Electronics](https://meltedelectronics.com/)
[Virtual Camera Bender](https://github.com/resonantcircuits/virtual-camera-bender)

The model uses full-range BT.601-style YCbCr with one chroma sample pair
per two pixels. BRIDGE pulls two chroma bits high together, CROSS couples
luma bits into the chroma sign bits, and STUCK sets a chroma bit high.
These yield abrupt hue changes and posterization with SYNC at 0. SYNC wraps
horizontal scanlines in bands defined as fractions of frame size.
[ITU-T T.871](https://www.itu.int/rec/T-REC-T.871)

The preview and JPEG use the same transform on encoded stock RGB, just before
palette quantization and JPEG encoding. It reuses the existing encoded preview
row and full develop look row. The module packs stock, color and sync into a
byte for UI handoff. SET commits a fully shown selection. INFO and the rear dial
use the existing command path and resident guards.

Kodak E-7022 and Fujifilm AF3-0217E provide characteristic, spectral sensitivity
and neutral dye-density traces under stated conditions. An RGB render identifies
a set of possible input spectra. The sheets leave scanner and print choices,
interlayer interactions and full dye separation underdetermined. The local Gold
and Superia LUT trials assume smooth reflectances, fitted dyes, 5500 K light and
an ENDURA print model. Their input is Q8 STD and output is display sRGB. The
stronger Q8.2 creative looks remain the camera choices. CineStill describes
halation as a red glow around overexposed highlights. The existing CINE800T
stock applies a spatial halo and bloom. An isolated host test used the same
spatial stream at the CINE800T settings with and without those effects. At one
pixel outside a white target the RGB changes were +54, +21, +11. A bright green
target (110,255,160) gave +9, +5, +4. Pure red and blue targets gave no halo
because their luma is below the stage thresholds. This is a synthetic
post-color test. The response to real neon on the EOS 30D needs qualification.
[Kodak E-7022](https://www.kodakprofessional.com/sites/default/files/wysiwyg/pro/resources/E7022_Gold_200.pdf)
[Fujifilm AF3-0217E](https://asset.fujifilm.com/www/mm/files/2020-10/ae72e4c27dd6921540466f69f210ae10/films_superia-xtra400_datasheet_01.pdf)
[RGB metamer-set study](https://opg.optica.org/josaa/abstract.cfm?uri=josaa-23-8-1814)
[CineStill 800T](https://cinestillfilm.com/blogs/news/cinestill-800t-in-your-toolbox)

### 4ak â€” Q8.3 physical white-preview root cause, palette/VRAM handshake, and Q8.3b recovery (2026-12-04, `[RE]` `[EMU]` `[HOST]`)

**Physical evidence (deployed commit `9ac4ccb59ea787a263a04badb0c23aac8da5dc42`, `Q83_lab_fat16.img`, `ENGINE.BIN` `45292ec6â€¦5473`).**
On the EOS 30D 1.0.6 with three RAW+JPEG pairs (`_MG_2761`, `_MG_2762`, `_MG_2763`) and the middle photo selected in PLAY, `MENU â†’ Trash â†’ INFO â†’ DEV â†’ DEVELOP LAB â†’ SET` turned the photo region white while Silver Lantern UI text/borders remained visible. A second `SET` while white was accepted. Read-only inspection of the CF card showed:
- `A:/SL/S2762_00.JPG`: 0 bytes (`2026-12-04 12:04:18`);
- no new DCIM export; all six originals (`_MG_2761..2763.{CR2,JPG}`) intact;
- `A:/SL/Q7DIAG00.TXT` (`2026-12-04 12:05:10`, 132 B):
  `Q7D1 10010107 0000140A 00000000 0000140A 00000000 00000002 00000001 10000001 00010003 00010002 0000010C 00000100 00616630 00616630`
  (`HEAD=0x10010107` `Q7_WHY_REQUEST|Q7D_LCD_ON|Q7_E_CANCEL`, `T_EVENT == T_TOTAL == 0x140A` = 5,130 ms, `ROWS=0`, `T_PREPASS=0`, `REQUEST=2`, `DEV_REQ=1`, `LAST_CMD=0x10000001` `CMD_DELETE`, `COUNTS=0x00010003` = 1 command + 3 draws, `GUI=0x00010002`, `CAPTURE=0x10C`, `MAIN_STATE=0x100`, `HEAD_WIN == OWN_WIN == 0x616630`).

**IFD2 decode and Canon palette ROM verification.**
- Offline decode of the copied `_MG_2761/2762/2763.CR2` IFD2 strips (384Ã—256 RGB) succeeded cleanly and matched Canon's JPEGs; the quantized 14-color palettes and 288Ã—170 preview buffers were normal and non-white.
- Disassembly of Canon 1.0.6 `SetYUVPaletteToDisplayDevice` (`0xFFA1173C`) â†’ `0xFFA112F8` â†’ `0xFFA13D4C` â†’ `0x89D4` (`0xC0F14080..BC`) confirmed full-range BT.601 YUV, offset-128 U/V, `flag >= 0xF0` mapping to opaque `0x03000000`, synchronous VSYNC commit, and that `REPAINT_HELPER` (`0xFF92F8CC`) does not rewrite the palette.

**Root cause (reproduced live in Unicorn on the exact deployed `9ac4ccb` binary + 1.0.6 ROM + `_MG_2762.CR2`).**
1. **IFD2 load vs `lab_preview` repaint starvation (primary cause of the white screen):** `q8_preview_load` passed IFD2 row `y = 0..255` to `lab_cancelled()` â†’ `q7_check_body(y)`. At `y = 64, 128, 192`, `q7_check_body` advanced `S.ui.dev_prog` to `64, 128, 192` and executed **3 repaints of the `DEV` tab** (`ROW:0040`, `ROW:0080`, `ROW:00C0`) â€” matching `Q7DIAG00.TXT` `COUNTS = 0x00010003` (`draw_count` delta = 3) exactly. When `lab_preview` then set `q8_lab.show = 1`, initialized `prog = 64`, incremented to `128`, and polled `128`/`136`, `q7_check_body` checked `progress >= S.ui.dev_prog + 64` (`>= 256`). That test was **false**, so `repaint_panel()` and `paint_lab()` **never ran**. Meanwhile `svc->palette(g_lab.yuv)` (`0xFFA1173C`) **did** run and programmed palette index `1` (the `DEV` tab's charcoal background ink) to pure white `(255, 255, 255)` (index `0` black, `2..15` photo colors), immediately turning the still-displayed `DEV` tab background pure white while its UI text and borders stayed visible.
2. **Premature `SET` unlock:** `lab_preview` set `q8_lab.shown = want` and cleared `q8_lab.rendering = 0` without verifying that `paint_lab()` actually painted the framebuffer. Pressing `SET` while white therefore set `q8_lab.commit = 1` and launched `develop_job` on `_MG_2762.CR2`.
3. **`INFO` repaint starvation:** pressing `INFO` inside Develop Lab set `u->menu_dirty = 1` in `q7_menu_cmd`, but `q7_check_body` never checked `u->menu_dirty` during an active job, so switching between `STOCK`, `GLITCH`, and `SYNC` did not repaint until the next dial step.
4. **Post-commit `develop_job` repaint starvation:** after `lab_preview` returned `1` and restored Canon's palette, `lab_job` entered `develop_job` without resetting `S.ui.dev_prog = 0` or repainting the `DEV` tab, leaving stale VRAM until `row >= dev_prog + 64`.
5. **Lifecycle & layout issues:** `lab_preview` called `svc->close(io->in_fd[0])` without checking `io->lost || !session_alive(io)`; `paint_lab` column offsets (`+8`, `+47`, `+83`, `+116`) overlapped 7â€“8 char stock names (`CINE800T`, `SUPERIA`, `VELVIA50`) with the Glitch label and `SYNC0` with `--`.

**Card timeline reconciliation.** `SL/S2762_00.JPG` (0 B, `12:04:18`) was created by `develop_job` after the accepted second `SET` and left 0 B when power-off/session-loss ended the job before the first JPEG flush (a clean cancel deletes partial JPEGs via `FIO_RemoveFile`, as verified in Q7/Q7b). `Q7DIAG00.TXT` (`12:05:10`) was recorded by a subsequent Trash (`CMD_DELETE = 0x10000001`) cancel during `lab_preview` after the 3 IFD2 draws (`COUNTS=00010003`, `T_EVENT==T_TOTAL==5130 ms`, 0 `SET`s) and flushed by the next job.

**Q8.3b fixes (`platform/q83-develop-lab-recovery`).**
- `runtime/sl_r78_30d.c` (`q7_check_body`, `q7_verify_relocate`): checks `u->menu_dirty` on every poll (`if (progress >= (unsigned)u->dev_prog + 64u) { u->dev_prog = (uint16_t)progress; u->menu_dirty = 1; } if (u->menu_dirty) repaint_panel(req);`), and drops a redundant `w[0..15] = 0` pre-clear in `q7_verify_relocate` (every bit is shifted out by the 4-byte load loop), keeping `r78.bin` at 7,724 B and load + BSS at 8,168 B / 8,192 B (24 B spare, `_image_end = 0x17FE2C`, `_bss_end = 0x17FFE8`).
- `payload/q7/q7.h`, `ui.c`, `main.c`: adds `render_gen`/`painted_gen` handshake (`q8_lab.painted_gen` updates only on `r == PANEL_ROWS - 1u` after all 170 photo rows of `render_gen` paint); `lab_preview` repaints first, verifies `painted_gen == gen` before calling `svc->palette()`, and fails closed with `Q8_E_DISPLAY` (`0x113`, `"PREVIEW DISPLAY FAILED"`) without touching Canon's palette if repaint did not complete; `q7_menu_cmd` refuses `SET` unless `!rendering && render_gen != 0 && painted_gen == render_gen && selection == shown`; `lab_cancelled` passes `row & 63u` (yielding every 8 rows without advancing `dev_prog`); `lab_job` resets `dev_prog = 0`, sets `menu_dirty = 1`, and repaints `DEV` before `develop_job`; `lab_preview` guards `svc->close` with `session_alive`; `paint_lab` uses non-overlapping columns (`+4`, `+54`, `+92`, `+123`, `+137`, `+206`).
- **Scene threshold note (R-94):** on `_MG_2762.CR2`, scene median luma (~199) straddles the bit-5 (`0xBF`/`0xC0`) boundary used by `bend.c`'s `CROSS` XOR, producing blurred export-vs-bent Î”E00 18.92 vs 4.67 (`IMG_8676`) and 7.14 (`_MG_2758`); recorded under R-94.

### 4al â€” Q8.3c Develop Lab preview quality: the Bayer grid, alternatives measured on 30D CR2s, error diffusion (2026-12-04, `[HOST]` `[EMU]`)

**Physical report.** Ari confirmed on the EOS 30D that the Q8.3b Develop Lab preview now works (the Â§4ak white panel is gone) but that its dither pattern is visibly distracting. Q8.3b (`2eabfa1`, `ENGINE.BIN` `e35a04cdâ€¦7a46`) quantised the 288Ã—170 render to 14 image colours plus black and white and mapped every overlay nibble with a 4Ã—4 Bayer threshold (Â±15 codes added to R, G and B alike) before a 5:5:5 nearest-colour LUT.

**Display facts that bound the choice (30D evidence only).**
- The overlay is Canon's 720Ã—240 4-bit surface with a 16-entry YUV palette (Â§4aa, Â§4ab; `0xFFA1173C`, Â§4ak). The lab draws 576Ã—170 nibbles (rows 2â€“171, bytes 4â€“291) and uses all 16 entries (0 black and 1 white double as the strip inks). No other display path is evidenced for the menu context: the YUV image buffers in `HARDWARE_MAP.md` follow the 5Dc layout family (`[RE]`, not 30D-verified for this use), so a full-colour layer was **not** pursued.
- A nibble is 0.444 of a row wide (720 columns and 240 rows over a 4:3 panel), so 576 nibbles Ã— 170 rows is already a 3:2 image. The panel is 2.5" 230k dots (`[DOC]`, about 320Ã—240 RGB triads), about 2.25 nibbles per dot horizontally and one overlay row per line. More horizontal resolution cannot reach the eye; a taller image (at most 192 panel rows minus the two caption strips) would gain under 13% and would change the paint/`SET` gating geometry. The IFD2 source is 384Ã—256. Resolution was therefore kept, and the work went into how the 16 colours are placed.
- Q8.3b's grid repeats every 4 rows (one LCD line each) and every 4 nibbles; vertically that is about 8 cycles/degree at 30 cm, where luminance contrast sensitivity is high, which matches the report.

**Method.** The Q8.3b `ENGINE.BIN` was rebuilt byte-identical (`e35a04cdâ€¦7a46`) and run in qemu-arm on copies of seven 30D CR2s: `IMG_8676` (sky gradient, wires), `IMG_9013` (night, lights), `_MG_2756` (stage, detail), `_MG_2758` (dark wall gradient), `_MG_2761` (saturated red object, carpet), `_MG_2762` (grey backdrop, figure) and `_MG_2763` (keyboard and mesh). Every stock's unquantised render and panel were dumped. A host prototype of `q8_preview_quantize` reproduced the ARM panels byte for byte (12/12 checked) and was used to sweep alternatives on those renders. Metrics (`tools/q8_preview_quality.py`): `grid4` (RMS of the 4Ã—4 phase means of per-nibble L* error), S-CIELAB Î”E (Zhangâ€“Wandell filters, 30 cm from the 2.5" panel, anisotropic nibble sampling), `sparkle` (â€° of flat-area nibbles > 20 Î”E76 off the render), block Î”E00 at 72Ã—42, L* bias, and stock distinctness kept on the panel (pairwise blurred Î”E00, panel Ã· render).

| Variant (host prototype, 7 scenes) | grid4 L* | S-CIELAB | sparkle â€° | block Î”E00 |
|---|---:|---:|---:|---:|
| Q8.3b Bayer Â±15 (ARM, 14 stocks) | 3.02 | 3.22 | â€” | 1.95 |
| No dither (14 stocks) | 0.03 | 3.47 | â€” | 2.11 |
| Bayer Â±8 (14 stocks) | 1.43 | 3.01 | â€” | 1.88 |
| Blue-noise 64Ã—64 threshold, anisotropic void-and-cluster, Â±15 / Â±10 (14 stocks) | 0.18 / 0.12 | 3.14 / 3.02 | â€” | 1.93 / 1.89 |
| Floydâ€“Steinberg (FS), full / 13/16 error (14 stocks) | 0.06 / 0.05 | 2.95 / 2.52 | â€” | 1.78 / 1.66 |
| FS in linear light, 13/16 (6 stocks) | 0.05 | 2.08 | â€” | 1.49 |
| FS 14/16, no clamp (6 stocks; Bayer on the same set: 2.99, 3.03, 2.47, 1.79) | 0.05 | 2.20 | 5.18 | 1.46 |
| FS full, carry clamped Â±16 (6 stocks) | 0.04 | 2.19 | 2.41 | 1.48 |
| **FS full, clamp Â±16, far-entry guard 20 codes (6 stocks; chosen)** | **0.04** | **2.31** | **0.96** | **1.52** |

Blue noise removes the periodicity but keeps Bayer's noise level. Plain FS has the lowest error but scatters isolated off-colour specks over flat greys and skies (cream dots on `_MG_2762`'s backdrop), because the carried error drifts toward a distant palette entry. Clamping the carry and refusing a pick more than 20 codes per channel (in the quantiser's own 2:4:3 metric) further from the pixel than the pixel's own nearest entry removes them at a small S-CIELAB cost. Linear-light FS scored best but depends on an unmeasured LCD response (R-96) and needs per-nibble table conversions, so it was not adopted. In the saturated scenes (`_MG_2761`, `_MG_2763`) most off-colour nibbles come from the 14-colour palette itself (carpet beige mixed from beige and red entries) and appear with both dithers, so `sparkle` is gated relative to the Bayer build.

**Q8.3c implementation (`payload/q7/lab.c` `dither_rows`).** Serpentine FS (7 | 3 5 1)/16 in sRGB codes over the 576Ã—170 nibbles (each preview pixel feeds two), carry clamped to Â±16, guard 9Â·20Â² in `dist3` units. The 7/16 carry and the two open cells below live in registers; each error cell is written once per row, the pixel's own nearest entry is looked up once per pixel, and each packed byte is stored once with its final value. The two error rows (3,468 B) share the halation stream buffer through an anonymous union (`_Static_assert`), so `sizeof(q8_preview)` and the lab arena do not change. The palette (median cut + k-means), its YUV programming, the render, repaint/`SET` gating (`painted_gen == render_gen`), Canon palette restore and export are unchanged. Mutants: `Q8_MUTANT=BAYER_DITHER` (the Q8.3b code) and `ED_UNGUARDED` (no clamp, no guard).

**Result on the ARM build (`tools/q8_preview_quality.py`, 7 CR2s Ã— 14 stocks, 98 renders byte-identical to the Bayer build).** Q8.3c vs Q8.3b: grid4 **0.041 vs 3.024** L* (max 0.105 vs 4.144); S-CIELAB **2.585 vs 3.218** (0.80Ã—; p95 8.51 vs 10.00; worst scene `_MG_2761` 4.20 vs 4.70); sparkle **2.39 vs 3.29 â€°** (all of it in `_MG_2761`/`_MG_2763`; 0.00â€“0.04 â€° in the other five scenes); block Î”E00 **1.699 vs 1.947**; mean L* bias +0.06 vs +0.23; stock distinctness kept 0.991 vs 0.983 (p5 0.915 vs 0.873). The unguarded mutant scores sparkle 15.56 â€° and S-CIELAB 3.64. Cost (qemu-arm): `q8_preview_quantize` 6.70 vs 4.54 ms best-of-30 (1.48Ã—), lab stock switch 36 vs 34 ms average, first preview 95 vs 93 ms; at the Ã—34 estimate about +0.07 s per switch on the camera. Module memory 149,168 vs 148,200 B (+968 B code), lab arena unchanged.

Remaining: the gain is a panel model until the operator steps Q1â€“Q4 in `docs/Q83_DEVELOP_LAB_30D.md` run on the camera (R-96). `VIEW LAST`'s luma preview (`ui.c` `paint_view`) still uses its own 4Ã—4 ordered dither over the live neutral inks; it was outside this change.

### 4am â€” JUMP opens a full-control panel through Canon's own MENU request (2026-12-07, `[RE]` `[EMU]`)

**Problem.** Q5c/Q6b proved the panel on hardware only from MENU â†’ Trash. From the shooting IDLE screen, JUMP opened the panel, but the rear dial and SET did not reach it. Canon's IDLE screen does not report a menu GUI mode to the MPU, so those controls stay with the shooting screen (R-78 row: "IDLE dial/SET remain restricted"). No second CFW is needed: Canon's own MENU button already uses the path that unlocks them.

**Canon's GUI-mode request (30D 1.0.6, `item1_MAIN_FIRMWARE.bin`).**

| Address | Role |
|---|---|
| `0xFF825930(mode, arg)` | Public request. Calls the callback in `[0x1E98]`, or does nothing if it is unset. |
| `[0x1E98] = 0xFF81B7C4` | MainCtrl's callback: `0xFF81B5E4(6, mode, arg)` posts MainCtrl event 6. |
| `0xFF81CD64` â†’ `0xFF81BD50` | MainCtrl's event-6 dispatch and its mode switch. Mode 2 (`0xFF81BE7C`) checks the busy word `[0x1C94]` and starts the MPU GUI-mode handshake (`0xFF93557C`). |
| `0xFF82AB34` â†’ `0xFF825978` | The MPU reply. GuiMainTask then runs SetGUIMode, which writes `[0x1E90]` and calls `[0x1E9C]`. |
| `0xFF81CB20(mode)` | A 12-way table that reports the new GUI mode to the MPU. In MENU mode the MPU forwards the rear dial (`0x82B`/`0x82C`) and SET (`0x812`). |

The Canon MENU button reaches the same entry: in the emulator, a stock MENU press (`0x80F`) in IDLE records `0xFF825930(2, 0)` from Canon code.

**Design (`runtime/sl_r78_30d.c`).** JUMP in IDLE (`[0x1E90] == 0`) passes the stock gates (`stock_allows_panel`, `capture_idle`) and then calls `0xFF825930(2, 0)`, the request Canon's own MENU button makes. It records the session in `jump_request`. The panel waits up to `JUMP_POLLS` (2 s) for `[0x1E90] == 2` with the LCD on, then opens over Canon's Menu window. If MainCtrl refuses (busy, capture, power-off), the session is dismissed with nothing allocated or drawn. The guest never drives the LCD: Canon's Menu turns it on, so the Q5 LCD-wake calls `0xFF8497BC`/`0xFF8497E4` were removed. While Canon is entering its Menu, its own commands do not cancel the session. The guest's close keys (JUMP, MENU) call `0xFF825930(0, 0)`, so the user returns to shooting, not to Canon's Menu. Canon-driven endings (half-shutter, capture, a stock modal, PLAY) leave the mode to Canon and make no request. A MENU â†’ Trash session never asks Canon to leave its Menu. MENU â†’ Trash is unchanged. The ROM fingerprint now pins `0xFF825930`, 38 words in all (`0x8411939D`/`0xAA5FA395`). Resident load+BSS is 8,168 / 8,192 B, unchanged.

**Emulator evidence (`tools/r78_check.py` `jump_menu_entry` and the updated scenarios).** In dark IDLE, JUMP records exactly one guest `(2, 0)` request. Canon's Menu window comes up with the LCD on. The panel's window is parented to the Menu window and its controller heads the CtrlSrv stack. DIAL, SET and INFO reach Silver Lantern and never Canon's IDLE handler `0xFF8249E8`. JUMP and MENU closes free the window, request `(0, 0)` and return to the shooting background with the LCD off. Half-shutter and PLAY endings make no guest request. A Trash session closes back to Canon's Menu. A Canon command during entry does not cancel the session. A refused request (MainCtrl never switches) opens nothing in 21 polls. Six negative controls fail as expected: no request, open without Canon's Menu, close stays in the Menu, close after a Canon dismissal, IDLE requested on PLAY, and an internal command cancelling the session. The fixture models MainCtrl's reply: it hooks the event-6 post and performs the Menu window, mode and LCD changes Canon would make. The MPU handshake is therefore **not** emulated, and the dial unlock is an `[RE]` reading of `0xFF81CB20`, not a measurement.

**Open (R-59, R-78).** Confirm on the camera that JUMP in IDLE opens the panel over Canon's Menu, that the rear dial and SET drive it, that JUMP and MENU return to shooting, and that half-shutter still exits at once.

### 4an â€” JUMP owns the whole screen; the Develop Lab in full colour on Canon's image plane (2026-12-08, `[RE]` `[EMU]`)

**Problem.** From JUMP, Canon's Menu (Â§4am) stayed visible around the 592Ã—192 panel at (64, 24).
The owner wants the JUMP menu to be its own screen, with full colour. The Develop Lab looked
frozen: the one successful Lab commit took 190 s at full size (card log, 2026-12-07).

**Whole screen (no flash).** The guest window is now the whole 720Ã—480 overlay
(`runtime/sl_r78_30d.c`: `PANEL_X = PANEL_ROW = 0`, `PANEL_W = VIEW_W`). The module's
`Q7_OP_SCREEN` paints each of the 240 rows: the panel at (64, 24) as before, and the margins in
the panel's own background ink. No Canon pixel remains; it is a RAM-only change.

**Canon's image plane (30D 1.0.6, `item1_MAIN_FIRMWARE.bin`).**

| Address | Role |
|---|---|
| `0xFFA12F08(buf, x, y, w, h, cb, arg)` | Latches the next VRAM buffer: `[0x1BAEC]` address, `[0x1BAF0..0x1BAFC]` x, y, w, h, `[0x1BADC]`/`[0x1BAE0]` callback and argument; `[0x8B38] = [0x8B3C] = 1`. Refuses x not a multiple of 8, or x + w / y + h beyond the screen. |
| `0xFFA14914` | Screen geometry: 704 wide on the LCD (`[0x8D60] == 0`), 720 on TV; 240 high; at most 720Ã—576. |
| `0xFFA12DC0` / `0xFFA12190` | VRAM is YUV 4:1:1 at wÂ·hÂ·3/2 bytes with a fixed 1080-byte row stride. |
| `0xFFA13074` | Sets `[0x8B38] = 2` (the Live View layer state). |
| `0xFFA12BC0` | Commits. With `[0x8B38] == 1` it calls `0xFFA14830` (layer byte `[0x8D66] = 0xF5`, `[[0x8B44]+0xDC] &= ~0xA`); with 2 it calls `0xFFA14868` (`0x0A`). |
| `0xFF8636C8` | Playback's RefreshImageVram: `0xFFA12F08` then `0xFFA12BC0`. |
| 20Da Live View path | `0xFFA14320`, `0xFFA12F08(buf, 0, 0, 704, 240, 0xFFA0A4CC, 0)`, `0xFFA13074`, `0xFFA12BC0`, `0xFFA13FDC`. The callbacks only log (`0xFF865694` "CompleteChangeDisplayCBR"). |

**Design (`payload/q7/main.c` `canon_image`, `lab.c` `q8_plane_fill`).** COLOR FULL renders the
Lab preview into a 1080Ã—240 buffer as `U Y0 V Y1 Y2 Y3` (signed U/V, BT.601) at the photo
window's position, black elsewhere, cleans the D-cache and passes the uncached address to
`0xFFA12F08(buf, 0, 0, 704, 240, 0, 0)` and `0xFFA12BC0`. Overlay palette entry 2 (flag `0x00`)
becomes transparent over the photo window. It refuses (and the Lab falls back to 16 colours)
on TV out, with the LCD off, when Canon has no buffer latched, or when the layer byte is not
`0xF5`/`0x0A`. Before the first show it saves Canon's five words and layer byte. COLOR 16, a
refused re-show and every exit restore them (`0xFFA13074` again for layer `0x0A`) before the
buffer is freed, but only while the plane still holds our buffer: a frame Canon latched itself
meanwhile (playback) is kept. When the restore is unsafe (power-off) or fails, the buffer is
never freed or written again.
`MODULE_ROM_WORDS` fingerprints each called entry.

**Emulator evidence (`tools/r78_check.py`).** `lab_full_colour` (in `lab_preview_session`) stubs
the three entries with the behaviour above and checks: the request (704Ã—240, uncached), the commit
and layer byte, entry 2 transparent with every photo-window byte `0x22`, black outside the window,
`COLOR:FULL`/`COLOR:16` captions, that COLOR 16 restores Canon's words and layer and repaints the
same render in 16 colours (plane within mean |Î”RGB| 12 of the 16-colour preview), and that MENU
restores the plane before the heap returns to baseline. A frame Canon latches mid-lab survives
COLOR 16 and a stock change in FULL, and is the one MENU restores. The original Part 1 runs with no buffer latched and so
covers the refusal fallback. Controls: `jump_leaves_canon_margin`, `lab_full_opaque_overlay`,
`lab_color16_keeps_plane`, `lab_plane_not_restored`, `lab_restores_over_canon_frame`.

**Open (R-101).** The byte order and chroma signedness are the CHDK/ML convention for DIGIC II,
not a 30D measurement. Whether the plane shows in Canon's Menu mode, the 704-to-720 horizontal
alignment of plane and overlay, and Fast-size timing on the body are unmeasured.
### 4an â€” Live View control chain: MPU class `0x83` to `LiveviewImage`, and an empty key stub (2026-12-07, `[RE]`)

Traced by disassembling `item1_MAIN_FIRMWARE.bin` (1.0.6). Full table and plan in
`docs/LIVE_VIEW_PLAN_30D.md` (S4 trace).

- MPU class `0x83` arrives at `IFControl 0xFF81DA80` and is posted to MainCtrl as message type 4
  (`PostMainMessage 0xFF81B5E4`). MainCtrl's `0xFF823EF0` dispatches acts `0x80..0x8B` through the
  table at `0xFF823DF4`.
- `IFControl` posts a heap copy `{len - 1, data[0..len-2]}`. Act `0x83` (`0xFF824044` â†’
  `0xFF821E74(copy + 1)`) is the start. It parses 4 data bytes (mode `âˆˆ {1,2}`, two halfword
  fields and a Tv code),
  allocates 12.16 MB from the memory suite (`0xFF93ECE0(0xC29238, 3)`), calls `LiveviewImage
  0xFFA06120`, inhibits release through the MPU (`0xFF81F20C`, `"[MAIN] inhibit release"`) and
  sets `[0x27160] = 0x400`. Act `0x84` (`0xFF8240A8` â†’ `0xFF822100`) is the stop.
- None of these functions issues a mirror or shutter command. On the 20Da the MPU does the
  mechanics before it sends `0x83`.
- `[MC] LView Sw` (`0xFF822188`, acts `0xA3..0xA8`) calls `0xFFA06404`, which on the 30D is an
  empty stub: `str r0, [fp, #-0x10]` then return.

Consequence: Live View on the 30D needs a source for the mirror-up, shutter-open state.
The film preview filter for a live frame is `[SRC]` `[HOST]` `[EMU]` (R-102).

Sensor cleaning, traced in the same image (`[RE]`; full table in `docs/LIVE_VIEW_PLAN_30D.md`):

- The Menu item (`0xFF84FAE0` â†’ `0xFF86823C`) requests GUI mode `0x24` (`0xFF825930(0x24, 0)`).
  Mode `0x24`'s handler (`0xFF81C438`, table `0xFF81BD70`) sends MPU class `0x62` subcode `0xB`
  through `0xFFA66A18`. Class `0x62` is sent only from modes `0x24`â€“`0x27`, and only this item
  requests mode `0x24`.
- The callback `0xFF8682B4` reads properties `0x61` and `0x64` and either shows error `0x9C` or
  opens `MnSensorClean 0xFF8683D8` (handler `0xFF867FC4`). Its OK (`0xFF868158`) requests GUI mode
  `0x13`, sleeps 200 ms, then requests mode 0. Nothing else in the ROM requests mode `0x13`.
- Mode `0x13` (`0xFF81C210`) is ReqGuiLock. The lock path sends MPU `0x60 {1, 0}` and sets
  `[0x1CA4] = 1` (`0xFF81C6C8`); the unlock path stores 0 (`0xFF81C2E8`). `[0x1CA4]` holds only
  0 or 1 (readers `0xFF81B8E4`, `0xFF81CD00`), so `[0x1CA4] == 1` marks cleaning started.
- IFControl's tail for class `0x83` (`0xFF81DAEC`) returns when `data[0] âˆˆ {1, 2}`; only other
  modes reach `0xFF8116E4`. `p[1]` and `p[3]` go to `[0xFF98+0x10/0x12]`, beyond the 4 words
  `LiveviewImage` copies to `0x265A0`. Act `0x84` does not read its data.
- The main CPU sends no mirror command in any of this; the MPU does the mechanics.

Whether the sensor and readout run during cleaning, and whether MainCtrl accepts act `0x83`
there, is unknown. E1 (`payload/q7/lvprobe.c`) asks the camera; it is `[SRC]` `[EMU]` and
M1-reviewed, not run (R-101).

*2026-12-08, first E1 camera run (`[EXEC]` for the observations only):* the **Live View test**
row showed `ARMED`. After the cleaning OK the mirror went up and the LCD went off. The CF lamp
never lit, and the card had no new file, so the module never loaded. Cause, traced (`[RE]`):
`[0x1CA4]`'s reader `0xFF81CD00` calls `0xFF8496F4` ("[DISPPOW] DisableTurnOnDisplay"), whose
first call `0xFFA14C14` stores 1 to `[0x8E78]` (`0xFFA14C30`, from EnableTurnOnDisplay
`0xFF849740`, stores 0). The resident's card lock required `[0x8E78] == 0` through
`stock_allows_panel()`, so it refused for the whole cleaning. E1b skips the screen checks while
the probe is armed and `[0x1CA4]` is set; the card-safety checks stay.

*2026-12-08, second camera run (E1b, `[EXEC]` for the observations only):* same result: `ARMED`,
mirror up, LCD off, CF lamp never lit, the card's FAT and `SL/` unchanged apart from access dates
(raw image `D:\SilverLantern_Qual_014cfbf\card\e1b-run1-ro\after-64mib.img`). Correction to the
E1 trace (`[RE]`): `0xFF81CD00` is not reached by the cleaning. Its only caller is `0xFF8244A0`,
MainCtrl act handler `0xFF824494` (table `0xFF823DF4`, entry `0xFF823ED8`, next to
`mcNoticeShutdownFactor`): with data 0 and `[0x1CA4]` set it disables the display, inhibits
release and starts `DefectsDetectTask` (`0xFF81D144`, priority 21: 12.7 MB from the memory suite,
then MainCtrl event 6/0x13), so it runs on the power-off that ends a cleaning. The cleaning OK's
lock path (`0xFF81C2F4`) only counts `[0x1C84]`, sends MPU `0x60 {1, 0}`, calls `0xFF823364`
(DisableAutoPowerOff) and sets `[0x1CA4] = 1`; the dark LCD is the 30D's normal shooting state
after the Menu closes. Which resident gate stops the probe is not known from the ROM.
E1c is a diagnostic build (`SL_LV_DIAG=1`, `[SRC]` `[EMU]`): while `[0x1CA4]` is set the CF lamp
flashes, every 3.2 s, the furthest gate reached (1 capture busy, 2 card lock refused, 3 module
load failed, 4 module ran) through Canon's lamp routines with hold 0; a retired guest holds the
lamp lit; no flashes means the probe branch never saw the armed lock. To fit the 8 KiB reserve it
leaves Canon's Menu open after JUMP and runs no panel Develop job.

- ~~Determine the `AUTOEXEC.BIN` load base and the bootloader's card-image behaviour (B-R1,
  H-6)~~ â€” done `[RE]` `[EMU]`, Â§4q. Next on route B: the read-only flag readout D-FLAGS
  (`docs/BOOTLOADER_ASSESSMENT_30D.md` Â§7.2), then the M4 decision. *Reviewed 2026-12-02
  (Â§4r):* the zero-write D-FLAGS-0 comes first. D-FLAGS crosses R-62.
- ~~The runtime's entry state (R-63). Do Canon's DTCM-window literals address the DTCM? What do
  `0xC0400004` bit 1 and the `0xC0200000` masks do? And how much does an uncached session cost
  against a stock boot?~~ The entry was reconciled offline (Â§4s), so the DTCM question and the
  uncached cost no longer apply. Still open:
  - the meaning of the dropped `0xC0400004` bit 1 and the `0xC0200000` masks;
  - ~~the CF interface state that stage 2 leaves~~ matched to the flag-set fallback at the GPIO
    level (Â§4t, LC7); the CF controller block `0xC0203000` is still not compared;
  - boot time with the flag set, with and without a card (R-76).
- R-78 (Â§4u): verify on-camera task and window lifetime, LCD and palette state, and capture
  and shutdown timing before route-B use. The offline read-only profile uses CtrlSrv
  observation, and retains no storage state that would require a synchronous hook.
- Which Canon callers hold the CF lamp (pass 1 to `0xFFAD121C`/`0xFFAD1228`), and whether the
  routines run with interrupts masked.
- ~~The erase-free flag clear (R-62, R-76): trace the calling context of the bypass primitives,
  and the exit and timeout of the poll at `0x10162C`.~~ â€” traced, built, and `[EMU]`-verified
  (Â§4v, `payload/recovery/clear_bootflag/`, `docs/RECOVERY_PAYLOADS_30D.md`; hardware `[EXEC]`
  remains behind M4).
- R-80: the MPU's behaviour while Canon's sector-0 RMW runs inside the `{0x61,1}` error-dialog
  session, without `{0x61,2}`/`{0x61,3}`; and the RMW's duration. Both are observed in Q2.
- The MPU's acknowledgement of `{0x61,2}` in a session the main firmware did not open (B-R2):
  the bootloader sends nothing to the MPU, so this needs MPU-side evidence.
- Decode `FlavorLutParam` / `CrwParam` formats â€” may let us ride Canon's own Picture Style
  LUT hardware for Phase 3 instead of a pure software pipeline.
- Confirm RAM budget on the 30D (less than the 5Dc's; affects full-res tiling in Phase 5).
- Establish an instruction-side install path for a cached hook, or keep it withdrawn.


## 6. Darkroom registration and fusion [HOST]

The integration tests use two kinds of evidence. Bridge tests decode genuine
Canon EOS 30D CR2s, including repeated bytes as a deterministic input for
registered exports. Numerical tests develop a genuine image, then apply known
bilinear translations and rotations plus deterministic RGB noise to create four
frames with ground-truth transforms. The two fixtures are independent scenes.

The half-resolution registration plane places its first sample at the centre
of the source block. The adapter scales translation and the rotation centre
back to input pixels, then inverts the affine map for super-resolution. Native
tests detect a missing scale factor, a reversed rotation and a missing
pixel-centre offset. The no-rotation gate for noisy translated inputs is
0.35 input px (0.175 plane px). The worst measured error across the two scenes
was 0.265 input px.

SR's back-projection uses a 0.55 px blur kernel and can amplify residual noise
in an already-developed input. The genuine-image native-scale test sets a
34 dB fidelity floor against the developed reference and requires a 1 px
displaced comparison to fail that floor and lose over 6 dB. A separate
known-truth, simulated sampling test measures recovered detail against bicubic.
An independently captured matched burst and measured optical ground truth
remain open. See the integration entry in `VERIFICATION.md`.

## 7. Optional Vulkan backend for the experimental SR engine [SRC] [HOST]

**Question.** Can the desktop multi-frame SR reconstruction use the RTX 4060
and the Radeon integrated GPU without moving camera code, changing the CPU
result, or making GPU support a build requirement?

**Design finding.** The tile-shaped split works cleanly: sr.c keeps frame
extraction, streaming readers, noise estimation, tiling and sRGB encoding, and
hands the padded high-resolution support to a portable job interface. The
Vulkan layer owns only device state, buffers, descriptors, dispatch and staging.
The embedded engine and the ARM alpha never include it, and make without the
Vulkan option is unchanged. The two expensive stages are stage-A splat and
stage-B residual/back-projection; the regulariser is small but is kept on the
device so a tile makes one round trip. On the CPU, stage B plus regularisation
is 1.027 s of the 1.064 s 2x run (96.5%, measured by running iterations=0).

**Numerical findings.** A gather formulation of stage A is not automatically
equivalent to the CPU's scatter. Two unit mistakes were found and fixed before
any speed claim:
1. The packed lin and 
es offsets are float indices, while confidence and
   weight offsets are pixel indices. Using pixel units for the RGB arrays made
   frame 1 read one third of the way into frame 0; the one-frame and constant
   tests passed while multi-frame textures failed.
2. The stage-A candidate radius must be the inverse-transform bound
   support/scale * ||inverse linear|| + 0.708, not support * ||inverse||.

After the fixes, the full 2x GPU image differs from the CPU by at most 4 codes
(RTX 4060) / 5 codes (Radeon iGPU), mean 0.0004 code and 80.67/81.35 dB; the
focused masked test reports 1 code and 90.96/89.71 dB. The difference is
accumulation order and transcendental rounding, not a different operator.

**Transfer finding.** Staging on write-combined host-visible memory spent
85% of a quick run's wall time in host copies. Selecting cached+coherent
host-visible memory moved the same bytes but cut that share to 13% and changed
the measured 2x speedup from about 5.9x to 100.05x (RTX 4060). Transfer remains
a measured cost: 10.6 MiB per 2x run, 10.3% of wall on the RTX and 3.0% on the
Radeon iGPU.

**Tile-plan finding.** sr_choose_tiles() was applying
sl_tile_height_for_ram() as a secondary cap, although that shared helper
already returns a height divided by row width. A 480x360 2x run therefore used
192x5 tiles and re-extracted halos 96 times. The experimental planner now uses
its own sr_estimate_tile_bytes(); the same CPU run fell from 4.287 s to
1.064 s. engine/src/tile.c was not modified, and the frozen photography
manifest remains 37/37.

**Result.** Measured median wall speedups for the complete reconstruction on
480x360, 8 frames, 5 iterations: 119.55x/34.75x at 1x, 87.87x/23.59x at 1.5x,
100.05x/27.19x at 2x and 151.69x/29.93x at 3x (RTX 4060 / Radeon iGPU). Peak
backend allocation is 3.4 MiB at 2x. Unsupported configurations refuse with a
reason and leave the CPU result byte-identical. Full tables:
engine/experimental/superresolution/gpu/vulkan/RESULTS_GPU.md; self-review:
VERIFICATION.md; residual risk: R-75. This is [HOST] only; no camera,
DIGIC II, ARM or deployment inference is made.
