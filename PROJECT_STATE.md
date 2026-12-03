# PROJECT_STATE — Silver Lantern (Canon EOS 30D Digital Film Engine)

## Current engineering state (2026-12-03)

This is a branch-aware documentation snapshot. Source code on master has not been merged with the newer development branches. The pinned branch records below supersede older status statements in the historical ledger.

### Camera hardware milestone

- [Physical platform 1758512](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md): S0 single-card backup, Q1 diagnostic, Q2 bootflag change, Q3 native passthrough, Q4 task residency, Q5c native status panel and Q6b interactive four-tab menu are recorded as physically successful on one EOS 30D with firmware 1.0.6. Q3 produced nine decodable stock JPEGs recovered from FAT16; Q4 produced six directly readable stock JPEGs.
- Q6b provides FILM/EXP/SYS/PAL tabs, neutral palette and native dial/SET editing in Canon MENU context. JUMP-from-idle opens a panel but dial/SET remain restricted there. Its exact binary is 7,732 B, with load+BSS 8,136 B of 8,192 B. A live heap sample reports 2,160,404 B (2.06 MiB) free. Neither total free heap nor the static frame sizes prove peak capture headroom.
- R-82 FAT12/FAT16 mismatch corrected in the card builder; Q4 verified the corrected geometry. R-83 lock-free diagnostic strip removed by Q6. R-80 enabler MPU behavior mitigated on this body by the successful Q2 run; interrupted-write recovery remains unverified. Both formal release gates remain WITHHELD.
- Q7 actual on-camera CR2 development is next. The menu values are not demonstrated camera photography algorithms.

### Parallel development

