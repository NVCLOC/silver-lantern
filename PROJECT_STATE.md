# PROJECT_STATE â€” Silver Lantern (Canon EOS 30D Digital Film Engine)

## Current engineering state (2026-12-07)

The native platform line includes Q7c and Q8 through the Q8.4 offline
candidate. The parallel development links below retain the evidence for
their own revisions.

### Camera hardware milestone

- [Physical platform 1758512](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md): S0 single-card backup, Q1 diagnostic, Q2 bootflag change, Q3 native passthrough, Q4 task residency, Q5c native status panel and Q6b interactive four-tab menu are recorded as physically successful on one EOS 30D with firmware 1.0.6. Q3 produced nine decodable stock JPEGs recovered from FAT16; Q4 produced six directly readable stock JPEGs.
- Q6b provides FILM/EXP/SYS/PAL tabs, neutral palette and native dial/SET editing in Canon MENU context. On that build, JUMP-from-idle opened a panel but dial/SET stayed restricted there. *2026-12-07 `[RE]` `[EMU]`:* JUMP now requests Canon's Menu mode through `0xFF825930(2, 0)` and opens the full-control panel over it (RESEARCH Â§4am, R-100). The camera test is pending. Its exact binary is 7,732 B, with load+BSS 8,136 B of 8,192 B. A live heap sample reports 2,160,404 B (2.06 MiB) free. Neither total free heap nor the static frame sizes prove peak capture headroom.
- R-82 FAT12/FAT16 mismatch corrected in the card builder; Q4 verified the corrected geometry. R-83 lock-free diagnostic strip removed by Q6. R-80 enabler MPU behavior mitigated on this body by the successful Q2 run; interrupted-write recovery remains unverified. Both formal release gates remain WITHHELD.
- Q7c developed a 3504 Ã— 2334 JPEG and showed VIEW LAST on the development body. Q8.3b later showed the Lab photo preview. Hardware evidence is tied to those builds.
- Q8.4 renders the documented settings palette, saves indexed-color thumbnails,
  and applies full sRGB SL3D cubes up to 65Â³ in Develop Lab and JPEG export.
  Fast single-frame development bins RAW to 1752 Ã— 1167. *2026-12-07 `[SRC]` `[HOST]` `[EMU]`:*
  the camera module now opens on the six-tile Home screen from `docs/GUI_DESIGN_SPEC.md`
  (Emulsion, Fusion, Exposure, Low Light, Develop, System, plus Live View in the footer),
  and Develop Lab / VIEW previews map directly to nearest palette colours with no dithering
  (R-96). Physical color, timing, card capacity and JPEG discovery still need qualification.
  [Q8.4 guide](docs/Q84_DEVELOP_LAB_30D.md).
- **Live View is not working on the 30D.** *2026-12-07 `[RE]`:* the MPU-to-engine chain is
  traced (RESEARCH Â§4an, `docs/LIVE_VIEW_PLAN_30D.md` S4). The main CPU never drives the mirror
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

**2026-12-03 â€” Physical qualification ladder S0, Q1â€“Q4 PASSED on EOS 30D 1.0.6 (`[EXEC]` `[FEAT]`)** (`VERIFICATION.md`, 2026-12-03 entry):
- **S0 (backup + imager):** Win32 Disk Imager 1.0.0 installed; single CF card (`ICSI IC1210 CF`, 2,004,516,864 B, `CanonEOS`/`EOS_DIGITAL`, LBA 63) backed up twice byte-identically to `B0_card.img` (`eea8a602â€¦0935`).
- **Q1 (D-FLAGS-0, zero-write):** `Q1_dflags0.img` (`22d5f55câ€¦1669`) verified before (`897ccf5eâ€¦f0e8`, `OK`) and after (`ab8c139fâ€¦568c`, `after-stock: OK`). Camera booted stock Canon menu â†’ bootflag initially clear; unlocked Q2.
- **Q2 (M4 bootflag enabler, operator-authorized):** Restored `B0_card.img`, staged `30D00107.FIR` (`64bb6cd9â€¦ded66`), ran on hardware. Operator reported clean write (`[EXEC]`), clean shutdown, and stock operation. Post-Q2 Q1 re-run gave no MENU response (`Q1_postq2_before.img` == `Q1_postq2_after.img`, `4538c169â€¦bdc9`, `after-blank: OK`, zero `DCIM` created), followed by clean card-less stock recovery after battery pull. Proves bootflag `-1` active and 30D accepts `EOS_DEVELOP`/`BOOTDISK` markers (`[EXEC]` `[FEAT]`).
- **Q3 (route-B passthrough, `[EXEC]`):** `Q3_passthrough.img` (`passthrough.bin` `e4142c40â€¦9b3b`, 216 B) ran on hardware, handed cleanly to Canon 1.0.6, and saved **9/9 valid full-res (`3504Ã—2336`) JPEGs** (`_MG_2723.JPG`â€“`_MG_2731.JPG`, decoded from FAT16 chains in `Q3_after.img`), with `AUTOEXEC.BIN` untouched and clean card-less stock fallback.
  - **Hardware finding (R-82, fixed 2026-12-03):** The old 64 MiB image (`32` sectors/cluster) yielded **4,029 clusters** (`< 4,085` Microsoft FAT12/FAT16 threshold), causing Windows to mount FAT12 while Canon mounted FAT16 and collided on cluster 5. Mitigated operationally in Q4/Q5 via `--size-mb 72` (4,541 clusters), and **fixed permanently in `tools/autoload_card.py`** (`_choose_fat16_geometry()` selects `spc=16` = **8,057 clusters** at 64 MiB; `verify_image` enforces `vbr-fat16-clusters` with 33/33 checks and `vbr-fat12-cluster-count` negative control, 15/15 rejected).
