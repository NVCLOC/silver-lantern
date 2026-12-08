# PROJECT_STATE — Silver Lantern (Canon EOS 30D Digital Film Engine)

## Current engineering state (2026-12-07)

The native platform line includes Q7c and Q8 through the Q8.4 offline
candidate. The parallel development links below retain the evidence for
their own revisions.

### Camera hardware milestone

- [Physical platform 1758512](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md): S0 single-card backup, Q1 diagnostic, Q2 bootflag change, Q3 native passthrough, Q4 task residency, Q5c native status panel and Q6b interactive four-tab menu are recorded as physically successful on one EOS 30D with firmware 1.0.6. Q3 produced nine decodable stock JPEGs recovered from FAT16; Q4 produced six directly readable stock JPEGs.
- Q6b provides FILM/EXP/SYS/PAL tabs, neutral palette and native dial/SET editing in Canon MENU context. On that build, JUMP-from-idle opened a panel but dial/SET stayed restricted there. *2026-12-07 `[RE]` `[EMU]`:* JUMP now requests Canon's Menu mode through `0xFF825930(2, 0)` and opens the full-control panel over it (RESEARCH §4am, R-100). The camera test is pending. Its exact binary is 7,732 B, with load+BSS 8,136 B of 8,192 B. A live heap sample reports 2,160,404 B (2.06 MiB) free. Neither total free heap nor the static frame sizes prove peak capture headroom.
- R-82 FAT12/FAT16 mismatch corrected in the card builder; Q4 verified the corrected geometry. R-83 lock-free diagnostic strip removed by Q6. R-80 enabler MPU behavior mitigated on this body by the successful Q2 run; interrupted-write recovery remains unverified. Both formal release gates remain WITHHELD.
- Q7c developed a 3504 × 2334 JPEG and showed VIEW LAST on the development body. Q8.3b later showed the Lab photo preview. Hardware evidence is tied to those builds.
- Q8.4 renders the documented settings palette, saves indexed-color thumbnails,
  and applies full sRGB SL3D cubes up to 65³ in Develop Lab and JPEG export.
  Fast single-frame development bins RAW to 1752 × 1167. *2026-12-07 `[SRC]` `[HOST]` `[EMU]`:*
  the camera module now opens on the six-tile Home screen from `docs/GUI_DESIGN_SPEC.md`
  (Emulsion, Fusion, Exposure, Low Light, Develop, System, plus Live View in the footer),
  and Develop Lab / VIEW previews map directly to nearest palette colours with no dithering
  (R-96). Physical color, timing, card capacity and JPEG discovery still need qualification.
  [Q8.4 guide](docs/Q84_DEVELOP_LAB_30D.md).
- **Live View is not working on the 30D.** *2026-12-07 `[RE]`:* the MPU-to-engine chain is
  traced (RESEARCH §4an, `docs/LIVE_VIEW_PLAN_30D.md` S4). The main CPU never drives the mirror
  or shutter, and the 30D's Live View key route ends in an empty stub (`0xFFA06404`). Canon's
  own sensor cleaning is the mechanical source: its OK is traced to GUI mode `0x13` and the lock
  flag `[0x1CA4]` (`[RE]`). The **Live View test** row arms experiment E1, which posts Canon's
  Live View start once during that cleaning and records `A:/SL/LVPRBnn.BIN`. The first camera
  run (2026-12-08) armed it and Canon raised the mirror, but cleaning turns the display off and
  the card lock then refused, so nothing loaded. E1b fixes that gate (`[SRC]` `[EMU]`,
  M1-reviewed) and waits for the next run (R-101, R-103). A **Film preview**
  option on the Live View page (off by default) filters a YUV 4:2:2 live frame with the chosen
  stock through `Q8_OP_LV_FILM`. That filter is `[SRC]` `[HOST]` `[EMU]` only, because there is
  no live frame to feed it yet (R-102).

### Parallel development

**Merged into `master` on 2026-12-07:** the desktop photography line (baseline,
library/batch, HDR and advanced film, Vulkan SR), Film Lab, the offline six-page GUI
simulator, the standalone CF storage policy, and the LJ92 regression/lifecycle-model/
recovery-architecture work. The camera pair still rebuilds byte-identically to the Q8.4
record. Still separate, because each would re-freeze the camera CR2 decoder or replace
the R-78 resident and so needs camera re-qualification: functional alpha `a57eda5`
(headless runtime, CF bridge, its own R-78 variant) and the portable correction
`3f7c210`. Superseded by commits already in `master`: `accepted-baseline-9c41`, the
normal-operation display, input, lifecycle, autoload, halation and film-row branches.