- [Functional alpha a57eda5](https://github.com/NVCLOC/silver-lantern/commit/a57eda5) contains the headless runtime, host GUI real develop integration, consolidated desktop sources and the reviewed 30D slice correction with a recorded three-file re-freeze ([photography state](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md)). Its native R-78 variant is not Q6b. At this snapshot it is 13 commits ahead / 10 behind the hardware branch from common base 87a235c; reconcile without losing the proven Q6b behavior. The older architecture branch recommended rather than performed the re-freeze.
- [Portable correction 3f7c210](https://github.com/NVCLOC/silver-lantern/blob/3f7c210/docs/CR2_30D_PORTABLE_PROPOSAL.md): zero RAW sample differences on four real 30D CR2s versus dcraw and LibRaw, 25,800 B ARM decoder arena, 297,784 B default session+job arenas; no on-camera photographic claim.
- [Architecture d9c735d](https://github.com/NVCLOC/silver-lantern/blob/d9c735d/docs/ALPHA_INTEGRATION_30D.md): storage policy bridge with real-file host evidence; trial corrected alpha text 196,604 / 196,608 B, only 4 B headroom in that trial. This is not the Q6b startup reserve.
- [CF policy 846b1ba](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md): 24,088 assertions with a genuine RAW, 115/115 mutation controls rejected; separate unapplied signed-shift correction proposal. Capture/shutdown exclusion, file identity and durable publication remain hardware dependencies.
- [Six-tile GUI 4fcb0f9](https://github.com/NVCLOC/silver-lantern/blob/4fcb0f9/HANDOFF.md): host simulator, 200 incremental/full render comparisons, 13 screenshot baselines and 9/9 controls. Distinct from four-tab Q6b.
- Desktop baseline [e25c033](https://github.com/NVCLOC/silver-lantern/blob/e25c033/docs/DESKTOP_PIPELINE.md), HDR/film [31145c2](https://github.com/NVCLOC/silver-lantern/blob/31145c2/HANDOFF.md), Vulkan [81a0d17](https://github.com/NVCLOC/silver-lantern/blob/81a0d17/HANDOFF.md), library/batch [8da2207](https://github.com/NVCLOC/silver-lantern/blob/8da2207/HANDOFF.md), and [consolidated pipeline](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/DESKTOP_PIPELINE.md). Host features include registered denoise/SR, HDR, float LUTs, 16-bit advanced film, TIFF/DNG, SLN, recipe assets and persistent queues. Genuine matched bursts/brackets, cross-feature regression, measured film fidelity and camera compatibility remain separate questions.

**Coordinator priority:** preserve Q6b physical baseline; reconcile the orchestrator's corrected decoder and headless runtime; qualify Q7 memory placement and CF interlocks; establish a separate developed JPEG on the real camera before promoting a photographic feature. Then progressively qualify settings, film, sequence and Fusion functions. Live View remains research only. See [FEATURES.md](FEATURES.md) and [ROADMAP.md](ROADMAP.md).


---


_Last updated: 2026-12-02 (R-78 normal-operation coexistence)_

Silver Lantern is a focused, lightweight DIGIC II / VxWorks firmware extension for the
Canon EOS 30D, plus a host-side computational-photography engine shared between the
camera and offline development. It is **not** a full Magic Lantern port; it reuses the
existing DIGIC II/VxWorks runtime work (ML 5Dc port, 400plus, 350D boot tooling) and
adds a film-simulation / multiple-exposure / low-light / live-view layer on top.

## Verification legend

Every claim in this repo carries one of these tags. Never promote a lower tag to a
higher one without the stated evidence (see `VERIFICATION.md`).

- `[SRC]`   source code implemented (compiles).
- `[HOST]`  host unit/integration test passed on a PC.
- `[EMU]`   runs under QEMU / firmware emulation.
- `[EXEC]`  custom code demonstrably executed on a physical EOS 30D.
- `[FEAT]`  a camera feature demonstrably works on a physical EOS 30D.
- `[PHOTO]` photographic image quality validated against reference captures.
- `[RE]`    reverse-engineering fact derived from the firmware image (addresses, strings).
- `[DOC]`   fact from vendor documentation / manuals.

## Current architectural priority

**R-78 is the sole architectural priority.** The offline EOS 30D 1.0.6 alpha
task opens a read-only status panel with JUMP on Canon's shooting screen when
the rear LCD is already on. CtrlSrv still forwards stock commands. Canon owns
the compositor, capture, CF recording and shutdown. The prototype uses a
volatile input callback, a Canon-managed window and read-only capture and
power checks. `docs/R78_COEXISTENCE_30D.md` records the traces, tests and
remaining qualification. The evidence is [SRC] [RE] [EMU].

The task runs only in the offline fixture. Normal-operation loading and
physical shooting with the panel active still require evidence. The
photography engine remains frozen and the FIR and autoload gates remain withheld.

## Previous bootloader evidence

**Bootloader fact probe ran on the EOS 30D and returned to stock shooting** (`[EXEC]` `[FEAT]`).
The operator completed the LCD loop, shut down with the power switch, then booted Canon 1.0.6
and saved a test photo. Page `00` showed CRC-32 `F2139226` and `0E496` non-erased bytes.
The window contains `AUTOEXEC.BIN`, `EOS_DEVELOP` and `BOOTDISK`. The string references,
card marker offsets, autoload behaviour and forced recovery still need a complete bootloader
image. `tools/bootrom_verify.py` checks a captured image against this body's probe fingerprint.
The probe was recorded as input to later backup and recovery qualification.
The FIR and autoload release gates remain withheld. See `VERIFICATION.md` for the run record.

**M1 bootloader video capture: rebuild reproduced, physical run awaits operator authorization**
(`[SRC]` `[HOST]` `[EMU]` `[RE]`; no `[EXEC]` for the capture). The candidate and its
[M1 review and handoff](https://github.com/NVCLOC/silver-lantern/blob/431e33a63ad686fdd5fec760fc0e907f7c025f5d/docs/BOOTLOADER_CAPTURE_30D.md#6-m1-hand-off-prepared-not-executed)
are pinned at `431e33a` on `platform/bootrom-video-capture-8e3d` (R-61 review; `7369929`'s FIR
`e8267475…` is NO-GO). On 2026-12-02, three fresh builds of `431e33a` reproduced blob
`5502a172541c0677d9e65c86bf040441e47ecefb11d97c076811f77911971803` (2,228 B). Two fresh FIR
builds reproduced `30D00107.FIR` SHA-256
`85eb1a4e34dec9c08bf418201571ae8937fc084a45dbc63cd450898879a2b2b8` (1,069,748 B).
- Toolchain: arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7.
- `bootcap_fir.py` passed with 19/19 controls rejected. `bootcap_m1_review.py` A–D passed with
  6/6 mutants rejected.
- `transition_audit.py` passed (`fails=-`). `test_bootcap_decode` (18) and `test_bootrom_verify`
  (7) passed, including the two-pass H.264 test.
- The host decoder runs on WSL Python 3.12.3, numpy 1.26.4 and Pillow 10.2.0, with Windows
  ffmpeg/ffprobe 9.1.
- Every ROM and every video frame was synthetic.

The operator procedure is §6 of that document. The decoder must print `PASS` with CRC-32
`F2139226`. This run writes nothing to the camera. Release gates are unchanged.

The probe source is `b32e147` and its
[M1 review and handoff](https://github.com/NVCLOC/silver-lantern/blob/3be0c17f84fabd4c18389cb4a7b2ec04ed201615/docs/BOOTLOADER_PROBE_30D.md#7-m1-hand-off-prepared-not-executed)
are pinned at `3be0c17` on `platform/normal-load-prereq-4d1a`. Two independent rebuilds
matched FIR SHA-256 `cb04b836f96191bf56aa3a750e0643654e7c06fba6f0a53d9e604ac41695fbc6`.
The probe rejected 10/10 controls and the access/protection review rejected 7/7. The
transition audit still reports its reviewed `F` flag for flash addresses used as search keys.

The consolidated runtime (`80fb681`) and JUMP toggle (`728d0aa`) are ancestors of the
reviewed commit. The 1.0.6 input trace, host JUMP tests and all 173 host/ARM acceptance
checks passed on that line. The physical normal-operation loader, display callback,
memory grant and playback state still need evidence before a camera alpha test.

**2026-12-01, normal-boot feasibility: no supported architecture today `[RE]`, offline.**
- Flash geometry closed: sector 0 (8 KB) holds the marker and the bootflag; board adjustment is
  in sector 1.
- Official type-4 items go to the ROM manager's `ProductParameter` store, never `UserSetting`.
- The lifecycle model counts recovery only on `[EXEC]` edges, with power loss injected at every
  step:
  - the menu-launched route A recovers;
  - the bootflag route recovers only if the unknown bootloader and MPU behaviour and the
    sibling-only card-removal fallback are assumed;
  - a modified main image has a dead end at any evidence level.
- P09 and P11 stay BLOCKED, as a recorded no-go. Details: `docs/NORMAL_BOOT_FEASIBILITY.md`.

**2026-12-01, startup/recovery evidence review (offline):** all public Canon 30D updates
(1.0.4, 1.0.5, 1.0.6) carry no type-5 bootloader item, so the bootloader cannot be obtained
from a public update. The public 30D-specific research, verified artifact hashes, maintainer
questions, sibling-vs-30D evidence split and the read-only acquisition plan are in
`docs/30D_STARTUP_RECOVERY_EVIDENCE.md`. No camera, card, flash or MPU was touched.

**2026-12-01, one portable runtime `[SRC]` `[HOST]` `[EMU]`:** `runtime/` is now the only runtime.
`alpha/` and the earlier lifecycle adapter are merged into it.
- It keeps alpha's v0.2 contract table, platform arenas and cooperative step.
- It develops genuine EOS 30D CR2s through the contract (`file_read_at`). The output is
  byte-identical to the engine's stdio pipeline.
- It loads, shows, saves and applies the v2 configuration settings. Halation, bloom and NR are
  saved but not yet rendered.
- Results: 247 host checks with each of 4 CR2 fixtures, and 15/15 negative controls. The ARM
  build under qemu-arm gives the same JPEGs as the host.
- Everything runs on simulated platform services only. An offline EOS 30D adapter
  (`runtime/sl_30d.c`, `docs/PLATFORM_ADAPTER_30D.md`) now implements the v0.2 table over
  emulated display, input and memory services and explicitly disables storage, Live View,
  RAW capture and exposure. 188 adapter checks, 12/12 adapter controls, `[HOST]` only; no
  camera adapter has run on hardware.

Details: `VERIFICATION.md`, "One portable runtime".

**2026-12-01, emulated GUI coexistence `[SRC]` `[HOST]`:** `gui/sl_gui_coexist.c`
arbitrates one display owner between a stand-in stock menu/shooting state and the portable
Silver Lantern menu. Entry requires the stock menu and an idle shutter; exit returns to the
stock cursor; MENU and shutter controls always reclaim the display; a guest fault releases
it. Stock input/state and shooting state are compared across sessions. 636 checks, 9/9
negative controls, 23/23 screenshot parity, ARM cross-compile OK. Host-only: U05 remains
BLOCKED and no concurrent-coexistence claim is made. Details: `docs/GUI_COEXISTENCE.md`.

**2026-12-01, native GUI in the volatile diagnostic context: conditional `[SRC]` `[HOST]`.**
The canonical portable GUI (`gui/sl_gui_model.c`, `gui/sl_gui_render.c`) was assessed against
the demonstrated 30D flasher session, not against normal camera operation. ARM armv5t
measurements: 48,591 B reachable interactive image (45,927 B code/rodata + 2,664 B state),
2,304 B worst render stack, no framebuffer and no heap in the render path. An offline preview
drives the unchanged model/renderer through a host model of the only evidenced surface:
560×200 window-local, packed 4bpp, `fill_rect` only (`blit_span = NULL`), 16 checks, 3,183
fill calls for a Home redraw. Verdict: **not operable as-is.** The 320×240 GUI does not fit
the 560×200 window; BACK/MENU is not delivered; `snprintf`/string/`memcpy` and
`__aeabi_idivmod` are unresolved; the stack, `GUI_CTX` geometry and colour mapping are
unmeasured. No deployment, no persistent change. Details:
`docs/GUI_DIAGNOSTIC_FEASIBILITY.md`, `RISK_REGISTER.md` R-28/R-29. U05 remains BLOCKED.

**2026-12-01, master consolidation (host-side integration):** platform research (CF readonly,
firmware recovery assessment, native display verify), stack diagnostic corrections, native
GUI/span backend, V3 branding, config backend, bounded RAW decoding, LJ92 header/scratch
corrections, JPEG reliability (begin/data/dest safety), film row adapter, and streaming
spatial film effects consolidated on `integration/master-consolidation` from current master.
Host verification: engine `tests/run` 157 pass, `test_jpeg_stream` 654 pass,
`test_film_stream` 317 pass, `test_film_jpeg` 154 pass (1282 total, 0 fail); GUI parity 23/23;
engine ARM cross-compile OK; `cf_startup_check` PASS 4/4, `cf_readonly_check` PASS 6/6,
`recovery_check` PASS 8/8, `m3_checks` PASS, `transition_audit` PASS; `test_sl_text_fir` 7/7
negative controls rejected, `test_sl_input_fir` 17/17 rejected. No camera access, no deploy.
Prior volatile-coexistence/platform state remains as below.

**2026-11-30, volatile coexistence: cause of the failed runtime transitions established `[RE]`
`[EMU]`.** A firmware update is an MPU-supervised session: the menu sends `{0x61,0}`, the main CPU
saves settings and resets itself by watchdog, and Canon's code ends the session only by an MPU
power-off. The warm restarts (A, A2, S-DRAW0) and the resident build replaced Canon's flasher and
started the main firmware inside that open session. Sequential coexistence (SL session, then
stock photography after the power switch) works through Canon's own exit; concurrent coexistence
has no Canon-defined path and is blocked. The rules are enforced by `tools/transition_audit.py`.
Details: `docs/VOLATILE_COEXISTENCE.md`.

**2026-11-30, display PoC: PASSED `[FEAT]`.** "CFW" was shown on the 30D LCD by a write-free FIR
that reuses Canon's own flasher GUI and forces its error dialog (photo:
`docs/evidence/cfw_lcd_2026-11-30.jpg`; method: `docs/CFW_DISPLAY_POC.md`). Also: the FIR loads
whole at `0x800000`, so payload code runs at `0x800030`, not `0x800000`.

**2026-11-30, SL text: PASSED on hardware `[EXEC]` `[FEAT]`** (operator report; photo pending).
The dialog's draw callback points at Silver Lantern code, which composed three lines at run time
and drew them on the 30D LCD. Canon's dialog strings are untouched: the only flasher change is
the 4-byte callback word. The interface is `payload/text/sl_text.h`. The FIR `f8f7a27b…fd31` is
kept as the verified baseline, tag `sl-text-verified-1`. Method and tests: `docs/SL_TEXT.md`.

**Next: SL menu, offline only (`[SRC]` `[HOST]`).** A portable three-entry menu
(`payload/text/sl_menu.h`) on the text interface, tested with simulated buttons. It is not linked
into the verified blob.

**2026-11-30, SL input: dial and SET work on hardware `[EXEC]` `[FEAT]`; freeze fix offline.**
The key log (FIR `3206788a…1990`, tag `sl-input-keylog-1`) ran on the 30D. Rear dial CW `AA01` →
DOWN, CCW `AAFF` → UP, SET `A600` → SET, up to `M0C`, `U03 D06 S03 B00`, `N0D`. The Main Dial
and MENU sent nothing. There were intermittent freezes; stock 1.0.6 and photography still work.
Cause `[RE]`: the MPU key callback runs in the SIO3 interrupt, and the redraw took GUI
semaphores there. Fix: SL input now runs in Canon's message task (case-7 word `0x806280`) and
the interrupt path is Canon's own (tag `sl-input-task-1`). That task has a 4096 B stack `[RE]`,
of which SL uses 136 B. Canon's share cannot be bounded offline, so the stack-readout build (FIR
`d4c272eb…5411`) was meant to show the never-used stack on the LCD. Offline, its readout fails
validation on Canon's real task layout (the task name takes the bottom 12 B), so it shows `F----`.
The corrected candidate (FIR `951ec3d6…02f6`, blob `3daa0dbb…c321`) is `[HOST]` `[EMU]` only:
not deployed, not run, and stack headroom stays unverified (`docs/SL_INPUT.md` §9–§10).

**2026-11-30, message-task build on hardware `[EXEC]` `[FEAT]`: Quick Control Dial and SET
work, no freeze reported.** FIR `d4c272eb…5411` ran. The Main Dial gave no response, as in the
key log; it is not pursued for now. The final `M`/`N`/`F` were not recorded, so stack headroom
is still unconfirmed (R-16). The soak in `docs/SL_INPUT.md` §10 has no reported result.
Details: `docs/SL_INPUT.md` §11.

Phase 0/1 feasibility **established on firmware evidence** `[RE]`; the operator's camera is
on **firmware 1.0.6** (Canon-official update, verified); a **validated volatile diagnostic
FIR is built and verified offline** `[HOST]` (payload load address `0x00800000` found;
FIR packer proven byte-exact by round-tripping Canon's own FIR). **`[EXEC]` achieved
2026-11-30, scoped to the volatile diagnostic only** (`30D00107.FIR` ran on the user's 30D;
CF lamp heartbeat indicates our code ran past the fingerprint check). The *resident runtime*
warm-restart path was exercised twice and **did not bring the camera to normal operation**
(menu visible but frozen, or black LCD; no shooting). Physical testing is **paused** for
consolidation, reproducible offline verification, and a retroactive Skeptic pass (see
`VERIFICATION.md`, M2). No `[FEAT]`/`[PHOTO]`. Live View, film simulation, multiple
exposure, and low-light remain the primary objectives.

## Where each phase stands

| Phase | Goal | Status |
|------|------|--------|
| 0 | Platform feasibility & loader | `[RE]` firmware decrypted/mapped; **payload load address `0x00800000` found**; `[HOST]` FIR packer validated (round-trip on Canon's FIR byte-exact) + diagnostic FIR built & verified. Camera on 1.0.6. **`[EXEC]`: diagnostic payload ran on hardware (2026-11-30), scoped to diagnostic only.** |
| 1 | Live View feasibility | `[RE]`/`[DOC]` **answered on paper**: genuine sensor LV path exists in 30D ROM; Canon only ever shipped it as a 5x/10x cropped 30 s focus aid. Full-field preview unproven; no hardware measurement yet. |
| 2 | Minimal extension runtime | `[SRC]`/`[EXEC]` design + diagnostic payload; boot method reused from ML 5Dc. **Warm restart exercised twice; did not complete startup** (menu frozen / black LCD; no shooting). Not functional. Physical testing paused. |
| 3 | Film simulation engine | `[SRC]`/`[HOST]` host engine + 13 profiles + tests. The genuinely finished, verifiable part. |
| 4 | Real-time preview engine | `[SRC]` fixed-point/LUT path shared with host engine; camera-side unbenchmarked. |
| 5 | Multiple exposure | `[SRC]`/`[HOST]` linear-light compositor + tests. Camera integration pending `[EXEC]`. |
| 6 | Low-light / extended ISO | `[SRC]`/`[HOST]` denoise + multi-frame merge + tests. Sensor characterization pending real RAWs. |
| 7 | UI | `[EXEC]`/`[FEAT]` run-time text on the LCD through the flasher GUI (SL text). `[SRC]`/`[HOST]` three-entry menu with simulated buttons (`payload/text/sl_menu.h`). `[EXEC]`/`[FEAT]` Quick Control Dial and SET input on hardware (key log, with intermittent freezes). `[EXEC]`/`[FEAT]` Quick Control Dial and SET input with the freeze fix (message task), no freeze reported; stack headroom unconfirmed; Main Dial and MENU send nothing there (`docs/SL_INPUT.md`). `[SRC]`/`[HOST]` host-only stock/SL display and input arbitration (`docs/GUI_COEXISTENCE.md`). `[SRC]`/`[HOST]` diagnostic-context feasibility and 560×200 offline preview of the canonical GUI; not operable as-is (no BACK, geometry/stack/libc gaps), no camera claim (`docs/GUI_DIAGNOSTIC_FEASIBILITY.md`). |
| 8 | Image output | `[SRC]` JPEG/TIFF/DNG writers (host); in-camera encode pending `[EXEC]`. |

## The two foundational answers (Execution Directive §17)

1. **Can an existing extension-loading architecture be adapted to the 30D?**
   **Yes, on paper.** The 30D is DIGIC II + VxWorks 5.5.1, ROM at `0xFF810000`, ModelID
   `0x80000234`, FIR "fw2" container (same family as 400D/5D). The ML **5Dc port**
   (DIGIC II/VxWorks, `platform/unmaintained/5DC.111`) and the **40D** `cache_hack` boot
   method are the correct bases to adapt; the 350D/5Dc bootflag enabler gives persistent
   `AUTOEXEC.BIN` booting. The 30D ROM even contains `EnableBootDisk`/`DisableBootDisk`
   event procedures. **But ML never completed a 30D port**, and no one has shown code
   running on a 30D. So this is *feasible and well-scaffolded*, not *proven*. See
   `HARDWARE_MAP.md`, `RESEARCH.md`.

2. **Can the 30D provide genuine continuous sensor readout for composition?**
   **Partially.** The 30D 1.0.6 ROM contains the full `LiveviewImagePass` engine and a
   `SetLvFrameRateTime` event procedure (sets a 50-unit frame interval) — the *same*
   binary code Canon shipped in the 20D/20Da (whose 2.0.3 updates are byte-identical).
   Canon exposed it on the 20Da only as **FC1 (5×, ≈4 % center crop) / FC2 (10×, ≈1 %)**,
   mirror-up, shutter-open, manual-focus, **≤30 s** focus aid. So a *sensor* live image is
   reachable; a *full-field composition* preview at 320×240/15fps is **not yet
   demonstrated** and may be gated by the cropped readout mode. See Phase 1 in `ROADMAP.md`
   and `RISK_REGISTER.md` R-07.

## Immediate next actions

- [x] Skeptic review of the Phase 0/1 evidence (M0, 2026-11-30) — done; found and fixed a
      broken anti-brick identity gate + address/doc precision errors (`VERIFICATION.md`).
- [x] Retroactive Skeptic review of runtime integration (M2, 2026-11-30) — done; warm
      restart is not functional; causes are hypotheses, not findings (`VERIFICATION.md`).
- [x] Host film engine built and test suite run: `38 passed, 0 failed`; ARM cross-compile OK.
- [x] Research artifacts recovered from temp scratchpad into `artifacts/` (git-ignored).
- [ ] Pin 30D address provenance (boot flag, bootloader entries, display shadow table,
      `create_task_cmd_shell`) on a ROM dump; replace sibling-body constants in `bl_match`.
- [ ] Make the emulator claim reproducible: commit `tools/emu_boot.py`, automate clone-vs-ROM
      check, add image-size guard to `build.sh` (done).
- [x] Cause of the frozen warm restarts identified (2026-11-30): the main firmware was started
      inside the MPU's open update session (`docs/VOLATILE_COEXISTENCE.md` §3). No warm restart
      or other handover is to be re-run: Canon defines no session resume (R-14, R-20).
- [ ] Hardware, when testing resumes: end a hosted SL session with the power switch and record
      whether the camera powers off without a battery pull (`docs/VOLATILE_COEXISTENCE.md` §8).
- [ ] Run `tools/transition_audit.py` on every FIR before it goes to the card.

## What is explicitly NOT done / NOT claimed

- `[EXEC]` is established **only for the volatile diagnostic payload** (2026-11-30). The resident
  runtime is **not** functional: three warm-restart tests and the resident build failed to bring
  the camera to normal operation (menu frozen / black LCD / crash; no shooting, no capture files).
- SL cannot run alongside Canon's shooting application: that needs the MPU to leave the update
  session without a power cut, which Canon's code never does (`docs/VOLATILE_COEXISTENCE.md` §6).
- The canonical GUI has **not** been shown to run in any camera context. The diagnostic preview
  is a host model; 320×240 does not fit the evidenced 560×200 window, BACK is unavailable, and
  the freestanding, stack, geometry and colour work is unfinished
  (`docs/GUI_DIAGNOSTIC_FEASIBILITY.md`, R-29).
- No `[FEAT]` or `[PHOTO]` claim exists. Film profiles are *inspired approximations*, uncalibrated.
- Live View is **not** declared working; only its underlying ROM path is proven to exist (no
  hardware measurement of readout window, fps, or thermal limit).
- The flasher/bootloader load address is found (`0x00800000`); the exact `taskCmdShell` hook
  offset and boot-flag location for the 30D are **not yet pinned** (sibling values are templates).
- The runtime identity fingerprint (`stubs_30d_106.h` `SL_FP_*`) now has an offline cross-check:
  the four words match the 1.0.6 `MAIN_FIRMWARE` image and differ in 1.0.4 and 1.0.5, so the gate
  rejects the older versions (fails safe). It is still not checked against a full ROM dump or
  other 1.0.6 builds.
- Black screen / LED activity is **not** evidence of successful runtime integration (Skeptic M2).
- No CF autoload at normal startup without writing internal flash: the bootflag is the only
  trigger, and an official FIR does not clear it. SL runs by a menu launch each session
  (`docs/CF_STARTUP_LOADING.md`, R-18).
- Genuine RAW fixture tests were not run in this consolidation: no `.CR2` fixture was present in
  the accessible artifacts/workspace paths; engine tests skip those cases when `SL_TEST_CR2` is unset.
- Useful branch work not fully merged into this consolidation is tracked, not silently discarded:
  `test/lj92-restart-stuffing-boundary` (restart/FF00 stuffing buffer-boundary regression tests)
  has run.c base divergence vs integrated engine; `audit/bounded-raw-56f4d91` and
  `audit/lj92-fixtures-939efc8` contain audit/fixture notes; `photo/film-row-adapter` and
  `photography/streaming-spatial-film` were selectively integrated for film_jpeg/spatial film,
  with remaining branch-specific doc/test deltas to reconcile during follow-up.