- **Q4 (native runtime `sl_autoload.bin` at `WAIT_CANON`, `[EXEC]`):** Built `Q4_autoload_72m_fat16.img` (`096e0be7â€¦f22b`, 75,497,472 B, 4,541 clusters, `sl_autoload.bin` `345a66ffâ€¦5a56`), verified clean 16-bit FAT16 read-back (`ee30e835â€¦41e9`, `OK`). On hardware: two quick startup CF flashes (bootloader + Canon mount) followed by the **delayed single CF-lamp blink** (`sl_root` â†’ `CreateTask("SilverLantern", 30, 4096)` succeeded), normal menus/playback/shutdown, clean card-less stock boot, `AUTOEXEC.BIN` untouched, and **6/6 full-res (`3504Ã—2336`) JPEGs** (`_MG_2732.JPG`â€“`_MG_2737.JPG`) decoded directly from `E:\DCIM\101CANON\` in Windows.
- **Q5 initial hardware run (`[EXEC]` no-crash) & Q5b fix (`[SRC]` `[RE]` `[EMU]` `[HOST]`):** Initial Q5 (`r78.bin` `e345096câ€¦cec9`, `Q5_r78_72m_fat16.img` `e2400508â€¦774e`, read-back `OK`) booted cleanly on the EOS 30D with zero crashes and preserved vanilla Canon MENU JUMP, but pressing `JUMP` never opened the Silver Lantern panel. ROM disassembly of `item1_MAIN_FIRMWARE.bin` (`RESEARCH.md` Â§4z) proved three bugs: (1) `0x8E78` (`DisableTurnOnDisplay`/`EnableTurnOnDisplay`) was inverted (`== 1` instead of `== 0`); (2) `CaptureEventFlag` (`0x286E0`) was inverted (`0x0D` = capture active, `0x10C`/`0x10E` = idle â†’ `(bits & 0x0D) == 0x0C`); (3) EOS 30D IDLE keeps the rear LCD asleep (`[0x8D68] == 0`), so `sl_task` must wake it via `REQUEST_LCD_ON` (`0xFF8497BC`) before `open_panel()` and sleep it back via `REQUEST_LCD_OFF` (`0xFF8497E4`) only on clean IDLE close. Fixed in `runtime/sl_r78_30d.c` + `tools/r78_check.py`: reproduced `r78.bin` `25ffc146â€¦6e8b` (6,872 B, 7,360 B / 8,192 B reserve; `r78_check.py` **16/16 groups, 24/24 controls**; `loader_contract_check.py` **LC1â€“LC8, 17/17 controls**; `autoload_card.py` **33/33, 15/15 controls**), staged as `D:\SilverLantern_Qual_014cfbf\card\Q5b_r78_fat16.img` (`7e214a2dâ€¦9f1c`, 64 MiB strict FAT16, 8,057 clusters) awaiting supervised hardware run. Both release gates (`release/fir/`, `release/autoload/`) remain `WITHHELD`.
- **Q5c physical run PASSED (`[EXEC]` `[FEAT]`):** Flashed `Q5c_r78_fat16.img` (`a63037edâ€¦eb47`, `r78_q5c.bin` `1445ac9dâ€¦a4aa`) to `/dev/sdb` on `pioneerpad` with byte-identical direct read-back (`IDENTICAL / OK`). On the real EOS 30D 1.0.6 (`IMG_6061`â€“`IMG_6063`): `JUMP` from dark shooting IDLE woke the rear LCD and displayed the framed **`SILVER LANTERN`** panel cleanly (`G:0000 Q:0000 M:0 L:10 S:00 H:1 F:10C N:0F X:2D1/2D0/0F0 B:1033F7C0 V:1032A578 K:00000810 R:1 D:02/00/0`), `JUMP` closed and slept the LCD (`R:5`), and MENU/INFO/shooting/playback coexisted cleanly with zero blocked draws. Operator also noted INFO vs MENU palette persistence in `0x1B908` (lowest-Y INFO entry is green; MENU is charcoal) â€” traced to `0xFFA114AC` offset-128 YUV chroma (`RESEARCH.md` Â§4ab) and fixed in **Q6**. Both release gates remain `WITHHELD`.
- **Q6b physical run PASSED on EOS 30D 1.0.6 (`[EXEC]` `[FEAT]`, `IMG_6066.jpg`):** Flashed `Q6b_menu_fat16.img` (`0fd76757â€¦aef9`, `r78_q6b.bin` `776f9cd3â€¦9bde1`, 7,732 B) to `/dev/sdb` on `pioneerpad` with byte-identical direct read-back (`READBACK_IDENTICAL_OK`). On real hardware, opening via **`MENU` â†’ Trash (`DELETE`)** rendered crisp white-on-charcoal `SILVER LANTERN Q6B` centered cleanly over Canon's Menu with **full interactive control** (rear Quick Control Dial, top Main Dial, `SET` value editing, `INFO.` 4-tab switching `FILM`/`EXP`/`SYS`/`PAL`, `MENU`/`DELETE` clean close, `PLAY` handoff; 22 completed draws `D:0016` across 56 commands `C:0038`, zero crashes). **`SYS` tab measured live Canon application-heap free RAM (`R-28`):** `HEAP 0020F714 KB:083D` = **`2,160,404 B` (`2,109 KiB` / `2.06 MiB` free)** alongside Canon's active Menu (`B:1033F7C0 V:1032A578 M:2 W:0 L:10 H:1 F:10C`), proving >5Ã— headroom for the frozen photography engine (~104 KiB code + ~298 KiB full-res CR2 arena â‰ˆ 402 KiB). Standalone `JUMP`-from-IDLE remains read-only for dial/SET by Canon MPU design (`GUI_MODE == 0`), making **`MENU` â†’ `DELETE`** the canonical full-control entry. Both release gates remain `WITHHELD`.
- **Q7 staged photography engine (`platform/q7-staged-develop-3f7c`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, not run on a camera):** route-B pair `AUTOEXEC.BIN` (`64976dc0c48df5902a8b59197c52d568071a89032a662e70b5a31d2cd2695c20`, 7,680 B, load + BSS 8,104 B / 8,192 B) + `A:/SL/ENGINE.BIN` (`9584084b5a3748ad6861b21c9a98e93f9c3fa0ff36b1bbc947af0f58697ed392`, 48,636 B). The resident loads the SHA-256-paired module into Canon's app heap (`0xFFB17F1C`) when the menu opens, keeps `[0xDFA8]+0x20` â‰¥ 512 KiB, and frees module and arena on close, so shooting holds 0 B. `DEV` â†’ `> DEVELOP LATEST` develops the 1â€“4 newest CR2s of the newest DCF folder (13 film stocks + `STD`, 3-frame HDR, 2Xâ€“4X multi-exposure, NR) into a new `A:/SL/Snnnn_kk.JPG`; originals are read-only and `KEEP CR2` stays locked. R-29 interlock: Canon's own CF permit (`CfProtectOn`, `RecordCfEventFlag` bit 0) is taken only with `SRec_Cf` proven parked, every card call and row is checked, and half-shutter/capture/MENU cancel the job (`RESEARCH.md` Â§4ac). Verified: `r78_check` 21 groups / 42 controls, `q7_rom_check` 6 scenarios + 6/6 mutants on Canon's real `SRec_Cf`/kernel code, `q7_photo_check` 15 modes + 11 controls on real CR2s (peak arena 647,000 B, stack 1,848 B), LC1â€“LC8 17/17, card 33/33 + 15/15, `q7_card` 35 checks + 5/5. Physical Q7 test needs its M1 review first (R-85). Both release gates remain `WITHHELD`. *First physical run 2026-12-03: develop cancelled at row 0x80â€“0xC0, see Q7b below.*
- **Q7 first physical run FAILED; Q7b diagnostic built (`platform/q7-staged-develop-3f7c`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, not yet run on a camera).**
  - **The run (operator report via the lead).** The develop was cancelled with no key pressed, between rows 128 and 192: `ROW:0080`, then the menu closed, then `ERR 0107` (`Q7_E_CANCEL`), and this reproduced. No output was written, both CR2s are unchanged, the camera did not crash and cleanup was clean. No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim exists for develop.
  - **Cause.** Not proven offline (`RESEARCH.md` Â§4ad, R-86). Ranked Canon-driven candidates: an internal CtrlSrv command, a refused row-192 repaint, a GUI-state change, an auto-power-off step, capture.
  - **Q7b resident.** It reports which cancel conditions failed (`Q7_WHY_*`). The cancel semantics, the R-29 interlock and coexistence are unchanged.
  - **Q7b module.**
    - Records the first non-`GO` check (14 words, with Canon state and Canon's millisecond clock) and shows it on `DEV`/`SYS`.
    - Saves it to `A:/SL/Q7DIAGkk.TXT` at the next job.
    - Writes a 288Ã—170 preview `A:/SL/Snnnn_kk.THM` beside each JPEG, which `DEV` â†’ `VIEW LAST` shows in the panel.
  - **Pair.**
    - `AUTOEXEC.BIN` `db97a35c15a733d7e6f2a95b580eb7a0c21f089e1ca137ce509e8fe04e966f15` (7,716 B, load + BSS 8,168 B / 8,192 B).
    - `ENGINE.BIN` `336aca60a5b6b43268bd30bb5d15412a6064b0be29c48248b3ea5c16384e7690` (54,060 B, 111,016 B storage).
    - Card `Q7b_staged_fat16.img` `3e3ba992c0dc0a6d5464cf8f8028dfc93e717c3d78a43da2da18e8383fb96fd5`, staged and not flashed.
  - **Verified:** `r78_check` 22 scenario groups, 48 controls rejected (6 new Q7b controls); `q7_rom_check` 6 scenarios + 6/6 mutants; `q7_photo_check` 15 modes + 11 controls, plus 13 Q7b runs (7 cases and 6 refusals), 16 previews within 0.80 luma of their JPEGs, stack 1,920 B; LC1â€“LC8 17/17; card 33/33 + 15/15; `q7_card` 35 checks + 5/5 and verify 35/35; two independent builds byte-identical.
- **Q7b hardware diagnostic + Q7c `0x10000006` clock-tick coexistence fix (`platform/q7b-develop-cancel-fix`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, staged, not flashed).**
  - **Root cause proven (`RESEARCH.md` Â§4ae, R-86).** Exact card log `A:/SL/Q7DIAG00.TXT` (`HEAD=0x10010107`, `T=49.19 s`, `R=0xAD`, `Q=4, V=3, K=0x10000006`, all LCD/GUI/window/capture/CF fields healthy) and Run 1 (`T=32.39 s`, `R=3`, `Q=A, V=9`) identified `CtrlSrv` command `0x10000006`. Disassembly of the 1.0.6 ROM proved `0x10000006` is solely Canon's 1 s Menu/Info RTC minute-rollover Date/Time text refresh (`0xFF82EF54` â†’ `0xFF82AFEC` â†’ `0xFF825C98` â†’ `0xFF851E70`/`0xFF850700`); `0x00000006` is never sent to `CtrlSrv`.
  - **Q7c fix.** `observe_body` ignores exact `CMD_CLOCK_TICK (0x10000006)` for `S.ui.request` (forwarding to Canon when closed/unlinked); `q7_menu_cmd` consumes `0x10000006` (`return 0`, no dirty repaint) while Silver Lantern covers Canon's Menu; `MODULE_ROM_WORDS` pins `0xFF825C98`/`0xFF82EF7C`/`0xFF850C54` (26 words). Zero weakening of capture/half-shutter/shutdown/CF/non-`0x10000006` guards.
  - **Pair & card (reproducible across two independent builds):**
    - `AUTOEXEC.BIN` `804215b53b0a752e9a34f0d89758a89a5c464d8bcd638f79aad38fd543368229` (7,724 B, load + BSS 8,168 B / 8,192 B).
    - `ENGINE.BIN` `82c491c4157440c7e59f43f18a42f32421ff7ef5d25ce36ed210d20b8e5a5d4e` (54,100 B, 111,056 B storage).
    - Card `Q7c_staged_fat16.img` `8303e180c11093aac7ad920b1a8c8a3f6a1ad34c5327942006532bc255cc2e99` (67,108,864 B, staged, not flashed).
  - **Verified:** `r78_check` 23 scenario groups, 51 controls rejected (adds `clock_tick_coexistence` running Canon's real `0xFF82EF54`/`0xFF82AFEC`/`0xFF825C18` + 3 new controls incl. blanket-`0x06`); `q7_rom_check` 6 scenarios + 6/6 mutants; `q7_photo_check` 15 modes + 11 Q7 controls + 13 Q7b runs, peak arena 647,008 B, stack 1,920 B; LC1â€“LC8 17/17; card 33/33 + 15/15; `q7_card` 35/35 + 5/5. No `[EXEC]`/`[FEAT]`/`[PHOTO]` claim for develop until Q7c runs on hardware.
- **Q7c physical develop PASSED (operator report, `[EXEC]` `[FEAT]` for develop and `VIEW LAST`).** A develop of `_MG_2758.CR2` completed in 4 min 34 s. It produced a valid 3504Ã—2334 JPEG and a working 288Ã—170 `VIEW LAST` preview, and all three CR2s matched their backups. The image was flat and muted, so there is no `[PHOTO]` claim; the preset used is unconfirmed (R-86 closed for develop, R-87).
- **Q8 colour + Develop Lab + DCIM export (`platform/q8-develop-lab`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, staged, not flashed).** Design and evidence: `RESEARCH.md` Â§4af/Â§4ag, `payload/q7/README.md`, `VERIFICATION.md` 2026-12-03 Q8, R-87â€“R-92.
  - **Colour.** The develop uses the EOS 30D camera matrix, white 3,100, a base tone fitted to Canon's in-camera JPEGs, and stock tone curves. STD is 2.3â€“4.1 Î”E00 from Canon, against Q7c's 10.7 on `IMG_8676`. All 14 stocks are distinct (â‰¥ 1.0 Î”E00); PROVIA, SUPERIA, PORT160 and PORTRA are subtle.
  - **Develop Lab.** `DEV` â†’ `DEVELOP LAB`, from `MENU` â†’ Trash:
    - It resolves the photo playback last showed (`[0x4198]` â†’ DCF ID â†’ `ddd-nnnn`), including RAW+JPEG pairs. A JPEG-only photo gives `NO RAW: JPEG ONLY PHOTO`.
    - The dial previews every stock from the CR2's IFD2 strip through Canon's overlay palette: about 99 ms to the first preview and 34 ms per switch under qemu, an estimated 3.4 s and 0.7â€“1.2 s on the camera.
    - SET develops the chosen stock and copies it into DCIM as an exclusive `IMG_mmmm.JPG`, below the folder's highest number.
    - Not done: an in-PLAY entry (R-89). Not proven: Canon playback discovery of the export (R-90).
  - **Pair & card (reproducible):**
    - `AUTOEXEC.BIN` `98901f1da55de0ef50f6cecb10b187e08c261c946a1b1f83ab67ec4ef6b6a672` (7,724 B; resident source unchanged).
    - `ENGINE.BIN` `31292082ace14f4228217a8a7083d559329358c4e328cd19a9567bc7e1cc3bc6` (76,460 B, 143,280 B storage).
    - Card `Q8_lab_fat16.img` `dfd9a9987b59b4ec52c024b93bcf196fe328f24804ed85dd168d2ad54bfaa665` (67,108,864 B, staged, not flashed).
  - **Verified:**
    - `r78_check`: 24 groups, 53 controls rejected.
    - `q8_lab_check`: L1â€“L9 + A1, 3/3 mutants rejected.
    - `q8_color_check`: 3 CR2s; the Q7c control is rejected.
    - `q7_photo_check`: all modes and controls.
    - `q7_rom_check`, LC1â€“LC8, autoload 15/15, and `q7_card` 35/35 + 5/5.
  - Both release gates remain `WITHHELD`.

- **Q8.3c Develop Lab preview quality (`platform/q83b-preview-quality`, base `2eabfa1`, `[SRC]` `[EMU]` `[HOST]`, staged, not flashed).**
  - **Physical report (2026-12-04):** Ari confirmed on the 30D that the Q8.3b preview works, but its 4Ã—4 ordered dither grid was visibly distracting.
  - **Change (`RESEARCH.md` Â§4al):** `payload/q7/lab.c` maps the 576Ã—170 panel nibbles by serpentine Floydâ€“Steinberg error diffusion (carry clamped Â±16 per channel, picks > 20 codes further than the pixel's own nearest entry refused). Render, palette, YUV programming, repaint/`SET` gating, Canon palette restore, export and card interlocks are unchanged; the error rows share the halation stream buffer, so the lab arena is unchanged (module +968 B code). Resolution and a full-colour layer were considered and not pursued: no 30D evidence for another display path, and the 576-nibble width already exceeds the 230k-dot panel.
  - **Measured on 7 real 30D CR2s Ã— 14 stocks (`tools/q8_preview_quality.py`, removed in 3ed04a1; ARM module in qemu):** grid 3.02 â†’ 0.04 L*, panel S-CIELAB 3.22 â†’ 2.59, block Î”E00 1.95 â†’ 1.70, off-colour nibbles 3.29 â†’ 2.39 â€°, stock distinctness kept (0.99); quantise 4.5 â†’ 6.7 ms in qemu (â‰ˆ +0.07 s per stock switch at the Ã—34 estimate). `BAYER_DITHER` and `ED_UNGUARDED` controls rejected.
  - **Pair & card:** see `VERIFICATION.md` (Q8.3c) and `docs/Q83_DEVELOP_LAB_30D.md` steps Q1â€“Q4. Physical judgement of the panel is open (R-96); release gates remain `WITHHELD`.

- **Q8.3 physical failure & Q8.3b Develop Lab recovery (`platform/q83-develop-lab-recovery`, `[SRC]` `[RE]` `[EMU]` `[HOST]`, staged, not flashed).**
  - **Physical Q8.3 failure (`9ac4ccb`, `Q83_lab_fat16.img`, `ENGINE.BIN` `45292ec6â€¦5473`):** on EOS 30D 1.0.6 with three RAW+JPEG pairs (`_MG_2761/2762/2763`, middle selected in PLAY), `DEVELOP LAB â†’ SET` turned the photo area white while SL UI remained visible, and a second `SET` while white was accepted; card read-only inspection showed 0-byte `SL/S2762_00.JPG`, no DCIM export, all 6 originals intact, and `SL/Q7DIAG00.TXT` (`HEAD=10010107`, `LAST_CMD=10000001`, `COUNTS=00010003`, `T=5,130 ms`).
  - **Proven root cause (`RESEARCH.md` Â§4ak, reproduced in Unicorn on exact deployed `9ac4ccb` binary + 1.0.6 ROM + `_MG_2762.CR2`):** `q8_preview_load` passed IFD2 row `0..255` into `q7_check_body`, advancing `S.ui.dev_prog` to 192 (3 `DEV` repaints matching `COUNTS=00010003`). `lab_preview` then polled `128 < 192 + 64`, so `repaint_panel()` / `paint_lab()` **never ran**, while `0xFFA1173C` programmed palette index `1` (DEV background ink) to pure white `(255, 255, 255)` and unlocked `SET` without verifying VRAM was painted. Also fixed `INFO` dirty repaint starvation, post-commit `dev_prog` reset, `lab_preview` `close` after session loss, and overlapping bottom-strip columns.
  - **Q8.3b pair & card (reproducible across independent builds, staged outside Git, not flashed):**
    - `AUTOEXEC.BIN` `be060ca362351ffb1de7a75ef813ec64f3676bc3451fc06d90adb5f7f3028e22` (7,724 B; load + BSS **8,168 B / 8,192 B**, 24 B spare).
    - `SL/ENGINE.BIN` `e35a04cdcb5985b3420ebf1e2d1303ad4750d264e930a66be88c0708ee5a7a46` (80,696 B; storage 148,216 B, 238 relocs).
    - Card `D:/SilverLantern_Qual_014cfbf/card/Q83b_lab_fat16.img` `1da0cef9eaa0ac77d6d04086dd2246943ec395b981052a868cef85db09dd6b83` (67,108,864 B, `verify` 35/35 PASS).
  - **Key guarantees:** `painted_gen == render_gen` handshake proves all 170 photo rows painted before touching Canon's palette (else fails closed with `0x113` `PREVIEW DISPLAY FAILED`) and before accepting `SET`; `q7_check_body` honors `menu_dirty`; `lab_cancelled` passes `row & 63u`. Physical Q8.3b qualification, direct PLAY entry, live tilt, Canon playback discovery/numbering, and `[PHOTO]` remain open (R-87â€“R-95). Both release gates remain `WITHHELD`. See `VERIFICATION.md`, `RESEARCH.md` Â§4ak, and `docs/Q83_DEVELOP_LAB_30D.md`.

- **Q8.2 and Q8.3 (`platform/q8-develop-lab`, superseded by Q8.3b above).** Q8.2
  increases stock separation and writes baseline Exif 4:2:2 JPEGs from both develop
  routes. Q8.3 adds BRIDGE, CROSS and STUCK chroma faults and independent SYNC to
  the 288Ã—170 Develop Lab preview and its export. INFO changes the field and the
  rear dial changes its setting. The paired `Q83_lab_fat16.img` is staged as
  a local file. Direct PLAY entry, live tilt, and Canon playback discovery and
  numbering are open. Q7c's develop and VIEW LAST have operator-reported
  `[EXEC]`/`[FEAT]` evidence. Release gates remain `WITHHELD`.
  See `VERIFICATION.md`, `RESEARCH.md` Â§4ahâ€“4aj and `docs/Q83_DEVELOP_LAB_30D.md`.

**Q2 bootflag enabler and qualification package (2026-12-02, `platform/q2-bootflag-fir-c4e1`): Q2 GO conditional on Q1; nothing deployed** (`docs/Q2_BOOTFLAG_ENABLER_30D.md`, `docs/QUALIFICATION_PACKAGE_30D.md`).
- **Q2 FIR** `30D00107.FIR` `64bb6cd9â€¦ded66` (blob `704acb70â€¦03f7`), reproducible. Canon's flasher with the two SL input words. Its only persistent effect is Canon's own block RMW `0x8022A8(0xF8000004, -1)`, the routine Canon's update runs on the same sector from the same task. The first key reads; SET twice on the action page writes; any dial step disarms; sector 0 and the MTD geometry are re-read before the write and verified after it. `[SRC]` `[RE]` `[EMU]`.
- **Verification** (`tools/bootflag_fir.py`, Canon's flasher booted in Unicorn with the MTD installed and the message task created by Canon's code): EN1â€“EN8 PASS, 17/17 controls. 87 torn states fall in 8 classes. Every class with a card exit was run end to end with the recovery images. The only class without one, {marker âˆ’1, flag â‰  âˆ’1, RAM-exec âˆ’1}, is R-62's own class; it needs R0 (B-R2).
- **New recovery image** `payload/recovery/disarm_marker/` (R2, 500 B, 0 erases): disarms the marker after the enabler's erased-sector tear. RP6 PASS, 4/4 controls; `recovery_payloads_check` RP1â€“RP6, 17/17.
- **Package** (`tools/qual_package.sh`): Q1, Q2, R1, R2, C, Q3 and Q4 artifacts and card images, two independent builds identical. Verdicts: Q1 GO; Q2 GO conditional on Q1 = stock boot (the user's acceptance of the bootflag change is the M4 authorization, confirmed on the day); R0/R1/R2 recovery only; C only to revert; Q3 GO once the flag is evidenced set; Q4 GO after Q3.
- **New risk R-80:** Canon's write runs without Canon's `{0x61,2}`/`{0x61,3}` MPU bracket; the MPU's reaction during the write is unevidenced. Its worst case is a power loss mid-write, covered by the exit table.
- No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim. Both release gates stay `WITHHELD`.


**Final readiness assessment: earliest supervised, non-writing physical diagnostic (2026-12-02, `review/q1-readiness-e5d2`): GO for Q1 (D-FLAGS-0), run by the user from the operator sheet; nothing deployed.**
- **What it is.** Q1 powers the camera on with a marked FAT16 card that holds no `AUTOEXEC.BIN` (`22d5f55câ€¦1669`). No Silver Lantern code runs, no FIR is launched, and Canon's code is asked for no flash write. Either the bootloader stops in its UART menu (no response from Canon's UI), which means the bootflag is already `-1`, or Canon boots stock, which is one-sided: the flag is clear or the markers were not accepted. Record: `docs/Q1_DFLAGS0_READINESS_30D.md`. The operator sheet is Â§8.
- **Deficiencies found at `87a235c` and resolved.**
  - Q1-D1: no M1 review or operator sheet existed.
  - Q1-D2: the card had no pinned hash, and "card hash unchanged" could not be checked on a real card. The new `autoload_card.py check-dflags0-card` judges the boot region exactly and the file system by root entries (7 positives, 10/10 controls).
  - Q1-D3: "blank LCD" is not a reliable discriminator on the 30D. The branch is now decided by Canon's MENU response, and the card rule is per branch.
  - Q1-D4: the flag-set branch waits in a write-capable UART menu. `tools/q1_readiness_check.py` QR3â€“QR5 enumerates it by emulation, with the 1.0.6 main firmware loaded. No single line writes or leaves the menu. `B`/`C`/`D` rewrite sector 0 after *any* second line, so the shortest write-capable input is 3 bytes. `3`/`4`/`5`/`9` write only after `Y`. `0` reaches stage 1's factory, TORNADO and block-call exits. New R-79; the dwell is capped at 15 s, with nothing connected to the camera.
- **Why GO.** It is non-writing: no input the procedure gives makes Canon's code write. The residual R-79 needs serial input that nothing in Q1 supplies, on a line with no known access. It is conditional, unlike R-62's deterministic sector-0 erase, which every route-A `[EXEC]` already accepted. The result (AC8) decides whether the M4 enabler is needed at all.
- **Prerequisites.** All offline prerequisites are met (P1â€“P9). Two items rest with the operator: the common rules checked on the day (P10) and the user's go-ahead (P11).
- **Still NO-GO.** Q2 (M4 enabler), Q3 (passthrough, its own M1 review), Q4, Q5, both M4 recovery images, and both release gates (`WITHHELD`, rerun unchanged). Q1 adds no `[EXEC]` for Silver Lantern code.

**Definitive Readiness Verdict (2026-12-02, re-issued after the independent review of `96176b6`):**
- **Independent review (`review/r78-offline-qual-11aa`).** Every reported result was reproduced from a clean export, with the same hashes. One recovery-model defect was found and corrected. The `96176b6` `repair_ramexec` wrote `{0,0,-1,-1}`, closing the update marker and the bootflag together. Because the pre-tear marker is indeterminate, a RAM-exec tear on a marker-armed body (official update interrupted) would boot a possibly torn main firmware with no card or update path. It now writes flagged stock `{0,-1,-1,-1}`, and `clear_bootflag` (0 erases) reaches stock after a card-less boot reaches Canon. `runtime/sl_r78_30d.c` had no offline-verifiable defect and is unchanged. The draw-callback context, fingerprint list and emulation boundaries were corrected in the docs. See `docs/RECOVERY_PAYLOADS_30D.md` Â§8, `docs/R78_COEXISTENCE_30D.md` and `RESEARCH.md` Â§4w.
- **Offline qualification: COMPLETE (`[SRC]` `[RE]` `[EMU]` `[HOST]`).** All offline-verifiable qualification blockers on the integrated native R-78 runtime â€” concurrency races, resource/window/framebuffer/ROM ownership, static + dynamic stack headroom, cross-tree reproducible ELF + BIN builds, word-aligned card packaging, Q1 D-FLAGS-0 card mode, Q3 passthrough `AUTOEXEC.BIN`, and M4 RAM-exec tear repair & erase-free bootflag clear images â€” are resolved and verified with paired negative controls.
- **Physical deployment / release: NOT READY / WITHHELD.** Stopped at the physical qualification boundary (Q1â€“Q5 + B-R2). No physical execution, card deployment, or persistent write has occurred. Both release gates (`release/fir/v0.1.0-alpha/GATE.json` and `release/autoload/v0.1.0-alpha/GATE.json`) remain `WITHHELD`, and the 37-file photography freeze and historical `payload/autoload` / `payload/startup` outputs remain intact.

**Hardened native R-78 baseline (`payload/r78/build.sh`):**
- Builds byte-identically across two independent clean-exported source trees and output directories: **BIN 6,316 B** (word-aligned to `_image_end`, SHA-256 `e345096câ€¦cec9`), **ELF 12,884 B** (SHA-256 `38f99b1fâ€¦bd89`), load + BSS **6,808 B / 8,192 B** reserve (`[0x0017E000, 0x0017FA98)`, 1,384 B spare).
- **Concurrency & ownership (`runtime/sl_r78_30d.c`):** 16-entry ROM fingerprint gate (`r78_rom_verified()`) before observer install; atomic `open_panel()` under one `LOCK_WINDOWS` + IRQ-masked publication + `REPAINT_HELPER` (`0xFF92F8CC`); atomic `destroy_panel()` under one `LOCK_WINDOWS` verifying `manager_alive()`, `capture_idle()`, and `guest_window_matches()` (`tag`, `deleting==0`, `draw==draw_panel`, `user==window_request`) so a recycled 48 B Canon window address is never deleted; strict DIGIC II cached/uncached SDRAM `fb_range_valid()` guard.
- **Stack headroom:** moved `row[192]` to lock-guarded `.bss` (`draw_panel` 248 B â†’ **64 B**); build-time `-fstack-usage` static gate `<= 128 B`; dynamic Unicorn `0xEE` stack watermarks: `sl_task` **292 B / 4,084 B** (92.8% headroom), `observe_command` **72 B** (Canon `CtrlSrv` 16 KiB), `draw_panel` **128 B** (Canon `GuiMainTask` 8 KiB).
- **Verified offline:** `tools/r78_check.py` **15/15 scenario groups, 20/20 controls**; `tools/loader_contract_check.py` **LC1â€“LC8, 17/17 controls**; `tools/autoload_card.py self-test` on `r78.bin` **32/32 checks, 14/14 controls**. See `docs/R78_COEXISTENCE_30D.md`.

**Offline qualification and recovery artifacts (`payload/recovery/`, `tools/autoload_card.py`):**
- **Q1 D-FLAGS-0 zero-write card (`tools/autoload_card.py build-dflags0`):** 24 checks + 9/9 card controls; flag set â†’ UART menu (`[1, 6]`), flag clear â†’ `MAIN` (`[]`, 0 card reads), 0 flash/CF writes.
- **Q3 Passthrough (`payload/recovery/passthrough/`):** 216 B BIN (`e4142c40â€¦9b3b`) / 5,016 B ELF (`c7a2bdb4â€¦6bdd`); matches Canon's flag-set stock fallback identically (`c1=0xC005107D`, CF GPIO off, 0 CP15 ops, 0 coherence violations, 0 flash writes); 4/4 ROM-word refusal checks.
- **M4 RAM-exec repair (`payload/recovery/repair_ramexec/`, withheld):** 508 B BIN (`82072183â€¦1875`) / 5,604 B ELF (`364de7d8â€¦aaf3`), DTCM stack peak **104 B**. It repairs 4/4 RAM-exec tear patterns to flagged stock `{0, -1, -1, -1}`, keeping the marked-card path, via resident `FLAG_WRITE(0)` (`0x103A50`), closes Canon's DF2 8-byte verify gap and unchecked erase, refuses non-RAM-exec/wrong-stage-2 states with 0 writes.
- **M4 Erase-free bootflag clear (`payload/recovery/clear_bootflag/`, withheld):** 524 B BIN (`73bd05a1â€¦83cc`) / 5,616 B ELF (`c4591eaeâ€¦0a1e`), DTCM stack peak **56 B**; **0 erases**, 4 flash ops (`0x101BAC`/`0x1017CC`/2Ã—`0x1017BC`/`0x1017F4`/`0x101BD0`), preserves words 0/2/3 and bytes `16..8191`, marked card boots `STOCK` (0 card reads), exhaustive power-loss and partial-bit-clear tears yield **0 `RAM_EXEC`, 0 `SECTOR0_TORN`**.
- **Verified offline:** `tools/recovery_payloads_check.py` **RP1â€“RP5 PASS, 13/13 controls**; `tools/lifecycle_check.py` **PASS, 11/11 controls** (`RAMEXEC_REPAIR` and `CLEARING_ERASEFREE` at `PREDICTED`; `recoverable(EXEC only) = False`, `supported = False`). See `docs/RECOVERY_PAYLOADS_30D.md` and `VERIFICATION.md`.

Previous: `f526457` unified `master` (`9539dd3`), `4c8408f` (D1â€“D5), and `d652b86` into `payload/r78/` (`ddd68047â€¦2f98`, 12 groups, 14 controls).

**Standalone CF policy** (`platform/cf-storage-offline-0bb2`, `[SRC]` `[HOST]`).
Host tests exercise guarded CR2 reads, separate staged outputs, settings
recovery and cancellation against real files. Camera storage remains withheld
at R-29 and Q5. See the [policy and physical gates](docs/CF_STORAGE_POLICY_30D.md).


> **Previous bootloader evidence** has been archived to [docs/archive/PROJECT_STATE_pre_q7.md](docs/archive/PROJECT_STATE_pre_q7.md).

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

## The two foundational answers (Execution Directive Â§17)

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
   `SetLvFrameRateTime` event procedure (sets a 50-unit frame interval) â€” the *same*
   binary code Canon shipped in the 20D/20Da (whose 2.0.3 updates are byte-identical).
   Canon exposed it on the 20Da only as **FC1 (5Ã—, â‰ˆ4 % center crop) / FC2 (10Ã—, â‰ˆ1 %)**,
   mirror-up, shutter-open, manual-focus, **â‰¤30 s** focus aid. So a *sensor* live image is
   reachable; a *full-field composition* preview at 320Ã—240/15fps is **not yet
   demonstrated** and may be gated by the cropped readout mode. See Phase 1 in `ROADMAP.md`
   and `RISK_REGISTER.md` R-07.

## Immediate next actions

- [x] Skeptic review of the Phase 0/1 evidence (M0, 2026-11-30) â€” done; found and fixed a
      broken anti-brick identity gate + address/doc precision errors (`VERIFICATION.md`).
- [x] Retroactive Skeptic review of runtime integration (M2, 2026-11-30) â€” done; warm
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
- [ ] D-FLAGS: a read-only route-A readout of `0xF8000000`â€“`0xF8001FFF` and `[0xF8002014]`
      (`docs/BOOTLOADER_ASSESSMENT_30D.md` Â§7.2), M1 review first. It is the next evidence step
      for route B and closes B-R3 for sector 0. Sector 1 and the ROM-manager stores still need
      a backup channel. *Reviewed 2026-12-02 (`docs/DFLAGS_REVIEW_30D.md`):* its launch crosses
      R-62, so it is an explicit R-62-accepting decision with the revised criteria (Â§5).
- [ ] D-FLAGS-0: a marked card without `AUTOEXEC.BIN` at power-on. It writes nothing to flash or
      card (`[EMU]` DF5) and decides whether the bootflag is already `-1`. Design only; needs its
      M1 review. Comes before D-FLAGS.
- [x] R-63: decide the runtime's entry state before the first route-B `[EXEC]`. Either reconcile
      it with Canon's cold path, or measure the uncached session. *Reconciled 2026-12-02
      (`ce81516aâ€¦`, `[SRC]` `[EMU]`, `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` Â§4).* The M1
      review and route-B `[EXEC]` are still needed.
- [ ] Repair image for the RAM-exec tear: a card-boot `AUTOEXEC.BIN` that calls `FLAG_WRITE(0)`.
      Build it and emulate every tear class before any enabler (R-62).
- [ ] Erase-free bootflag clear (program-only, through stage 2's bypass primitives): design in
      `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` Â§5.2; not built (R-76).
- [x] Offline review of the native startup runtime against Canon's stock environment
      (2026-12-02, `docs/NATIVE_STARTUP_REVIEW_30D.md`): D1â€“D5 fixed, image `345a66ffâ€¦5a56`.
- [ ] Passthrough `AUTOEXEC.BIN` for Q3 (mode 1's exit writes, then `0xFF810000`), checked like
      LC4/LC7; then the Q0 M1 package (`docs/NATIVE_STARTUP_REVIEW_30D.md` Â§8).
- [x] R-78 offline: verify the stock CtrlSrv command observer, native owned-window
      lifecycle, read-only capture sampling, and storage-free shutdown policy.
- [ ] R-78 camera qualification: prove the attach and teardown context, display/capture
      behaviour and scheduling budget before a route-B coexistence claim.
- [x] Normal-context display adapter for the canonical GUI (`runtime/sl_gui_d30.c`) â€” host and
      ARM build only, no camera caller (2026-12-01); input/storage adapters and a measured
      RAM/code budget remain; the updater adapter (`runtime/sl_30d.c`) does not fit normal
      operation.
- [x] Cause of the frozen warm restarts identified (2026-11-30): the main firmware was started
      inside the MPU's open update session (`docs/VOLATILE_COEXISTENCE.md` Â§3). No warm restart
      or other handover is to be re-run: Canon defines no session resume (R-14, R-20).
- [x] Establish one authoritative offline alpha executable and its gate driver
      (`arm_alpha/`, `tools/arm_alpha_build.py`, `docs/ARM_ALPHA.md`,
      `docs/EMBEDDED_ARCHITECTURE.md`); the two earlier alpha builds are reconciled into it and
      the duplicate `runtime/` target is removed; photography frozen.
- [ ] Replace the emulated 30D service body with a camera-side implementation and measure the
      on-camera RAM/code/stack context. Blocked by a loader context and M4 (R-24).
- [ ] Hardware, when testing resumes: end a hosted SL session with the power switch and record
      whether the camera powers off without a battery pull (`docs/VOLATILE_COEXISTENCE.md` Â§8).
- [ ] Run `tools/transition_audit.py` on every FIR before it goes to the card.
- [x] Q7 physical test, first run (2026-12-03): **failed**. Develop was cancelled between rows 128
      and 192 (`ERR 0107`); no output; originals unchanged; no crash (R-86).
- [x] Q7b physical diagnostic (2026-12-03): ran on EOS 30D 1.0.6; `A:/SL/Q7DIAG00.TXT` proved
      `Q7_WHY_REQUEST` from `0x10000006` (Canon's 1 s Menu RTC minute-rollover clock tick,
      `RESEARCH.md` Â§4ae, R-86). No output written; 3 original CR2s intact.
- [ ] Q7c physical re-test (M1 review in `VERIFICATION.md` Q7c entry): set Canon Auto power off to
      Off (or â‰¥ 8 min), stage/flash `Q7c_staged_fat16.img` (`8303e180â€¦2e99`) with existing CR2s,
      run `MENU` â†’ Trash â†’ `DEV` â†’ `DEVELOP LATEST` past at least one minute rollover, then verify
      `STATE:DONE`, `VIEW LAST`, output JPEG/THM on card, develop timing, `SYS` heap, a half-shutter
      cancel mid-job, and original CR2 immutability (R-29, R-85, R-86).
- [ ] Before any residency claim, measure Canon's heap occupancy read-only with its own
      memory-reporting commands (`memShow`/`GetMemoryInformation`; name strings at
      `0xFFB291FC`/`0xFFB29220`) and prove that a ~305 KB request succeeds while Canon is
      shooting (`docs/MEMORY_ARCHITECTURE.md` Â§7, R-28).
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
  session without a power cut, which Canon's code never does (`docs/VOLATILE_COEXISTENCE.md` Â§6).
- The canonical GUI has **not** been shown to run in any camera context. The diagnostic preview
  is a host model; 320Ã—240 does not fit the evidenced 560Ã—200 window, BACK is unavailable, and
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