- [Functional alpha a57eda5](https://github.com/NVCLOC/silver-lantern/commit/a57eda5) contains the headless runtime, host GUI real develop integration, consolidated desktop sources and the reviewed 30D slice correction with a recorded three-file re-freeze ([photography state](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md)). Its native R-78 variant is not Q6b. At this snapshot it is 13 commits ahead / 10 behind the hardware branch from common base 87a235c; reconcile without losing the proven Q6b behavior. The older architecture branch recommended rather than performed the re-freeze.
- [Portable correction 3f7c210](https://github.com/NVCLOC/silver-lantern/blob/3f7c210/docs/CR2_30D_PORTABLE_PROPOSAL.md): zero RAW sample differences on four real 30D CR2s versus dcraw and LibRaw, 25,800 B ARM decoder arena, 297,784 B default session+job arenas; no on-camera photographic claim.
- [Architecture d9c735d](https://github.com/NVCLOC/silver-lantern/blob/d9c735d/docs/ALPHA_INTEGRATION_30D.md): storage policy bridge with real-file host evidence; trial corrected alpha text 196,604 / 196,608 B, only 4 B headroom in that trial. This is not the Q6b startup reserve.
- [CF policy 846b1ba](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md): 24,088 assertions with a genuine RAW, 115/115 mutation controls rejected; separate unapplied signed-shift correction proposal. Capture/shutdown exclusion, file identity and durable publication remain hardware dependencies.
- [Six-tile GUI 4fcb0f9](https://github.com/NVCLOC/silver-lantern/blob/4fcb0f9/HANDOFF.md): host simulator, 200 incremental/full render comparisons, 13 screenshot baselines and 9/9 controls. Distinct from four-tab Q6b.
- Desktop baseline [e25c033](https://github.com/NVCLOC/silver-lantern/blob/e25c033/docs/DESKTOP_PIPELINE.md), HDR/film [31145c2](https://github.com/NVCLOC/silver-lantern/blob/31145c2/HANDOFF.md), Vulkan [81a0d17](https://github.com/NVCLOC/silver-lantern/blob/81a0d17/HANDOFF.md), library/batch [8da2207](https://github.com/NVCLOC/silver-lantern/blob/8da2207/HANDOFF.md), and [consolidated pipeline](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/DESKTOP_PIPELINE.md). Host features include registered denoise/SR, HDR, float LUTs, 16-bit advanced film, TIFF/DNG, SLN, recipe assets and persistent queues. Genuine matched bursts/brackets, cross-feature regression, measured film fidelity and camera compatibility remain separate questions.

**Coordinator priority:** qualify Q8.4 display, card coexistence, and JPEG timing on the development body. Qualify desktop and multi-frame work against their own baselines. Live View remains research only. See [FEATURES.md](FEATURES.md) and [ROADMAP.md](ROADMAP.md).


---


_Last updated: 2026-12-02 (R-78 normal-operation coexistence)_

Silver Lantern is a focused, lightweight DIGIC II / VxWorks firmware extension for the
Canon EOS 30D, plus a host-side computational-photography engine shared between the
camera and offline development. It is **not** a full Magic Lantern port; it reuses the
existing DIGIC II/VxWorks runtime work (ML 5Dc port, 400plus, 350D boot tooling) and
adds a film-simulation / multiple-exposure / low-light / live-view layer on top.

**Expanded interface [SRC] [HOST].** The standalone offline simulator exercises the six camera pages, physical controls, draft edits, capability gates and capture preemption. The reference R-78 native panel rebuilds byte-identically. See the [simulator and integration boundary](gui/offline/README.md) and [verification record](VERIFICATION.md#expanded-six-tile-interface-src-host).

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

## Current architectural priority and readiness verdict

**2026-12-03 — Physical qualification ladder S0, Q1–Q4 PASSED on EOS 30D 1.0.6 (`[EXEC]` `[FEAT]`)** (`VERIFICATION.md`, 2026-12-03 entry):
- **S0 (backup + imager):** Win32 Disk Imager 1.0.0 installed; single CF card (`ICSI IC1210 CF`, 2,004,516,864 B, `CanonEOS`/`EOS_DIGITAL`, LBA 63) backed up twice byte-identically to `B0_card.img` (`eea8a602…0935`).
- **Q1 (D-FLAGS-0, zero-write):** `Q1_dflags0.img` (`22d5f55c…1669`) verified before (`897ccf5e…f0e8`, `OK`) and after (`ab8c139f…568c`, `after-stock: OK`). Camera booted stock Canon menu → bootflag initially clear; unlocked Q2.
- **Q2 (M4 bootflag enabler, operator-authorized):** Restored `B0_card.img`, staged `30D00107.FIR` (`64bb6cd9…ded66`), ran on hardware. Operator reported clean write (`[EXEC]`), clean shutdown, and stock operation. Post-Q2 Q1 re-run gave no MENU response (`Q1_postq2_before.img` == `Q1_postq2_after.img`, `4538c169…bdc9`, `after-blank: OK`, zero `DCIM` created), followed by clean card-less stock recovery after battery pull. Proves bootflag `-1` active and 30D accepts `EOS_DEVELOP`/`BOOTDISK` markers (`[EXEC]` `[FEAT]`).
- **Q3 (route-B passthrough, `[EXEC]`):** `Q3_passthrough.img` (`passthrough.bin` `e4142c40…9b3b`, 216 B) ran on hardware, handed cleanly to Canon 1.0.6, and saved **9/9 valid full-res (`3504×2336`) JPEGs** (`_MG_2723.JPG`–`_MG_2731.JPG`, decoded from FAT16 chains in `Q3_after.img`), with `AUTOEXEC.BIN` untouched and clean card-less stock fallback.
  - **Hardware finding (R-82, fixed 2026-12-03):** The old 64 MiB image (`32` sectors/cluster) yielded **4,029 clusters** (`< 4,085` Microsoft FAT12/FAT16 threshold), causing Windows to mount FAT12 while Canon mounted FAT16 and collided on cluster 5. Mitigated operationally in Q4/Q5 via `--size-mb 72` (4,541 clusters), and **fixed permanently in `tools/autoload_card.py`** (`_choose_fat16_geometry()` selects `spc=16` = **8,057 clusters** at 64 MiB; `verify_image` enforces `vbr-fat16-clusters` with 33/33 checks and `vbr-fat12-cluster-count` negative control, 15/15 rejected).
- **Q4 (native runtime `sl_autoload.bin` at `WAIT_CANON`, `[EXEC]`):** Built `Q4_autoload_72m_fat16.img` (`096e0be7…f22b`, 75,497,472 B, 4,541 clusters, `sl_autoload.bin` `345a66ff…5a56`), verified clean 16-bit FAT16 read-back (`ee30e835…41e9`, `OK`). On hardware: two quick startup CF flashes (bootloader + Canon mount) followed by the **delayed single CF-lamp blink** (`sl_root` → `CreateTask("SilverLantern", 30, 4096)` succeeded), normal menus/playback/shutdown, clean card-less stock boot, `AUTOEXEC.BIN` untouched, and **6/6 full-res (`3504×2336`) JPEGs** (`_MG_2732.JPG`–`_MG_2737.JPG`) decoded directly from `E:\DCIM\101CANON\` in Windows.
- **Q5 initial hardware run (`[EXEC]` no-crash) & Q5b fix (`[SRC]` `[RE]` `[EMU]` `[HOST]`):** Initial Q5 (`r78.bin` `e345096c…cec9`, `Q5_r78_72m_fat16.img` `e2400508…774e`, read-back `OK`) booted cleanly on the EOS 30D with zero crashes and preserved vanilla Canon MENU JUMP, but pressing `JUMP` never opened the Silver Lantern panel. ROM disassembly of `item1_MAIN_FIRMWARE.bin` (`RESEARCH.md` §4z) proved three bugs: (1) `0x8E78` (`DisableTurnOnDisplay`/`EnableTurnOnDisplay`) was inverted (`== 1` instead of `== 0`); (2) `CaptureEventFlag` (`0x286E0`) was inverted (`0x0D` = capture active, `0x10C`/`0x10E` = idle → `(bits & 0x0D) == 0x0C`); (3) EOS 30D IDLE keeps the rear LCD asleep (`[0x8D68] == 0`), so `sl_task` must wake it via `REQUEST_LCD_ON` (`0xFF8497BC`) before `open_panel()` and sleep it back via `REQUEST_LCD_OFF` (`0xFF8497E4`) only on clean IDLE close. Fixed in `runtime/sl_r78_30d.c` + `tools/r78_check.py`: reproduced `r78.bin` `25ffc146…6e8b` (6,872 B, 7,360 B / 8,192 B reserve; `r78_check.py` **16/16 groups, 24/24 controls**; `loader_contract_check.py` **LC1–LC8, 17/17 controls**; `autoload_card.py` **33/33, 15/15 controls**), staged as `D:\SilverLantern_Qual_014cfbf\card\Q5b_r78_fat16.img` (`7e214a2d…9f1c`, 64 MiB strict FAT16, 8,057 clusters) awaiting supervised hardware run. Both release gates (`release/fir/`, `release/autoload/`) remain `WITHHELD`.
- **Q5c physical run PASSED (`[EXEC]` `[FEAT]`):** Flashed `Q5c_r78_fat16.img` (`a63037ed…eb47`, `r78_q5c.bin` `1445ac9d…a4aa`) to `/dev/sdb` on `pioneerpad` with byte-identical direct read-back (`IDENTICAL / OK`). On the real EOS 30D 1.0.6 (`IMG_6061`–`IMG_6063`): `JUMP` from dark shooting IDLE woke the rear LCD and displayed the framed **`SILVER LANTERN`** panel cleanly (`G:0000 Q:0000 M:0 L:10 S:00 H:1 F:10C N:0F X:2D1/2D0/0F0 B:1033F7C0 V:1032A578 K:00000810 R:1 D:02/00/0`), `JUMP` closed and slept the LCD (`R:5`), and MENU/INFO/shooting/playback coexisted cleanly with zero blocked draws. Operator also noted INFO vs MENU palette persistence in `0x1B908` (lowest-Y INFO entry is green; MENU is charcoal) — traced to `0xFFA114AC` offset-128 YUV chroma (`RESEARCH.md` §4ab) and fixed in **Q6**. Both release gates remain `WITHHELD`.
- **Q6b physical run PASSED on EOS 30D 1.0.6 (`[EXEC]` `[FEAT]`, `IMG_6066.jpg`):** Flashed `Q6b_menu_fat16.img` (`0fd76757…aef9`, `r78_q6b.bin` `776f9cd3…9bde1`, 7,732 B) to `/dev/sdb` on `pioneerpad` with byte-identical direct read-back (`READBACK_IDENTICAL_OK`). On real hardware, opening via **`MENU` → Trash (`DELETE`)** rendered crisp white-on-charcoal `SILVER LANTERN Q6B` centered cleanly over Canon's Menu with **full interactive control** (rear Quick Control Dial, top Main Dial, `SET` value editing, `INFO.` 4-tab switching `FILM`/`EXP`/`SYS`/`PAL`, `MENU`/`DELETE` clean close, `PLAY` handoff; 22 completed draws `D:0016` across 56 commands `C:0038`, zero crashes). **`SYS` tab measured live Canon application-heap free RAM (`R-28`):** `HEAP 0020F714 KB:083D` = **`2,160,404 B` (`2,109 KiB` / `2.06 MiB` free)** alongside Canon's active Menu (`B:1033F7C0 V:1032A578 M:2 W:0 L:10 H:1 F:10C`), proving >5× headroom for the frozen photography engine (~104 KiB code + ~298 KiB full-res CR2 arena ≈ 402 KiB). Standalone `JUMP`-from-IDLE remains read-only for dial/SET by Canon MPU design (`GUI_MODE == 0`), making **`MENU` → `DELETE`** the canonical full-control entry. Both release gates remain `WITHHELD`.
- **Q7 staged photography engine (`platform/q7-staged-develop-3f7c`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, not run on a camera):** route-B pair `AUTOEXEC.BIN` (`64976dc0c48df5902a8b59197c52d568071a89032a662e70b5a31d2cd2695c20`, 7,680 B, load + BSS 8,104 B / 8,192 B) + `A:/SL/ENGINE.BIN` (`9584084b5a3748ad6861b21c9a98e93f9c3fa0ff36b1bbc947af0f58697ed392`, 48,636 B). The resident loads the SHA-256-paired module into Canon's app heap (`0xFFB17F1C`) when the menu opens, keeps `[0xDFA8]+0x20` ≥ 512 KiB, and frees module and arena on close, so shooting holds 0 B. `DEV` → `> DEVELOP LATEST` develops the 1–4 newest CR2s of the newest DCF folder (13 film stocks + `STD`, 3-frame HDR, 2X–4X multi-exposure, NR) into a new `A:/SL/Snnnn_kk.JPG`; originals are read-only and `KEEP CR2` stays locked. R-29 interlock: Canon's own CF permit (`CfProtectOn`, `RecordCfEventFlag` bit 0) is taken only with `SRec_Cf` proven parked, every card call and row is checked, and half-shutter/capture/MENU cancel the job (`RESEARCH.md` §4ac). Verified: `r78_check` 21 groups / 42 controls, `q7_rom_check` 6 scenarios + 6/6 mutants on Canon's real `SRec_Cf`/kernel code, `q7_photo_check` 15 modes + 11 controls on real CR2s (peak arena 647,000 B, stack 1,848 B), LC1–LC8 17/17, card 33/33 + 15/15, `q7_card` 35 checks + 5/5. Physical Q7 test needs its M1 review first (R-85). Both release gates remain `WITHHELD`. *First physical run 2026-12-03: develop cancelled at row 0x80–0xC0, see Q7b below.*
- **Q7 first physical run FAILED; Q7b diagnostic built (`platform/q7-staged-develop-3f7c`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, not yet run on a camera).**
  - **The run (operator report via the lead).** The develop was cancelled with no key pressed, between rows 128 and 192: `ROW:0080`, then the menu closed, then `ERR 0107` (`Q7_E_CANCEL`), and this reproduced. No output was written, both CR2s are unchanged, the camera did not crash and cleanup was clean. No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim exists for develop.
  - **Cause.** Not proven offline (`RESEARCH.md` §4ad, R-86). Ranked Canon-driven candidates: an internal CtrlSrv command, a refused row-192 repaint, a GUI-state change, an auto-power-off step, capture.
  - **Q7b resident.** It reports which cancel conditions failed (`Q7_WHY_*`). The cancel semantics, the R-29 interlock and coexistence are unchanged.
  - **Q7b module.**
    - Records the first non-`GO` check (14 words, with Canon state and Canon's millisecond clock) and shows it on `DEV`/`SYS`.
    - Saves it to `A:/SL/Q7DIAGkk.TXT` at the next job.
    - Writes a 288×170 preview `A:/SL/Snnnn_kk.THM` beside each JPEG, which `DEV` → `VIEW LAST` shows in the panel.
  - **Pair.**
    - `AUTOEXEC.BIN` `db97a35c15a733d7e6f2a95b580eb7a0c21f089e1ca137ce509e8fe04e966f15` (7,716 B, load + BSS 8,168 B / 8,192 B).
    - `ENGINE.BIN` `336aca60a5b6b43268bd30bb5d15412a6064b0be29c48248b3ea5c16384e7690` (54,060 B, 111,016 B storage).
    - Card `Q7b_staged_fat16.img` `3e3ba992c0dc0a6d5464cf8f8028dfc93e717c3d78a43da2da18e8383fb96fd5`, staged and not flashed.
  - **Verified:** `r78_check` 22 scenario groups, 48 controls rejected (6 new Q7b controls); `q7_rom_check` 6 scenarios + 6/6 mutants; `q7_photo_check` 15 modes + 11 controls, plus 13 Q7b runs (7 cases and 6 refusals), 16 previews within 0.80 luma of their JPEGs, stack 1,920 B; LC1–LC8 17/17; card 33/33 + 15/15; `q7_card` 35 checks + 5/5 and verify 35/35; two independent builds byte-identical.
- **Q7b hardware diagnostic + Q7c `0x10000006` clock-tick coexistence fix (`platform/q7b-develop-cancel-fix`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, staged, not flashed).**
  - **Root cause proven (`RESEARCH.md` §4ae, R-86).** Exact card log `A:/SL/Q7DIAG00.TXT` (`HEAD=0x10010107`, `T=49.19 s`, `R=0xAD`, `Q=4, V=3, K=0x10000006`, all LCD/GUI/window/capture/CF fields healthy) and Run 1 (`T=32.39 s`, `R=3`, `Q=A, V=9`) identified `CtrlSrv` command `0x10000006`. Disassembly of the 1.0.6 ROM proved `0x10000006` is solely Canon's 1 s Menu/Info RTC minute-rollover Date/Time text refresh (`0xFF82EF54` → `0xFF82AFEC` → `0xFF825C98` → `0xFF851E70`/`0xFF850700`); `0x00000006` is never sent to `CtrlSrv`.
  - **Q7c fix.** `observe_body` ignores exact `CMD_CLOCK_TICK (0x10000006)` for `S.ui.request` (forwarding to Canon when closed/unlinked); `q7_menu_cmd` consumes `0x10000006` (`return 0`, no dirty repaint) while Silver Lantern covers Canon's Menu; `MODULE_ROM_WORDS` pins `0xFF825C98`/`0xFF82EF7C`/`0xFF850C54` (26 words). Zero weakening of capture/half-shutter/shutdown/CF/non-`0x10000006` guards.
  - **Pair & card (reproducible across two independent builds):**
    - `AUTOEXEC.BIN` `804215b53b0a752e9a34f0d89758a89a5c464d8bcd638f79aad38fd543368229` (7,724 B, load + BSS 8,168 B / 8,192 B).
    - `ENGINE.BIN` `82c491c4157440c7e59f43f18a42f32421ff7ef5d25ce36ed210d20b8e5a5d4e` (54,100 B, 111,056 B storage).
    - Card `Q7c_staged_fat16.img` `8303e180c11093aac7ad920b1a8c8a3f6a1ad34c5327942006532bc255cc2e99` (67,108,864 B, staged, not flashed).
  - **Verified:** `r78_check` 23 scenario groups, 51 controls rejected (adds `clock_tick_coexistence` running Canon's real `0xFF82EF54`/`0xFF82AFEC`/`0xFF825C18` + 3 new controls incl. blanket-`0x06`); `q7_rom_check` 6 scenarios + 6/6 mutants; `q7_photo_check` 15 modes + 11 Q7 controls + 13 Q7b runs, peak arena 647,008 B, stack 1,920 B; LC1–LC8 17/17; card 33/33 + 15/15; `q7_card` 35/35 + 5/5. No `[EXEC]`/`[FEAT]`/`[PHOTO]` claim for develop until Q7c runs on hardware.
- **Q7c physical develop PASSED (operator report, `[EXEC]` `[FEAT]` for develop and `VIEW LAST`).** A develop of `_MG_2758.CR2` completed in 4 min 34 s. It produced a valid 3504×2334 JPEG and a working 288×170 `VIEW LAST` preview, and all three CR2s matched their backups. The image was flat and muted, so there is no `[PHOTO]` claim; the preset used is unconfirmed (R-86 closed for develop, R-87).
- **Q8 colour + Develop Lab + DCIM export (`platform/q8-develop-lab`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, staged, not flashed).** Design and evidence: `RESEARCH.md` §4af/§4ag, `payload/q7/README.md`, `VERIFICATION.md` 2026-12-03 Q8, R-87–R-92.
  - **Colour.** The develop uses the EOS 30D camera matrix, white 3,100, a base tone fitted to Canon's in-camera JPEGs, and stock tone curves. STD is 2.3–4.1 ΔE00 from Canon, against Q7c's 10.7 on `IMG_8676`. All 14 stocks are distinct (≥ 1.0 ΔE00); PROVIA, SUPERIA, PORT160 and PORTRA are subtle.
  - **Develop Lab.** `DEV` → `DEVELOP LAB`, from `MENU` → Trash:
    - It resolves the photo playback last showed (`[0x4198]` → DCF ID → `ddd-nnnn`), including RAW+JPEG pairs. A JPEG-only photo gives `NO RAW: JPEG ONLY PHOTO`.
    - The dial previews every stock from the CR2's IFD2 strip through Canon's overlay palette: about 99 ms to the first preview and 34 ms per switch under qemu, an estimated 3.4 s and 0.7–1.2 s on the camera.
    - SET develops the chosen stock and copies it into DCIM as an exclusive `IMG_mmmm.JPG`, below the folder's highest number.
    - Not done: an in-PLAY entry (R-89). Not proven: Canon playback discovery of the export (R-90).
  - **Pair & card (reproducible):**
    - `AUTOEXEC.BIN` `98901f1da55de0ef50f6cecb10b187e08c261c946a1b1f83ab67ec4ef6b6a672` (7,724 B; resident source unchanged).
    - `ENGINE.BIN` `31292082ace14f4228217a8a7083d559329358c4e328cd19a9567bc7e1cc3bc6` (76,460 B, 143,280 B storage).
    - Card `Q8_lab_fat16.img` `dfd9a9987b59b4ec52c024b93bcf196fe328f24804ed85dd168d2ad54bfaa665` (67,108,864 B, staged, not flashed).
  - **Verified:**
    - `r78_check`: 24 groups, 53 controls rejected.
    - `q8_lab_check`: L1–L9 + A1, 3/3 mutants rejected.
    - `q8_color_check`: 3 CR2s; the Q7c control is rejected.
    - `q7_photo_check`: all modes and controls.
    - `q7_rom_check`, LC1–LC8, autoload 15/15, and `q7_card` 35/35 + 5/5.
  - Both release gates remain `WITHHELD`.

- **Q8.3c Develop Lab preview quality (`platform/q83b-preview-quality`, base `2eabfa1`, `[SRC]` `[EMU]` `[HOST]`, staged, not flashed).**
  - **Physical report (2026-12-04):** Ari confirmed on the 30D that the Q8.3b preview works, but its 4×4 ordered dither grid was visibly distracting.
  - **Change (`RESEARCH.md` §4al):** `payload/q7/lab.c` maps the 576×170 panel nibbles by serpentine Floyd–Steinberg error diffusion (carry clamped ±16 per channel, picks > 20 codes further than the pixel's own nearest entry refused). Render, palette, YUV programming, repaint/`SET` gating, Canon palette restore, export and card interlocks are unchanged; the error rows share the halation stream buffer, so the lab arena is unchanged (module +968 B code). Resolution and a full-colour layer were considered and not pursued: no 30D evidence for another display path, and the 576-nibble width already exceeds the 230k-dot panel.
  - **Measured on 7 real 30D CR2s × 14 stocks (`tools/q8_preview_quality.py`, ARM module in qemu):** grid 3.02 → 0.04 L*, panel S-CIELAB 3.22 → 2.59, block ΔE00 1.95 → 1.70, off-colour nibbles 3.29 → 2.39 ‰, stock distinctness kept (0.99); quantise 4.5 → 6.7 ms in qemu (≈ +0.07 s per stock switch at the ×34 estimate). `BAYER_DITHER` and `ED_UNGUARDED` controls rejected.
  - **Pair & card:** see `VERIFICATION.md` (Q8.3c) and `docs/Q83_DEVELOP_LAB_30D.md` steps Q1–Q4. Physical judgement of the panel is open (R-96); release gates remain `WITHHELD`.

- **Q8.3 physical failure & Q8.3b Develop Lab recovery (`platform/q83-develop-lab-recovery`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, staged, not flashed).**
  - **Physical Q8.3 failure (`9ac4ccb`, `Q83_lab_fat16.img`, `ENGINE.BIN` `45292ec6…5473`):** on EOS 30D 1.0.6 with three RAW+JPEG pairs (`_MG_2761/2762/2763`, middle selected in PLAY), `DEVELOP LAB → SET` turned the photo area white while SL UI remained visible, and a second `SET` while white was accepted; card read-only inspection showed 0-byte `SL/S2762_00.JPG`, no DCIM export, all 6 originals intact, and `SL/Q7DIAG00.TXT` (`HEAD=10010107`, `LAST_CMD=10000001`, `COUNTS=00010003`, `T=5,130 ms`).
  - **Proven root cause (`RESEARCH.md` §4ak, reproduced in Unicorn on exact deployed `9ac4ccb` binary + 1.0.6 ROM + `_MG_2762.CR2`):** `q8_preview_load` passed IFD2 row `0..255` into `q7_check_body`, advancing `S.ui.dev_prog` to 192 (3 `DEV` repaints matching `COUNTS=00010003`). `lab_preview` then polled `128 < 192 + 64`, so `repaint_panel()` / `paint_lab()` **never ran**, while `0xFFA1173C` programmed palette index `1` (DEV background ink) to pure white `(255, 255, 255)` and unlocked `SET` without verifying VRAM was painted. Also fixed `INFO` dirty repaint starvation, post-commit `dev_prog` reset, `lab_preview` `close` after session loss, and overlapping bottom-strip columns.
  - **Q8.3b pair & card (reproducible across independent builds, staged outside Git, not flashed):**
    - `AUTOEXEC.BIN` `be060ca362351ffb1de7a75ef813ec64f3676bc3451fc06d90adb5f7f3028e22` (7,724 B; load + BSS **8,168 B / 8,192 B**, 24 B spare).
    - `SL/ENGINE.BIN` `e35a04cdcb5985b3420ebf1e2d1303ad4750d264e930a66be88c0708ee5a7a46` (80,696 B; storage 148,216 B, 238 relocs).
    - Card `D:/SilverLantern_Qual_014cfbf/card/Q83b_lab_fat16.img` `1da0cef9eaa0ac77d6d04086dd2246943ec395b981052a868cef85db09dd6b83` (67,108,864 B, `verify` 35/35 PASS).
  - **Key guarantees:** `painted_gen == render_gen` handshake proves all 170 photo rows painted before touching Canon's palette (else fails closed with `0x113` `PREVIEW DISPLAY FAILED`) and before accepting `SET`; `q7_check_body` honors `menu_dirty`; `lab_cancelled` passes `row & 63u`. Physical Q8.3b qualification, direct PLAY entry, live tilt, Canon playback discovery/numbering, and `[PHOTO]` remain open (R-87–R-95). Both release gates remain `WITHHELD`. See `VERIFICATION.md`, `RESEARCH.md` §4ak, and `docs/Q83_DEVELOP_LAB_30D.md`.

- **Q8.2 and Q8.3 (`platform/q8-develop-lab`, superseded by Q8.3b above).** Q8.2
  increases stock separation and writes baseline Exif 4:2:2 JPEGs from both develop
  routes. Q8.3 adds BRIDGE, CROSS and STUCK chroma faults and independent SYNC to
  the 288×170 Develop Lab preview and its export. INFO changes the field and the
  rear dial changes its setting. The paired `Q83_lab_fat16.img` is staged as
  a local file. Direct PLAY entry, live tilt, and Canon playback discovery and
  numbering are open. Q7c's develop and VIEW LAST have operator-reported
  `[EXEC]`/`[FEAT]` evidence. Release gates remain `WITHHELD`.
  See `VERIFICATION.md`, `RESEARCH.md` §4ah–4aj and `docs/Q83_DEVELOP_LAB_30D.md`.

**Q2 bootflag enabler and qualification package (2026-12-02, `platform/q2-bootflag-fir-c4e1`): Q2 GO conditional on Q1; nothing deployed** (`docs/Q2_BOOTFLAG_ENABLER_30D.md`, `docs/QUALIFICATION_PACKAGE_30D.md`).
- **Q2 FIR** `30D00107.FIR` `64bb6cd9…ded66` (blob `704acb70…03f7`), reproducible. Canon's flasher with the two SL input words. Its only persistent effect is Canon's own block RMW `0x8022A8(0xF8000004, -1)`, the routine Canon's update runs on the same sector from the same task. The first key reads; SET twice on the action page writes; any dial step disarms; sector 0 and the MTD geometry are re-read before the write and verified after it. `[SRC]` `[RE]` `[EMU]`.
- **Verification** (`tools/bootflag_fir.py`, Canon's flasher booted in Unicorn with the MTD installed and the message task created by Canon's code): EN1–EN8 PASS, 17/17 controls. 87 torn states fall in 8 classes. Every class with a card exit was run end to end with the recovery images. The only class without one, {marker −1, flag ≠ −1, RAM-exec −1}, is R-62's own class; it needs R0 (B-R2).
- **New recovery image** `payload/recovery/disarm_marker/` (R2, 500 B, 0 erases): disarms the marker after the enabler's erased-sector tear. RP6 PASS, 4/4 controls; `recovery_payloads_check` RP1–RP6, 17/17.
- **Package** (`tools/qual_package.sh`): Q1, Q2, R1, R2, C, Q3 and Q4 artifacts and card images, two independent builds identical. Verdicts: Q1 GO; Q2 GO conditional on Q1 = stock boot (the user's acceptance of the bootflag change is the M4 authorization, confirmed on the day); R0/R1/R2 recovery only; C only to revert; Q3 GO once the flag is evidenced set; Q4 GO after Q3.
- **New risk R-80:** Canon's write runs without Canon's `{0x61,2}`/`{0x61,3}` MPU bracket; the MPU's reaction during the write is unevidenced. Its worst case is a power loss mid-write, covered by the exit table.
- No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim. Both release gates stay `WITHHELD`.


**Final readiness assessment: earliest supervised, non-writing physical diagnostic (2026-12-02, `review/q1-readiness-e5d2`): GO for Q1 (D-FLAGS-0), run by the user from the operator sheet; nothing deployed.**
- **What it is.** Q1 powers the camera on with a marked FAT16 card that holds no `AUTOEXEC.BIN` (`22d5f55c…1669`). No Silver Lantern code runs, no FIR is launched, and Canon's code is asked for no flash write. Either the bootloader stops in its UART menu (no response from Canon's UI), which means the bootflag is already `-1`, or Canon boots stock, which is one-sided: the flag is clear or the markers were not accepted. Record: `docs/Q1_DFLAGS0_READINESS_30D.md`. The operator sheet is §8.
- **Deficiencies found at `87a235c` and resolved.**
  - Q1-D1: no M1 review or operator sheet existed.
  - Q1-D2: the card had no pinned hash, and "card hash unchanged" could not be checked on a real card. The new `autoload_card.py check-dflags0-card` judges the boot region exactly and the file system by root entries (7 positives, 10/10 controls).
  - Q1-D3: "blank LCD" is not a reliable discriminator on the 30D. The branch is now decided by Canon's MENU response, and the card rule is per branch.
  - Q1-D4: the flag-set branch waits in a write-capable UART menu. `tools/q1_readiness_check.py` QR3–QR5 enumerates it by emulation, with the 1.0.6 main firmware loaded. No single line writes or leaves the menu. `B`/`C`/`D` rewrite sector 0 after *any* second line, so the shortest write-capable input is 3 bytes. `3`/`4`/`5`/`9` write only after `Y`. `0` reaches stage 1's factory, TORNADO and block-call exits. New R-79; the dwell is capped at 15 s, with nothing connected to the camera.
- **Why GO.** It is non-writing: no input the procedure gives makes Canon's code write. The residual R-79 needs serial input that nothing in Q1 supplies, on a line with no known access. It is conditional, unlike R-62's deterministic sector-0 erase, which every route-A `[EXEC]` already accepted. The result (AC8) decides whether the M4 enabler is needed at all.
- **Prerequisites.** All offline prerequisites are met (P1–P9). Two items rest with the operator: the common rules checked on the day (P10) and the user's go-ahead (P11).
- **Still NO-GO.** Q2 (M4 enabler), Q3 (passthrough, its own M1 review), Q4, Q5, both M4 recovery images, and both release gates (`WITHHELD`, rerun unchanged). Q1 adds no `[EXEC]` for Silver Lantern code.

**Definitive Readiness Verdict (2026-12-02, re-issued after the independent review of `96176b6`):**
- **Independent review (`review/r78-offline-qual-11aa`).** Every reported result was reproduced from a clean export, with the same hashes. One recovery-model defect was found and corrected. The `96176b6` `repair_ramexec` wrote `{0,0,-1,-1}`, closing the update marker and the bootflag together. Because the pre-tear marker is indeterminate, a RAM-exec tear on a marker-armed body (official update interrupted) would boot a possibly torn main firmware with no card or update path. It now writes flagged stock `{0,-1,-1,-1}`, and `clear_bootflag` (0 erases) reaches stock after a card-less boot reaches Canon. `runtime/sl_r78_30d.c` had no offline-verifiable defect and is unchanged. The draw-callback context, fingerprint list and emulation boundaries were corrected in the docs. See `docs/RECOVERY_PAYLOADS_30D.md` §8, `docs/R78_COEXISTENCE_30D.md` and `RESEARCH.md` §4w.
- **Offline qualification: COMPLETE (`[SRC]` `[RE]` `[EMU]` `[HOST]`).** All offline-verifiable qualification blockers on the integrated native R-78 runtime — concurrency races, resource/window/framebuffer/ROM ownership, static + dynamic stack headroom, cross-tree reproducible ELF + BIN builds, word-aligned card packaging, Q1 D-FLAGS-0 card mode, Q3 passthrough `AUTOEXEC.BIN`, and M4 RAM-exec tear repair & erase-free bootflag clear images — are resolved and verified with paired negative controls.
- **Physical deployment / release: NOT READY / WITHHELD.** Stopped at the physical qualification boundary (Q1–Q5 + B-R2). No physical execution, card deployment, or persistent write has occurred. Both release gates (`release/fir/v0.1.0-alpha/GATE.json` and `release/autoload/v0.1.0-alpha/GATE.json`) remain `WITHHELD`, and the 37-file photography freeze and historical `payload/autoload` / `payload/startup` outputs remain intact.

**Hardened native R-78 baseline (`payload/r78/build.sh`):**
- Builds byte-identically across two independent clean-exported source trees and output directories: **BIN 6,316 B** (word-aligned to `_image_end`, SHA-256 `e345096c…cec9`), **ELF 12,884 B** (SHA-256 `38f99b1f…bd89`), load + BSS **6,808 B / 8,192 B** reserve (`[0x0017E000, 0x0017FA98)`, 1,384 B spare).
- **Concurrency & ownership (`runtime/sl_r78_30d.c`):** 16-entry ROM fingerprint gate (`r78_rom_verified()`) before observer install; atomic `open_panel()` under one `LOCK_WINDOWS` + IRQ-masked publication + `REPAINT_HELPER` (`0xFF92F8CC`); atomic `destroy_panel()` under one `LOCK_WINDOWS` verifying `manager_alive()`, `capture_idle()`, and `guest_window_matches()` (`tag`, `deleting==0`, `draw==draw_panel`, `user==window_request`) so a recycled 48 B Canon window address is never deleted; strict DIGIC II cached/uncached SDRAM `fb_range_valid()` guard.
- **Stack headroom:** moved `row[192]` to lock-guarded `.bss` (`draw_panel` 248 B → **64 B**); build-time `-fstack-usage` static gate `<= 128 B`; dynamic Unicorn `0xEE` stack watermarks: `sl_task` **292 B / 4,084 B** (92.8% headroom), `observe_command` **72 B** (Canon `CtrlSrv` 16 KiB), `draw_panel` **128 B** (Canon `GuiMainTask` 8 KiB).
- **Verified offline:** `tools/r78_check.py` **15/15 scenario groups, 20/20 controls**; `tools/loader_contract_check.py` **LC1–LC8, 17/17 controls**; `tools/autoload_card.py self-test` on `r78.bin` **32/32 checks, 14/14 controls**. See `docs/R78_COEXISTENCE_30D.md`.

**Offline qualification and recovery artifacts (`payload/recovery/`, `tools/autoload_card.py`):**
- **Q1 D-FLAGS-0 zero-write card (`tools/autoload_card.py build-dflags0`):** 24 checks + 9/9 card controls; flag set → UART menu (`[1, 6]`), flag clear → `MAIN` (`[]`, 0 card reads), 0 flash/CF writes.
- **Q3 Passthrough (`payload/recovery/passthrough/`):** 216 B BIN (`e4142c40…9b3b`) / 5,016 B ELF (`c7a2bdb4…6bdd`); matches Canon's flag-set stock fallback identically (`c1=0xC005107D`, CF GPIO off, 0 CP15 ops, 0 coherence violations, 0 flash writes); 4/4 ROM-word refusal checks.
- **M4 RAM-exec repair (`payload/recovery/repair_ramexec/`, withheld):** 508 B BIN (`82072183…1875`) / 5,604 B ELF (`364de7d8…aaf3`), DTCM stack peak **104 B**. It repairs 4/4 RAM-exec tear patterns to flagged stock `{0, -1, -1, -1}`, keeping the marked-card path, via resident `FLAG_WRITE(0)` (`0x103A50`), closes Canon's DF2 8-byte verify gap and unchecked erase, refuses non-RAM-exec/wrong-stage-2 states with 0 writes.
- **M4 Erase-free bootflag clear (`payload/recovery/clear_bootflag/`, withheld):** 524 B BIN (`73bd05a1…83cc`) / 5,616 B ELF (`c4591eae…0a1e`), DTCM stack peak **56 B**; **0 erases**, 4 flash ops (`0x101BAC`/`0x1017CC`/2×`0x1017BC`/`0x1017F4`/`0x101BD0`), preserves words 0/2/3 and bytes `16..8191`, marked card boots `STOCK` (0 card reads), exhaustive power-loss and partial-bit-clear tears yield **0 `RAM_EXEC`, 0 `SECTOR0_TORN`**.
- **Verified offline:** `tools/recovery_payloads_check.py` **RP1–RP5 PASS, 13/13 controls**; `tools/lifecycle_check.py` **PASS, 11/11 controls** (`RAMEXEC_REPAIR` and `CLEARING_ERASEFREE` at `PREDICTED`; `recoverable(EXEC only) = False`, `supported = False`). See `docs/RECOVERY_PAYLOADS_30D.md` and `VERIFICATION.md`.

Previous: `f526457` unified `master` (`9539dd3`), `4c8408f` (D1–D5), and `d652b86` into `payload/r78/` (`ddd68047…2f98`, 12 groups, 14 controls).

**Standalone CF policy** (`platform/cf-storage-offline-0bb2`, `[SRC]` `[HOST]`).
Host tests exercise guarded CR2 reads, separate staged outputs, settings
recovery and cancellation against real files. Camera storage remains withheld
at R-29 and Q5. See the [policy and physical gates](docs/CF_STORAGE_POLICY_30D.md).

## Previous bootloader evidence

**Bootloader fact probe ran on the EOS 30D and returned to stock shooting** (`[EXEC]` `[FEAT]`).
The operator completed the LCD loop, shut down with the power switch, then booted Canon 1.0.6
and saved a test photo. Page `00` showed CRC-32 `F2139226` and `0E496` non-erased bytes.
The window contains `AUTOEXEC.BIN`, `EOS_DEVELOP` and `BOOTDISK`. The string references,
card marker offsets, autoload behaviour and forced recovery still need a complete bootloader
image. `tools/bootrom_verify.py` checks a captured image against this body's probe fingerprint.
The probe was recorded as input to later backup and recovery qualification.
The FIR and autoload release gates remain withheld. See `VERIFICATION.md` for the run record.

**Historical M1 handoff before the completed bootloader capture at 8707d93**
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

Previous:

**2026-12-02, R-78 prototype at `d652b86` and `9539dd3` (`[SRC]` `[RE]` `[EMU]`)** — superseded by the unified native-startup integration above.

Previous:

**2026-12-02, native startup runtime reviewed against Canon's stock environment; five compatibility defects fixed (offline `[SRC]` `[RE]` `[EMU]`).**
- Record: `docs/NATIVE_STARTUP_REVIEW_30D.md`; traces in `RESEARCH.md` §4t. Nothing ran on a
  camera, nothing was written or deployed, and no gate was relaxed.
- Fixed (each with a new emulated check that fails on `f7e872d`, and a control):
  - D1: `CreateTask` returns the task object, or odd 3/5 on failure; `boot.c` read success as
    `rc == 0`, so every real creation looked failed.
  - D2: on that "failure" `sl_root` ran `sl_task` inside Canon's priority-0 root task. Removed;
    the root task signals and returns.
  - D3: the native refusal blinked from an uncalibrated cached busy-wait; it now holds the lamp
    lit and stops (LC8).
  - D4: after Canon starts, the lamp goes only through Canon's routines with hold 0, so a Canon
    card access is never darkened.
  - D5: mode 6 entered the image with the CF interface powered; the entry now replays mode 1's
    exit `0x101CA8`, and the GPIO state at `usrInit` matches the flag-set fallback (LC7).
- New image `345a66ff…5a56` (4,008 B, reproducible); LC1–LC8 PASS, 17/17 controls. The startup
  build is `e2310fa8…b56a`; the historical runtime build changed because `boot.c` is shared.
- New R-77 (ambiguous startup signals) and R-78: route B cannot reach the key filter, power-off
  and capture-start hooks with the evidenced hook points. The sequential services are reachable.
- Staged supervised qualification Q0–Q5 with fixed pass/stop criteria (review §8). None is
  authorized. The autoload gate and the FIR release gate stay WITHHELD.

Previous:
**2026-12-02, CF boot configuration reassessed under the revised requirement; R-63 reconciled (offline `[SRC]` `[RE]` `[EMU]`).**
- Revised requirement: enabling Canon's native CF boot configuration (bootflag `-1`) is
  acceptable in principle as the sole intentional persistent change. SL stays RAM-resident.
  Main-firmware replacement, bootloader modification and calibration changes stay prohibited.
  Nothing was written or deployed. See `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md`.
- Route B is the normal-operation architecture. Daily operation writes no flash (BL7, DF5).
  Removing the card gives a stock boot: mode 1 changes no CP15 state and makes only GPIO writes
  (new LC6).
- R-63 is reconciled. The autoload entry keeps stage 1's c1 and c9 and makes only the cold
  path's two MMIO writes. It cleans the image and the `usrInit` clone by D-cache line, drains,
  invalidates the I-cache, and passes `0xC0000000`.
  - New image `ce81516a…3c2e`, 4,044 B, reproducible. LC4 is all MATCH except `usrInit`; new
    LC5 cache-coherence rules pass; 15/15 controls. The `cf7a033` image fails LC4/LC5.
  - Runtime and startup builds are unchanged.
- R-62 is reassessed. It is confined to the configuration transition: two erase windows to
  enable, none if D-FLAGS-0 finds the flag set, none in daily use. There is an erase-free design
  for clearing. New R-76 covers the configuration's own residuals.
- Prerequisites, in order:
  1. M1 review of `ce81516a…`.
  2. D-FLAGS-0.
  3. The repair image built and `[EMU]`-verified before any enabler (M4).
  4. A passthrough route-B `[EXEC]`, then the runtime.
- Gates rerun and unchanged: the autoload gate and the FIR release gate stay WITHHELD.

Previous:
**2026-12-02, D-FLAGS and R-62 reviewed; route-B runtime reconciled with the loader contract (offline `[RE]` `[EMU]`).**
- R-62 is confirmed, and its severity is raised to 🟥. A power loss during the launch's erase
  can leave the RAM-exec flag set. Every later power-on then jumps to RAM ahead of update mode,
  and Canon has no way back (`tools/dflags_check.py` DF1–DF6, 6/6 controls). "No state is a
  brick" is withdrawn.
- No write-free FIR route exists (DF6). The zero-write check **D-FLAGS-0** (a marked card
  without `AUTOEXEC.BIN`) decides whether route B's trigger is already set, and it comes first.
  D-FLAGS's AC5/AC6 confirm the rewrite, not the body. The revised criteria and the new AC0 are
  in `docs/DFLAGS_REVIEW_30D.md` §5.
- The runtime's entry state diverges from Canon's cold path (`tools/loader_contract_check.py`
  LC1–LC4, 6/6 controls). `entry.S`'s `c1 = 0x78` leaves Canon's OS with no PU, cache or TCM
  for the session, because Canon never sets them up itself (new R-63). There are also 18 extra
  MMIO writes. The start type is 2 against the ROM's `0xC0000000`, with no effect on route B.
- Gates unchanged and rerun: autoload gate and FIR release gate WITHHELD.

Previous:
**2026-12-02, bootloader image assessed offline `[RE]` `[EMU]`: route B's loader is the 30D's own code; route B is still not supported.**
- `tools/bootloader_check.py` re-derives the bootloader's behaviour from the image the capture
  read from this body. Canon's code runs under emulation for the power-on decision, the card
  check, the loader, update mode and the `AUTOEXEC.BIN` handoff. Result: 12/12 checks, 12/12
  isolated controls.
- Closed `[RE]` `[EMU]`: B-R1, B2, F3–F8.
  - Load `0x00800000`, entry at offset 0, FAT12/16 markers `0x2B`/`0x40`, no ID or checksum.
  - Bootflag `0xF8000004` is "set" at `-1`. With no marked card, Canon's code boots the main
    firmware.
  - The bootloader never talks to the MPU, so no update session is open on the card path.
- Corrected: every menu launch enters update mode, which erases sector 0 and reprograms 16
  bytes before it reads any FIR (new R-62). Route A is write-free for SL's code, not for
  Canon's launch path.
- Confirmed: no image check and no key trigger exist, so route C stays rejected (B-R5).
- Open: B-R2 (MPU acknowledgement).
- Next, non-destructive: D-FLAGS, a read-only route-A readout of sector 0 and the board ID
  (acceptance criteria in `docs/BOOTLOADER_ASSESSMENT_30D.md` §7.2; M1 review first). The
  bootflag write after it is M4 and is not authorized. Gates unchanged.

Previous:
**2026-12-02, bootloader video capture on the 30D `[EXEC]` `[FEAT]`: full 64 KB window decoded, CRC-32 `F2139226`, probe fingerprint match.**
- FIR `85eb1a4e…a2b2b8` ran from the card (copied and read back by SHA-256; the previous probe
  FIR backed up). One pass at MODE 5 was filmed hand-held (`IMG_6046.mov`, kept outside git).
  The camera's control page showed `CRC F2139226 USED 0E496`. Pages advanced through every
  burst (R-61 (1) resolved), at a median 0.091 s per page.
- `bootcap_decode.py` read nothing from the video: the LCD shows each glyph row twice, the text
  barely differs from the box in luma, and the camera moved. New `tools/bootcap_track.py`,
  `bootcap_recover.py` and `bootcap_transcribe.py` keep every `bootcap_decode` check and
  decoded 2,428/2,428 pages (2,166 direct, 250 CRC-guided repairs, 7 targeted, 5 by-eye with a
  unique CRC-16-valid reading). Image SHA-256 `8b0ec62d…1080e`, not in git (Canon code).
  `test_bootcap_track` 13/13 with controls; decoder and verifier suites unchanged (38/38).
- Not recorded: power-switch time during a burst, boot back into 1.0.6. Next: RE of the image
  for B-R1, B2, F4, F7. Gates unchanged. Details: `docs/BOOTLOADER_CAPTURE_30D.md` §10.

**2026-12-02, HDR + advanced film desktop integration `[SRC]` `[HOST]`, offline; no camera claim.**
- `integration/hdr-film-darkroom-75ac` (from `e25c033`) connects the experimental HDR
  reconstruction and advanced film modules to the desktop bridge, preview and 16-bit export:
  read-only CR2/SLN sources, EXIF exposure ratios (`cr2_exif.c`), exposure-normalized
  registration with local-motion rejection and deghosting, adjustable tone mapping to
  explicit C2 sRGB or C1 DNG, 8-bit/16-bit streaming advanced film, non-destructive
  Advanced-tab settings, and LUT-then-film preview/final consistency.
- `integration/desktop-photography-10` (from `5c81b25`) consolidates `b732054` (16-bit export),
  `90898a8` (registered preview), `614cabc` (film engine), `25cfa66` (HDR), `c55732b` (Vulkan
  SR), `902e45f` (sensor calibration) and `7a5cce6` (Film Lab) into one desktop workflow with a
  written colour-space contract and look order (`docs/DESKTOP_PIPELINE.md`).
- **CR2 two-component defect (R-72) root-caused and fixed on the desktop.** A 30D CR2 is
  sliced (`[1, 1798, 1798]`); the frozen decoder emits the slice-major stream as raster rows.
  `desktop/native/cr2_frame.c` places samples at sensor positions: all four fixtures equal
  `dcraw -E -4 -t 0` sample for sample, the frozen raster stream differs on every one. Every
  desktop CR2 path uses it; caches and journals are re-versioned. The frozen engine and
  `runtime/sl_cr2src.c` are unchanged and still affected (camera side open).
- Desktop CR2 development takes **1..64** exposures (blend, denoise, super-resolution,
  16-bit); the camera's 8-exposure policy is unchanged and still enforced for camera
  development (`sl_seq_policy` 431/431, bridge `--camera-policy 1`).
- Custom LUTs (`.cube`/`.sl3d`, declared colour spaces must be sRGB) grade display sRGB before
  the film stage in preview, 8-bit export, sequences and the 16-bit TIFF (float tetrahedral,
  within 1 code of the engine's 8-bit apply). Sensor calibration profiles feed black level and
  defect repair. Preview vs final on a genuine frame: mean 1.355 sRGB codes (p99 13).
- Genuine full-resolution benchmarks (3504x2334): develop16 TIFF16 0.47 s / 18.7 MiB; 16
  exposures 6.17 s / 112 MiB; denoise of 9 frames 10.3 s / 245 MiB; 2x super-resolution of 4
  frames 105 s / 118 MiB (CPU). Photography freeze 37/37.
- Not yet in the bridge: the Vulkan SR backend (R-75); denoise/SR remain 8-bit (R-68); the
  advanced film engine is host-only and uncalibrated (R-73); HDR has no genuine same-scene
  bracket (R-74). Duplicate risk IDs reconciled (R-69–R-75; the platform keeps R-62/R-63).
- HDR/advanced-film evidence: 785 HDR core tests, 489 film tests, 109 native bridge checks,
  70 desktop tests, full-resolution 3504x2334 HDR TIFF/DNG >40 MB, HDR preview/final mean
  1.957 sRGB codes (p99 17), photography freeze 37/37. The full-resolution pair duplicates one
  capture; synthetic brackets carry the known-shift/moving-object controls. No genuine
  bracketed EOS 30D capture exists in the repository.

**2026-12-02, desktop recipe/LUT library and persistent batch queue `[SRC]` `[HOST]`, offline; no camera claim.**
- `photo/desktop-library-batch` (isolated from `e25c033`) adds an organised recipe and managed
  LUT library with portable JSON import/export, per-job batch development snapshots, a
  persistent queue with progress/cancel/retry, deterministic output naming, and classified
  bridge errors. The native bridge, frozen engine, `.film` profiles and SLN format are
  unchanged.
- The desktop path accepts 1..64 exposures per job; the camera's 8-exposure policy is still
  separate. Real cancellation at denoise band 9/37 left no output, then retry resumed 9 bands;
  CR2 and SLN SHA-256 hashes were unchanged. 104 desktop tests passed (9 skipped) with genuine
  fixtures. Details: `docs/DESKTOP_LIBRARY_BATCH.md`; evidence: `VERIFICATION.md`.

**2026-12-02, experimental HDR reconstruction `[SRC]` `[HOST]`, offline; no camera claim.**
- `photo/hdr-reconstruction-7c3a` (isolated worktree from `5c81b25`) adds
  `engine/experimental/hdr/`, a tiled linear-light reconstruction from 2–64 bracketed
  RAW exposures. It reuses `sl_reg_result`/`sl_reg_tile_info` for subpixel transforms,
  confidence and local motion, normalises every sample by its linear exposure, and
  fuses radiance with saturation, shadow, read/shot-noise and confidence weights.
  Deghosting compares each sample with a single best-exposed reference radiance and
  adds registration moving-tile rejection. Output is high-precision double radiance
  with an optional adjustable-tone-mapped 16-bit display callback.
- Host regression: **785 passed, 0 failed** (`make test`), **785 passed** under
  ASan/UBSan (`make asan`; the standalone branch recorded 528 before the integration
  additions). Known step-wedge radiance 0.002–32 within 4% per band;
  image log2 RMSE < 0.05. Controls cover wrong exposure normalisation, saturation,
  shadow/noise weighting, alignment, deghosting, motion tiles, tiling, band output,
  memory, callbacks and frame policy.
- Bounded memory: 227,744 B at 64x32 tiles on 640x480 for every bracket from 2 to 64
  frames; 85,984 B at 32x24 tiles for both 2 and 64 frames. 64x32 vs 128x64 tiles and
  two output bands are bit-identical. Deghosting cuts moving-patch MAE 32.9x at eight
  frames. The eight-exposure camera development policy is unchanged and asserted
  against `sl_seq_policy.h`; the 37-file photography freeze is unchanged. Details:
  `docs/HDR_RECONSTRUCTION.md`, `engine/experimental/hdr/RESULTS.md`; residual R-74.

**2026-12-02, optional Vulkan SR backend `[SRC]` `[HOST]`, offline; no camera or deployment claim.**
- `photo/sr-vulkan-5c81b25` (from `5c81b25`, isolated worktree) adds
  `engine/experimental/superresolution/gpu/vulkan/`: optional Vulkan compute for stage-A splat,
  stage-B residual/back-projection and regularisation. The portable CPU path stays the default;
  embedded builds never include a Vulkan type. Unsupported loader/ICD/device/limits are refused
  with a reason and the CPU reconstruction completes byte-identically.
- Measured medians on the recorded host (480x360 reference, 8 frames, 5 iterations, engine
  192x96 tile): complete-call speedups **119.55x/34.75x** at 1x, **87.87x/23.59x** at 1.5x,
  **100.05x/27.19x** at 2x, **151.69x/29.93x** at 3x (RTX 4060 / Radeon integrated GPU).
  2x peak backend allocation 3.4 MiB, transfer 10.6 MiB (10.3% of wall RTX, 3.0% Radeon),
  max CPU/GPU difference 4/5 sRGB codes at 80.67/81.35 dB. Tables:
  `engine/experimental/superresolution/gpu/vulkan/RESULTS_GPU.md`.
- Tests: CPU suite **61/61**; Vulkan agreement/refusal suite **17/17** on the RTX 4060, the
  Radeon iGPU, Mesa lavapipe, and with no ICD (CPU fallback). ASan/UBSan clean. Linux and
  Windows builds reproduce byte-identically. Photography freeze **37/37**. Residual risk R-75.
- The experimental tile planner now uses its own byte estimate instead of double-applying
  `sl_tile_height_for_ram()`; the same 2x CPU run fell from 4.287 s to 1.064 s. `engine/src`
  and the frozen surface are unchanged.

**2026-12-02, experimental multi-frame super-resolution `[SRC]` `[HOST]`, offline; no camera claim.**
- `photo/superresolution-04` (from `431e33a`) adds `engine/experimental/superresolution/`, a tiled
  linear-light reconstruction that consumes caller-supplied subpixel transforms and confidence
  masks. It uses shift-and-add over the union of measured samples, confidence/noise weighting,
  iterative back-projection and edge-preserving regularisation; it does not rely on interpolation
  or sharpening. Scales: native, 1.5x, 2x, and an explicitly gated desktop-only 3x.
- Host regression: **45 passed, 0 failed** (`make test`, ASan/UBSan clean). Known-reference
  simulated 2x improves over bicubic by +1.12 dB PSNR and +0.75 dB in the detail band; 1.5x by
  +2.69 dB; native fusion by +5.19 dB. Tiled vs whole-image max difference 1 sRGB code. Working
  memory is independent of output size (332,152 B for two 2x outputs differing 4x in bytes).
- Negative controls: identity capture with no subpixel diversity is within 0.01 dB of bicubic;
  wrong transforms lose 2.25 dB; an unmasked corrupt frame loses 1.88 dB; equal weights on a
  noisy frame raise overshoot from 0.23% to 2.79%. No genuine multi-frame sequence is in the
  repository; simulated sampling only. The 37-file photography freeze is unchanged. Details:
  `docs/SUPERRESOLUTION.md`, `engine/experimental/superresolution/RESULTS.md`; residual R-70.

**2026-12-02, experimental storage-backed tile cache `[SRC]` `[HOST]`, offline; host-only,
not in the alpha. Bootloader M1 verdict unchanged (GO for FIR `85eb1a4e…`, physical run NOT
yet authorized).**
- `photo/storage-backed-tiles-05` (from `431e33a`): `engine/experimental/scratch/` is a
  portable C99 tile cache over abstract storage callbacks with a configurable RAM window,
  bounded scratch files, sequential forward writes, dirty-tile writeback, prefetching and
  a resumable job layer (output file + checksummed journal). Cancellation, torn writes,
  storage exhaustion, damaged tails and crash cleanup are covered. 424 host checks pass,
  3/3 mutations rejected, cache + journal compile for armv5te. Benchmark: 8.19 MP,
  3.5–32 MB RAM, modelled 2–7 MB/s storage. No OS swap, camera storage, flash or bootflag
  access; original images are read-only. Details: `engine/experimental/scratch/README.md`,
  `RESULTS.md`; risks R-64, R-65.

**Desktop Digital Darkroom integration [SRC] [HOST].**
- `integration/photo-darkroom-07` combines SLN import, export and recovery
  with registered denoise, super-resolution and resumable, storage-backed
  development. Loose CR2 jobs with 9-64 selected exposures routed to SLN export
  (superseded 2026-12-02: the desktop now develops 1..64 CR2 exposures directly).
- The bridge reuses the frozen engine and links the experimental fusion
  modules on the host. See `docs/DESKTOP_DARKROOM.md` and the integration entry
  in `VERIFICATION.md` for workflow, evidence and remaining limits.
- `photo/registered-preview-09` (from `5c81b25`) replaces the unaligned recipe
  preview with a proxy registration pipeline: cached transforms by proxy
  content, linear-light translation/rotation compositing, local-motion masks,
  non-destructive film overrides, BEFORE/AFTER split, single-exposure
  inspection and per-job cancellation of superseded previews. A genuine 30D
  preview/final comparison measured mean 1.917 sRGB codes; 41 desktop tests
  pass. The 37-file photography freeze is unchanged (R-71).

**2026-12-02, R-61 review of the bootloader video capture `[RE]` `[SRC]` `[HOST]` `[EMU]`, offline; final M1 verdict GO for FIR `85eb1a4e…a2b2b8`; physical run NOT yet authorized.**
- Review of `7369929` (same branch; `docs/BOOTLOADER_CAPTURE_30D.md` §9, `RESEARCH.md` §4p).
  No flasher code services a watchdog, so a burst cannot starve one. Canon's flush is
  synchronous in the message task. Two defects in the power-switch path were fixed. Under
  `7369929`, `TERMINATE` waited behind the burst and every queued key: 383 pages in emulation.
  Canon's 40-entry queue also filled up during bursts, and its `TERMINATE` poster asserts when
  a post fails. Now a burst ends after the page on screen whenever a message waits, read from
  Canon's queue count as its accessor `0x8C0DB4` reads it. Pages and the decoder are unchanged.
  Blob `5502a172…`, FIR `85eb1a4e…` reproducible; 19/19 + 6/6 controls; queue layout checked
  against Canon's code on the booted kernel. `7369929`'s FIR `e8267475…` is NO-GO.

**2026-12-02, bootloader video capture `[SRC]` `[HOST]` `[EMU]`, offline; M1 self-review GO (superseded above); physical run NOT yet authorized.**
- `platform/bootrom-video-capture-8e3d` (from `3be0c17` + `8b6480e`'s probe record and verifier):
  `payload/text/bootcap.c` extends the probe that ran on the 30D into a read-only full-window
  capture. 2,428 CRC-16-checked pages of 27 bytes play in automatic bursts (QCD sets the pace,
  STEP fallback) for filming the LCD. `tools/bootcap_decode.py` OCRs the video with the
  flasher's own font, fits the box corners, votes across frames and passes, and writes the
  64 KB image only when it is complete, matches the camera's on-screen CRC-32 and passes
  `tools/bootrom_verify.py`. FIR `e8267475…1bdb49` (reproducible), 6 synthetic ROMs byte-exact
  end to end, 13/13 + 5/5 controls, two-pass x264 video byte-exact. R-50 note added; new R-61.
  FIR and autoload gates unchanged (WITHHELD). Details: `docs/BOOTLOADER_CAPTURE_30D.md`.

**2026-12-01, bootloader fact probe `[SRC]` `[HOST]` `[EMU]`, offline; M1 review GO; physical run NOT yet authorized.**
- M1 review of `b32e147` (same branch, `tools/bootprobe_m1_review.py`): **GO** for the §7
  physical run, on the user's explicit go-ahead.
  - An independent static taint audit resolves all 67 stores to the blob or its stack.
    Flash is read only through the window base (6 loads), the search keys are only compared,
    and 5 mutants are rejected. The audit's F is accepted.
  - The flasher never enables the PU itself, its `+0x30` entry never resets c1, and it only
    extends an inherited region map. So window coverage is the card loader's, supported by
    Canon's own reads on the same path, and a freeze is the recoverable worst case.
  - Rebuilds are byte-identical (`cb04b836…fbc6`).
  - R-60: (1) narrowed, (2) resolved, (3)–(5) open. Gates unchanged.
- `platform/normal-load-prereq-4d1a` (from `728d0aa`): R-50's channel is chosen and built. A
  write-free `30D00107.FIR` (`cb04b836…fbc6`, reproducible) is started from *Firmware update*
  and shows 32 QCD-stepped pages: a CRC-32, the vectors, and the strings, references and code
  windows behind route B's go/no-go facts (`AUTOEXEC.BIN`, marker offsets, load base, flag
  consumer). It reads only the 64 KB Canon's own flasher digests (`0xF87F0000`). 32/32 pages
  match a host model on five synthetic ROMs; 10/10 controls are rejected. R-50 is mitigated
  offline; R-55 is narrowed and open; R-60 records the probe's residuals. Details:
  `docs/BOOTLOADER_PROBE_30D.md`, `VERIFICATION.md`.

**2026-12-01, JUMP toggles Silver Lantern `[RE]` `[EMU]` `[SRC]` `[HOST]`, offline; physically NOT READY.**
- `input/jump-toggle-7a31` (from `80fb681`): JUMP is class `0xA2`, identified from the 30D
  image (event 8 → command `0x810` → playback's `StartPlJumpNApp`; only `0xA2` reaches it).
  `sl_cx_jump` opens SL with one press and closes it with the next; Canon never sees a JUMP
  SL used, and Canon's playback keeps JUMP. The MENU+SET chord, `SL_CX_EV_TOGGLE` and the
  emulated "Silver Lantern" stock-menu item are removed; every harness enters and exits with
  JUMP. R-49, R-56, R-57 and R-58 are closed; R-59 records what the camera must still show (press
  count, playback source, hook placement after MPU `0x72`). Details: `VERIFICATION.md`,
  `docs/NORMAL_INPUT_30D.md` §3.1.

**2026-12-01, one canonical normal-operation runtime `[SRC]` `[HOST]` `[EMU]`, offline; physically NOT READY.**
- `integration/normal-operation-5e21` (from `a725b25`) carries the route-B autoload artifact
  (`19435b1`), the lifecycle readiness latch and post-init re-check (`1bf179b`), the MENU+SET
  chord recogniser (`146029d`) and the callback-side GUI adapter (`a293fa3`) over the
  single-lifetime-owner policy. Every host, interleave, coexist, alpha, acceptance and
  freestanding gate passes with its controls; alpha `2ff966a8…`, freestanding `0de3efba…`,
  both reproducible. Details and the per-conflict resolutions: `VERIFICATION.md`.
- Verdict: not ready for a physical test. (Superseded for entry by `input/jump-toggle-7a31`
  above: JUMP replaces MENU+SET and the stock-menu item.) No load path (R-55, FIR WITHHELD,
  R-54), no draw context outside Canon's callback (R-26), no granted memory (R-28).

**2026-12-01, one embedded application architecture and one integrated alpha executable `[SRC]` `[HOST]` `[EMU]`, offline.** The six accepted branches (`4b97028` platform, `9fed738` imaging, `b2f22cb` storage, `1dffbcf` startup, `e8c015d` ARM build, `3f84941` FIR) are integrated from `604b605` on `integration/alpha-architecture-d41c`.
- One product: `sl_coexist` owns the lifecycle, the display authority, the key filter and shutdown; `sl_runtime` is the one session; `sl_30d` (+ `sl_fio`/`sl_store`) is the one platform. Emulator infrastructure and the harness are separate link groups, and every physical service is listed as unavailable (`docs/EMBEDDED_ARCHITECTURE.md`).
- `arm_alpha/sl_alpha.elf` links exactly that product over SIMULATED services and checks the minimum alpha as gates A0–A7 (init, Canon's menus, SL's menu, photography first, resources, shutdown, frozen develop path): 82 checks under qemu-arm and on the host, identical artifacts, 19/19 controls (five of them behavioural mutants of the product). `runtime_demo` is retired; the FIR pipeline's ARM stage builds the alpha (still WITHHELD).
- Fixed: power-off left the display with SL (SL-016) and could free the session under a suspended step (SL-015, segfault reproduced, then fixed with one lifetime owner); the startup payload no longer linked after the display-authority merge.
- Fixed: the product closure (103,680 B text) needs no host stdio and no host allocator (R-41, closed here). The alpha builds the frozen engine with `SL_ENGINE_NO_HOST_IO`, so the JPEG encoder writes only through the caller's sink and the LJ92 bitstream reads only caller memory; the desktop engine keeps every FILE/heap mode and photographic output is byte-identical. `pow` is the one remaining libm dependency; semihosting exists only in the alpha image.
- Independent acceptance: `arm_alpha/accept_minimal.c` is a second executable over the same product/emulator objects, with its own driver and oracle. 172 checks (init, menu entry/exit, stock event preservation, capability gating, insufficient memory, orderly shutdown), identical on host and qemu-arm, 12/12 behavioural controls (SL-024, SL-025; residuals R-48/R-49). The alpha image and its 82 checks are unchanged (`8edbcfa5…`).
- Measured: a 30D CR2 job now needs 305,496 B of arenas on host, 303,416 B under qemu-arm (was 205,120 B before `9fed738`). Risk IDs from the branches are reconciled (`RISK_REGISTER.md`). No camera claim. Details: `VERIFICATION.md`, "Embedded alpha architecture".
- Project control (2026-12-01, `audit/pending-issues-20261201`): every assignment runs in its own fresh worktree and branch (SL-002); one canonical contract v0.2 (`runtime/sl_contract.h`, SL-004); risk IDs unique with separate namespaces, R-01–R-43 (SL-005); and this page, `ROADMAP.md`, `VERIFICATION.md`, the photography-freeze manifest and the ARM release records reconciled with `6728c57` (SL-003, SL-006). SL-015–SL-018 carry the resolutions imported from `334ce91`.

**2026-12-01, freestanding ARM runtime: one `-nostdlib` image with the canonical GUI `[SRC]` `[HOST]` `[EMU]`, offline.**
- `arm_alpha/freestanding/` links the same product and canonical GUI **without** newlib,
  `rdimon`, semihosting, libc or libm. Target support is `ft_libc.c` (mem/str/format),
  `ft_math.c` (pow), `ft_console.c` (two verification syscalls) and `start.S`; the only
  archive is `libgcc.a`. The image is 128,568 B text, 4 B data, 197,400 B bss, 8,192 B
  stack (separate); the product closure is 106,656 B text.
- There is no CF backend and no card in this image: storage, Live View and Fusion are
  disabled by construction, not only by policy. No updater-specific GUI and no new
  photography feature. The canonical LCD frame equals the accepted alpha's
  `ALPHA_30D_LCD.PPM` byte for byte.
- `tools/freestanding_check.py` gates the ELF, complete closure, memory, worst linked frame,
  direct-call stack chains and two byte-identical builds, and runs 11/11 negative controls.
  Reproducible hash `927bfaa6…e7848c`; 49 checks, host and qemu-arm identical. Records:
  `release/arm-freestanding/v0.1.0-alpha/`. Still no loader or camera service body (R-54);
  SL-034 is resolved for the offline build.

**2026-12-01, offline resource budget: SL-020–SL-023 offline portions resolved `[SRC]` `[HOST]`, no camera claim.**
- `tools/resource_report.py` measures the portable application from the ARM objects and a
  `-fno-inline` analysis build: linked product closure 104,568 B text, 5,132 B closure bss plus
  7,508 B instances; menu-only configuration 53,105 B of code, photographic 82,771 B
  (source-boundary split); worst static stack chain 2,160 B, not the 920 B single frame.
- Arenas are measured by `tools/resource_probe.c` through the real runtime over the SIMULATED
  platform: 9,664 B session; 264,376 / 271,304 / 611,288 B PPM jobs at 3504 / 3596 / 8192 wide
  (peaks with session 274,040 / 280,968 / 620,952 B); 295,832 B CR2 job at 3596 (305,496 B peak).
- Emulator and harness overhead is separated: 8,100 B + 148,384 B for the emulated platform and
  9,737 B + 44,144 B for the harness, none of it a product requirement. No heap capacity is
  assumed; physical timing, camera stack headroom and free memory remain unmeasured (R-24, R-27,
  R-28). Details: `docs/OFFLINE_RESOURCES.md`, `docs/OFFLINE_RESOURCE_REPORT.json`.

**2026-12-01, normal-operation input map: MENU/INFO/PLAY/SET named `[RE]` `[EMU]`, offline.**
- The normal firmware's own path (`0xFFA6684C` → `0xFF81DA68` → `MainMessQueue` → MainCtrl
  type 2 → `0xFF822E84` → `0xFF81B8A4` → `0xFF82A954` → `0xFF8252C8` → `0xFF90F0F4` →
  `0xFF8249E8` → `0xFF825930`) is traced and emulated.
- `0xA0` MENU, `0xA1` INFO, `0xA4` PLAY are named by Canon's mode requests; `0xA6` SET and
  `0xA9`/`0xAA` dials are the same events Canon maps; `0xA3` is a 10-position selector;
  `0xA7`/`0xA8` are press/release buttons. Labels beyond those are not established.
- MENU remains unknown in the updater (R-17): the flasher never sends it. This map does not
  change the hardware-tested updater result.
- `runtime/sl_input_30d.c` encodes the map; `tools/normal_input_check.py` re-derives it and
  rejects 7/7 mutants; `runtime/test_input_30d.c` drives the real policy and GUI from raw
  classes. Details: `docs/NORMAL_INPUT_30D.md`.
- The visibility gesture is JUMP (`0xA2`, `sl_cx_jump`), one toggle per message as Canon
  counts it; the earlier MENU+SET chord is removed (R-56/R-57 closed). Host tests cover
  activation, navigation, exit, playback, shutter priority and R-58; 7/7 mutants rejected.

**2026-12-01, normal-boot feasibility: no supported architecture today `[RE]`, offline.**
The startup lifecycle itself is now `[EMU]`-validated against Canon's real code, conditional
on a loader (new section below).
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

**2026-12-01, normal-operation memory architecture `[RE]` `[SRC]` `[HOST]`:** the 30D's
memory ownership boundaries, allocator interfaces and resident budget are derived from the
1.0.6 image and re-checked on every run (`tools/memory_map_check.py`: 9 facts, 17 controls;
constants in `runtime/sl_30d_memmap.h`). Every byte from `0x1900` to `0x800000` has an owner:
image `.data`/`.bss`, the VxWorks system partition to `0x180000`, two 256 KiB app-init
buffers, and Canon's 6 MB application heap (`../Memory/Memory.c`; allocate `0xFFB17F1C` fails
closed with 0, free `0xFFB17F38` asserts on a foreign block). Nothing above `0x800000` is
attributed, and **no range is spare**: the runtime needs 205,120 B of arenas (session 9,664 +
a 195,456 B CR2 job at the 3596-sample width; up to 430,224 B at the largest image it accepts)
plus 5,136 B bss, and has no grant in normal operation. Offline validation found and fixed a
grant-overlap defect in the adapter allocator and pins the budget boundary (177,520 B admitted
for a 3596-wide PPM job, one byte less refused). Details: `docs/MEMORY_ARCHITECTURE.md`; risk
R-40.

**2026-12-01, normal-startup loader mechanisms audited `[RE]`:** the first-task hook is pinned
on the 30D itself: `CreateTask("Startup", prio 25, stack 0x2000, entry 0xFF810F9C)` at
`0xFF811328`, in the root task after the heap exists and before the `Startup` task that
installs the flash device and creates Canon's main tasks.
The 30D has no VxWorks shell task, so the 5Dc `create_task_cmd_shell` hijack has no
name-identifiable counterpart; `Startup` is the only `usrRoot` task. A `bl` from the site
reaches `0x00800000` through the 32-bit wrap, so the branch needs no trampoline. Canon's c9
cache-lockdown sequence exists only in the uncalled warm-reset block (`0xFF81017C`), and no
evidenced path installs new instructions at a ROM address (D4), so the cache hook is withdrawn
from the 30D normal-boot design. A boot-glue dispatcher (`0xFF810408`) can continue at
`0xFF810004` or a `0x00810000` image selected by a header check; no writer of that image is in
the image, so it is recorded, not proposed. The bootflag is built only by
`EnableBootDisk`/`DisableBootDisk`; nothing else in the image reads it. Route B stays the only
normal-boot candidate, still behind B-R1/B-R3 and M4. Details:
`docs/LOADER_MECHANISMS_30D.md`; `tools/loader_check.py` (13 checks, 12/12 controls rejected).

**2026-12-01, platform branch consolidation `[RE]` `[SRC]` `[HOST]` `[EMU]`:** the seven open
platform branches (loader research, memory map/allocator, display ownership, CF adapter,
coexistence audit, integration, normal-input map) are consolidated on
`integration/platform-consolidate-9f21` from `604b605`, without changing the camera story.
Reconciled into one system:
- the 30D adapter has one interface — a per-callback display view (window, bounds, stride, live
  16-entry palette, generation) with a per-row ownership check, plus an *optional* filesystem
  service so the same table models the updater (no filesystem) and normal operation (mounted
  CF);
- the arena allocator tests the whole candidate range, so a request larger than a hole is
  refused instead of aliasing a live grant;
- storage is gated, not assumed: the adapter serves it when a mounted filesystem is supplied,
  and the concurrent coexistence policy strips every file capability because no file/card
  interlock with `SRec_Cf` exists (R-29); shutdown refuses while an arena grant or file handle
  is live;
- display ownership is one `sl_gui_display_t` shared by the policy and the GUI model; a
  shutter key returns the screen and never fabricates a capture (capture is a `SHOOT_BEGIN`
  notification, K10), and power-off cleanup runs synchronously in Canon's `0x5C` handler;
- normal-operation keys (`sl_input_30d.c`, MENU `0xA0` etc.) and the loader-mechanism findings
  are in the tree and documented.
Host/emulation only: `test_runtime` 234, `test_30d` 502, `test_cf` 272, `test_integrated` 1317
and `test_input_30d` PASS, 0 failed; all mutant sets rejected (11 + 15 + 18 + 12 + 5); GUI 279
+ 661; ARM gates and `qemu-arm` runs pass. No `[EXEC]`/`[FEAT]`/`[PHOTO]`. Details and the
self-review: `VERIFICATION.md` "Consolidated platform branches".
**2026-12-01, normal-startup alpha: lifecycle validated `[SRC]` `[EMU]`, loader still absent.**
The normal-operation path is **not** supported by the current evidence: the only normal-boot
candidate that could become supportable is the bootflag + bootloader route, and its loading
step is not in any image the project holds (`docs/NORMAL_STARTUP_ALPHA.md` §2). The startup lifecycle is now checked by
executing Canon's real 1.0.6 code under Unicorn, not by another scheduler model:
`payload/startup/` replays Canon's cold start, Canon's own `usrRoot` creates
`CreateTask("Startup", 25, 0x2000, 0xFF810F9C)`, the payload creates `SilverLantern` at
priority 30, Canon's own `Startup` body still creates `ShootMain` and `MainCtrl` with the same
trace before and after the payload, and the real coexistence policy's first step is
`WAIT_CANON` with zero platform calls. 14 checks, 7/7 negative controls; the payload writes
no ROM or flash. This is `[EMU]` only. Blockers: bootloader/card loading (B-R1/B2), the
persistent flag write (M4, R-01/R-18), the cache-fake install path (R-21), the normal-context
adapter (R-23/R-26), runtime size/RAM (R-24), readiness/key routing (R1/R2/R4), and recovery
(R-22). Details: `docs/NORMAL_STARTUP_ALPHA.md`.
**2026-12-01, autoload artifact for route B `[SRC]` `[HOST]` `[EMU]`, still BLOCKED.**
The normal-boot artifact now exists offline: `payload/autoload/` is a raw ARM `AUTOEXEC.BIN`
linked at `0x0017E000`, loaded at the sibling base `0x00800000`, relocates with memmove
semantics, replays Canon's cold start and creates `SilverLantern` at priority 30.
`tools/autoload_card.py` builds the MBR/FAT16 card with the sibling `EOS_DEVELOP`/`BOOTDISK`
markers and a byte-exact `AUTOEXEC.BIN`; `tools/autoload_check.py` executes the image and
Canon's real 1.0.6 startup code at six load bases (14 checks each), rejects 6 payload controls
at every base, verifies the card (32 checks, 14/14 mutations) and keeps the gate closed with
7/7 controls. `RESULT: PASS (artifact deployable: False)`. No camera, card, flash, NVRAM or MPU
was touched; no bootflag write exists. The path is still not supported: the 30D bootloader is
not in any held image (B-R1/B2), the flag write is M4/R-01/R-18, recovery is R-22, and the
normal-context adapter/RAM grant are R-23/R-24/R-26/R-28/R-30. P09/P11 stay BLOCKED. Details:
`docs/AUTOLOAD_PATH.md`, `release/autoload/v0.1.0-alpha/GATE.json`.
**2026-12-01, ARM alpha executable for offline emulation `[SRC]` `[HOST]` `[EMU]`:** `arm_alpha/`
builds one static armv5te ELF linking the portable runtime, the GUI, the EOS 30D platform
adapter (over emulated services) and the simulated platform, and runs it under `qemu-arm` user
mode. Two independent builds are byte-identical; the static/relocation, initialisation, stack
(920 B worst frame) and code/data/BSS gates pass; the 27 in-image checks pass and the ARM
artifacts equal the host build byte for byte. Measured: text 161,424 B, data 2,024 B, BSS
344,684 B. Not a firmware image and not deployable: it is 62x the 8 KiB camera reserve (R-24).
Details: `docs/ARM_ALPHA.md`, `release/arm/v0.1.0-alpha/`.

**2026-12-01, offline FIR release pipeline (v0.1.0-alpha) `[SRC]` `[HOST]`; release withheld.**
`tools/fir_release.py` builds and verifies the alpha FIR release without a camera: the stock
1.0.6 container round-trips byte-identically through the fw2 keys and passes Canon's own FIR
check; the load base `0x00800000` and payload run base `0x00800030` are re-derived from the
stock flasher's cstart; 4/4 runtime identity fingerprint points match `MAIN_FIRMWARE`; the
container's payload region is byte-exact with only transition rule `S` tripped and no flash
write or boot handover in emulation; the integrated ARM executable (armv5te, stack and libc
gates) builds twice identically; the container rebuild equals the archived hardware-verified
diagnostic `dfb5dc6f…9dbf`. The **loading gate withholds** publication: no evidenced
normal-operation architecture exists, and the container carries the reference diagnostic, not
the alpha payload. No deployable FIR, no updater-menu substitute, no hardware access.
Release record `release/fir/v0.1.0-alpha/`; method `docs/FIR_RELEASE.md`; controls
`tools/test_fir_release.py` (12 container mutants, 1 acceptance check, 8 gate controls,
2 relabel controls). Risk R-40.
*Audit 2026-12-01, consolidated here (`audit/release-readiness-3f84941`):* three gate bypasses
closed: criteria fixed in code, payload and form relabel rejected, and startup and shooting
criteria added. The authoritative readiness record is `docs/RELEASE_READINESS_LEDGER.md`:
tier I (container) is met, tiers II–IV (startup, normal operation, recovery) are not, and the
release stays WITHHELD.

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
- It loads, shows, saves and applies the v2 configuration settings. All configured effects are
  rendered: bounded streaming luma/chroma NR and hot-pixel removal (`sl_denoise_stream`), then
  per-pixel film, halation, bloom and grain in the arena-backed `sl_film_stream`.
- Results: 442 host checks (473 with each of 4 CR2 fixtures), 22/22 runtime controls, and the
  adapter's 188 checks with 12/12 controls. The ARM build under qemu-arm gives the same JPEGs as
  the host, including a 30D RAW job with halation+bloom.
- Memory measured: a 30D CR2 job is 296 KB (305 KB platform peak on host) with default settings
  and 458 KB (467 KB peak) with halation+bloom. The NR workspace is 147.6 KB and the effects
  arena 173 KB; both are O(width) / O(width * radius), never the full frame.
- Everything runs on simulated platform services only. An offline EOS 30D adapter
  (`runtime/sl_30d.c`, `docs/PLATFORM_ADAPTER_30D.md`) now implements the v0.2 table over
  emulated display, input and memory services (storage stays disabled in the updater context;
  the optional normal-operation file path is described below) and explicitly disables Live
  View, RAW capture and exposure. 188 adapter checks, 12/12 adapter controls, `[HOST]` only; no
  camera adapter has run on hardware.

Details: `VERIFICATION.md`, "One portable runtime" and "Streaming halation and bloom in the runtime".

**2026-12-01, CF file adapter over the evidenced FIO interface `[SRC]` `[HOST]`:** `runtime/sl_fio.c`
implements the v0.2 file calls over the normal-operation Canon FIO shape and is wired into the
30D adapter as an optional service; `runtime/sl_cf_emu.c` is the emulated CF volume used as
the offline body. It scopes SL names under an SL-only root, owns handles, bounds I/O to 4 KB,
preserves the position across read_at and maps errors to the contract statuses. With a mounted
card the runtime loads profiles and configuration from the card, saves settings through the
dual-slot protocol and writes JPEGs; genuine CR2 rows decode through the card in 4 KB windows.
`runtime/sl_store.c` arbitrates the card against Canon's capture path: a capture signal makes
the adapter touch nothing, defers writes whole (up to 4 KB) and drains them in order, refusing
shutdown while bytes are buffered, Canon records or a handle is live. 396 adapter checks,
26/26 file-adapter controls. No normal-operation SL context exists (R-23),
and the service-status derivation, `A:/SL/` provisioning and Canon-side locking are untraced
(R-30). Details: `VERIFICATION.md`, "CF filesystem adapter", and `docs/PLATFORM_ADAPTER_CF.md`.

**2026-12-01, emulated GUI coexistence `[SRC]` `[HOST]`:** `gui/sl_gui_coexist.c`
arbitrates one display owner between a stand-in stock menu/shooting state and the portable
Silver Lantern menu. Ownership is one `sl_gui_display_t` (`gui/sl_gui_display.c`), shared
with the runtime policy when both run together. Entry requires the stock menu and an idle
shutter; exit returns to the stock cursor; MENU and shutter controls always reclaim the
display; a guest fault or Canon-side revocation releases it. Stock input/state and shooting
state are compared across sessions. 661 checks, 14/14 negative controls, 23/23 screenshot
parity, ARM cross-compile OK. Host-only: U05 remains BLOCKED and no concurrent-coexistence
claim is made. Details: `docs/GUI_COEXISTENCE.md`.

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

**2026-12-01, integrated 30D adapter + policy + GUI ownership `[SRC]` `[HOST]`:**
`runtime/test_integrated.c` runs the offline 30D adapter, the coexistence policy and the GUI
ownership model together over simulated services and one shared display authority. It covers
asynchronous display revocation between rows, shutter priority (including a mid-frame
shutter interrupt), resource cleanup after exit/revocation/fault/power-off, a configuration
round trip through a labelled in-memory storage graft, and 64 repeated sessions with no
grant, lock, file-handle or authority-transition growth. 1316 checks, 11/11 integrated
negative controls; ARM stack/libc gates still pass for the portable library. Host-only, not
camera evidence; concurrent coexistence stays BLOCKED (R-14, R-20). Details:
`docs/INTEGRATION_30D_COEXIST_GUI.md`.

**2026-12-01, normal-operation GUI services `[RE]` `[HOST]` `[EMU]`:** Canon's 1.0.6
`MAIN_FIRMWARE` contains the same GUI core as the flasher with application globals: magic
`0x5C18`, ctx `0x5C34`, window `0x5C58`, GUI task `0x5C5C`. `gui_redraw 0xFF9309BC`
publishes window/task, clips to the dirty rectangle, calls the window callback and clears
both globals to 7; `box_fill 0xFF9303A4` returns `0xD` outside that callback. The 4-bit
pixel is an index into a live 16-entry palette, not luma: the fast fill indexes `0x1B908`
by `colour&0xF`, and Canon programs it through `SetYUVPaletteToDisplayDevice 0xFFA1173C` /
`SetRGBPaletteToDisplayDevice 0xFFA119B0`. The 30D adapter now takes a per-callback view
(window, bounds, live palette), clips to the window, maps RGB to the nearest palette entry,
re-checks ownership per row and returns `SL_ERR_BUSY` on loss; Canon's next stock redraw
restores the screen. `tools/verify_native_gui.py` 19 checks / 11 controls; adapter
`test_30d` 234 checks, 15/15 mutants; host and ARM. No camera claim (R-26).
Details: `docs/handover/NATIVE_GUI_NORMAL.md`.

**2026-12-01, normal-operation GUI display adapter `[SRC]` `[HOST]`, offline:**
`runtime/sl_gui_d30.c` is the callback-side presenter for the canonical GUI. It renders the
portable GUI through the shared packed-4bpp mapping (`runtime/sl_30d_pixel.c`, one nearest
live-palette entry per pixel), draws only when the single display authority says SL owns the
screen, refuses while Canon's capture path is active (before the frame and before every row),
clips to the callback's window, re-checks ownership per row, always releases the GUI lock, and
returns the display to Canon on loss or capture. `close()` disables all further drawing and
leaves the repaint to Canon's own `gui_redraw`; the adapter never restores Canon's pixels. It
fails closed where the physical interface is unverified: no callback installation, window
creation/destruction, palette programming, Canon draw primitives or non-320x240 context, and
init refuses without the capture signal. The updater dialog is not used. `test_gui_d30` 203
checks, 12/12 mutants; product closure gates and ARM stack/libc gates pass. No camera caller,
so the alpha harness does not drive it. Details: `docs/GUI_DISPLAY_30D.md`; risk R-26.

**2026-12-01, guest-coexistence policy audited against the 1.0.6 image `[RE]` `[SRC]` `[HOST]`
`[EMU]`:** `runtime/sl_coexist.[ch]` now follows the power switch as MPU class `0x5C` into
`MainCtrl`'s synchronous handler (K8/K9; cleanup runs inside it, not in a deferred SL task),
takes capture priority from the `CaptureEventFlag`/SCap path rather than an MPU key (K10), and
withholds storage because no file/card interlock with `SRec_Cf` exists (R-29). Display presents
are split per row with a revocation epoch. `tools/coexist_check.py` re-derives 11 facts with
19 word-level controls; `make coexist` 37 checks, `make coexist-controls` 5/5 mutants rejected;
ARM run identical. No camera claim; U05 stays BLOCKED. Details:
`docs/COEXISTENCE_ARCHITECTURE.md`.

**2026-12-01, normal-operation lifecycle `[SRC]` `[HOST]`, offline:** the guest policy is
complete over the normal-operation 30D adapter. Readiness is latched: a shot before
`CANON_READY` returns `WAIT_CANON`, so nothing opens a session or calls the platform before
start-up is known complete. An event that preempts `sl_rt_init` stops the resumed pass before
`sl_rt_step`. Unverified capture services are withheld with storage (frame acquire, RAW
capture, exposure info, live view, preview fps and RAW size cleared/zeroed). Hidden is inert:
`BACKGROUND` makes no platform call, holds no arena and causes no display transition.
`runtime/test_lifecycle.c` checks ordering, hidden idle, init preemption, resource ownership
and synchronous termination over the real adapter/policy/runtime and an emulated mounted
card: 84 checks, 6/6 controls rejected; `make coexist` and `arm_alpha` check remain green.
No camera claim; P09/P10/U05 stay BLOCKED. Details: `VERIFICATION.md`.

**2026-12-01, master consolidation (host-side integration, historical):** platform research
(CF readonly, firmware recovery assessment, native display verify), stack diagnostic
corrections, native GUI/span backend, V3 branding, config backend, bounded RAW decoding, LJ92
header/scratch corrections, JPEG reliability (begin/data/dest safety), film row adapter, and
streaming spatial film effects were consolidated on `integration/master-consolidation` from the
then-current master; that work is contained in the integrated base `604b605` and is not a
separate integration step any more.
Host verification: engine `tests/run` 157 pass, `test_jpeg_stream` 654 pass,
`test_film_stream` 317 pass, `test_film_jpeg` 154 pass (1282 total, 0 fail); GUI parity 23/23;
engine ARM cross-compile OK; `cf_startup_check` PASS 4/4, `cf_readonly_check` PASS 6/6,
`recovery_check` PASS 8/8, `m3_checks` PASS, `transition_audit` PASS; `test_sl_text_fir` 7/7
negative controls rejected, `test_sl_input_fir` 17/17 rejected. No camera access, no deploy.
Prior volatile-coexistence/platform state remains as below.

**2026-12-01, reconciled ARM alpha executable `[SRC]` `[HOST]` `[EMU]`, offline executable
only:** the portable runtime, the EOS 30D v0.2 adapter, the portable GUI, the hardware-tested
MPU key decoder, the emulated service body and the simulated storage platform link as one
executable (`arm_alpha/`; `python3 tools/arm_alpha_build.py`). Two parallel alpha builds — a
standalone ARM executable and a separate `runtime/` integration target — were reconciled into
this single authoritative target: its acceptance gates (contract, input, fail-closed, cycles)
now run inside the same image, and its dependency gates moved into the one driver. The
driver builds twice with an identical SHA-256, gates the ELF, budgets, stack, memory split and
dependencies, runs the image twice under qemu-arm with identical transcripts and artifacts,
and requires the host build to produce byte-identical artifacts. Result at that time: PASS,
66/66 checks on host and armv5te, 10/10 negative controls rejected (superseded by the embedded
alpha architecture: 82 checks per architecture, 17/17 controls). The size report separates emulated
platform memory (334,792 B, simulator state) from portable runtime memory (5,132 B) instead of
reporting one inflated total. Photography is frozen (`docs/PHOTOGRAPHY_FREEZE.sha256`). The
target contains no FIR, bootflag, flash or card write path and is not an installer. No camera
claim. Details: `docs/ARM_ALPHA.md`, `docs/EMBEDDED_ARCHITECTURE.md`, `VERIFICATION.md`.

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
| 0 | Platform feasibility & loader | `[RE]` firmware decrypted/mapped; **payload load address `0x00800000` found**; `[HOST]` FIR packer validated (round-trip on Canon's FIR byte-exact) + diagnostic FIR built & verified. Camera on 1.0.6. **`[EXEC]`: diagnostic payload ran on hardware (2026-11-30), scoped to diagnostic only.** Offline release pipeline (`tools/fir_release.py`) verifies container, compatibility, integrity and reproducibility, and withholds the alpha (no evidenced normal-operation route). |
| 1 | Live View feasibility | `[RE]`/`[DOC]` **answered on paper**: genuine sensor LV path exists in 30D ROM; Canon only ever shipped it as a 5x/10x cropped 30 s focus aid. Full-field preview unproven; no hardware measurement yet. |
| 2 | Minimal extension runtime | `[SRC]`/`[EXEC]` design + diagnostic payload; boot method reused from ML 5Dc. **Warm restart exercised twice; did not complete startup** (menu frozen / black LCD; no shooting). `[SRC]`/`[EMU]` normal-startup payload (`payload/startup/`) now replays Canon's cold start and validates the task lifecycle in Canon's real code; no loader delivers it at normal power-on. Not functional. Physical testing paused. |
| 3 | Film simulation engine | `[SRC]`/`[HOST]` host engine + 13 profiles + tests. The genuinely finished, verifiable part. |
| 4 | Real-time preview engine | `[SRC]` fixed-point/LUT path shared with host engine; camera-side unbenchmarked. |
| 5 | Multiple exposure | `[SRC]`/`[HOST]` linear-light compositor + tests. Camera integration pending `[EXEC]`. |
| 6 | Low-light / extended ISO | `[SRC]`/`[HOST]` denoise + multi-frame merge + tests. Sensor characterization pending real RAWs. |
| 7 | UI | `[EXEC]`/`[FEAT]` run-time text on the LCD through the flasher GUI (SL text). `[SRC]`/`[HOST]` three-entry menu with simulated buttons (`payload/text/sl_menu.h`). `[EXEC]`/`[FEAT]` Quick Control Dial and SET input on hardware (key log, with intermittent freezes). `[EXEC]`/`[FEAT]` Quick Control Dial and SET input with the freeze fix (message task), no freeze reported; stack headroom unconfirmed; Main Dial and MENU send nothing there (`docs/SL_INPUT.md`). `[RE]`/`[EMU]` normal-operation map: MENU `0xA0`, INFO `0xA1`, PLAY `0xA4`, SET `0xA6`, dials `0xA9`/`0xAA` (`docs/NORMAL_INPUT_30D.md`). `[SRC]`/`[HOST]` host-only stock/SL display and input arbitration (`docs/GUI_COEXISTENCE.md`). `[RE]`/`[SRC]`/`[HOST]`/`[EMU]` normal-operation draw context, live 16-entry palette and window ownership traced; adapter clips to the window, re-checks ownership per row and leaves stock restoration to Canon's redraw (`docs/handover/NATIVE_GUI_NORMAL.md`). `[SRC]`/`[HOST]` callback-side GUI display adapter renders the canonical GUI inside the window, refuses during capture and fails closed on unverified interfaces (`docs/GUI_DISPLAY_30D.md`). |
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
- [x] Pin the 30D first-task hook site: `CreateTask("Startup")` @ `0xFF811328` (2026-12-01,
      `docs/LOADER_MECHANISMS_30D.md`).
- [x] Pin the bootloader entries, the `AUTOEXEC.BIN` load base and the `0x00810000` image
      (2026-12-02, `docs/BOOTLOADER_ASSESSMENT_30D.md`): load `0x00800000`, entry at offset 0;
      the bootloader never forms `0x00810000`. `bl_match` in `payload/runtime/task.c` was not
      changed by this pass.
- [ ] Make the emulator claim reproducible: commit `tools/emu_boot.py`, automate clone-vs-ROM
      check, add image-size guard to `build.sh` (done).
- [x] Validate the normal-startup lifecycle in Canon's real 1.0.6 code (2026-12-01):
      `payload/startup/` + `tools/startup_lifecycle_emu.py`; 14 checks, 7/7 controls. The
      loader is still absent, so this is `[EMU]` only (`docs/NORMAL_STARTUP_ALPHA.md`).
- [x] Bootloader image read (2026-12-02 capture) and assessed (`tools/bootloader_check.py`).
- [ ] D-FLAGS: a read-only route-A readout of `0xF8000000`–`0xF8001FFF` and `[0xF8002014]`
      (`docs/BOOTLOADER_ASSESSMENT_30D.md` §7.2), M1 review first. It is the next evidence step
      for route B and closes B-R3 for sector 0. Sector 1 and the ROM-manager stores still need
      a backup channel. *Reviewed 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md`):* its launch crosses
      R-62, so it is an explicit R-62-accepting decision with the revised criteria (§5).
- [ ] D-FLAGS-0: a marked card without `AUTOEXEC.BIN` at power-on. It writes nothing to flash or
      card (`[EMU]` DF5) and decides whether the bootflag is already `-1`. Design only; needs its
      M1 review. Comes before D-FLAGS.
- [x] R-63: decide the runtime's entry state before the first route-B `[EXEC]`. Either reconcile
      it with Canon's cold path, or measure the uncached session. *Reconciled 2026-12-02
      (`ce81516a…`, `[SRC]` `[EMU]`, `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §4).* The M1
      review and route-B `[EXEC]` are still needed.
- [ ] Repair image for the RAM-exec tear: a card-boot `AUTOEXEC.BIN` that calls `FLAG_WRITE(0)`.
      Build it and emulate every tear class before any enabler (R-62).
- [ ] Erase-free bootflag clear (program-only, through stage 2's bypass primitives): design in
      `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §5.2; not built (R-76).
- [x] Offline review of the native startup runtime against Canon's stock environment
      (2026-12-02, `docs/NATIVE_STARTUP_REVIEW_30D.md`): D1–D5 fixed, image `345a66ff…5a56`.
- [ ] Passthrough `AUTOEXEC.BIN` for Q3 (mode 1's exit writes, then `0xFF810000`), checked like
      LC4/LC7; then the Q0 M1 package (`docs/NATIVE_STARTUP_REVIEW_30D.md` §8).
- [x] R-78 offline: verify the stock CtrlSrv command observer, native owned-window
      lifecycle, read-only capture sampling, and storage-free shutdown policy.
- [ ] R-78 camera qualification: prove the attach and teardown context, display/capture
      behaviour and scheduling budget before a route-B coexistence claim.
- [x] Normal-context display adapter for the canonical GUI (`runtime/sl_gui_d30.c`) — host and
      ARM build only, no camera caller (2026-12-01); input/storage adapters and a measured
      RAM/code budget remain; the updater adapter (`runtime/sl_30d.c`) does not fit normal
      operation.
- [x] Cause of the frozen warm restarts identified (2026-11-30): the main firmware was started
      inside the MPU's open update session (`docs/VOLATILE_COEXISTENCE.md` §3). No warm restart
      or other handover is to be re-run: Canon defines no session resume (R-14, R-20).
- [x] Establish one authoritative offline alpha executable and its gate driver
      (`arm_alpha/`, `tools/arm_alpha_build.py`, `docs/ARM_ALPHA.md`,
      `docs/EMBEDDED_ARCHITECTURE.md`); the two earlier alpha builds are reconciled into it and
      the duplicate `runtime/` target is removed; photography frozen.
- [ ] Replace the emulated 30D service body with a camera-side implementation and measure the
      on-camera RAM/code/stack context. Blocked by a loader context and M4 (R-24).
- [ ] Hardware, when testing resumes: end a hosted SL session with the power switch and record
      whether the camera powers off without a battery pull (`docs/VOLATILE_COEXISTENCE.md` §8).
- [ ] Run `tools/transition_audit.py` on every FIR before it goes to the card.
- [x] Q7 physical test, first run (2026-12-03): **failed**. Develop was cancelled between rows 128
      and 192 (`ERR 0107`); no output; originals unchanged; no crash (R-86).
- [x] Q7b physical diagnostic (2026-12-03): ran on EOS 30D 1.0.6; `A:/SL/Q7DIAG00.TXT` proved
      `Q7_WHY_REQUEST` from `0x10000006` (Canon's 1 s Menu RTC minute-rollover clock tick,
      `RESEARCH.md` §4ae, R-86). No output written; 3 original CR2s intact.
- [ ] Q7c physical re-test (M1 review in `VERIFICATION.md` Q7c entry): set Canon Auto power off to
      Off (or ≥ 8 min), stage/flash `Q7c_staged_fat16.img` (`8303e180…2e99`) with existing CR2s,
      run `MENU` → Trash → `DEV` → `DEVELOP LATEST` past at least one minute rollover, then verify
      `STATE:DONE`, `VIEW LAST`, output JPEG/THM on card, develop timing, `SYS` heap, a half-shutter
      cancel mid-job, and original CR2 immutability (R-29, R-85, R-86).
- [ ] Before any residency claim, measure Canon's heap occupancy read-only with its own
      memory-reporting commands (`memShow`/`GetMemoryInformation`; name strings at
      `0xFFB291FC`/`0xFFB29220`) and prove that a ~305 KB request succeeds while Canon is
      shooting (`docs/MEMORY_ARCHITECTURE.md` §7, R-28).
- [x] Offline FIR release pipeline built and verified; alpha **withheld** by the loading gate
      (2026-12-01). Record: `release/fir/v0.1.0-alpha/GATE.json`.
- [ ] Before any camera alpha release: close route B's required prerequisites at `[EXEC]`
      (`release/fir/v0.1.0-alpha/LOADING_EVIDENCE.json`) and build the alpha payload in a
      loader form that route accepts (needs a measured loader context, R-24).

## What is explicitly NOT done / NOT claimed

- No normal-operation alpha: no loader delivers SL at normal power-on. `payload/startup/` is a
  coexistence-policy bring-up with a labelled stub runtime, not the imaging runtime; its
  startup lifecycle result is `[EMU]` and carries no camera claim (`docs/NORMAL_STARTUP_ALPHA.md`).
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
- No deployable alpha FIR is published. `v0.1.0-alpha` is withheld: the container is a
  reference diagnostic, not the alpha payload, and no loading route passes the gate
  (`release/fir/v0.1.0-alpha/GATE.json`, R-40).
- Genuine RAW fixture tests were not run in this consolidation: no `.CR2` fixture was present in
  the accessible artifacts/workspace paths; engine tests skip those cases when `SL_TEST_CR2` is unset.
- The embedded alpha integration target is an **offline executable**, not a persistent firmware
  installer: it writes no FIR/BIN, bootflag, flash or card. Its only camera service body is the
  explicitly labelled emulator; no camera-side service implementation exists.
- Useful branch work not fully merged into this consolidation is tracked, not silently discarded:
  `test/lj92-restart-stuffing-boundary` (restart/FF00 stuffing buffer-boundary regression tests)
  has run.c base divergence vs integrated engine; `audit/bounded-raw-56f4d91` and
  `audit/lj92-fixtures-939efc8` contain audit/fixture notes; `photo/film-row-adapter` and
  `photography/streaming-spatial-film` were selectively integrated for film_jpeg/spatial film,
  with remaining branch-specific doc/test deltas to reconcile during follow-up.
- `photo/subpixel-registration-02` (from `431e33a`) adds an experimental, freeze-external
  registration module (`engine/experimental/registration/`): bounded coarse-to-fine subpixel
  translation + rotation, confidence, local-motion tiles and frame rejection. Host tests are
  87/87 `[HOST]` and ARM cross-sanity passes; there is no camera evidence. Design and measured
  results are in `docs/SUBPIXEL_REGISTRATION.md`; residual is R-69.
