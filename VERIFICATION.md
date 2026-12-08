# VERIFICATION

## E1c: CF-lamp gate diagnostic for the probe during cleaning (2026-12-08, `platform/live-view-film`) [EXEC] [RE] [SRC] [EMU]

**Live View is still not working on the 30D.** The owner ran E1b (card from the E1b flash,
`77cc472`). Observed (`[EXEC]`, observations only): `ARMED`, mirror up, LCD off, CF lamp never
lit, no `LVPRB` file; the card's FAT and `SL/` differ from the flashed image only in access
dates (raw read `card\e1b-run1-ro\after-64mib.img`, sha256 `0324ae76...28b7`). The module still
never loaded.

The E1 cause was mis-traced (`[RE]`, RESEARCH §4an): `0xFF81CD00` runs from MainCtrl act
`0xB9` at the power-off that ends a cleaning, not during it, so `[0x8E78]` was not the gate.
The ROM does not show which resident gate refuses, so E1c reports it on the camera.

E1c is a separate diagnostic build (`SL_LV_DIAG=1` in `payload/r78/build.sh`); the normal build
is byte-identical to E1b's. While `[0x1CA4]` is set the resident calls Canon's CF-lamp routines
(`0xFFACD70C` / `0xFFACD6D0`, hold 0, outside the ROM fingerprint) once per 100 ms tick and
flashes the furthest gate reached, every 3.2 s: 1 capture busy, 2 card lock refused, 3 module
load failed, 4 module ran. A retired guest holds the lamp lit. No flashes: the probe branch never
saw the armed lock. To fit the reserve the diagnostic build leaves Canon's Menu open after JUMP
and runs no panel Develop job.

| Check | Result |
| --- | --- |
| Normal build | `AUTOEXEC.BIN` `1b3d8aaf...0a2d` and `SL/ENGINE.BIN` `19080880...87b7`, identical to E1b. |
| `tools/r78_check.py`, normal build (full run) | **PASS 27 scenario groups, 75 controls rejected**, `rc=0`; sl_task stack peak 984 B of 4,084 B. Run with the updated `lv_probe_session` (lamp stubs, `sl_task` bound from the next symbol) also passes alone. |
| `SL_LV_DIAG=1 tools/r78_check.py --only lv_probe_diag --only lv_probe_session --only lv_probe_diag_skips_gate` | **PASS, PASS, REJECTED.** `lv_probe_diag` forces each gate (capture flag `0x10D`, SRec_Cf flag not parked, 4 KiB heap, MainCtrl state `0x40`) and counts the lamp: codes 1, 2, 3, and steady on for the retired guest; every call has hold 0; no card call; no lamp call before the lock or after it drops. `lv_probe_session` runs all seven modes on the diagnostic build and asserts code 4 after the live probe. Control `lv_probe_diag_skips_gate` (no `DIAG(3)`) is rejected: "heap: lamp code 2, expected 3". The session's lamp stubs also assert the normal build never drives the lamp. |
| Diagnostic build | Two builds byte-identical. `AUTOEXEC.BIN` 7,728 B `491ad584890345004efa26c5d45f69e820c66806d46c7c3b35bd513ae20bc650`; `SL/ENGINE.BIN` unchanged. `_image_end` `0x17FE30`, `_bss_end` `0x17FFE8`. Card image `E1c_lvdiag_fat16.img` 67,108,864 B `415baf31bac4a785e0328526528d43ae58d0e6b0a9563416adc0d8c1d72952ce`, `q7_card verify` 35/35. arm-none-eabi-gcc 13.2.1 20231009, WSL. |

Self-review (M1, E1c before the third physical test):

1. Hardware assumptions. **Pass.** The lamp routines and their hold word are the ones the boot
   path already uses (`rom30d.h`, HARDWARE_MAP); hold 0 never overrides Canon's hold.
2. Addresses traced. **Pass.** `0xFF824494`, `0xFF823ED8`, `0xFF81CCFC`, `0xFF81D144`,
   `0xFF81C2F4`, `0xFF823364` are from the pinned 1.0.6 image (§4an).
3. Related-model claims. **Pass.** None.
4. Performance. **Pass.** No timing claim.
5. Reversibility. **Pass.** RAM only; the lamp is a status LED driven through Canon's routines;
   the card writes are E1b's.
6. Real behaviour. **Pass for `[EMU]`.** Real Canon allocator, flag and window code; the lamp
   routines are stubbed to count calls.
7. Tags. **Pass.** Camera observations `[EXEC]`; trace `[RE]`; diagnostic `[SRC]` `[EMU]`.

## E1b: the first camera run, and the card lock during cleaning (2026-12-08, `platform/live-view-film`) [EXEC] [RE] [SRC] [EMU]

**Live View is still not working on the 30D.** The owner ran E1 once (card from the E1 flash,
`dd54dad`). Observed on the camera (`[EXEC]`, observations only): the Live View page's **Live
View test** row showed `ARMED`; after Canon's sensor-cleaning OK the mirror went up and the LCD
went off; the CF lamp never lit; the card came back with no `LVPRB` file and its files
unchanged. So the resident ran and armed, Canon's cleaning raised the mirror, and the module
never loaded.

Cause (`[RE]`, RESEARCH §4an): `[0x1CA4]`'s reader `0xFF81CD00` calls `0xFF8496F4`
(DisableTurnOnDisplay), which sets `[0x8E78] = 1` through `0xFFA14C14`. The card lock required
`stock_allows_panel()`, and that requires `[0x8E78] == 0`, so it refused on every tick of the
cleaning. The emulator missed this because its cleaning model left the display on.

Fix: `stock_allows_panel()` returns 1 at once while `lv_probe` is armed and `[0x1CA4]` is set.
The card lock still needs capture idle, the recorder parked and the card's protect bit; the
trigger runs only in a step that found the guest live and not powering off;
`card_session_held()` re-checks both before every card call; and no panel opens with the display
off (`lcd_is_on()` also reads `[0x8E78]`). The trigger now tests `lv_probe & [0x1CA4]` (both 0 or
1). To fit the reserve, `rom_verified()` (one caller) is no longer kept out of line, which saves
16 B; the static stack check covers the larger step frame.

| Check | Result |
| --- | --- |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | **PASS 27 scenario groups, 75 controls rejected** (full run). `lv_probe_session` now models the first run's state: GUI mode `0x13`, `[0x1CA4] = 1`, the real ROM `0xFF8496F4` (asserted to set `[0x8E78]`), RequestTurnOffDisplay and `[0x8D68] = 0`. One tick then runs and disarms the probe in all seven modes. New control `lv_probe_display_gate` (the bypass removed, which is the camera's build) is rejected with "the probe stayed armed", the camera's result. `lv_probe_without_lock` now drops the `[0x1CA4]` term of the trigger and is still rejected ("the armed probe ran without Canon's sensor-cleaning lock"). |
| Build-only sweep | Every r78 control mutant builds inside the reserve (the two largest end at `_image_end` `0x17FE3C`). |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,732 B `1b3d8aafc763ed8ae8b2e5c8a809b7cee5c1ce4afb028254a9b0e73610f80a2d`; `SL/ENGINE.BIN` 119,268 B `19080880f6bf7960c5c968d7f9be861563acfaec46d4c955a1ba79902d4787b7` (module unchanged; the resident embeds its fingerprint). Resident `_image_end` `0x17FE34`, 12 B under the `0x17FE40` limit. arm-none-eabi-gcc 13.2.1 20231009, WSL Ubuntu 24.04. |

Self-review (M1, E1b before the second physical test):

1. Hardware assumptions. **Pass.** The new claim is the camera's own observation (mirror up,
   LCD off, no card access) plus the traced `[0x8E78]` store. Whether the card-safety checks
   pass during cleaning is not assumed; a missing record will say they do not (R-103).
2. Addresses traced. **Pass.** `0xFF81CD00`, `0xFF8496F4`, `0xFFA14C14` and `0xFFA14C30` are
   from the pinned 1.0.6 image (§4an). No new RAM address.
3. Related-model claims. **Pass.** None.
4. Performance. **Pass.** No timing claim; the probe's bounds are unchanged.
5. Reversibility. **Pass.** RAM only, as E1. The bypass widens only when the card may be
   locked, never what is written: one new file through Canon's file calls.
6. Real behaviour. **Pass for `[EMU]`.** The display-off state comes from the real ROM routine,
   and the camera's build fails the scenario as the camera did (`lv_probe_display_gate`).
7. Tags. **Pass.** Camera observations `[EXEC]`; cause `[RE]`; fix `[SRC]` `[EMU]`. Live View
   not working.

## E1 Live View probe inside Canon's sensor cleaning (2026-12-07, `platform/live-view-film`) [RE] [SRC] [EMU]

**Live View is still not working on the 30D.** Canon's manual sensor cleaning raises the mirror
and opens the shutter under MPU control, so E1 uses it as the mechanical state. The route is
traced (RESEARCH §4an, `docs/LIVE_VIEW_PLAN_30D.md`). Its OK is the only request for GUI mode
`0x13`, which sets MainCtrl's lock flag `[0x1CA4]`. The Live View page has a new **Live View
test** row that arms the probe. With no panel open and the lock set, the resident runs the
module once. The module posts Canon's own Live View start through `IFControl` (act `0x83`,
`{1, 0, 0x60, 0}`), records MainCtrl's state and 1 MiB of the readout buffer to
`A:/SL/LVPRBnn.BIN`, then posts Canon's stop (act `0x84`). This is ready for one owner-present
camera run. Nothing about the sensor, the readout or MainCtrl's answer during cleaning is known
until then (R-103).

| Check | Result |
| --- | --- |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | **PASS 27 scenario groups, 74 controls rejected** (full run). It reproduces the BIN, ELF and ENGINE.BIN. Static stack worst frame 88 B (`draw_panel_body`), `sl_task` 984 / 4,084 B: both unchanged, so the probe's waits and card writes fit the existing `sl_task` stack. New `lv_probe_session` runs the real resident, module and `IFControl` on Canon's ROM against a **modelled** MainCtrl: a FIFO of acts, where `0x83` gives state `0x400` and a buffer at `[0xFFA4]`, and `0x84` gives state 2. Every mode checks the following. The lock alone does nothing. The Live View page's third row shows `LV TEST` `OFF`, and SET shows `ARMED` with the resident byte at 1. Armed without the lock, three ticks touch no card and post nothing. In GUI mode `0x13` the card lock is refused, so the probe stays armed with no card call. Back in mode 0, one tick runs it and disarms it. Later ticks with the lock still held do nothing. The heap returns to baseline. Seven modes: **live** posts exactly `0x83 {1,0,0x60,0}` then `0x84 {0}` and writes `LVPRB00.BIN` = header + the buffer's exact 1 MiB + final header (state 2 after the stop). **cancelled** drops the lock during the 1.5 s settle: no act, `NOT_CLEANING`. **delayed** has MainCtrl handle the start only when the stop arrives: `NO_START`, the stop is still posted, and Live View ends stopped. **refused** (state 8): no stop. **lost**, **stat_lost** and **write_lost** have Canon take the card at the create, during the free-name stat, or with a failed write. Each gives `0x108`, makes no card call after the loss (no create, no close) and still posts the stop. Controls rejected: `lv_probe_set_ignored` ("SET left Live View test showing 'OFF  '"), `lv_probe_without_lock` ("the armed probe ran without Canon's sensor-cleaning lock"), `lv_probe_not_one_shot` ("the probe stayed armed"), `lv_probe_ignores_cancel` ("cancelled cleaning still posted …"), `lv_probe_stop_needs_state` ("delayed: MainCtrl acts [(131, …)]": no stop), `lv_probe_close_after_loss` ("card call close after the session was lost") and `lv_probe_create_after_loss` ("card call creat after the session was lost"). |
| `engine` `make test` | All suites pass: 200/0, 715/0, 392/0, 16/0, lv_film 77/0. |
| Host gates | `q7_rom_check`: PASS, every mutant rejected. `q7_photo_check` (IMG_8676, IMG_9013): PASS, peak arena 685,584 B, ARM stack 2,348 / 4,084 B (unchanged). `lv_film_check` (IMG_8676, IMG_9955, IMG_9963, IMG_9013): PASS (VELVIA vs TRI-X control 9.60 vs own 1.49). A build-only sweep of every r78 control mutant: all 69 behavioural mutants build, and both build-gate controls are rejected. |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,732 B `1eef4670e030082b600792394157a0e0234279420ef5f18ae2b4273013c6d843`; `SL/ENGINE.BIN` 119,268 B `19080880f6bf7960c5c968d7f9be861563acfaec46d4c955a1ba79902d4787b7`. Resident .text 6,964 B (`_image_end` `0x17FE34`, 12 B under the `0x17FE40` limit; the resident embeds the paired ENGINE.BIN's fingerprint, so its hash follows the module), load + BSS 8,168 / 8,192 B. The probe trigger costs 16 B; the resident stops storing three `q7_ctx` fields the module never reads before writing (`reserved[3]`, and `output`/`high_water`, which `q7_main` zeroes first), so every control mutant fits again. arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2), WSL Ubuntu 24.04. |

Self-review (M1: the E1 payload before it goes to the owner for a physical test):

1. Hardware assumptions. **Pass, with the unknowns logged.** The only mechanical claim is
   Canon's own: its cleaning mode moves the mirror and shutter. Whether the sensor and readout
   run in that mode, and whether the buffer is below 32 MiB, are unknowns. The probe is built to
   measure them (R-103), not assume them.
2. Addresses traced. **Pass.** Every address is from the pinned 1.0.6 ROM (§4an). The probe
   checks 12 ROM words before it does anything. The resident's lock read is one fixed RAM word.
3. Related-model claims. **Pass.** The 20Da's MPU-driven start is labelled as the 20Da's. The
   30D's cleaning route is traced on the 30D image.
4. Performance. **Pass.** No timing is claimed. The probe's waits are bounded: at most 1.5 + 10
   + 1 + 2 s plus the 1 MiB card write.
5. Reversibility. **Pass.** RAM only. No flash, bootflag, MMIO or Canon-state writes. The only
   Canon calls are `IFControl` with acts Canon's MPU sends itself, and the card write of one
   new file. Power-off ends Canon's cleaning; a battery pull recovers. One mirror and shutter
   cycle per run, like a manual cleaning.
6. Real behaviour. **Pass for `[EMU]`.** The fixture runs the real resident, module and
   `IFControl` on Canon's ROM. MainCtrl's answer is a model and is labelled so; it supports
   nothing above `[EMU]`. The stop rule rests on the traced handler (`0xFF822100` is
   state-guarded; act `0x84` with nothing running rewrites the state at `0xFF824134`). Each new
   behaviour has a failing control. A GPT 6.2 Sol review found a missed stop for a start
   still queued, card calls after a loss, a stale-dump case and the GUI mode `0x13` card-lock
   gate. All four are fixed or documented and covered by the modes above. The start wait is
   now 10 s, so the stop is decided on MainCtrl's handling of the start.
7. Tags. **Pass.** Sensor-cleaning route `[RE]`; probe `[SRC]` `[EMU]`. Live View not working.
   `[EXEC]` needs a card record with `LIVE` and a non-constant dump.

## Live View trace and film preview option (2026-12-07, `platform/live-view-film`) [RE] [SRC] [HOST] [EMU]

**Live View is still not working on the 30D.** This change traces the Live View control chain in
the 1.0.6 ROM (RESEARCH §4an, `docs/LIVE_VIEW_PLAN_30D.md` S4). It finds that the main CPU never
drives the mirror or shutter, and that the 30D's Live View key route ends in an empty stub
(`0xFFA06404`). It plans the M1-gated experiment E1 (R-101). It also adds a **Film preview**
option, Off by default, to the Live View page. With the option on, `Q8_OP_LV_FILM` filters a YUV
4:2:2 live frame with the Develop menu's stock (R-102). No code posts Live View messages to
Canon, and nothing calls the new op on the camera yet.

| Check | Result |
| --- | --- |
| `engine/tests/test_lv_film` (new, in `make test`) | **77 passed, 0 failed.** Reference: the real `sl_film_pixel` render of 13 `.film` profiles over 40,000 random 4:2:2 pairs. Fitted mean 0.62–2.41 codes, p99 3–19. Identity table exact (max change ≤ 2). Video range identity ≤ 3. UYVY unaligned path = aligned YUYV. Controls rejected: wrong layout (> 4× error), cross-stock table (Velvia's table on Tri-X 78.30 vs 0.82), NULL arguments refused. Host 0.39 ms per 720×240 frame. |
| `tools/lv_film_check.py` (new; exact ENGINE.BIN under qemu-arm, 4 genuine 30D CR2s: IMG_8676, IMG_9955, IMG_9963, IMG_9013) | **PASS.** The module's output vs. its own Develop Lab render, per stock, in 4:2:2: STD 0.00–0.81 mean (identity), other stocks 0.00–3.24 mean, p99 ≤ 23. CINE800T is reported, not gated: its Lab render carries spatial halation (up to 9.00 mean, p99 43). The ratio test (≥ 2.5× closer than the unfiltered frame) applies where a stock moves the photo by ≥ 5 codes. Controls: option off leaves the frame byte-identical; a cached second call returns 1 with identical output; a misaligned work buffer returns `0x10B`; VELVIA's output misses the TRI-X render by ≥ 3× (40.23 vs 0.68 on IMG_8676). Fit about 90 ms per stock change, 288×170 frame 0.3 ms (qemu wall clock, not a camera timing). |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | **PASS 26 scenario groups, 66 controls rejected** (full run), and it reproduces the BIN, ELF and ENGINE.BIN hashes below. `interactive_menu` now also checks the Live View page's second row: Film preview is focused by the dial, shows OFF, the resident byte `S_DIAG + 0x52` is 0 at first open, SET shows ON with the byte at 1, and SET again shows OFF with the byte at 0. New control `lv_film_set_ignored` is rejected (`--only` run) with `SET left Film preview showing 'OFF'`. Static stack worst frame 88 B (`draw_panel_body`), `sl_task` 984 / 4,084 B: both unchanged. |
| `engine` `make test` | All suites pass: 200/0, 715/0, 392/0, 16/0, lv_film 77/0. |
| Host gates | `q7_rom_check`: PASS, every mutant rejected. `q7_photo_check` (IMG_8676, IMG_9013): PASS, peak arena 685,584 B, ARM stack 2,348 / 4,084 B (unchanged). `q8_lab_check` (IMG_8676, IMG_9013): the same 2 A1 CINE800T failures as recorded for clean `master` (IMG_9013 stands in for the private `_MG_2758`), every other check and control PASS. |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,728 B `6a5bfe93c1f3e4bb2f8806812b2d8d5bec5838194ece93908d04e77141b05600`; `SL/ENGINE.BIN` 117,240 B `3c46fbc013b73749bc3b667688d3169f6816647379051ef21867d1d003a807dc`. Resident load + BSS 8,168 / 8,192 B (unchanged). arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2), WSL Ubuntu 24.04. |
| Cost estimate | The aligned YUYV loop of `sl_lvf_apply` compiles to 84 ARM instructions per pixel pair (objdump of `engine.elf`): about 7–11 M cycles per 720×240 frame before cache misses. **Estimate, not measured on the camera.** |

Self-review (M0-level; nothing goes to the camera):

1. Hardware assumptions. **Pass.** No hardware behaviour is claimed. The live-frame layout, range and pitch are unknown, and the op takes both layouts and both ranges (R-102).
2. Addresses traced. **Pass.** Every Live View address in §4an comes from disassembling the pinned 1.0.6 ROM. The empty stub was re-read for this record.
3. Related-model claims. **Pass.** The 20Da's MPU-driven mechanics are labelled as 20Da behaviour. The sensor-cleaning route is labelled a hypothesis.
4. Performance. **Pass.** Every timing is labelled qemu or host wall clock. The per-frame cost is labelled an estimate.
5. Reversibility. **Pass.** Nothing touches flash, the bootflag or the MPU. E1 is a plan that needs its own M1 review (R-101).
6. Real behaviour. **Pass.** The tests run the real ENGINE.BIN on genuine CR2s, against the real film renderer. Each check has a failing control.
7. Tags. **Pass.** Live View: `[RE]`, not working. Film preview: `[SRC]` `[HOST]` `[EMU]`.

## Six-tile Home on the camera, and no dithering (2026-12-07, `platform/camera-six-tile`) [SRC] [HOST] [EMU]

The camera module now opens on the Home screen from `docs/GUI_DESIGN_SPEC.md`: six tiles
(Emulsion, Fusion, Exposure, Low Light, Develop, System) in a 2×3 grid with their icons, plus
a Live View entry in the footer. The Quick Control Dial moves between tiles, SET opens one, and
INFO on a page returns to the tiles. Every JUMP opens on Home; the focused tile and all settings
stay in resident memory. The pages carry the camera's real controls: Emulsion has stock, grain,
highlights, contrast, KEEP CR2 and OUTPUT SIZE. Fusion has HDR, multi-exposure and blend. Low
Light has chroma NR. Develop keeps its three actions and status. System keeps its diagnostics.
Exposure and Live View only list their controls as unavailable, with the reason. Text uses the
shared 5×7 alphabet (`gui/sl_gui_bitmaps.h`), so labels are mixed case, as in the spec, and
themed page rows include a 1 px charcoal separator between cards.

By the owner's choice, nothing is dithered any more. The Develop Lab maps each preview pixel to
its nearest palette colour (Q8.3c error diffusion removed). VIEW maps each pixel to the nearest
live neutral ink (ordered dither removed). Smooth gradients can now band (R-96).

| Check | Result |
| --- | --- |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | PASS 26 scenario groups, 66 controls rejected. Covers Home six-tile navigation, mixed-case spec rendering + 24×24 icons, INFO back to tiles, unavailable Exposure/Live View pages, and undithered VIEW and Develop Lab previews. New controls rejected with exact messages: `six_tile_home_skipped`, `info_does_not_return_home`, `q7b_view_dithered`, `q8_lab_preview_dithered`. |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,724 B `89139f6e8d26666b41a89e4f9586a260c9b571a431b5ba9bcf3f36c496acb4f1`; `SL/ENGINE.BIN` 109,524 B `02fb12e297e6c3c13450f975aa9346fd4bd3117006a88cd31b5bbce6e3564845`. Resident load + BSS 8,168 / 8,192 B. arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2). |
| Stack | Static worst frame 88 B (`draw_panel_body`); dynamic `sl_task` 984 / 4,084 B (3,100 B headroom), `ctrl_observer` 104 B, `gui_draw` 224 B. |
| Host gates | `q7_rom_check`, `loader_contract_check` (1.0.6 bootloader), `autoload_card self-test` (33 checks, 15/15 controls), `q7_card self-test` (35 checks, 5/5 controls), `q7_photo_check` (IMG_8676, IMG_9013; peak arena 685,584 B, stack 2,348 B): rc 0. `q84_cube_check` (IMG_8676): rc 0 (`cube-17-auto` 1.76 s, `cube-33-auto` 1.74 s, `cube-65-auto` 2.02 s, `cube-65-full` 2.45 s, `standard-fast` 1.78 s, `standard-full` 3.42 s ARM926 qemu wall). `q8_lab_check`: all L1–L13, E1, D1–D3 and mutant controls PASS; `IMG_8676` A1 panel ΔE00 without dithering PASS (PORTRA 2.90, VELVIA 4.62, TRI-X 0.78); `IMG_9013` stand-in STD panel ΔE00 5.78 (vs 5.37 dithered), CINE800T 7.29 blurred / 8.84 panel (vs 7.29 / 8.36 dithered, R-96). |
| Screens & candidate card | `camera_home.png` and `camera_emulsion.png` rendered from Unicorn frames and visually inspected; 64 MiB candidate FAT16 image `sl10_six_tile_fat16.img` verified 35/35 by `tools/q7_card.py` (staged locally under `artifacts/candidates/sl10-six-tile/`, not flashed and not committed). |

Self-review (M1 for the UI and preview-mapping change):

1. No new hardware assumption. The UI draws into the same 4-bit overlay and the same
   16-entry palette as before.
2. No new firmware address.
3. Nothing is carried over from another model.
4. Timing: 65³ cube development remains 2.02 s auto / 2.45 s full in QEMU ARM926 (within the
   50–80 s 30D estimate, under 1–2 min); the Lab nearest-colour map is simpler than error diffusion.
5. Nothing is flashed and no bootflag is written. The card files replace old ones like any update.
6. The r78 scenarios drive the real resident and module on Canon's ROM code. Every new behaviour
   has a demonstrated failing control (`six_tile_home_skipped`, `info_does_not_return_home`,
   `q7b_view_dithered`, `q8_lab_preview_dithered`).
7. Highest tag is `[EMU]`. Physical LCD appearance and undithered preview banding remain pending (R-96, R-100).

## JUMP opens full control through Canon's Menu request (2026-12-07, `platform/jump-full-control`) [SRC] [HOST] [EMU] [RE]

JUMP pressed in shooting IDLE now asks Canon for its own Menu GUI mode with the
same call Canon's MENU key makes (`0xFF825930(2, 0)`, RESEARCH §4am). The panel
opens inside that mode, so the Quick Control Dial and SET reach Silver Lantern
without the earlier "MENU, then DELETE" step. Closing with JUMP, MENU or DELETE
asks Canon for mode 0 and returns to shooting. Half-shutter, PLAY and capture
keep Canon's own handling. The resident's private LCD wake code is gone; Canon's
mode change turns the LCD on and off. The theme palette is now exactly the
GUI_DESIGN_SPEC §3 colours (AMBER was one step off), and OUTPUT SIZE reads FULL
when MULTI-EXP is on, because that job always develops at full size.

Also merged: `t3/desktop-export-bug-fixes` (`49868d1`) and
`t3/offline-gui-simulator-fixes` (`8d9a4cd`). Not merged:
`t3/fix-engine-host-bugs` (`6eb6056`) edits frozen photography files, so it
belongs on `photography/engine`.

| Check | Result |
| --- | --- |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | PASS 26 scenario groups, 63 controls rejected. New `jump_menu_entry`: dark IDLE JUMP makes exactly one guest request (mode 2), the panel is parented to Canon's Menu window, dial/SET stay with Silver Lantern, JUMP close requests mode 0 and frees the window, MENU/half-shutter/PLAY/Trash/internal-command paths, and a Canon that ignores the request (21 steps, no allocation). |
| New controls | `jump_menu_not_requested`, `jump_opens_without_canon_menu`, `jump_close_stays_in_canon_menu`, `jump_close_ignores_dismissal`, `jump_play_requests_idle`, `jump_internal_cmd_cancels`, `q84_theme_drifts_from_spec`, `q84_multi_exp_shows_auto_size`: each rejected with its assertion message. |
| Build | Two builds byte-identical. `AUTOEXEC.BIN` 7,728 B `00f2ca30ac273ebef4272e72b9b3a87a93b14b92e075e7a3207924a6e8e9804f`; `SL/ENGINE.BIN` 108,176 B `5ddbf433f1dba24da8bb0a056dcec6eceb061110490a42b9d4f50194b886ee57`. Resident load + BSS 8,168 / 8,192 B. arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2). |
| Stack | Static worst frame 88 B (`draw_panel_body`); dynamic `sl_task` 1,000 / 4,084 B. |
| Host gates | `q7_rom_check`, `loader_contract_check` (1.0.6 bootloader), `autoload_card self-test`, `q7_card self-test`, `q7_photo_check` (IMG_8676, IMG_9013): rc 0. `q84_cube_check` (IMG_8676): rc 0. `q8_lab_check`: 2 failures, A1 CINE800T 7.29 / 8.36 ΔE00 on `IMG_9013`, which stands in for the private `_MG_2758` the Q8.4 evidence used; a clean `master` build (`afb93b74…`, the recorded Q8.4 engine) fails the same two checks with identical numbers. `q8_color_check` (`IMG_8676`, `IMG_9013`, `IMG_9955`, `IMG_9963`): 8 failures (scenes 3–4 and 4-scene mean), identical to the clean `master` build (`afb93b74…`) on the same four fixtures. |
| Merged branches | `make -C gui/offline test`: 207 incremental frames match full redraws, 14 simulator frames pixel-matched; `controls`: 12/12 mutants rejected. `pytest simulator/tests`: 63 passed. Desktop: 134 tests, 9 skipped, 1 failure (`test_frozen_surface_hashes`): this Windows checkout of `engine/src/cr2_decode.c` has CRLF endings; the index copy is LF and has no content diff, so the committed frozen file is intact. |

Self-review (M1, before the camera test):

1. The JUMP path uses Canon's own MENU-key request, traced in the 1.0.6 ROM
   (`0xFF825930` → MainCtrl event 6 → `0xFF81BE7C` → SetGUIMode `0xFF825978`).
   Whether dial and SET reach the panel on the camera is not shown yet: R-100.
2. Every address is in RESEARCH §4am with its trace.
3. No claim is carried over from another model.
4. No performance claim.
5. Nothing is flashed and no bootflag is written. The card files are ordinary
   files; removing `AUTOEXEC.BIN` or pulling the battery returns stock behaviour.
6. The scenarios run Canon's real ROM code under Unicorn; every new positive check
   has a control that fails with its own message.
7. Highest tag is `[EMU]`. No `[EXEC]` claim until the camera test.

Camera test still to do (R-100): in shooting mode with the LCD off, press JUMP.
Canon's Menu should appear for a moment and the panel open over it. Turn the Quick
Control Dial and press SET to change GRAIN, then press JUMP: the LCD should go off
and a capture should work normally.

## Branch integration into master (2026-12-07) [SRC] [HOST] [EMU]

Merged on `integration/master-sync-1207` from Q8.4 `7dfd05c`: the film
integration plan, Film Lab, the desktop photography line (`e25c033`,
`8da2207`, `31145c2`, `81a0d17`), `integration/lj92-reconcile`, the offline
six-page GUI (`4fcb0f9`) and the CF storage policy (`846b1ba`). No camera,
card or persistent state was touched.

| Check | Result |
| --- | --- |
| Camera pair | Rebuilt after the last merge that could affect it: `AUTOEXEC.BIN` `c1df0871…fd22`, `SL/ENGINE.BIN` `afb93b74…4285`, identical to Q8.4. `payload/`, `runtime/sl_r78_30d.c`, `engine/src` and the freeze manifest are unchanged; freeze 37/37 OK. |
| Q8.4 ARM cube check | 16 checks pass. The Bayer control (`Q8_MUTANT=SWAP_BAYER`) is rejected on two genuine RAWs. |
| Engine | `make test`: 200 + 715 + 392 + 16 passed, including the new LJ92 restart/FF00 boundary groups (ported to `uint16_t` samples). |
| Experimental engine | film 489, hdr 785, multiframe 85, registration 103, scratch 427, sequence 431, sln 389, superresolution 61; 0 failures. |
| Desktop | 123 tests, 9 skipped, OK with two genuine 30D CR2s. |
| Desktop fixes | Queue persistence race: 0/40 failures (8/20 against the previous `jobs.py`). The orphaned settings timer test fails against the old `ui.py`. |
| Recovery facts | `tools/recovery_check.py` on 1.0.6: PASS, 23/23 mutants rejected (master R1–R11 plus branch checks as R12–R15). Lifecycle model OK. |
| GUI | 279 + 674 passed, 16/16 controls; offline GUI 13 frames pixel-matched, 9/9 mutants. |
| CF policy | 30,856 assertions with a genuine fixture, 6 mutation controls rejected; runtime suite green; fixed-shift proposal OK with its control failing. |

Self-review: items 1–3 are not affected, because no hardware or firmware claim
changed. Item 4 has no new performance claim. Item 5: nothing was flashed or
deployed. Item 6: every merged suite ran on real binaries and fixtures, with
controls. Item 7: tags are limited to the merged branches' own scopes.
Deferred: functional alpha `a57eda5` and portable correction `3f7c210`
modify the frozen CR2 decoder and the R-78 resident, so merging them
requires re-freeze and camera re-qualification.

## Q8.4 Develop Lab and settings (2026-12-07) [SRC] [HOST] [EMU] [RE]

The camera changes build on Q8.3c (`013af76`). Q7c's physical JPEG and
Q8.3b's physical preview retain their own evidence. The Q8.4 candidate
was built with WSL Ubuntu 24.04, arm-none-eabi-gcc 13.2.1, ARMv5TE, and
tested under qemu-arm 8.2.2 and Unicorn 2.1.4. Device tests used the
pinned EOS 30D 1.0.6 ROM with emulated device I/O. Private RAW fixtures
and the ROM stay outside Git.

| Reproducible artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `AUTOEXEC.BIN` | 7,736 | `c1df0871bb936f4005cfbdd57e04c7fb0b0a27d1db452ae2d1abd785e9f4fd22` |
| `SL/ENGINE.BIN` | 108,144 | `afb93b745c344e6d8379f0927a9f8b2f80b93c68d9426b7dbc5cd1762fdd4285` |

Resident load plus BSS is 8,168 of 8,192 bytes. The exact pair is built
with `OUT=/absolute/output bash payload/q7/build.sh`. The largest cube
allocates 823,875 bytes of table data. The additional 146,880-byte color
thumbnail buffer is optional and leaves a legacy luma preview if the
allocation would consume Canon's reserve.

### Results

- On a genuine 30D RAW, `tools/q84_cube_check.py` rendered the full
  17³, 33³ and 65³ grids, decoded both JPEG sizes, matched the DCIM and
  staged JPEG hashes, and preserved the original. Standard full-size
  output matched Q8.3c byte-for-byte. Fast RAW binning differed from a
  box-downsampled full JPEG by 2.01 mean RGB codes on `IMG_8676.CR2`
  and 3.28 on `_MG_2762.CR2`. A `Q8_MUTANT=SWAP_BAYER` red/blue phase
  control built from the same tree differed by 26.41 and 7.06, and the
  check rejected it on both RAWs (rerun 2026-12-07 against the
  byte-identical rebuilt pair).
- The cube checks rejected malformed size, magic, reserved bits, short
  and trailing data. Simulated card-session loss while opening the cube
  stopped all further card calls. A refused second preview restored the
  originally saved palette. SET after Canon replaced the palette wrote
  neither an output nor a restore over Canon's replacement.
- The ARM Lab and RAW suites exercised split CR2 decoding, all built-in
  stocks, RAW+JPEG selection, Exif orientation, protected originals,
  exposure modes, DCIM collision rules, card loss and cancellation.
  The themed resident fixture checked settings text and focus color in
  the actual packed overlay, color VIEW, legacy VIEW, menu navigation,
  palette replacement and a capture during the initial draw.
- The native JPEG/film tests passed 1,470 assertions with a genuine
  30D fixture, including exact tetrahedral values at off-grid points and
  the endpoints. The independent 14-bit fixture was omitted.
- The photography manifest was refreshed for the inherited Q8.2 4:2:2
  changes in `engine/src/jpeg.c` and `engine/src/jpeg.h` only. The
  separate ARM alpha compiles JPEG with `-Os` to retain its 196,608-byte
  text ceiling. Its final text is 194,028 B, with 83 checks passing on
  both ARM and host, byte-identical output artifacts, and two identical
  ELF builds. Historical release artifacts remain withheld.

### Timing on the reference RAW

| Job | QEMU ARM926 wall time |
| --- | ---: |
| Q8.3c standard full JPEG | 5.26 s |
| Q8.4 standard full JPEG | 3.26 s |
| Q8.4 65³ cube, Fast JPEG | 1.63 s |
| Q8.4 65³ cube, Full JPEG | 2.22 s |
| Prepared 65³ Gold creative LUT, Fast JPEG | 1.52 s |

The historical Q7c JPEG took 274 s on the camera. Its byte-identical
rebuild on the same RAW used 8.29 s of ARM926 emulator CPU time. That
ratio gives a rough estimate of about 50–75 s for the two measured 65³
modes. CF throughput, scene content, heap fragmentation and Canon
task timing can change the result. A physical run must confirm the
under-two-minute target.

### Self-review

| Item | Result |
| --- | --- |
| 30D evidence | The 4bpp compositor and early physical builds are 30D-specific. Q8.4 LCD color and direct RGB remain open under R-97. |
| ROM identities | Palette service and live table traced in `RESEARCH.md`. The existing ROM fingerprint and draw guards still apply. |
| Related models | No other body supplies a Q8.4 compatibility claim. |
| Performance | ARM emulator measurements and a separate 30D estimate. Physical speed and memory remain R-98. |
| Reversibility | Offline builds and test card fixtures. No persistent camera change or card deployment took place. |
| Real behavior | Actual staged ARM binary, genuine CR2s, and native 1.0.6 code in emulation. Palette hardware I/O is modeled. Mutants cover the new regressions. |
| Scope | [SRC], [HOST], [EMU], and [RE] for Q8.4. Physical timing, native playback and formal release qualification remain open. |

## Current evidence index (2026-12-03, documentation reconciliation)

This index summarizes recorded results on pinned development branches. It is not a new test run, hardware observation, or promotion of the older master source. The source branches retain detailed artifacts, self-reviews, commands and evidence tags; private camera photos and card backups remain local.

| Evidence | Recorded outcome | Pinned source |
| --- | --- | --- |
| S0/Q1-Q4 physical qualification | Backup/readback, Q2 successful configuration change and independent bootflag confirmation, native startup, nine Q3 and six Q4 stock JPEGs, stock fallback | [1758512 hardware ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md) |
| Q5c/Q6b physical UI | Native JUMP panel; interactive four tabs from Canon MENU; 2,160,404 B live free heap; Q6b 7,732 B BIN, 8,136 B load+BSS | [1758512 hardware ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md) |
| Q6b offline | 20 scenario groups, 36 controls rejected; LC1-LC8 / 17 controls; 33 card checks / 15 controls | [1758512 hardware ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md) |
| Bounded camera RAW | Four genuine CR2s match dcraw/LibRaw and desktop-developed RGB; ARM decoder arena 25,800 B | [3f7c210 proposal](https://github.com/NVCLOC/silver-lantern/blob/3f7c210/docs/CR2_30D_PORTABLE_PROPOSAL.md) |
| CF policy follow-up | 24,088 genuine-fixture assertions; 115/115 mutations; signed-shift proposal A/B 3,173,049 cases; baseline not changed | [846b1ba handoff](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md) |
| Six-tile simulator | 200 full/incremental comparisons, 13 exact screenshots, 9/9 controls | [4fcb0f9 handoff](https://github.com/NVCLOC/silver-lantern/blob/4fcb0f9/HANDOFF.md) |
| Offline architecture | CF bridge trial on all four RAWs, 196,604 B text under 196,608 B limit, no physical backend | [d9c735d](https://github.com/NVCLOC/silver-lantern/blob/d9c735d/docs/ALPHA_INTEGRATION_30D.md) |
| Functional alpha | Host real-develop GUI, reported engine/runtime/ARM/gui tests, decoder re-freeze and desktop consolidation; different R-78 binary | [a57eda5 commit](https://github.com/NVCLOC/silver-lantern/commit/a57eda5), [photography state](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md) |
| HDR and film | 785 HDR, 489 film and 109 native checks; 70 desktop tests, 9 skipped; duplicate full-res pair and synthetic bracket | [31145c2](https://github.com/NVCLOC/silver-lantern/blob/31145c2/HANDOFF.md) |
| Vulkan | Windows RTX 4060/Radeon and Linux lavapipe checks; max 1 sRGB code difference; full pipeline 2.98-11.50 s RTX for duplicated full-res input | [81a0d17](https://github.com/NVCLOC/silver-lantern/blob/81a0d17/engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md) |
| Library/batch | 104 desktop tests, 9 skipped with fixtures; actual denoise resume after 9 bands, original hashes unchanged | [8da2207](https://github.com/NVCLOC/silver-lantern/blob/8da2207/HANDOFF.md) |

The exact tested Q6b is not the functional-alpha R-78. No Q7 camera development or genuine photographic-quality validation is asserted. Both release gates remain WITHHELD. The older entries below remain historical evidence, not current readiness statements.


---


Evidence ledger. Each row: claim, tag, how it was verified, and the artifact.

## Digital Darkroom integration `[SRC]` `[HOST]`

Branch `integration/photo-darkroom-07`, base `431e33a`. The six topic merges
end at `3d4a1a8`. The integration composes the experimental host modules and
the frozen engine through the native bridge.

| Claim | Result |
|---|---|
| CR2 and SLN workflow | Verified real EOS 30D JPEG and TIFF development, byte-exact SLN entries with embedded EXIF, late-entry caching, and a nine-exposure SLN round trip. The bridge refused nine loose CR2s for Camera development and recovered nine intact entries from a torn trailer into a new file. A Windows Tk run imported and cached a two-entry SLN, then exported a registered 3596x2360 TIFF with the film recipe and final preview. |
| Registration | Four known warps on each of two developed CR2 scenes yielded worst-corner source-map errors of 0.13-1.70 px. Dropping the plane scale made the large-shift controls worse by over 2 px. With added noise, the largest centre error across translation-only cases was 0.265 px against a 0.35 px gate on input coordinates. |
| Denoise | Four warped noisy copies per scene, including one rotated copy, yielded 33.90 and 33.30 dB, gains of 5.72 and 4.34 dB over a single noisy frame. The corresponding unaligned means scored 28.55 and 21.03 dB. |
| Super-resolution | Native reconstruction scored 38.49 and 35.15 dB against the developed reference, exceeding the 34 dB fidelity floor. Displacing the comparison by one pixel gave 28.25 and 23.41 dB. The lightly noisy single frames scored 38.59 and 39.31 dB. The standalone known-reference suite measured 17.621 dB SR against 16.049 dB bicubic, with detail-band PSNR of 17.031 versus 16.026 dB. |
| Retry and cancellation | An output-open failure kept 37 verified bands. Retry reused all 37 without re-rendering. A separate worker was killed after fusion began, and a competing worker was refused while the lock was held. The next run reused a verified subset, rendered the remainder, and produced a byte-identical TIFF. |
| Memory and output | Two genuine CR2 entries produced a 5394x3540 TIFF at 1.5x. The 96 MiB denoise ran at 64.9 MiB peak RSS on Windows and 61.7 MiB on WSL. The 128 MiB SR ran at 62.1 MiB on Windows and 61.7 MiB on WSL. A 16 MiB registered export returned a budget error without an output. |
| Frozen alpha | All 37 photography hashes matched. The ARM alpha host and emulated runs each passed 83 checks. The build reproduced ELF SHA-256 `dc128f4f993e4832505c22571a16f9067739fa9f2f22a1025b2d6098459350e9` with arm-none-eabi-gcc 13.2.1 and GNU ld 2.42. |

The bridge workflow repeats a genuine CR2 to make decode and export coverage
deterministic. The numerical suite uses two independent EOS 30D photographs
with controlled warps and noise. Match quality on an independently captured
burst remains open, along with calibrated optical detail and device budgets
(R-69, R-70, R-65, R-66).

### Reproduction

- Desktop on Windows (Python 3.12.10, MSVC 14.44.35207) and Ubuntu WSL
  (Python 3.12.3, gcc 13.3.0): set `SL_TEST_CR2` and `SL_TEST_CR2_2` to
  `IMG_8676.CR2` and `IMG_9013.CR2`. Run
  `python -m unittest discover -s desktop/tests -v`. Each platform passed
  all 30 tests.
- WSL sequence adapters: run `make -C desktop/native test` with
  `SL_TEST_CR2` set to `IMG_8676.CR2`, then to `IMG_9963.CR2`.
  Both runs passed 36 checks.
- WSL standalone modules: run `make test` in each of
  `engine/experimental/{sln,registration,multiframe,superresolution,scratch,sequence}`.
  Use `SL_TEST_CR2_DIR` for the four SLN fixtures and
  `SL_TEST_CR2_PAIR=IMG_8676.CR2,IMG_9013.CR2` with full paths for the
  unrelated-scene registration rejection. Results in that order were 389,
  108, 85, 61, 427 and 431 passed. `make -C engine/experimental/scratch controls`
  rejected all three deliberate mutations.
- Run `python3 desktop/build_bridge.py --force` twice with separate
  `SL_DARKROOM_BUILD` directories. WSL returned byte-identical executables
  with SHA-256 `81331c7f42b761dbe1524362d985d961bbc208d042d1c1acca968d00dfd332e1`.
  The observed Windows executable hash was
  `835d3a9c5f877a4df374b27921f68ddf5102b21410d233dd166db8cc27cf910a`.
  The alpha check used `python3 tools/arm_alpha_build.py --no-release-copy`.

### Self-review

| Checklist | Result |
|---|---|
| 1-3. Hardware, firmware identities, related models | Host-only change. Camera references are limited to the fixture metadata and the existing alpha test. |
| 4. Performance and resources | Measured process RSS and numerical fidelity are limited to the exercised jobs. |
| 5. Persistent camera state | Offline verification only. |
| 6. Real behavior and negative controls | Real bridge, CR2, SLN and TIFF files plus controlled registration, memory, container, output and journal failure cases. |
| 7. Evidence tags | `[SRC]` and `[HOST]` for the darkroom integration. |

## Desktop recipe library and persistent batch queue `[SRC]` `[HOST]` (2026-12-02)

Branch `photo/desktop-library-batch` (implementation commit `7fe3c32`), base `e25c033`. The desktop gains a
recipe/LUT library, portable recipe import/export, a persistent per-job batch
queue, batch output naming and classified bridge errors. The native bridge,
frozen `engine/` sources, `.film` profiles and SLN container format are
unchanged. This is host-only; no camera or `[PHOTO]` claim is made.

| Claim | Result |
|---|---|
| Recipe library and portability | A session with a managed LUT saved as a user recipe, round-tripped through JSON export/import, re-applied after importing the LUT, and preserved the session's sensor calibration. Duplicate names receive a suffix instead of replacing a file. Built-in engine recipes are read-only. A missing LUT imports with a warning and is not silently replaced. |
| LUT validation | A generated 2³ `.cube` was accepted, copied once and de-duplicated by SHA-256. A cube without `LUT_3D_SIZE`, a wrong-size `.sl3d`, and an oversized/out-of-range declaration were refused. Removing a managed copy never deletes the original. |
| Batch planning and the desktop limit | 130 synthetic exposures split into 64/64/2 jobs; 64 exposures passed bridge validation and 65 were refused. Per-frame mode produced single-exposure jobs. No batch path used the camera's eight-exposure constant. Outputs taken by already queued jobs were avoided. |
| Queue persistence and interruption | The queue JSON round-tripped per-job settings, arguments, output paths and work roots. A stored `running` job restored as `interrupted`; a corrupt document was preserved as `queue.corrupt-*.json`. Simulated close/interruption then resume re-submitted identical arguments and completed. The startup-cancel race in `JobManager` was fixed with a regression test. |
| Real CR2 batch | Two genuine `IMG_8676.CR2` inputs produced a 3504x2334 JPEG (482,323 bytes for the check run) through the real bridge; the source SHA-256 was unchanged. |
| Real SLN interoperability | `sln-export` wrote a two-entry container; a batch job addressed entries 0 and 1 through `--sln`, produced a 3504x2334 JPEG, and left the container SHA-256 unchanged. |
| Real registered resume | A duplicate-frame denoise job was cancelled after progress 0.5546 (`denoise band 9/37`). No output and no `.part` remained; the native journal and tiles were kept. Retry used identical arguments and completed with `bands_resumed: 9`, `bands_rendered: 28`, output 24,535,148 bytes; the source SHA-256 was unchanged. |
| Progress, cancellation and errors | Per-job progress/stage and overall queue progress are displayed. Cancelling one job leaves the others alone and cleans partial output. Failure details retain the raw `ERR` line, add an actionable hint and expose the bridge log tail. |
| UI identity and screenshots | A programmatic charcoal/amber darkroom identity, aperture mark and existing Silver Lantern window icon. Screenshots of the Library window and running/completed queue are in `docs/screenshots/desktop-library-batch/`; the demo workspace uses a synthetic test chart and identity LUT, not a user photograph. |
| Regression suite | `python -m unittest discover -s desktop/tests -v` on Windows with `SL_TEST_CR2=IMG_8676.CR2` and `SL_TEST_CR2_2=IMG_9013.CR2`: **104 tests, 9 skipped, 72.093 s, OK**. Without fixtures: 104 tests, 21 skipped, 20.000 s, OK. The 37-file photography freeze remains unchanged. |

Reproduction (PowerShell):

```powershell
$env:SL_DARKROOM_HOME="$env:TEMP\sl-full-home"
$env:SL_DARKROOM_BUILD="$env:TEMP\sl-darkroom-build"
$env:SL_TEST_CR2="C:\path\to\IMG_8676.CR2"
$env:SL_TEST_CR2_2="C:\path\to\IMG_9013.CR2"
python -m unittest discover -s desktop/tests -v
```

The targeted real-fixture batch tests are
`desktop/tests/test_batch_real.py`; the unit suites are `test_library.py`,
`test_naming.py`, `test_develop.py`, `test_batch.py`, `test_jobs.py` and
`test_ui_workflow.py`. The library/queue design is in
`docs/DESKTOP_LIBRARY_BATCH.md`.

### Self-review

| Checklist | Result |
|---|---|
| 1-3. Hardware, firmware identities, related models | No hardware or firmware claim. Host-only desktop workflow; the camera's policy is mirrored only in existing model code. |
| 4. Performance and resources | The real denoise job reported 74.9 MiB peak RSS in the retry run; batch itself adds no image processing. Queue persistence is one JSON file. |
| 5. Persistent camera state | No camera writes, flashing or bootflag changes. Originals are hashed before/after. |
| 6. Real behaviour and negative controls | Real bridge, CR2, SLN, cancellation/resume and hash checks; negative tests refuse invalid recipes/LUTs, duplicate output paths, 65 exposures, unknown naming tokens, output/source aliases and missing LUTs. |
| 7. Evidence tags | `[SRC]` `[HOST]` only. Screenshots are presentation evidence, not behavioural evidence. |
## HDR + advanced film desktop integration `[SRC]` `[HOST]` (2026-12-02)

Branch `integration/hdr-film-darkroom-75ac`, base `e25c033`. This integrates the
experimental HDR reconstruction and advanced film modules into the desktop bridge,
preview and 16-bit export. No camera, ARM, emulator, photographic or deployment claim
follows; the 37-file photography freeze is unchanged.

| Claim | Result |
|---|---|
| HDR core | `make -C engine/experimental/hdr test asan`: **785 passed, 0 failed**, ASan/UBSan clean. |
| Advanced film core | `make -C engine/experimental/film test asan`: **489 passed, 0 failed**, ASan/UBSan clean; 8-bit and 16-bit streaming are bit-identical to the whole-image renderers across band heights and tiny images. |
| Registration core | `make -C engine/experimental/registration test`: **103 passed, 0 failed**. |
| Native HDR bridge | `desktop/native/test_hdr_seq` synthetic: **87 passed, 0 failed**; with `SL_TEST_CR2`/`SL_TEST_CR2_DIR`: **109 passed, 0 failed**. Covers EXIF ratios/APEX/manual-lens refusal, known subpixel shift + rotation, moving-object deghosting on/off, wrong-exposure control, DNG/TIFF16 colour-space contract, 16-bit LUT + `sl_fx16` precision, camera/desktop policy, HDR preview cache, full-resolution 3504x2334 TIFF/DNG >40 MB, mismatched-scene refusal and a <1.5 GiB peak-RSS gate. |
| Desktop integration | `python -m unittest discover -s desktop/tests`: **70 tests OK, 9 skipped** (the skips need `tifffile`, not a fixture). Includes 16-bit HDR TIFF with LUT + advanced film (>1000 distinct 16-bit codes, >90% interior non-257-divisible), linear DNG scene-linear contract and LUT/film refusal, HDR argument ordering, sidecar roundtrip and the Advanced-tab persistence test. |
| Preview-to-final | Real EOS 30D pair, HDR preview vs 8-bit HDR export: **mean 1.957 sRGB codes, p99 17**. The preview uses EXIF-derived relative exposures, cached transforms and the same LUT-then-film order. |
| Genuine vs synthetic | The full-resolution HDR test duplicates one genuine 30D capture; it is a pipeline/numerical test, not a genuine same-scene bracketed capture. The synthetic bracket supplies the known shift/rotation, moving object and analytic radiance controls. No genuine 30D bracket exists in the repository. |
| Freeze and scope | `sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256`: **37/37 OK**. No changes to native camera startup, recovery, `arm_alpha/`, `firmware/`, `payload/`, `runtime/`, `host_alpha/` or the Vulkan SR tree. |

Reproduction: run the three `make` commands above in WSL Bash; run
`SL_TEST_CR2=<IMG_8676.CR2> SL_TEST_CR2_DIR=<fixture dir> make -C desktop/native test`
and the desktop unittest command on Windows or WSL. The HDR fixture is private and
read-only; the tests hash it before/after.

## Registered recipe preview `[SRC]` `[HOST]` (2026-12-02)

Branch `photo/registered-preview-09`, base `5c81b25` (carrying
`integration/photo-darkroom-07`). The recipe preview no longer composites the
unaligned proxies: it registers the cached reduced-resolution proxies, caches
the transforms by proxy content/reference/working bound, masks local-motion
tiles, and applies the film recipe non-destructively after the composite. The
camera alpha and the 37 frozen photography hashes are unchanged.

| Claim | Result |
|---|---|
| Registered preview matches the selected fusion | `desktop/native/preview_reg.c` calls `sl_reg_estimate` on the proxy luma planes, maps the result to proxy pixels, and composites translation+rotation in linear light. The reference contributes exactly; each used frame is bilinearly sampled; moving tiles fall back to the reference/remaining frames. |
| Transform cache | A text cache (`SLPREV 1`) stores per-frame translation, rotation, confidence, local-motion metrics and moving tiles plus a 64-bit proxy content hash. The bridge reloads only when header, dimensions, reference, bound and every proxy hash match. A cache key in `desktop/darkroom/preview.py` additionally includes proxy path/size/mtime. |
| Known shift, real and synthetic | A synthetic 640x480 proxy shifted by (6,-4) registered to 6.0/-4.0 within 0.5 px; registered mean absolute error against the reference was <2 sRGB codes, while the unaligned blend was more than 5 codes worse. A genuine 30D proxy (800x525) shifted by (5,-3) and cropped to a shared interior registered to 5.0/-3.0 within 0.6 px. |
| Cache reuse and invalidation | A second preview reported `cached: 1`, identical transforms and a byte-identical BEFORE image; a 480x360 display request also reused the transforms (cached: 1) because registration is fixed at proxy resolution. Changing a film override reused the cache and kept BEFORE byte-identical while AFTER changed. Overwriting the cache with invalid text forced `cached: 0` and a correct recomputation. |
| Motion mask | A synthetic moving 100x100 patch under a (3,2) global shift was flagged in the registration tiles; the mask had nonzero pixels, and the registered BEFORE image in the masked region matched the reference to <0.5 sRGB codes while the unaligned blend differed by >5. |
| Preview/final numerical consistency | On genuine `IMG_8676.CR2`, the proxy recipe preview and the final-render preview (film at working resolution, then area downscale) matched at mean 1.917 sRGB codes, p99 23 and p99.5 35, with grain/halation/bloom disabled and push/saturation/contrast applied. The unaligned blend preview also matched its blend export at <2.5 mean codes. |
| Before/after and inspection | The bridge writes the neutral composite (`--before`) and the film result (`--out`) from one registration/composite pass; `--mask` writes the motion mask. The UI shows a draggable split with BEFORE/AFTER labels, toggles comparison, re-renders on material canvas resize, and has `Inspect frame` for the selected proxy. Tk tests exercise the split, toggle and labels. |
| Superseded preview cancellation | `JobManager.cancel(job_id)` cancels one queued or running job (idempotent outstanding accounting); UI requests that differ from the running preview key cancel only that preview and queue the newest request. Tests cover queued cancellation, running cancellation, and the UI supersede path. |
| Frozen alpha | The 37-file `docs/PHOTOGRAPHY_FREEZE.sha256` manifest matched; no frozen engine/profile source changed. |

### Reproduction

- WSL Ubuntu 24.04, Python 3.12.3, gcc 13.3.0:
  `SL_TEST_CR2=.../IMG_8676.CR2 SL_TEST_CR2_2=.../IMG_9013.CR2 python3 -m unittest discover -s desktop/tests -v`
  -> **41 passed, 0 failed**, including the genuine-CR2 preview/final comparison.
- `SL_TEST_CR2=.../IMG_8676.CR2 make -C desktop/native clean test`
  -> **36 passed, 0 failed** (adapter suite; the compiled set now includes
  `preview_reg.c`).
- Two clean WSL bridge builds in separate `SL_DARKROOM_BUILD` directories
  produced byte-identical executables:
  SHA-256 `e0870e1332a2e2fc714bc075c91011e8c5096ec23509e13eabda7e57f845add1`.

### Self-review

| Checklist | Result |
|---|---|
| 1-3. Hardware, firmware identities, related models | Host-only. No camera register, address or family assumption is used; the estimator is the existing 30D host-tested module. |
| 4. Performance and resources | Registration runs on proxies bounded by `--reg-max-dim 640`; preview memory is the proxy set plus row accumulators. Timings were observed on the host, not the camera. |
| 5. Persistent camera state | Read-only; no flash, bootflag, NVRAM, card or camera write. |
| 6. Real behavior and negative controls | Real engine bridge and genuine CR2; synthetic known shift; unaligned-blend control; corrupted-cache control; moving-patch mask control; real preview/final numerical comparison; queued/running cancellation tests. |
| 7. Evidence tags | `[SRC]` `[HOST]` only. No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim. |

## Desktop darkroom precursor `[SRC]` `[HOST]` (2026-12-02)

| Claim | How verified | Artifact |
|---|---|---|
| Drag-and-drop CR2 sequences, exposure inspection/rejection, non-destructive film settings, progress/cancel, output preview and JPEG/TIFF export run as a host desktop app | Real engine bridge built with MSVC 14.44 on Windows and gcc 13.3 in WSL; 18 desktop tests pass with genuine 30D fixtures (15 pass, 3 skip without them); end-to-end UI flow cached two fixtures, rejected one, previewed, and exported JPEG at 3596x2360 | `desktop/`, `desktop/tests/`, `docs/DESKTOP_DARKROOM.md` |
| The bridge reuses the engine's decoder, streaming developer, linear-light compositor, film renderer and JPEG encoder; no engine source is edited | Bridge links the unmodified `engine/src` sources; the frozen 37-file manifest is hashed on every run and matches; `python3 tools/arm_alpha_build.py --no-release-copy` passes all 83 alpha gates with the photography freeze check | `desktop/native/bridge.c`, `desktop/tests/test_core.py` |
| SLN importer and alignment/denoise/fusion modules are interfaces only and cannot be used as working stages | Registry reports `available: false`; `UnavailableError` tested; UI renders UNAVAILABLE with the reason; no code path applies them | `desktop/darkroom/importers.py`, `desktop/darkroom/processing.py` |
| Windows and Linux builds work from the same sources | Windows: `python desktop/build_bridge.py --force` -> bridge; WSL: `python3 desktop/build_bridge.py --force` -> bridge; both test suites pass; MSVC gets a force-included attribute shim only | `desktop/darkroom/engine.py`, `desktop/native/msvc_compat.h` |
| Cancellation leaves no partial output | Job test terminates a bridge process and removes a `.part` file; integration export checks no `.part` remains | `desktop/darkroom/jobs.py`, `desktop/tests/test_jobs.py`, `desktop/tests/test_bridge.py` |

Host-only. No camera, flash or deployment behaviour is claimed.

## Reverse-engineering `[RE]`

| Claim | How verified | Artifact |
|---|---|---|
| 30D 1.0.6 FIR decrypts with fw2 XOR keys; header CRC matches | `tools/fir_decrypt.py` + `fir_dissect.py`; computed CRC `0xE3F51364` == embedded | dissect output in `HARDWARE_MAP.md` Â§2 |
| ModelID `0x80000234`, VxWorks 5.5.1, ROM `0xFF810000` | header + ROM strings | Â§1â€“2 |
| 12-item FIR directory incl. `MAIN_FIRMWARE`, `FlavorLutParam`, `CrwParam` | `fir_dissect.py` | Â§2 |
| **20D â‰¡ 20Da (2005) 2.0.3 FIRs byte-identical** (NOT the 30D â€” a separate 2007 ROM) | SHA-256 of both extracted FIRs equal (`1d9e88e2â€¦`); says nothing about full-field vs cropped readout | `RESEARCH.md` Â§3 |
| 30D ROM contains `LiveviewImagePass`/`SetLvFrameRateTime` handler `@0xFFA06068`/`[MC] LView Sw` (presence only; no full-field-preview evidence) | string + xref scan, handlers have valid ARM entries | `firmware/stubs/`, `HARDWARE_MAP.md` Â§4 |
| 206-entry event-procedure table incl. sensor AFE/CMOS/TG + EnableBootDisk | `tools/fw_analyze.py` BL-xref of `RegisterEventProcedure @0xFFB1195C` | `firmware/stubs/eos30d_106.eventprocs.txt` |
| Sensor/capture handlers are real code (not dangling labels) | first-word entry check â€” valid `STMFD` frame, APCS `mov ip,sp`+`STMFD`, or bare-leaf `STR lr,[sp,#-4]!`/reg-setup (leaf procs/thunks skip `STMFD`) | run log, `HARDWARE_MAP.md` Â§4 note |
| No card-autoload route in `MAIN_FIRMWARE`/flasher; bootflag set = whole-block copy, erase, program; Canon FIR erases only `0xF8010000`+ (main) and `0xF87F0000`+ (bootloader); board adj `0xF8002000` and ROM-manager regions in the first 64 KB | `tools/cf_startup_check.py` F1â€“F5: PASS; 4/4 negative controls rejected (2026-11-30) | `docs/CF_STARTUP_LOADING.md` |
| No mounted filesystem in the updater: the flasher installs only the tty driver, adds only `/null` and `/tyCo/0`, and has no catFs/ATA/FSU code and no CF controller constant. Main-firmware `FIO_*` = VxWorks open/read/lseek/close/stat over catFs `A:`, and its globals overlap the flasher `.bss` | `tools/cf_readonly_check.py` C1â€“C7: PASS; 6/6 negative controls rejected, each tripping only its own check (2026-12-01) | `docs/CF_READONLY_ACCESS.md` |
| ModelID/version strings are **not** in the loaded ROM; identity gate fingerprints code words | `0xFF810000`=`0xE3A00002` (reset stub); `0x80000234` word-aligned hits = 0 | Skeptic M0 below; `payload/src/stubs_30d_106.h` |

## Documentation `[DOC]`

| Claim | Source |
|---|---|
| 20Da Live View = FC1 5Ã— (â‰ˆ4% center) / FC2 10Ã— (â‰ˆ1%), mirror-up, shutter-open, â‰¤30 s, MF-only, non-capturing | `eos20da.pdf` (Canon 2005), read in full |
| 30D 1.0.6 is the last firmware; adds lens EXIF names over 1.0.5 | Canon/Softpedia release notes |

## Host tests `[HOST]`

Run `python -m pytest engine/tests` (or `engine/tests/run.py`). Status recorded in
`engine/tests/RESULTS.md` after each run. These validate **portable image math only** and
are explicitly **not** evidence of camera behaviour.

## Emulated GUI coexistence `[SRC]` `[HOST]`

| Claim | How verified | Artifact |
|---|---|---|
| One display owner is arbitrated between a stand-in stock Canon menu and the portable Silver Lantern menu; stock input/state and shooting state survive guest sessions; entry is refused while exposing/writing; a guest fault releases the display | `make -C gui test`: 279 GUI checks + 636 coexistence checks, 0 failed; `make -C gui controls`: 9/9 mutants rejected; ARM cross-compile OK; screenshot parity 23/23 | `gui/sl_gui_coexist.c`, `gui/test_gui_coexist.c`, `gui/controls.sh`, `docs/GUI_COEXISTENCE.md` |

The stock menu and shutter are a labelled mock, so this is host-only: it does not show
that Canon permits display or input handover, and U05 stays BLOCKED behind P10/U04 and
R-14/R-20. Self-review (2026-12-01): all seven checklist items pass within host scope; no
hardware, firmware, flash or persistent change; tags `[SRC]` `[HOST]` only. Details:
`docs/GUI_COEXISTENCE.md` §5.2.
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
| Payload load address = `0x00800000` | official `flasher.bin` cstart (offset 0x54) does `ldr pc,=0x008000BC`, `SP=0x1900`; matches 5Dc precedent | `HARDWARE_MAP.md` Â§3, `tools/flasher.py` |
| FIR packer (decrypt/checksum/encrypt) byte-exact | round-trip: decrypt Canon's `30d00106.fir` â†’ re-encrypt â†’ **byte-identical**; stored checksum recomputes | `tools/fir_build.py` `roundtrip_ok()` |
| Built `30D00107.FIR` decrypts to a valid 30D FIR | ModelID `0x80000234`, version 1.0.7 (> 1.0.6 so the version gate accepts it), checksum OK, payload embedded byte-exact; 480 B, sha256 `dfb5dc6fâ€¦9dbf` | `build/30D00107.FIR` (git-ignored) |
| Payload writes only the CF lamp, calls no ROM, loops forever | store audit of `sl_diag.elf`: 6Ã— `str [sp,#n]` (delay locals) + 6Ã— `str [r4,#0xA0]`, `r4=0xC0220000`; nothing else written; IRQ/FIQ masked at entry (CPU only); ROM reads for fingerprint | payload disasm |
| LED `0xC02200A0` bit 1 = 30D CF access lamp | 30D ROM: RMW of bit 1 from `SRec_Cf`/`CFTestTask`/`ShootMain`/`SCap` (constructed-constant scan; see `HARDWARE_MAP`); payload now does the same RMW instead of full-word `0x46`/`0x44` | `HARDWARE_MAP.md` LED entry |

> These are `[HOST]`/`[RE]`. The FIR has **not** been accepted or run by the camera â€” camera
> acceptance (version-gate etc.) and the LED/fingerprint addresses are confirmed only by the
> pending supervised test (safe failure = "update file error" or no blink; nothing is written).

## Emulation `[EMU]`

| Claim | How verified | Artifact |
|---|---|---|
| Runtime boot (test A) reaches Canon's `usrInit` correctly | Unicorn (ARM946 model) runs `sl_rt.bin` from `0x800000` on the real 1.0.6 ROM: 21 IO writes, all Canon's own reset values; ROM DMA `.data` copy with cold-boot args; no RAM writes outside reserve/stack/.data; enters clone with r0=2. Clone vs ROM: 16/16 `bl` targets identical, only the 2 intended changes (pool end âˆ’64 KB, root=`sl_root`). Reset block: 48/48 instructions identical to ROM `0xFF81017C`. CP15 ops not modelled (skipped). | `tools/emu_boot.py` (scratchpad), `payload/runtime/` |

> `[EMU]` only covers up to the hand-off to Canon's `usrInit`. Whether a warm restart brings the
> camera up normally is confirmed only by test A on hardware.
## Normal-startup lifecycle on Canon's real code `[SRC]` `[EMU]`

| Claim | How verified | Artifact |
|---|---|---|
| The normal-startup payload's cold-start replay executes and applies the 8 KB reserve | Unicorn runs the built ARM image from the FIR-observed layout `0x00800030`; real relocation to `0x0017E000`; Canon's real `.data` copy; cloned `usrInit` reaches `kernelInit` with `memPoolEnd = 0x0017E000`, root `sl_root`, pool `[0x2CE70,0x17E000)` | `payload/startup/`, `tools/startup_lifecycle_emu.py` |
| Canon's own `usrRoot` creates its first task unchanged | Real path `0xFF810A10 -> 0xFF810B40 -> 0xFF8104B0 -> 0xFF8112E4`; Canon's instructions call `CreateTask("Startup", 25, 0x2000, 0xFF810F9C)`; the only stubs are the named driver/library init calls | same |
| SL is created below the shooting/GUI/watchdog set | Payload's real `CreateTask("SilverLantern", 30, 0x1000, sl_task)` at priority 30; Canon's real `CreateTask` (`0xFFB171C0 -> 0xFFB21A10`) accepts it and rejects priority 0/33 and entry 0 | same |
| Stock shooting task creation is preserved | Canon's real `Startup` body (`0xFF810F9C`) reaches its wrappers and its own instructions call `CreateTask("ShootMain", 21, ...)` and `CreateTask("MainCtrl", 21, 0x4000, ...)`; the trace is identical before and after the payload ran | same |
| The first policy step is `WAIT_CANON` with no platform call | Real `sl_cx_init`/`sl_cx_iterate` from `runtime/sl_coexist.c`; state 0, `sl_start_pf_calls == 0`, delay 100 ms; a liveness probe moves the counter by one | same |
| The payload writes no ROM or flash | Unicorn write hook over `0xF0000000+` and the ROM image: 0 writes | same |
| Negative controls reject the failure modes | 7/7: SL priority 20, Startup priority 24, corrupted root literal (gate refuses), removed 8 KB reserve, wrong SL name, NOP'd Canon first-task call, branch-to-self payload entry | same |

Results 2026-12-01: `RESULT: PASS (14 positive checks, 7/7 controls rejected)`. Payload
footprint 4,636 B of the 8,192 B reserve; `sl_startup.bin` sha256
`8f675f08...a22e7b`; input `item1_MAIN_FIRMWARE.bin` sha256 `0eb3bf7f...88488e3`;
arm-none-eabi-gcc 13.2.1, Unicorn 2.1.4, Capstone 5.0.7. Existing suites rerun: `runtime`
`make test` 224 + 188, `make controls` 23/23, `make arm` gates, `make coexist` host and ARM,
`tools/coexist_check.py` 8/8 + 12/12, `tools/cf_startup_check.py`, `tools/recovery_check.py`,
`tools/lifecycle_check.py`, `payload/runtime/build.sh`.

> `[EMU]` only. The driver init, the VxWorks scheduler, the `CreateTask` tail and the imaging
> runtime behind `sl_rt_*` are stubbed and named. Nothing here loads the payload at normal
> power-on: the bootloader is not in any image the project holds, the bootflag write is behind
> M4, and the normal-context adapter and runtime size/RAM remain open (R-23, R-24, R-26).
**Self-review 2026-12-01 (AGENTS.md checklist, M1-prep):**

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | Pass, scoped: the executed hook/startup addresses are Canon 1.0.6; the loader is explicitly unknown, not assumed |
| 2 | Addresses traced | Pass: every executed address is a Canon address or a payload symbol; input and payload hashes recorded |
| 3 | Related-model carry-over labelled | Pass: the cache-fake mechanism is labelled sibling and is not the loader; the `0x800000`+`0x30` base is labelled the FIR layout, not the `AUTOEXEC.BIN` base |
| 4 | Performance estimates measured or labelled | Pass, labelled: no timing claimed; scheduler and task costs are not modelled |
| 5 | Reversibility / brick safety | Pass: offline only; no flash, NVRAM, bootflag, card or camera write; the payload writes no ROM/flash |
| 6 | Real behaviour, not only mocks | Pass, scoped: real payload, `CreateTask`, `usrRoot`, `Startup` body and shooting wrappers; named stubs keep the result at `[EMU]` |
| 7 | Evidence tags | Pass: `[SRC]` `[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]` |

Findings that remain open are `RISK_REGISTER.md` R-36 (and R-21/R-23/R-24/R-26).

## Autoload artifact for route B `[SRC]` `[HOST]` `[EMU]` (2026-12-01)

Method and scope: `payload/autoload/`, `tools/autoload_card.py`, `tools/autoload_check.py`,
`docs/AUTOLOAD_PATH.md`. Offline only: no camera, CF card, flash, NVRAM or MPU was touched,
and `tools/autoload_check.py` records zero writes to ROM/flash. The gate stays withheld; no
release claim follows.

| Claim | How verified | Artifact |
|---|---|---|
| The autoload image is linked in the 8 KB reserve and carries harmless entry points at 0x00/0x30/0x40 | Build guard: `_start = 0x0017E000`, first word `0xEA00000E` (`b sl_entry`), footprint 5,704 B of 8,192 B | `payload/autoload/build.sh` |
| The image is load-base independent | The real image + Canon's real 1.0.6 startup path execute at `0x00800000`, `0x00100000`, `0x0017C000`, `0x0017DE00`, `0x0017E000`, `0x00180000`; 14/14 checks at each base, including the Canon first task, SL priority 30, unchanged `ShootMain`/`MainCtrl` trace, and the 8 KB reserve | `tools/autoload_check.py` |
| The relocation handles an overlapping load | The `0x0017C000` and `0x0017DE00` bases exercise the backward copy (the latter overlaps the destination); `0x00180000` exercises the forward copy; all reach the same task trace | same |
| Failure modes are rejected at every base | 6 payload mutations (branch-to-self entry, no reserve, SL priority 20, wrong task name, corrupted `usrInit` literal, NOP'd Canon first task) x 6 bases, all rejected | same |
| The host-built card is a valid MBR/FAT16 bootable image with the sibling markers | 32 checks: MBR signature/type/start/size, VBR signature/BPB, `EOS_DEVELOP` at 0x2B, `BOOTDISK` at 0x40, `AUTOEXEC.BIN` dirent, FAT chain, payload byte-for-byte, entry words | `tools/autoload_card.py` |
| Card mutations are rejected | 14/14: both markers, FAT32 partition type, MBR signature, bytes/sector, fs type, dirent name, first cluster, dirent size, FAT cycle, payload byte, entry word, and two bad payload entry points | same |
| The bootflag routines are registered by name, not called by the image | `"EnableBootDisk"` at `0xFF937358`, `"DisableBootDisk"` at `0xFF937368`; one pointer hit each (`0xFF93739C`, `0xFF9373A4`) passed to the registration call `0xFFB1195C`; no menu string names them. The consumer of the flag is still the bootloader. | `[RE]`, `docs/AUTOLOAD_PATH.md` §5 |
| The loading gate remains closed and is not hardcoded false | `WITHHELD`; seven missing prerequisites; 7/7 gate controls, including a synthetic all-`[EXEC]` route that passes, a sibling-evidence route that fails, a missing citation that fails, an updater relabelled as normal boot that fails, an empty prerequisite list that fails, and a non-power-on route that fails | `tools/autoload_check.py`, `release/autoload/v0.1.0-alpha/GATE.json` |

Result 2026-12-01 (WSL, `arm-none-eabi-gcc` 13.2.1, Python 3.12.3, Unicorn 2.1.4, Capstone
5.0.7; input `item1_MAIN_FIRMWARE.bin` sha256 `0eb3bf7f...88488e3`): `RESULT: PASS
(artifact deployable: False)`; 6 bases x 14 checks, 6/6 payload controls per base, 2/2 ROM
controls per base, card 32/32 with 14/14 mutations, gate 7/7 controls. The built payload is
3,932 B (`sl_autoload.bin`); the card image is 64 MiB. The generated record is
`release/autoload/v0.1.0-alpha/GATE.json`.

Existing checkers rerun on the same inputs: `tools/cf_startup_check.py` `positive: PASS` +
4/4 controls; `tools/loader_check.py` `RESULT: PASS` (13 facts) + 12/12 controls;
`tools/lifecycle_check.py` `positive: PASS` + 5/5 controls.

> `[EMU]`/`[HOST]` only. The 30D bootloader remains absent, so nothing here shows that the
> camera loads the image. The bootflag write is behind M4/R-01/R-18, recovery is R-22, and the
> normal-context adapter and RAM grant are R-23/R-24/R-26/R-28/R-30. The marker offsets and the
> `0x00800000` base are `[SIBLING]`, not 30D `[RE]`.

**Self-review: autoload artifact (AGENTS.md checklist).**

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | Pass, scoped: Canon's task/startup path is 30D `[RE]`/`[EMU]`; the bootloader, load base and markers are labelled `[SIBLING]`/`UNKNOWN` |
| 2 | Firmware identities/addresses traced | Pass: the executed Canon addresses are re-derived; the image hash and input hash are recorded; the bootloader is explicitly missing |
| 3 | Related-model carry-over labelled | Pass: the `0x00800000` base and FAT16 marker offsets are marked sibling; the `0x00800030` FIR layout is not reused |
| 4 | Performance estimates measured or labelled | Pass: footprint measured; no timing claimed; the normal-operation RAM grant is labelled unmeasured |
| 5 | Reversibility / brick safety | Pass: no flash/card/camera/MPU write; the artifact is inert without the M4 step; the gate is not weakened |
| 6 | Real behaviour, not only mocks | Pass, scoped: real payload, Canon `usrRoot`, `CreateTask`, `Startup`, shooting wrappers; scheduler/imaging runtime stubbed and named, so `[EMU]` |
| 7 | Evidence tags | Pass: `[SRC]` `[HOST]` `[EMU]` + existing `[RE]`; no `[EXEC]`/`[FEAT]`/`[PHOTO]` |

## Camera execution `[EXEC]`

| Claim | How verified | Artifact |
|---|---|---|
| Custom code executes on a real EOS 30D (fw 1.0.6) via the Firmware-update menu | 2026-11-30, user-run: card held only `30D00107.FIR` (sha256 `dfb5dc6fâ€¦9dbf`); menu offered 1.0.6â†’1.0.7; no Canon update UI; LCD black/frozen; CF access lamp gave the **slow steady heartbeat** â€” the pattern our payload only reaches after the fingerprint check (4 ROM words match 1.0.6) | `build/30D00107.FIR`, `payload/` |
| `0xC02200A0` bit 1 = CF access lamp | the lamp blinked under bit-1 RMW from our payload â†’ `[RE]` upgraded to `[EXEC]` | same test |
| Flasher load/entry at `0x00800000`; `msr cpsr_c` IRQ/FIQ masking OK in that context | the code ran from offset 0 and kept running | same test |

> Recovery confirmed by the user: after battery removal, the camera boots and shoots normally and
> still reports 1.0.6, so the test left nothing persistent. The user didn't see the 3 opening fast blinks. That
> doesn't weaken the result: the heartbeat is only reachable after phase 1, so the blinks ran but
> were probably too short or missed. The M2 Skeptic pass is **waived by the user** (token budget).
>
> **Scope (2026-11-30, per retroactive M2 Skeptic review):** `[EXEC]` here covers the *volatile
> diagnostic payload only*. It does **not** cover the resident runtime (warm restart), which has
> not achieved normal camera operation. LED attribution is inferred, not independently verified.
## CFW display PoC (2026-11-30) â€” offline only, pending hardware

| Claim | How verified | Tag |
|---|---|---|
| Whole FIR loaded at `0x800000`; flasher code at `0x800030` | string xref deltas; `0x801638` header copy; emulated checksum control reproduces Canon's value | `[RE]`+`[EMU]` |
| Invalid data checksum â†’ Canon's `InitializeGUI` â†’ error dialog (3 static strings); no flash write reachable | caller/message-flow trace (`docs/CFW_DISPLAY_POC.md` Â§1) | `[RE]` |
| CFW FIR fails `0x801624`; Canon FIR passes (control) | Unicorn run of real flasher code, every build of `tools/cfw_fir.py` | `[EMU]` |
| Flasher font covers `C F W` | glyphs rendered offline from `HCanonGothic` | `[RE]` |
| Candidate `92fdf14bâ€¦b9a1` = Canon flasher + 55 changed string bytes only | `tools/cfw_fir.py` self-check | `[HOST]` |

Skeptic subagent not run (user directive: no subagents); lead self-review in `docs/CFW_DISPLAY_POC.md` Â§7.

## SL text: run-time text via the flasher GUI (2026-11-30): passed on hardware

| Claim | How verified | Tag |
|---|---|---|
| GUI redraw `0x88C33C` calls `cb(win, win->user, x, y, w, h)` from `win+0x20` and ignores its return value | disassembly (`docs/SL_TEXT.md` Â§3) | `[RE]` |
| Canon callback `0x8019F0` = box `0x88BD24` + font `0x874DE0(0xC)` + 3Ã— text `0x88BDB0` at `(x+0x14, y+0x14+0x32Â·i)` | disassembly + emulated control (stubbed primitives reproduce Canon's strings and arguments) | `[RE]`+`[EMU]` |
| Candidate `f8f7a27bâ€¦fd31` = Canon flasher + the 4-byte callback word `0x801C60` â†’ `0x904A00` + 784 B SL blob after the data index; FIR check still takes the error path | `tools/sl_text_fir.py` self-check | `[HOST]`+`[EMU]` |
| SL callback makes Canon's exact call pattern with run-time strings; counter advances across draws; partial redraw handled; confined to the blob + 3 primitives; writes only its stack and its own variables; sanitizer cuts and replaces bytes; glyphs and widths fit | Unicorn (ARM946 model), every build; `r4â€“r11` canaries with clobbering stubs (Canon's callback as control); 7 negative controls rejected (`tools/test_sl_text_fir.py`) | `[EMU]` |
| Loader copies the file into RAM through EOF | Canon's 1.0.6 data checksum covers bytes up to exactly the file size, and it passed during the official update on this body | `[RE]` |
| Flasher `.data`/`.bss`/heap/stacks stay below `0x200000`, clear of `0x904A00` | init disassembly `0x8000CC`, `0x800F5C`, `0x800BB8`, `0x8004E0` (Skeptic F2) | `[RE]` |
| Run-time MPU permissions over the image region | resolved for the GUI draw context: the blob's variable writes come before the text, and the text appeared on hardware (Skeptic F3) | `[EXEC]` |
| Baseline preserved: `tools/cfw_fir.py` still builds `92fdf14bâ€¦b9a1` after the refactor | rebuilt and hashed | `[HOST]` |

Not proven offline: pixel output (the primitives are stubbed in emulation) and the run-time MPU
state. The hardware pass under "Camera feature" below now covers both. Skeptic M1: see "Skeptic
reviews" below.

### SL menu (`payload/text/sl_menu.c`), 2026-11-30: offline only

| Claim | How verified | Tag |
|---|---|---|
| Three entries; UP/DOWN move the cursor and wrap both ways; SET selects; unknown buttons are ignored; the selection survives cursor moves; each line is drawn in its slot, â‰¤23 printable chars | `payload/text/test_menu.sh`: 10-step simulated-button host test of the real `sl_menu.c` (`sl_text_line` records, does not draw) | `[SRC]`+`[HOST]` |
| The test detects broken behaviour | 7 mutants of `sl_menu.c`, all rejected by the same test | `[HOST]` |
| Fits the blob unchanged: only `sl_str` and `sl_text_line` are external; no libgcc helper; no forbidden instruction | ARM compile with `build.sh`'s flags, `nm -u`, objdump scan; a `%` mutant shows `__aeabi_idivmod` (control for the guard) | `[SRC]` |
| Verified blob untouched | `build.sh` still produces `77debf11â€¦73c3` with the menu files present | `[HOST]` |

Not covered: the menu has not run on the camera. Camera button input: see "SL input" below.

## SL input (2026-11-30): key log ran on hardware, freeze fix offline

| Claim | How verified | Tag |
|---|---|---|
| Quick Control Dial and SET reach SL code in the flasher dialog: CW `AA01` â†’ DOWN, CCW `AAFF` â†’ UP, SET `A600` â†’ SET; 12 messages and 13 draws (`M0C`, `U03 D06 S03 B00`, `N0D`) | operator-run, FIR `3206788aâ€¦1990` (tag `sl-input-keylog-1`), read off the LCD | `[EXEC]` `[FEAT]` |
| Main Dial and MENU send no key message there | same run; no visible change | `[EXEC]` (negative) |
| The key log is not stable: intermittent freezes, recovered by battery pull; stock 1.0.6 and normal photography work afterwards | same run, operator report | observation |
| Cause: the key callback runs in the SIO3 interrupt (`0x8BBD98` â†’ `0x8BA0DC` â†’ `0x8B99B8`), and the GUI update and show it called take semaphores, which TakeSemaphore reports as an error in an interrupt | disassembly (`docs/SL_INPUT.md` Â§7) | `[RE]` |
| Fix: SL input runs only in Canon's message task (case-7 word `0x806280` â†’ `sl_msg7`); the key callback stays Canon's | `tools/sl_input_fir.py`: ISR exclusion check; 1000 messages run from `sl_msg7` through Canon's real case 7, posts equal the standalone oracle, decode equals Canon's relay | `[EMU]` |
| The checks detect the defect | `tools/test_sl_input_fir.py`: 11/11 mutants rejected, including the key callback pointed at the blob; the real key-log FIR `3206788aâ€¦1990` is rejected ("SL code would run in the ISR") | `[EMU]` |

Not proven: that the message-task candidate `84d85890â€¦4432` is free of freezes on the camera.

| Claim | How verified | Tag |
|---|---|---|
| The message task's stack is 4096 B: CreateTask with size 0 takes the kernel default `*0x111A8` = `0x1000`, and nothing else sets it | disassembly `0x801378`, `0x8CC994`, `0x8CC898`; xref: the setter's only wrapper `0x8C1B7C` has no references | `[RE]` |
| The stack is filled with `0xEE` at creation, and its bounds are at TCB+0x78/+0x7C; the task's TCB is `*(*0x1BE0 + 0x5C)` | disassembly `0x8E0200..0x8E0220`, `0x8E0654`, `0x8E06A8`, `0x8CCA34`, `0x801384` | `[RE]` |
| Interrupts do not use the task stack | IRQ entry `0x8D6A30` (IRQ stack, then `*0x12FA0`), preemption save into the TCB `0x8D6B74` | `[RE]` |
| SL frames on the message-task stack: 8 B on the show path, 136 B on the flush/draw path (not 144 B: `sl_msg` tail-calls flush) | `-fstack-usage` of the build and its disassembly | `[SRC]` |
| Headroom on the message task | **not established offline**: Canon's GUI update has a window-list recursion and about 120 run-time indirect calls. An exploratory walk gave a lower bound of 888 B below `sl_msg` | open, measured by the Â§10 candidate |
| The stack readout reports the never-used bytes of a task laid out as taskInit does, and `----` on any failed pointer check | `tools/sl_input_fir.py`: 9 emulated cases; `tools/test_sl_input_fir.py`: 3 readout mutants rejected | `[EMU]` |

| Claim | How verified | Tag |
|---|---|---|
| The message-task build runs on the 30D: the box is shown, the Quick Control Dial and SET are taken, and no freeze was reported | operator-run, FIR `d4c272ebâ€¦5411`, 2026-11-30 (report corrected the same day); final `M`/`N`/`F` not recorded | `[EXEC]` `[FEAT]` |
| The Main Dial gives no response there | same run, operator report; not pursued for now | `[EXEC]` (negative) |
| Freedom from freezes under the Â§10 soak | no soak result reported | open |
| Message-task stack headroom | **not confirmed**: no `F` value recorded; offline, this build's readout shows `F----` on Canon's real task layout (2026-12-01, below) | open (R-16) |
| Every key code `0xA0..0xBF` reaches the message task through Canon's dispatcher and key callback, as `{7, code, param}` | disassembly (`RESEARCH.md` Â§4a); `tools/sl_input_fir.py` runs Canon's dispatcher `0x8B99B8` and key callback on raw messages for all 32 key codes (posts `{7, code, param}`), with classes `0x9A`/`0xC0` as controls | `[RE]` `[EMU]` |
| The check detects a delivery break for one key code | `tools/test_sl_input_fir.py`: a dispatcher bound of `0xA9` instead of `0xBF` (SET works, dial does not) is rejected; it passed every earlier check | `[EMU]` |
| Canon's relay of key events reaches no handler on this path, and no CtrlSrv path sends to the MPU | disassembly: CtrlSrv default case, empty chain `*0x2950`; branch scan of MPU send callers | `[RE]` |

## Camera feature `[FEAT]`

| Claim | How verified | Artifact |
|---|---|---|
| Custom text "CFW" shown on the 30D (fw 1.0.6) rear LCD | 2026-11-30, operator-run; card held only `30D00107.FIR` sha256 `92fdf14bâ€¦b9a1`; LCD showed Canon's dialog box reading "CFW", lines 2â€“3 blank, exactly as predicted offline | `docs/evidence/cfw_lcd_2026-11-30.jpg`, `docs/CFW_DISPLAY_POC.md` |

> Scope: Canon's unmodified flasher code drew the box; only its data was modified (text and a
> deliberately failing data index). This is a display-method `[FEAT]`, not an `[EXEC]` of our own
> instructions. Post-test recovery (normal boot, still 1.0.6) is pending the operator's report.

| Claim | How verified | Artifact |
|---|---|---|
| Silver Lantern code runs on the 30D and draws run-time text on the LCD: the flasher's dialog box showed the three lines of `docs/SL_TEXT.md` Â§2 (`SILVER LANTERN` / `ID 80000234 V 1.0.7` / `Nâ€¦`) instead of Canon's strings | 2026-11-30, operator-run, pass reported by the operator; card held `30D00107.FIR` sha256 `f8f7a27bâ€¦fd31` (tag `sl-text-candidate-1`) | `docs/SL_TEXT.md` Â§5; photo pending |

> Scope: `[EXEC]` of our own instructions (`sl_draw` at `0x904A00`, reached through the patched
> callback word) and `[FEAT]` run-time text, inside Canon's flasher GUI only. It says nothing
> about the main firmware, the resident runtime or Live View. The evidence is the operator's
> report; the photo and the N/x/y/w/h values read from it are still to be added. Nothing was
> written to flash, NVRAM or the bootflag. Verified baseline: tag `sl-text-verified-1`, rebuilt
> from the tag to the same blob (`77debf11â€¦73c3`) and FIR (`f8f7a27bâ€¦fd31`) hashes.

## Photographic quality `[PHOTO]` â€” none yet

---

## Skeptic reviews

### M0 â€” Phase 0/1 feasibility â€” DONE (2026-11-30)

Independent Skeptic review. It reproduced the FIR CRC (`e3f51364`==embedded), the
20Dâ‰¡20Da SHA-256 (`1d9e88e2â€¦`), the ModelID (`34 02 00 80`), and the LV/sensor/bootflag
strings + ARM entries. **Verdict: feasibility case sound; no camera-execution overclaims;
license clean. Defects were precision errors in three files â€” one load-bearing for brick
safety.** Findings and resolutions:

| # | Finding | Resolution |
|---|---|---|
| 1 | **Identity gate can never pass on a real 30D.** `0xFF810000`=reset stub `0xE3A00002`, not ModelID; `0x80000234` is nowhere word-aligned; "1.0.6"/"Canon EOS 30D" absent from loaded ROM (FIR metadata only). The broken check sits in `diag.c`'s anti-brick gate. | **FIXED.** Replaced with a 4-word code fingerprint (`stubs_30d_106.h` `SL_FP_*`), rewrote `rom_is_30d_106()`, removed the false `[RE]` comments. Still must be re-verified on a full ROM dump before any hardware run; fails safe. |
| 2 | `SetLvFrameRateTime @0xFFA060CC` is the **registrar**; real handler is `0xFFA06068`. The `0x32` (50) is an init-time default written by the registrar, not a handler action. | **FIXED** in `HARDWARE_MAP Â§4`, `VERIFICATION`, `stubs_30d_106.h`. |
| 3 | `ShutDown` address mismatch (`HARDWARE_MAP` `0xFFB1DEF0` vs table `0xFF81DD98`). | **FIXED**: cite `0xFF81DD98` (event proc), note the internal one, "trust the table". |
| 4 | Prologue claim too strong â€” 12/36 key procs aren't `STMFD`-first (leaf/thunk). | **FIXED** wording in `HARDWARE_MAP Â§4`, `VERIFICATION`. Conclusion ("real code") stands. |
| 5 | Registrar-vs-handler labeled inconsistently. | **FIXED** in `HARDWARE_MAP Â§4`. |
| 6 | Byte-identical fact should be scoped to 20Dâ‰¡20Da (2005), not the 30D. | **FIXED** in `VERIFICATION`, already scoped in `RESEARCH Â§3`. |
| 7 | Â§2 FIR item table omitted item 0 `BIND_RESOURCE` / item 6 `FileSizeTable`. | **FIXED** (now lists items 0â€“11). |

Skeptic's own caveats (accepted, logged): it did not re-derive the XOR keys or disassemble
past prologues, so no handler is verified to *do what its name says* except `SetLvFrameRateTime`
(traced). Biggest residual risk: the identity fingerprint is verified only against the
extracted MAIN_FIRMWARE image, not a full ROM dump â€” **blocks the first `[EXEC]` run until
confirmed** (see `RISK_REGISTER` R-02).

### M1 â€” Diagnostic payload design â€” WAIVED BY USER (2026-11-30)

**Formal waiver (2026-11-30, M3):** The M1 full report was not carried into the session that
rebuilt the FIR. Only the LED-block finding is recorded as resolved. The remaining M1
findings (if any) are **explicitly waived in writing** by the user for token-budget reasons
and are not considered open blockers. Safety-critical properties (payload writes only
0xC02200A0 + stack, calls no ROM, writes nothing persistent) were re-verified by a store
audit of the final binary (see FIR table). No further M1 pass will be attempted unless a
new payload design change warrants it.
One pass ran (native subagent). The user then waived the rest of the M1 gate, including the
planned Opus 5.5 confirmation, and asked to go straight to the physical LED test.
- **Finding: "`0xC02200A0` is never used in 30D firmware; real LED block is `0xC02200E0â€“EC`."**
  â†’ **Rebutted with evidence, payload still changed.** The address is used, but it's built with `mov`+`add`, which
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
- Test A2: reserve cut to 8 KB (`0x17E000`), otherwise identical (`[EMU]` re-verified). Card sha256 `68b96eeaâ€¦e1b4`.
- **Test A2 result (8 KB reserve):** after a delay the LCD showed Canon's menu (GUI/display came up, unlike A),
  but it was frozen: no input, no capture files (FIO never available). So the pool size mattered somewhat, but a
  warm restart from the updater leaves the camera unable to finish normal startup. Leading hypothesis
  (unverified): the power/input sub-MCU is still in firmware-update mode. Next: see the decision in `ROADMAP`.

### M2 â€” Runtime integration (retroactive, 2026-11-30)

Independent Skeptic pass run after the fact, on the user's request to pause physical testing and
consolidate. Full report preserved in the session log; summary of findings:

**Confirmed observations**
- Volatile diagnostic payload ran on a real 30D (`[EXEC]`, scoped to diagnostic only).
- `0xC02200A0` bit 1 = CF access lamp blinked under our RMW.
- FIR delivery channel works; packer round-trips byte-exact.
- Identity gate was broken and fixed (M0).
- Warm restart does **not** restore normal operation: Test A (black LCD), Test A2 (menu visible but frozen, no input, no capture files). Recovery only by battery removal.
- Reserve size changes symptoms (64 KB â†’ black LCD; 8 KB â†’ frozen menu) but is not the sole cause.
- An earlier runtime build crashed the camera during an 86400-byte bitmap probe (now reduced to 64 bytes, uncommitted).

**Hypotheses (unverified â€” must not be treated as findings)**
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
- `20D â‰¡ 20Da` says nothing about the 30D readout window.
- Presence of `LiveviewImagePass`/`SetLvFrameRateTime` does not imply full-field preview.
- Address lists are `[RE]` from scans/xrefs; only `0xC02200A0` is `[EXEC]`-validated.
- User recovery report is anecdotal.

**Verdict:** `[EXEC]` is supported only for the *volatile diagnostic payload*. The resident runtime is **not functional** (both warm-restart tests failed to bring the camera to normal operation). `[FEAT]`/`[PHOTO]` remain none. Bootflag/NVRAM work remains blocked (R-01, M4). Next acceptance milestone is a camera that **boots and shoots normally after our code runs** â€” not another LED blink.

### M3 â€” Runtime failure diagnosis (2026-11-30)

Independent Skeptic pass completed. Full report: `docs/SKEPTIC_REVIEW_M3.md`.

**Confirmed (Skeptic agrees):** boot-flag address [RE], usrInit integrity words, pool reconciliation (1.39 MB), display shadow table refs, emulator reproduces clone entry, warm restart failed, reserve size affects symptoms.

**Defects closed in this turn:** `m3_checks.py` tautological boot-flag check (now real checks + documented git-ignored dep); `bl_match` relabelled in `task.c` as sibling comparison only; R-15 added for heuristic buffer writes; `SL_DRAW_BANDS` build switch (DRAW=0/1) for the isolation test; `PHYSICAL_VALIDATION.md` LED protocol reconciled; CP15 non-coverage documented.

**Remaining for unconditional pass:** instrumented warm restart (CreateTask result, sl_task ran, buf found) via LED codes; `DRAW=0` isolation test on hardware; fingerprint version discrimination (no 1.0.4/1.0.5 available).

**Verdict:** conditional. Resident runtime still not functional. No bootflag/NVRAM work.

### M1: SL text candidate `f8f7a27bâ€¦fd31` (2026-11-30): APPROVE WITH CONDITIONS

Independent Skeptic (Opus 5.5). Full report: `docs/SKEPTIC_REVIEW_SL_TEXT.md`. It reproduced every
hash and confirmed every RE claim on its own disassembly. It found no path to a flash, NVRAM or
bootflag write.

| Finding | Answer |
|---|---|
| F1: the loader-through-EOF claim has better evidence than the doc gave | **Accepted.** The data-checksum argument is now in `SL_TEXT.md` Â§3, tagged `[RE]`. |
| F2: the memory-safety argument rested on the wrong evidence | **Accepted.** Â§3 now cites the flasher's `.data`/`.bss`/heap/stack init; the "4.7 MB, so free" argument is dropped. |
| F3: the run-time MPU state is unresolved; a read-only region would abort our first variable write | **Deferred as a risk.** It is a second cause for "empty box" in the Â§5 outcome table. Worst case is a hang, recoverable by battery pull, with nothing written. |
| F4: the harness did not check `r4â€“r11`, and its stubs did not clobber scratch registers (a mutant was accepted) | **Fixed now**, not deferred: canaries plus clobbering stubs, with Canon's callback as the control, and the mutant is a 7th negative control. This blob passes. The candidate hash is unchanged. |
| F5: the emulator ran a newer CPU than the camera's | **Fixed:** it now uses the `UC_CPU_ARM_946` model. |
| F6: limits of the emulation | **Accepted.** They are listed in Â§4. |
| F7: flash safety | **Pass.** The Â§5 wording is now "unreachable from our code and from Canon's error path". |
| F8: the candidate depended on uncommitted inputs | **Fixed:** committed and tagged `sl-text-candidate-1`; the candidate was re-verified from the tag. |
| F9: tag wording | **Fixed:** the M1 line, the Â§3 wording, and "N/x/y/w/h from the photo". |

## Self-review

### SL text hardware pass + SL menu (2026-11-30)

Lead self-review against the AGENTS.md checklist. No subagent was used, per the user's directive.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The run was on the operator's 30D, fw 1.0.6. It answers the MPU question (F3) for the GUI draw context only. |
| 2 | Addresses traced | **Pass.** Unchanged from the candidate (`docs/SL_TEXT.md` Â§3). The menu adds no addresses. |
| 3 | No carry-over from related models | **Pass.** |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** FIR-only test through Canon's error path, with nothing persistent written. The menu work touched no hardware. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The `[EXEC]`/`[FEAT]` claim rests on the hardware run. The menu test runs the real `sl_menu.c` but records `sl_text_line` calls instead of drawing them, so it supports `[HOST]` only. |
| 7 | Tags | **Pass, one open item.** The `[FEAT]` row cites the operator's report; the photo and the N/x/y/w/h values are still to be added. |

Regression and controls: the `tools/sl_text_fir.py` self-check and `tools/test_sl_text_fir.py`
(7/7 rejected) were re-run from the tag. `payload/text/test_menu.sh` passes, with 7/7 mutants
rejected. Reproducible build: from tag `sl-text-candidate-1` with arm-none-eabi-gcc 13.2.1 (WSL),
blob `77debf11â€¦73c3` and FIR `f8f7a27bâ€¦fd31`, both identical to the tested files.

### SL input, offline (2026-11-30)

Lead self-review against the AGENTS.md checklist, for the input design (M1: a diagnostic
payload is designed, but not yet handed over for a physical test). No subagent was used.
Method and evidence: `docs/SL_INPUT.md`.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every input fact is from the 30D 1.0.6 flasher. The physical controls are the Quick Control Dial, the Main Dial, SET and MENU (AGENTS.md input model). UP/DOWN are logical events from dial rotation. Unproven on hardware: H1â€“H6 (`SL_INPUT.md` Â§4). |
| 2 | Addresses traced | **Pass.** The trace is in `RESEARCH.md` Â§4a and `HARDWARE_MAP.md`. The relay semantics are re-derived on every build by running Canon's `0x806420` in emulation. |
| 3 | No carry-over from related models | **Pass.** No other model's key codes are used. MENU stays unassigned rather than guessed (R-17). |
| 4 | Performance estimates | n/a. The stack figure is measured (`-fstack-usage`), for SL frames only. |
| 5 | Reversibility | **Pass.** FIR only, through Canon's error path. The two flasher words are the only changes; `sl_key` forwards to Canon first; there is no flash/NVRAM/bootflag path. Worst case is a hang from the redraw context (R-16), recovered by a battery pull. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The decoder runs as packaged ARM code against Canon's own relay code (the oracle), not against a model of it. Canon's GUI primitives are stubs, so the redraw is `[EMU]` call-pattern evidence only. `test_menu.sh` is `[HOST]`. |
| 7 | Tags | **Pass.** `[RE]` `[EMU]` `[HOST]` only. No `[EXEC]`/`[FEAT]` claim for input. |

Regression and controls (all through WSL Bash): `tools/sl_input_fir.py`: the oracle control
passes, 1000 messages match Canon's relay, and the call pattern and confinement hold.
`tools/test_sl_input_fir.py`: 8/8 mutants rejected. `payload/text/test_menu.sh`: 20 steps,
14/14 mutants rejected, ARM externals `sl_str sl_text_line`. The baselines are unchanged: SL text
`tools/test_sl_text_fir.py` rejects 7/7, the blob is `77debf11â€¦73c3`, the FIR is
`f8f7a27bâ€¦fd31`, and CFW is `92fdf14bâ€¦b9a1`.

Reproducible build (arm-none-eabi-gcc 13.2.1, WSL; Python 3 with unicorn 2.1.4 and capstone
5.0.7): blob `build/input/sl_input.bin` is 1,088 B, sha256 `74905eefâ€¦db4cc`. FIR
`30D00107.FIR` is 1,068,608 B, sha256 `3206788aâ€¦1990`. Both are the same from a clean rebuild
on Windows Python and on WSL.

Open: R-16 (redraw context), R-17 (MENU code), H1â€“H6.

Handover for the physical test (2026-11-30, at `90e0793`): a clean rebuild into an empty directory
gave blob `74905eefâ€¦db4cc` and FIR `3206788aâ€¦1990`, byte-identical (`cmp`) to the candidate copy.
`sl_input_fir.py` passed, `test_sl_input_fir.py` rejected 8/8, and `test_menu.sh` passed. The FIR
was copied to `E:\30D00107.FIR`, and its hash on the card matches. It has not been run on the camera.

### SL input freeze fix, offline (2026-11-30)

Lead self-review against the AGENTS.md checklist, for the redesigned input candidate (M1: a
payload design before a physical test). No subagent was used, per the user's directive.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The key codes and the freeze come from the 30D hardware run. The interrupt context and the semaphore rules are read from the 30D 1.0.6 flasher. |
| 2 | Addresses traced | **Pass.** `SIO3_ISR` `0x8BBD98`, `0x8BA0DC`, nesting count `*0x5050`, TakeSemaphore `0x8C16AC`, message task `0x806210` and its case-7 word `0x806280`, owner marker `*0x2C54`. Trace in `RESEARCH.md` Â§4a and `docs/SL_INPUT.md` Â§7. |
| 3 | No carry-over from related models | **Pass.** No other model's data is used. |
| 4 | Performance estimates | n/a. Stack figures are `-fstack-usage` measurements of SL frames only. The message task's stack size is unknown (R-16). |
| 5 | Reversibility | **Pass.** FIR only, through Canon's error path. Two flasher words change, and the key-callback literal is now unchanged. There is no flash/NVRAM/bootflag path. Worst case: a hang, recovered by a battery pull, as on 2026-11-30. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** Each message runs through the packaged blob and on into Canon's real case-7 code. Canon's GUI and kernel are stubs, so semaphore behaviour and stack depth are not emulated. The fix's stability claim stays `[RE]`+`[EMU]` until it runs on the camera. |
| 7 | Tags | **Pass.** Hardware results carry `[EXEC]`/`[FEAT]` only for what the LCD showed. The fix is `[RE]` `[EMU]` `[HOST]`. |

Regression and controls (WSL Bash and Windows Python): `tools/sl_input_fir.py` passes.
`tools/test_sl_input_fir.py`: 11/11 mutants rejected, and the hardware key-log FIR is rejected.
`payload/text/test_menu.sh`: passes, 14/14 mutants rejected. SL text: `tools/test_sl_text_fir.py`
7/7 rejected, and the blob is still `77debf11â€¦73c3`. The key-log baseline rebuilds to
`74905eefâ€¦db4cc` with the same toolchain.

Reproducible build (arm-none-eabi-gcc 13.2.1, WSL; Python 3 with unicorn 2.1.4 and capstone
5.0.7): blob `build/input/sl_input.bin` is 1,080 B, sha256 `1b6c28fdâ€¦88958`. FIR `30D00107.FIR`
is 1,068,600 B, sha256 `84d85890â€¦94432`. A clean rebuild into an empty directory, packaged by
WSL Python, is byte-identical (`cmp`) to the Windows Python build. Not deployed: the CF card still
holds the key-log FIR.

Open: R-16 (hardware confirmation of the fix, message-task stack), R-17 (MENU), H5.

### SL input stack verification and measurement candidate, offline (2026-11-30)

Lead self-review against the AGENTS.md checklist (M1: a diagnostic payload before a physical
test). No subagent was used, per the user's directive.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Stack size, fill and TCB layout are read from the 30D 1.0.6 flasher. Whether the fill happens on the camera is checked on hardware by the readout itself: a value other than `----` that is stable across draws. |
| 2 | Addresses traced | **Pass.** `docs/SL_INPUT.md` Â§9 lists each instruction; `HARDWARE_MAP.md` and `RESEARCH.md` Â§4a are updated. |
| 3 | No carry-over from related models | **Pass, scoped.** The VxWorks names (`taskSpawn`, `taskInit`, `VX_NO_STACK_FILL`) are labels. The behaviour used (fill byte, option bit, offsets) is read from this flasher, not taken from VxWorks documentation. |
| 4 | Performance estimates | **Labelled.** 136 B is measured (gcc). Headroom is **not** established offline, and the 888 B figure is only a lower bound. The real figure comes from the readout. |
| 5 | Reversibility | **Pass.** The same two flasher words as `sl-input-task-1`. The readout only reads RAM, after validating each pointer. There is no flash/NVRAM/bootflag path. Worst case: a freeze, recovered by a battery pull. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The readout runs as packaged ARM code against an emulated task layout, so it is `[EMU]`. Its result on hardware is the evidence for headroom. |
| 7 | Tags | **Pass.** Nothing above `[RE]`/`[EMU]`/`[SRC]` for the stack until the test runs. |

**Outcome:** the stack capacity and the SL share are verified. Headroom cannot be confirmed offline,
so the candidate is built to measure it, with pass/fail limits set in advance
(`docs/SL_INPUT.md` Â§10). It is not deployed.

Regression and controls: `tools/sl_input_fir.py` passes, with 1000 messages and 9 readout cases.
`tools/test_sl_input_fir.py` rejects 14/14, and the hardware key-log FIR is rejected.
`payload/text/test_menu.sh` passes, 14/14. SL text: `tools/test_sl_text_fir.py` rejects 7/7, and
the blob is `77debf11â€¦73c3`. Baselines rebuilt from their tags: `sl-input-keylog-1` gives
`74905eefâ€¦db4cc`, and `sl-input-task-1` (tagged here at `a924096`) gives `1b6c28fdâ€¦88958`.

Reproducible build (arm-none-eabi-gcc 13.2.1, WSL; Python 3, unicorn 2.1.4, capstone 5.0.7): blob
1,272 B, sha256 `ac54f16aâ€¦f6d54`. FIR 1,068,792 B, sha256 `d4c272ebâ€¦85411`. A clean rebuild in
an empty directory, packaged by WSL Python, is byte-identical (`cmp`) to the Windows Python build.

Handover for the physical test (2026-11-30, at `605f32a`): a clean rebuild into an empty directory
gave blob `ac54f16aâ€¦f6d54` and FIR `d4c272ebâ€¦85411`, byte-identical (`cmp`) to the candidate copy.
`sl_input_fir.py` passed (1000 messages, 9 readout cases), and `test_sl_input_fir.py` rejected all
negative controls. The FIR replaced the key-log FIR `3206788aâ€¦1990` at `E:\30D00107.FIR`; its hash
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
| 2 | Addresses traced | **Pass.** Unchanged hooks (`0x801C60`, `0x806280`); key path traced in `RESEARCH.md` Â§4a. |
| 3 | No carry-over from related models | **Pass.** No other model is used. |
| 4 | Performance estimates | **Open.** Stack headroom is not confirmed: no `F` value was recorded (R-16). |
| 5 | Reversibility | **Pass.** Two flasher words; no flash, NVRAM or bootflag path. The run ended without a reported freeze. |
| 6 | Real behaviour, not mocks | **Pass.** The claim rests on the operator's run of the packaged FIR. |
| 7 | Tags | **Pass.** `[EXEC]` `[FEAT]` for Quick Control Dial and SET in the message-task build; soak stability and headroom stay open. |

Regression and controls (unchanged since `a4b8a5c`): `tools/sl_input_fir.py` passes (32 key codes
Ã— 2 params through Canon's dispatcher, 2 class controls, 1000 messages, 9 readout cases).
`tools/test_sl_input_fir.py` rejects 15/15. `payload/text/test_menu.sh` passes.

Build (arm-none-eabi-gcc 13.2.1, WSL; Python 3, unicorn 2.1.4, capstone 5.0.7): a clean rebuild
gives blob `ac54f16aâ€¦f6d54` (1,272 B) and FIR `d4c272ebâ€¦85411` (1,068,792 B), byte-identical
(`cmp`) to the candidate copy and to the FIR that ran.

### SL input stack readout corrected, offline (2026-12-01)

Lead self-review against the AGENTS.md checklist (M1: a diagnostic payload before any physical
test). No subagent was used. Nothing was deployed; no hardware was touched.

| Claim | How verified | Tag |
|---|---|---|
| Canon's message task has the task name `"tNONAME_TA"` at the bottom of its 0x1000-byte stack (`pName` TCB+0x34 = base âˆ’ 0x1000) and `pStackLimit` = base âˆ’ 0x1000 + 12 | `canon_msg_task` in `tools/sl_input_fir.py`: Canon's flasher boots to `usrRoot` `0x80108C`, then `memInit` `0x8ED0F8`, task-module init `0x8C1A50` and `CreateTask` `0x8C1F28` run as the error path calls it; `taskStackAllot` `0x8E0498` | `[EMU]` `[RE]` |
| The deployed readout (`605f32a`, blob `ac54f16aâ€¦f6d54`, FIR `d4c272ebâ€¦5411`) cannot measure that task: it shows `F----` | the corrected verifier on the `605f32a` blob, rebuilt byte-identical from `master`: `stack readout, Canon's task (0xFCC never used): b'LAST DOWN N02 F----'` | `[EMU]` |
| The corrected readout reports the never-used bytes of Canon's real task (`F0FCC` in emulation) and of 4 valid layout variants, and `F----` for 8 invalid ones | `tools/sl_input_fir.py` passes: Canon's task + 13 layout cases (including the deep-byte case) | `[EMU]` |
| Input behaviour is unchanged from `605f32a` | the same verifier passes the input checks (32 key codes through Canon's dispatcher, 1000 messages decode == Canon's relay, case 7 = show + flush + Canon's relay, confinement); `sl_input.o` and `sl_text.o` are byte-identical to the `605f32a` build, `sl_input_event` is identical, `sl_text_render` differs only in the inlined stack check (+11 instructions = +44 B) and literal-pool offsets | `[HOST]` `[EMU]` |
| Stack headroom on the camera | **unverified**: the corrected candidate has not run | open (R-16) |

Negative controls: `tools/test_sl_input_fir.py` accepts the unmodified build and rejects 17/17
mutants, each with its expected reason. The handover's "18" counted the acceptance check with
the 17 mutants; there is no 18th mutant. The 17 are the 13 kept from the previous record
(15/15, minus the two readout mutants that were rewritten) and four readout mutants: TCB/base
check removed, name/size check removed, name bound 16 B instead of 12, and limit = base âˆ’ 0x1000
(the `605f32a` check). The last one is the deployed bug as a mutant.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The layout comes from the 30D 1.0.6 flasher's own `CreateTask` in emulation (MMIO as RAM, `.data` copy done directly); it is not yet observed on the camera. |
| 2 | Addresses traced | **Pass.** `0x8000BC`, `0x8000FC`, `0x80108C`, `0x8ED0F8`, `0x8C1A50`, `0x8C1F28`, `0x8E0498`, TCB+0x34/+0x78/+0x7C; `docs/SL_INPUT.md` Â§9. |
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
`artifacts/candidates/sl_input_stack/30D00107.FIR` is unchanged (`d4c272ebâ€¦85411`).

## Volatile coexistence and the failed runtime transitions (2026-11-30): offline

Method and evidence: `docs/VOLATILE_COEXISTENCE.md`. Checked by `tools/transition_audit.py`.

| Claim | How verified | Tag |
|---|---|---|
| The firmware-update menu sends intercom `{0x61, 0}` to the MPU (`StartFirmup` `0xFF81E144`); the MPU's `0x61` reply runs the power-off settings save `0xFF820AE0` and `SelfReset` `0xFFB289A0`, a watchdog reset (`0xC0410000`) | P1â€“P3: instruction words and branch targets; one negative control each | `[RE]` |
| The main firmware has no literal into the bootloader region; the FIR is loaded after the reset by code outside our images | P4: literal scan, 0 hits; control | `[RE]` |
| Canon's flasher error path sends `{0x61, 1}` and waits for the MPU's ack; MPU `TERMINATE` (`0x5C`) leads to `COM_CMD_SHUT_DOWN` (`0x52`) to the MPU; the flasher never refers to the main firmware's boot path | P5â€“P7; P9 runs `0x805EBC` and the message task's dispatch in Unicorn (kernel calls stubbed); controls | `[RE]` `[EMU]` |
| Canon's cold path to `usrInit` has no CP15 operation; `0xFF81017C` has no caller | P8; control | `[RE]` |
| The intercom programs MPU/LPU ROM (`0xC6`) and EEPROM (`0xCB`) | P10; control | `[RE]` |
| Cause of the failed warm restarts A, A2, S-DRAW0: they replaced the flasher and started the main firmware inside the open update session | the protocol above, plus the audit of DRAW=0 `361de548â€¦`: rule S, and rule H (enters `0xFF8100BC` after 2007 emulated steps). A and A2 binaries were not preserved; their `entry.S`/`boot.c` path is the same | `[RE]` `[EMU]`; MPU behaviour inferred |
| The resident build `e6a382d8â€¦` stores to `0xFF81018C`, `0xFF810190`, `0xFF811328`, `0xFF81132C`, and enters `0xFF810000` with `c1 = 0x1004` | emulated from `0x800030` with CP15 `c1` tracked | `[EMU]` |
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
| 2 | Addresses traced | **Pass.** P1â€“P10 cite each address; the checker re-derives them. `HARDWARE_MAP.md` and `RESEARCH.md` Â§4c are updated. |
| 3 | No carry-over from related models | **Pass.** No sibling address is used. D4 (a data store cannot change instruction fetch) is general ARM9 cache behaviour, tagged `[DOC]` and not load-bearing. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Offline only. The architecture writes nothing persistent, and rules F and M forbid flash-space stores and MPU messages from SL (R-20, R-21). No MPU experiment is proposed. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The audit runs the real historical binaries, the ones that ran on the camera, and Canon's real handler code (P9). Stubs: MMIO as memory, CP15 other than `c1` skipped, kernel calls in P9. |
| 7 | Tags | **Pass.** `[RE]` and `[EMU]` only. No new `[EXEC]`/`[FEAT]`. |

Regression and controls (WSL, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7):
`tools/transition_audit.py <30d00106.fir> <30d106.dec> <item1_MAIN_FIRMWARE.bin> <11 FIRs>` gives
`RESULT: PASS`: P1â€“P10 ok; 10/10 fact controls rejected (the P6 mutation is also caught by P9,
a declared overlap); 10/10 synthetic audit controls give their expected verdicts; 11/11 historical
FIRs match. `tools/m3_checks.py`: all passed. No payload source changed, so the SL baselines
(`77debf11â€¦73c3`, `ac54f16aâ€¦f6d54`) are untouched. Nothing is built, so there is no build hash.

Open: the hardware observation in `docs/VOLATILE_COEXISTENCE.md` Â§8 (power-switch exit), and
concurrent coexistence, which is blocked (R-14, R-20).

## Firmware recovery assessment (2026-12-01): offline

Method and evidence: `docs/FIRMWARE_RECOVERY_ASSESSMENT.md`. Checked by `tools/recovery_check.py`
on the decrypted `30d00106.fir` (sha256 `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f`).

| Claim | How verified | Tag |
|---|---|---|
| A valid update arms the marker `0xF8000000 := 0xFFFFFFFF` after the MPU acks `{0x61,2}` and before any item is written; it clears it to `0` only on success | R1: instruction sequence `0x806330..0x8063A4`; 2 controls | `[RE]` |
| The marker write `0x8022A8` copies the containing block to RAM, erases it and programs it back, so the bootflag's block is rewritten twice per update | R2; control | `[RE]` |
| Items are dispatched by type: 3 main fw, 4 resource, 5 bootloader (only if its digest differs), 8 bind resource (`0xF85F0000`, 3 Ã— 64 KB), 9â€“12 intercom writers (`0xC6`/`0xC8`/`0xCB`) | R3â€“R5: jump table `0x804460` and handlers; 2 controls | `[RE]` |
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
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every new fact is read from the 30D 1.0.6 flasher and item directory. The bootloader's reaction to the marker is labelled inference, as are the MPU's behaviour and the â‰¤ 8 KB sector argument. |
| 2 | Addresses traced | **Pass.** R1â€“R8 cite each address and are re-derived by the checker. Corrections are made in `CF_STARTUP_LOADING.md` Â§2.4/Â§3, `RECOVERY.md`, `CACHE_HOOK_DESIGN.md` Â§5, `RESEARCH.md` Â§4b/Â§4d and R-18. |
| 3 | No carry-over from related models | **Pass.** No sibling address or behaviour is used as evidence. The "update mode on interrupted update" behaviour is not claimed for the 30D. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Offline only. Every proposed next step is a read-only dump behind an M1 review. Writes, intercom probes and deliberate update interruption stay behind M4 (R-01, R-18, R-20, R-22). |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The checker runs on Canon's real image. It is static: nothing is emulated, and no hardware run is claimed beyond the operator's 2026-11-30 re-flash. |
| 7 | Tags | **Pass.** `[RE]` for new facts. The only `[EXEC]` cited predates this work. |

Regression and controls (WSL, Python 3.12.3, capstone 5.0.7): `tools/recovery_check.py` gives
`positive: PASS` and rejects 8/8 negative controls. `tools/cf_startup_check.py` gives
`positive: PASS` and rejects 4/4. No payload source changed and nothing is built, so there is no
build hash. `tools/transition_audit.py` was not re-run: none of its inputs changed.

### 30D firmware artifact provenance (2026-12-01): offline

Method and evidence: `docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §2. The Canon artifacts were checked
outside the repository; no Canon bytes are committed. No camera, card, flash or MPU was touched.

| Claim | How verified | Tag |
|---|---|---|
| 1.0.4/1.0.5/1.0.6 `.exe` carry a valid Canon Inc. Authenticode signature; their SHA-1s match the archive records | `Get-AuthenticodeSignature` + `Get-FileHash` on the archived downloads | `[RE]` |
| Their extracted `.fir` files have the recorded SHA-256 values and all carry 12 items, types 8/3/4 only; **no type 5** | StuffIt extraction + FIR directory parse | `[RE]` |
| A public 30D rescue FIR (`DUMP_30D.FIR`) has a valid 30D header (`ModelID 0x80000234`, `hsz 0x120`, checksum) and is marked untested on the 30D | Decrypt/parse; ML thread status | `[RE]` / `[COMMUNITY]`; no `[EXEC]` |
| The four `SL_FP_*` words match 1.0.6 and differ in 1.0.4/1.0.5, so the gate rejects the older versions | Extract `MAIN_FIRMWARE` from the three decrypted FIRs and compare the four words at `0xFF810000`, `0xFF9373C8`, `0xFFA06068`, `0xFFB0C370` | `[RE]` |

Self-review: offline only; the hashes are reproducible; the bootloader result is a negative over
three real Canon images, not an inference; the public rescue tool's hardware behaviour stays
`[COMMUNITY]`/untested. No claim above `[RE]` is made.

### Self-review: CF read-only access investigation (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used. No camera access, no
card or flash writes, no firmware change, nothing deployed.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every fact is read from the 30D 1.0.6 main firmware and flasher. The CF controller block comes from the ROM's own ATA driver. |
| 2 | Addresses traced | **Pass.** `docs/CF_READONLY_ACCESS.md` cites each address, and `RESEARCH.md` Â§4b' records the trace. The checker re-derives C1â€“C7. |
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

Open: R-23 (blockers B1, B2, B4 and B5 in `docs/CF_READONLY_ACCESS.md` Â§5).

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

## Portable alpha runtime over Platform Contract v0.2 (2026-12-01): host + emulation

Branch `platform/alpha-runtime`, based on `04b6562`. New `alpha/`:

- `sl_contract.h`: the v0.2 platform table (status codes, capabilities, input, display, arenas,
  files).
- `sl_alpha.c`: the portable runtime.
- `sl_simpf.c`: the SIMULATED platform.
- A demo and tests.

`engine/src/jpeg.{c,h}` gains `sl_jpeg_footprint` and `sl_jpeg_begin_sink`, so the encoder can
live in arena memory and write through the contract.

| Claim | Tag | Evidence |
|---|---|---|
| Logical input, GUI display, dual-slot config and film->JPEG jobs run through the v0.2 table only (no runtime stdio or heap). | `[HOST]` | `make test`: 107 checks pass, each paired with a negative control (unmapped control, off-screen/stride/format rects, torn config write, missing storage, over-budget job, write failure, truncated input, existing output, missing profile). |
| RAM budget enforced: the session uses 9632 B (host, 64-bit) / 7752 B (ARM), the job arena peaks at 29256 B (host) for 320x240, and a 3504-wide job is refused with `SL_ERR_NOMEM` under 64 KB but admitted under 1 MB. | `[HOST]` | test_alpha `test_jobs`; demo report |
| Without storage capabilities, the runtime makes zero file calls; configuration uses defaults and saves and jobs return `SL_ERR_UNSUPPORTED`. | `[HOST]` | test_alpha `test_no_storage` (`file_calls == 0`) |
| The sink encoder is byte-identical to memory-mode output. | `[HOST]` | test_alpha `test_jpeg_sink` |
| armv5te soft-float build; the demo runs under qemu-arm and its JPEG is byte-identical to the host JPEG (SHA-256 `fc0b419câ€¦48dd`). | `[EMU]` | `make arm`, `make arm-run`; qemu-arm 8.2.2 user mode |
| No function in the runtime's objects uses more than 1 KB of stack per frame (worst: 920 B, `draw_detail_screen`). | `[HOST]` | `make arm` gate; control: `STACK_LIMIT=512` fails |

Existing suites still pass on this tree: engine 157/654/317/154, GUI 279, engine `make cross`.

**Build/toolchain (reproducible):** arm-none-eabi-gcc 13.2.1 20231009 and gcc 13.3.0 under WSL
(Ubuntu 24.04). Two clean `make arm` runs give identical hashes:
`libslalpha.a` `e987ccb727cbd2df208a34959cd19520f73cc081ccf850957823c9eaceba52dd`, and
`alpha_demo.elf` `80cbfe7b59b72b40ea0ff402c0a287d334eef59d06227355282cbc12f9240bdb`.

### Self-review: alpha runtime (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No hardware claim is made. The simulator's dial mapping is labelled as a proposal, and Live View is reported unavailable. |
| 2 | Addresses/registers traced | **Pass.** No firmware addresses are used. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass, scoped.** Byte figures are measured on host and ARM. The 64 KB budget is the documented unmeasured target (R-24). No timing claim is made. |
| 5 | Reversibility/brick safety | **Pass.** No firmware change, bootflag/NVRAM write or deployment. |
| 6 | Tests exercise real behaviour; mocks labelled | **Pass, scoped.** Real engine encoder and film code, real files and real ARM binaries run. The platform is a labelled simulation, so nothing goes above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags match evidence | **Pass.** Only `[HOST]`/`[EMU]` claims are made. |

Open items: RAW input through the contract (v0.2 Â§13 gate 6), spatial film effects in jobs, and
camera fit (R-24).

## Portable runtime lifecycle and platform adapter (2026-12-01, master): offline

**Scope.** `runtime/`: `sl_runtime.[ch]` (lifecycle `sl_rt_init/step/submit_develop/shutdown`
and the platform adapter interface `sl_platform_adapter_t`) and `sl_psim.[ch]` (simulated
platform services). The runtime connects logical input (`InputEvent`, `engine/src/platform.h`)
to the GUI model (`gui/sl_gui_model.c`), renders through the adapter's `sl_gui_backend_t`, loads
and saves `sl_config_t` (`engine/src/config*.c`) only when the adapter grants storage, and runs
RAW -> film -> JPEG jobs through the streaming `sl_raw_develop_film_to_jpeg`. The simulator feeds
30D MPU key messages through the hardware-tested decoder `payload/text/sl_input.c`. No camera
adapter exists; no firmware was changed or deployed. `[SRC]` `[HOST]`

**Engine fix.** `sl_raw_develop_film_to_jpeg` wrote straight to the final path, so a RAW that
failed mid-stream left a partial JPEG. It now writes `<path>.sl_tmp` and renames on success, as
`sl_raw_develop_to_jpeg` already did (`sl_jpeg_tmp_path` made public in `jpeg.h`). `[HOST]`

**Host verification (`[HOST]`, WSL, 2026-12-01).** Run on HEAD `04b6562` plus only this change
(clean export; the shared checkout had other sessions' edits in progress):
- `runtime/test.sh` with `SL_TEST_CR2` = `SAMPLE.CR2` (SHA-256 `3dd3b017...cecc1777`): 194 checks,
  0 failed. Covers invalid adapter, contract 0.1/1.2 refused, missing display/input caps refused,
  each init acquisition failing in turn (alloc, display open, input open, first present) with all
  resources released and a second shutdown a no-op, navigation matching a reference GUI model with
  the display buffer equal to a render of the runtime's model after every event, unmapped
  controls ignored, events per step bounded, 30D dial/SET messages reaching the GUI, settings
  saved and restored, corrupt settings -> defaults, unwritable storage -> `SL_ERR_IO` with
  resources released, storage refused when caps deny it even if the service answers, job queue
  bounds, dropped jobs not run, a genuine CR2 developed with the profile chosen in the GUI
  (byte-identical to a direct engine call with Velvia 50), and a CR2 cut mid-raw failing with no
  output or temp file left.
- Negative controls: 18/18 mutants rejected (resources not closed/released, no unwind, version
  or caps unchecked, storage without caps, MENU unmapped, redraw dropped, settings not saved /
  not marked dirty / not shown, unbounded events, full queue overwritten, film ignored by the job,
  develop writing the final path, temp JPEG kept).
- ARM: `sl_runtime.c` builds for armv5te; its only externals are `sl_*`, `memcpy`, `memset`,
  `strlen`, `__aeabi_ldivmod` (no libc I/O or allocator). Stack: `run_job` 936 B, `sl_rt_init`
  280 B, `sl_rt_shutdown` 272 B (`-Os`).
- Engine regressions with the fix: `tests/run` 190, `test_jpeg_stream` 654, `test_film_stream`
  317, `test_film_jpeg` 154 passed, 0 failed; `make cross` OK, `scan_jpeg_file stack OK: 592`.

**Not claimed / open.** Host behaviour only. Settings are saved only at shutdown (a mid-session
power loss loses changes). Jobs run synchronously inside `sl_rt_step`, one per step, without
cancellation. The develop job and config persistence use the engine's stdio file code through
adapter-resolved paths; on the camera there is no SL file access (R-23), so a camera adapter
must leave `SL_CAP_FILE_*` clear. `run_job`'s 936 B stack has not been measured against a
camera task.

### Self-review: portable runtime lifecycle (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass.** None made. The key path reuses the decoder whose dial/SET mapping is `[FEAT]`; MENU stays unassigned as on hardware. |
| 2 | Addresses/registers traced | **Pass.** No addresses; the runtime object has no Canon references. |
| 3 | Related-model carry-over labeled | **Pass.** None. |
| 4 | Performance estimates backed/labeled | **Pass.** Only measured ARM stack sizes are reported; no throughput claim. |
| 5 | Reversibility/brick safety | **Pass.** Host only; nothing deployed or flashed. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real engine, GUI, config and decoder code, real files and a genuine CR2; the platform is simulated and labelled as such, so the evidence is `[HOST]` only. |
| 7 | Evidence tags match evidence | **Pass.** `[SRC]` `[HOST]` only. |

**Build/toolchain:** gcc 13.3.0 (Ubuntu 24.04, WSL), arm-none-eabi-gcc 13.2.1 20231009.

## One portable runtime: alpha/ and runtime/ consolidated (2026-12-01, master): host + emulation

**Scope.** `alpha/` and the earlier `runtime/` lifecycle adapter are merged into one
authoritative runtime in `runtime/`. Both old trees are removed.

What it keeps from alpha:

- the v0.2 contract table (`sl_contract.h`);
- platform arenas for all memory;
- the cooperative step: at most 8 events and 16 job rows per step;
- dual-slot configuration;
- the SIMULATED platform (`sl_simpf.c`).

The API is renamed from `sl_alpha_*` to `sl_rt_*`. What it adds:

- **Genuine RAW through the contract.** `sl_cr2src.c` is a resumable CR2 row source.
  - It reads only through `file_read_at`, which is new in the table (`SL_CAP_FILE_READ_AT`,
    v0.2 §6/§13 gates 1 and 6), using a 4 KB compressed-input window.
  - Its memory is carved from the job arena.
  - It reuses the engine's LJ92 Huffman decoder, TIFF/maker-note parser and demosaic/WB.
- **Current configuration settings.** The `sl_rt_settings` table maps 14 GUI items to their
  `sl_config_t` v2 fields. Together with the profile, every one is loaded into the GUI,
  synced back on GUI events, and saved.
- **Settings in jobs.** Jobs apply `sl_config_build_effective_profile` (the engine function
  host_alpha uses) and grain.
- **30D MPU key input.** `sl_simpf_key` feeds 30D MPU key messages through the hardware-tested
  `payload/text/sl_input.c`. This was the earlier `runtime/` simulator's input path.

**Engine changes (no behaviour change):** three internal helpers are now public, so the runtime
reuses one implementation of each instead of copying it:

- `cr2_meta.c`: `sl_cr2_parse_tiff(read_fn, user, out)`. `sl_cr2_parse_metadata` is now a stdio
  wrapper around it.
- `raw_dev.c`: `sl_raw_demosaic_row` and `sl_raw_levels`, both used by the streaming developer.
- `film.c`: `sl_film_grain_row`, used by `sl_film_stream`.

| Claim | Tag | Evidence |
|---|---|---|
| A genuine EOS 30D CR2 is developed through the contract table only. The job's JPEG is byte-identical to the engine's stdio pipeline (`sl_raw_develop_stream` -> `sl_film_stream` -> JPEG) with the same profile and settings, for the default settings and for Velvia 50 + contrast +2 + Filmic chosen in the GUI and persisted. Control: the bare profile without settings differs. | `[HOST]` | `make test` with `SL_TEST_CR2`: 247 checks pass for each of `IMG_8676`, `IMG_9013`, `IMG_9955`, `IMG_9963` (all `Canon EOS 30D`, 1798x2360 x2 components, 12 bits) |
| RAW jobs stay cooperative and bounded. The first step develops exactly 16 rows and handles a dial event arriving during the job. The 30D frame takes 148 steps. | `[HOST]` | test_runtime `test_cr2` |
| RAW memory comes from one job arena. On host (64-bit) it is 224112 B, with a platform peak of 233776 B. On ARM it is 224032 B, with a peak of 231816 B. Under the 64 KB target the job is refused with `SL_ERR_NOMEM` and the UI keeps running. Tests and the demo grant a SIMULATED 512 KB. | `[HOST]` `[EMU]` | test_runtime, demo report |
| Without `SL_CAP_FILE_READ_AT`, RAW jobs return `SL_ERR_UNSUPPORTED` with no output, and PPM jobs still work. A CR2 cut mid-raw fails with `SL_ERR_CORRUPT`, no output, and everything released. | `[HOST]` | test_runtime `test_cr2` |
| Each of the 14 settings matches its GUI option labels. Each survives GUI -> config -> storage -> restart -> GUI. Loading does not mark the config dirty. Control: GUI edits without a sync event save nothing. | `[HOST]` | `test_settings_table`, `test_settings_persist` |
| These settings each change the developed JPEG: contrast, saturation, WB preset, tone curve, push/pull, EV compensation, highlight tone and grain. Control: identical settings give identical bytes. Halation, bloom, NR and hot pixel are saved but not rendered, and a job logs this. | `[HOST]` | `test_settings_output` |
| 30D MPU key messages (Quick Control Dial 0xAA, SET 0xA6) drive the GUI through the hardware-tested decoder, and the LCD equals a render of the model after each event. Control: an unrelayed code does nothing. | `[HOST]` | `test_keys` |
| Negative controls: 15 of 15 mutants are rejected. Eleven are in the runtime: events/step, rows/step, job arena release, partial output, overwrite, live config slot, storage without caps, settings not shown, settings not saved, develop settings ignored, grain. Four are on the RAW path: read_at cap unchecked, input window not refilled, demosaic row below, maker-note WB. | `[HOST]` | `make controls` (11/11 without `SL_TEST_CR2`) |
| armv5te soft-float build. No frame exceeds 1 KB of stack (worst: 920 B, GUI detail screen). `sl_runtime.o` and `sl_cr2src.o` reference no libc file I/O or allocator. Under qemu-arm the demo's three JPEGs, including the RAW one, are byte-identical to the host demo's. | `[EMU]` | `make arm`, `make arm-run`. Controls: `STACK_LIMIT=512` fails; a mutant with `fopen`/`fclose` is flagged by the libc filter |

**Host verification.** Run on a clean export of `HEAD` `76193f3` plus only this change. The
shared checkout had another session's uncommitted `engine/src/jpeg.c` and
`engine/tests/test_jpeg_stream.c` work in progress, which was excluded from the build and from
the commit. Results:

- engine: `tests/run` 157 (190 with `SL_TEST_CR2`), `test_jpeg_stream` 654, `test_film_stream`
  317 and `test_film_jpeg` 154 passed, 0 failed; `make cross` OK;
- GUI: 279 passed;
- runtime: 224 passed (247 with each of the 4 CR2s);
- controls: 15/15.

Fixture: `IMG_9955.CR2`, SHA-256 `faf0a01b...deda9c9609`, kept outside Git under `artifacts/`.

**Build/toolchain (reproducible):** gcc 13.3.0, arm-none-eabi-gcc 13.2.1 20231009 and qemu-arm
8.2.2, under WSL (Ubuntu 24.04). Two clean `make arm` runs gave identical hashes:

- `libslruntime.a` `1decd5b64bb04ff18b5f9a8089364b7b2ac1d45df561f2162c48532c211234fc`
  (text 102965 B);
- `runtime_demo.elf` `d692640ca7dd7ab11b0d872ec76cf4b3818305bdd2954217e71396268bdb25ee`.

### Self-review: consolidated runtime (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No hardware claim is made. The CR2 facts (30D model tag, 1798x2360x2, 12 bits) come from the files themselves. The key decoder's dial/SET mapping is the existing hardware-tested one. The simulator's other control mapping stays labelled as a proposal. |
| 2 | Addresses/registers traced | **Pass.** No firmware addresses are used in the runtime. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass, scoped.** Byte figures are measured on host and ARM. Step counts are counted. No timing claim is made. The 64 KB budget is the unmeasured target (R-24). |
| 5 | Reversibility/brick safety | **Pass.** No firmware change, bootflag/NVRAM write or deployment. |
| 6 | Tests exercise real behaviour; mocks labelled | **Pass, scoped.** Tests use real engine code, four genuine 30D CR2s, real files and real ARM binaries under qemu. The platform is a labelled simulation, so nothing goes above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags match evidence | **Pass.** Only `[SRC]`/`[HOST]`/`[EMU]` claims are made. |

Open items:

- Halation, bloom and NR in jobs need arena-backed multi-row buffers.
- Camera fit: a RAW job needs about 232 KB against the unmeasured 64 KB target, and the
  library is ~103 KB of text (R-24). *(Superseded 2026-12-01 by the measured banded-encoder
  figures: 195,456 B job and 205,120 B peak at the 3596-sample width, plus 5,136 B bss;
  `docs/MEMORY_ARCHITECTURE.md`, R-24/R-28.)*
- Camera storage (R-23).

## JPEG band and spatial-effect memory profile (2026-12-01, master): host

**Scope.** `engine/src/jpeg.c` encoder band, `engine/src/film.c` streaming spatial
rings, and the end-to-end RAW -> film -> JPEG job. Measured on four genuine EOS 30D
CR2 fixtures (`artifacts/fixtures/canonraw/IMG_{8676,9013,9955,9963}.CR2`, each
1798x2360, 2 components, 12 bits, so the encoded frame is 3596x2360), developed at
full resolution through `engine/tests/validate_raw`. All fixtures are git-ignored
research artifacts, so these numbers are reproducible only where they exist.

**What changed.** The encoder's 16-row RGB band (`48*width` bytes) became a 16-row
planar YCbCr 4:2:0 band of `16*width + 48*cw` bytes with `cw = mcu_w/2`: Y as u8, Cb
and Cr as i16, plus i32 row sums. Chroma stays 16-bit so the full centered range
(-128..128) is preserved exactly, and the row-sum scratch lets a partial band pad
chroma the way the previous pixel-clamped scan did. The Y plane is *not* padded to the
MCU width; right-edge blocks clamp their indices, so narrow images pay no rounding.

**Measured allocation peaks.**

| Buffer | Before | After | Delta |
|---|---:|---:|---:|
| `sl_jpeg_footprint()` (encoder struct + band), 3596 wide | 183,184 B | 154,528 B | -28,656 B (-15.6%) |
| Encoder band proper, 3596 wide | 172,608 B (48*3596) | 143,936 B (16*3596 + 48*1800) | -28,672 B (-16.6%) |
| `sl_jpeg_footprint()`, 1798 wide (the raw's own width) | 96,880 B | 82,752 B | -14,128 B (-14.6%) |
| Observed `sl_jpeg_peak_memory()` after a full 3596-wide encode | 183,176 B | 154,528 B | -28,648 B |
| Spatial film stream peak, worst profile (CineStill 800T: halation r=5 + bloom) | 209,072 B | 209,072 B | unchanged |
| Spatial film stream peak, halation-only profiles (r=2..4) | 65,232-83,212 B | 65,232-83,212 B | unchanged |
| Spatial film stream peak, grain-only profiles | 11,292 B | 11,292 B | unchanged |
| Process peak RSS, all 108 develops | 2,828 KB | 2,856 KB | within run-to-run noise |

**Spatial buffers: no reduction made, and why.** Each streaming stage holds exactly
`(r+1)` RGB rows (the oldest is still live when its slot is computed), `(2r+1)`
horizontally blurred mask rows, and one mask row of scratch. The ring capacities in
`stage_init` equal those bounds, so the 209,072 B worst case is the algorithm's
minimum rather than slack: 58 bytes per output column against 3 bytes per pixel per
row for a full frame (25.5 MB at 3596x2360). Reducing it further would mean changing
the window or the two-pass halation -> bloom chain, which changes output. Recorded as
a measured bound, not a saving.

**Processing performance (full resolution, host, `cc 13.3.0`, `-O2`).**

| Fixture | no-film | pixel film mean (max) | spatial film mean (max) |
|---|---:|---:|---:|
| IMG_8676 | 453 ms | 647 ms (744) | 867 ms (1269) |
| IMG_9013 | 428 ms | 641 ms (796) | 841 ms (1234) |
| IMG_9955 | 344 ms | 497 ms (559) | 673 ms (1087) |
| IMG_9963 | 550 ms | 740 ms (839) | 943 ms (1461) |

Across all 52 pixel runs: mean 631 ms, min 460 ms, max 839 ms. Across all 52 spatial
runs: mean 831 ms, min 493 ms, max 1461 ms. A pre-change run on the same host measured
634/829 ms, so the planar band is performance-neutral within noise. These are host
wall-clock times for a 2360-row frame; they are not camera performance and imply
nothing about DIGIC II.

**Numerical parity.** Three independent checks, all passing:

1. **Encoder-level parity against the previous implementation.** A frozen copy of the
   pre-change encoder (`git show 76193f3:engine/src/jpeg.c`, symbols renamed) was
   compiled alongside the new one and both encoded the same RGB for 14 sizes
   (including 1798x2360 and widths not divisible by 16), 4 patterns (including
   saturated primaries, which exercise the +128 chroma bound) and 3 qualities:
   **504/504 byte-identical**. This harness is a throwaway tool, not committed.
2. **End-to-end parity on genuine CR2 data.** All 27 IMG_8676 outputs (1 no-film, 13
   per-pixel profiles, 13 spatial profiles) are byte-identical to files produced by
   the pre-change build: `compared=27 differing=0`.
3. **Committed regression.** `engine/tests/test_jpeg_golden.c` compares encoder output
   against three golden JPEGs generated by the pre-change encoder, covering an even
   partial band (40x8), an odd partial band with odd width (37x29) and a full padded
   band (33x16), plus a negative control that must differ. 16/16 pass.

Check 1 found a real defect: clamping the last *chroma* row differs from clamping the
last *pixel* row, so every height with `h%16` even diverged from the old output. The
same subtlety applies at the right edge, where a padded chroma sample is the last
pixel doubled rather than the last pair average. Both are now handled explicitly
(`jpeg_pad_chroma_rows`, pixel-clamped chroma intake).

**Test inventory (host):** `tests/run` 157/157, `test_jpeg_stream` 654/654,
`test_film_stream` 317/317, `test_film_jpeg` 154/154, `test_jpeg_golden` 16/16.
`make -C engine test` runs all five.

**Hashes.** `src/jpeg.c` recorded with the commit; `tests/test_jpeg_golden.c`
`e2e507c6261226984baf549b651a0bf8df60f40e81551415c001b3a9b95bb103`; goldens
`8b4ae443...` (40x8), `d3818ccf...` (37x29), `17f53a7c...` (33x16).

### Self-review: JPEG band and spatial memory (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No new hardware claim. Frame geometry (1798x2360x2, 12 bits) is read from the fixtures themselves. |
| 2 | Addresses/registers traced | **Pass.** None used; this is host encoder and streaming code. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass.** Times and byte counts are measured on host; camera implications are explicitly excluded. |
| 5 | Reversibility/brick safety | **Pass.** No firmware, bootflag or NVRAM change. |
| 6 | Tests exercise real behaviour; mocks labelled | **Pass.** Real encoder, real profiles, four genuine CR2s, real files; the golden bytes come from the actual previous implementation, not a reimplementation. |
| 7 | Evidence tags match evidence | **Pass.** `[HOST]` only. No `[EXEC]`/`[FEAT]`/`[PHOTO]` claim. |

Open items:

- The spatial stream's 209,072 B worst case stands; see the bound above.
- Camera-fit remains unmeasured (R-24). This change lowers the JPEG band but does not
  establish an on-camera memory budget.

## Planar JPEG, streaming NR and film effects in the runtime (2026-12-01, 9fed738): host + emulation

Merged from `integration/jpeg-runtime-consolidate` (9fed738). That branch updated the claims of
"One portable runtime" in place; the earlier entries above are kept as recorded and its
superseding claims, results and hashes are recorded here instead. Figures below are the
branch's own run; the consolidated rerun is in "Embedded alpha architecture" at the end.


| Claim | Tag | Evidence |
|---|---|---|
| A genuine EOS 30D CR2 is developed through the contract table only. The job's JPEG is byte-identical to the engine's reference pipeline (streamed RAW -> the engine's full-image NR filters in the runtime's gated order -> `sl_film_stream` -> JPEG) with the same profile and settings, for the default settings and for Velvia 50 + contrast +2 + Filmic chosen in the GUI and persisted. Control: the bare profile without settings differs. | `[HOST]` | `make test` with `SL_TEST_CR2`: 473 checks pass for each of `IMG_8676`, `IMG_9013`, `IMG_9955`, `IMG_9963` (all `Canon EOS 30D`, 1798x2360 x2 components, 12 bits) |
| RAW jobs stay cooperative and bounded. The first step develops exactly 16 rows and handles a dial event arriving during the job. The 30D frame takes 148 steps. | `[HOST]` | test_runtime `test_cr2` |
| RAW memory comes from two platform arenas. For a 3596-wide 30D job with default settings the base arena is 284528 B (planar JPEG band ~100.6 KB + 147584 B streaming NR workspace + RAW ring + rows) and the film-stream arena is 11304 B: 295832 B job / 305496 B platform peak on host. With halation+bloom the stream arena is 173144 B: 457672 B job / 467336 B peak on host, and the ARM demo measured 457472 B / 465256 B. Under the 64 KB target the job is refused with `SL_ERR_NOMEM` and the UI keeps running. Tests and the demo grant a SIMULATED 512 KB. | `[HOST]` `[EMU]` | test_runtime `test_cr2` (memory gates 304000/466000), demo report |
| Streaming NR (hot pixel -> chroma -> luma) uses 147584 B of the base arena at 3596 wide. It is `O(width)` (a few rows), independent of height, and its rows are byte-identical to the engine's full-image filters for every gating combination (63 cases, 3 sizes x 3 strengths). | `[HOST]` | `test_denoise_equivalence`, `test_cr2` |
| A PPM job with halation and bloom enabled is byte-identical to the host engine's full-image render (`sl_film_render_image`) with the same effective profile, including the default Low Light trio. A genuine 30D CR2 with both enabled is byte-identical to the engine reference pipeline. Controls: enabling the effects changes the JPEG; disabling them changes it back. | `[HOST]` `[EMU]` | `test_spatial_output`, `test_cr2`; `make arm-run` compares the ARM RAW spatial JPEG byte-for-byte with the host's |
| Without `SL_CAP_FILE_READ_AT`, RAW jobs return `SL_ERR_UNSUPPORTED` with no output, and PPM jobs still work. A CR2 cut mid-raw fails with `SL_ERR_CORRUPT`, no output, and everything released. | `[HOST]` | test_runtime `test_cr2` |
| Each of the 14 settings matches its GUI option labels. Each survives GUI -> config -> storage -> restart -> GUI. Loading does not mark the config dirty. Control: GUI edits without a sync event save nothing. | `[HOST]` | `test_settings_table`, `test_settings_persist` |
| These settings each change the developed JPEG: contrast, saturation, WB preset, tone curve, push/pull, EV compensation, highlight tone, grain, halation and bloom; the Low Light trio (NR strength, chroma NR, hot pixel) changes it too. Control: identical settings give identical bytes. | `[HOST]` | `test_settings_output`, `test_nr_output` |
| 30D MPU key messages (Quick Control Dial 0xAA, SET 0xA6) drive the GUI through the hardware-tested decoder, and the LCD equals a render of the model after each event. Control: an unrelayed code does nothing. | `[HOST]` | `test_keys` |
| Negative controls: 22 of 22 runtime mutants are rejected (plus 12/12 adapter mutants). Eighteen are in the portable runtime: events/step, rows/step, job arena release, stream arena release, partial output, overwrite, live config slot, storage without caps, settings not shown, settings not saved, develop settings ignored, grain, halation/bloom, streaming NR, hot-pixel toggle, chroma NR, streaming hot-pixel threshold, streaming luma edge. Four are on the RAW path: read_at cap unchecked, input window not refilled, demosaic row below, maker-note WB. | `[HOST]` | `make controls` (18/18 without `SL_TEST_CR2`) |
| armv5te soft-float build. No frame exceeds 1 KB of stack (worst: 920 B, GUI detail screen). `sl_runtime.o` and `sl_cr2src.o` reference no libc file I/O or allocator. Under qemu-arm the demo's three JPEGs, including the RAW one, are byte-identical to the host demo's. | `[EMU]` | `make arm`, `make arm-run`. Controls: `STACK_LIMIT=512` fails; a mutant with `fopen`/`fclose` is flagged by the libc filter |

**Host verification.** Run in the isolated worktree `integration/jpeg-runtime-consolidate`,
based on `master` `604b605`, consolidating the planar JPEG band (a66be46), streaming
halation/bloom (8ae9f5e) and streaming NR (c2c869c) with the master runtime adapter and
coexistence work. The main checkout's uncommitted work was excluded. Results:

- engine: `tests/run` 158, `test_jpeg_stream` 654, `test_film_stream` 392, `test_film_jpeg`
  154 and `test_jpeg_golden` 16 passed, 0 failed;
- GUI: 636 passed;
- runtime: 442 passed (473 with each of the 4 CR2s); `test_30d` 188 passed;
- controls: 22/22 runtime mutants (18/18 without `SL_TEST_CR2`) and 12/12 adapter mutants;
- coexist: 26/26 host and 26/26 armv5te under qemu-arm;
- `make arm`: stack gate OK (worst 920 B, GUI detail screen), libc gate OK.

Fixtures: `IMG_{8676,9013,9955,9963}.CR2`, kept outside Git under `artifacts/`.

**Build/toolchain (reproducible):** gcc 13.3.0, arm-none-eabi-gcc 13.2.1 20231009 and qemu-arm
under WSL (Ubuntu 24.04). `make arm`:

- `libslruntime.a` `1a715d321d074daf6867f1b97042b9d18fa5bb989eb42ba9411c83a9c82d4445`
  (text 110649 B);
- `runtime_demo.elf` `eb2882ddf1eaba5e3fd305c7da3f00d87df6a520402286bc5b282cbc2fed8995`
  (text 164468 B);
- `build/arm/test_coexist.elf` `0600b850b1bdebaf2078b6c6bf112ef3af14f7dacac8cd8acc8524fae689e013`.

### Self-review: imaging consolidation (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No hardware claim is made. The CR2 facts (30D model tag, 1798x2360x2, 12 bits) come from the files themselves. The key decoder's dial/SET mapping is the existing hardware-tested one. The simulator's other control mapping stays labelled as a proposal. |
| 2 | Addresses/registers traced | **Pass.** No firmware addresses are used in the runtime. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass, scoped.** Byte figures are measured on host and ARM. Step counts are counted. No timing claim is made. The 64 KB budget is the unmeasured target (R-24). |
| 5 | Reversibility/brick safety | **Pass.** No firmware change, bootflag/NVRAM write or deployment. |
| 6 | Tests exercise real behaviour; mocks labelled | **Pass, scoped.** Tests use real engine code, four genuine 30D CR2s, real files and real ARM binaries under qemu. The platform is a labelled simulation, so nothing goes above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags match evidence | **Pass.** Only `[SRC]`/`[HOST]`/`[EMU]` claims are made. |

### Streaming halation and bloom in the runtime (2026-12-01)

**Scope.** Three streaming stages now share one job path: bounded NR/hot-pixel
(`sl_denoise_stream`), then the engine's `sl_film_stream` (per-pixel film -> halation -> bloom ->
grain), then the planar JPEG band. No effect was reimplemented and no photography feature was
added.

- **Engine.** `sl_film_stream_footprint()` reports the exact bytes; `sl_film_stream_init()`
  carves the stream, row scratch and both radius rings from caller memory. `sl_film_stream_new()`
  is a heap wrapper over the same initializer, so host and runtime run one implementation. A
  reused arena is zeroed, so output does not depend on a previous job.
- **Runtime.** A job uses two platform arenas: the base arena (planar JPEG band, profile, film,
  input row, CR2 decoder, NR workspace) and a stream arena of exactly
  `sl_film_stream_footprint()`. Raw rows enter the optional NR stage; its emitted rows enter the
  film stream; the film stream emits JPEG rows after its radius delay. Finish runs in pipeline
  order (NR tail, film tail, `sl_jpeg_end`). `sl_rt_step` still processes at most 16 input rows
  per step.
- **Configuration.** The GUI -> config -> `sl_config_build_effective_profile()` path is
  unchanged. All configured effects are rendered; the former "saved but not rendered" log line
  is gone because no setting is in that state.

**Memory requirements (measured).**

| Workload | Base arena | Stream arena | Job total | Platform peak |
|---|---:|---:|---:|---:|
| 30D CR2 3596x2360, default settings, host | 284528 B | 11304 B | 295832 B | 305496 B |
| 30D CR2 3596x2360, default settings, ARM (derived) | 284448 B | 11224 B | 295672 B | 303376 B |
| 30D CR2 3596x2360, halation+bloom (default 3 px radius), host | 284528 B | 173144 B | 457672 B | 467336 B |
| 30D CR2 3596x2360, halation+bloom (default 3 px radius), ARM | 284408 B | 173064 B | 457472 B | 465256 B |

The base arena is additive: 136944 B for the planar JPEG band/RAW path (a66be46) +
147584 B streaming NR workspace (c2c869c) = 284528 B. The stream arena is
`align(struct) + align(3*width) + sum(stage)`; a stage is
`align((r+1)*3*width) + align((2r+1)*width) + align(width)`. It is independent of height, so a
full 30D frame costs the same as a strip of the same width. A 512 KB simulated budget holds the
spatial job; the documented 64 KB target still refuses it (R-24). The ARM default row is derived
from the measured ARM effect row (465256 - (467336 - 305496)) and is labelled as derived.

**Parity.** The runtime's PPM job with halation+bloom is byte-identical to
`sl_film_render_image` (the engine's full-image render) for the same effective profile. The
runtime's 30D CR2 job with both effects is byte-identical to the engine's
`sl_raw_develop_stream -> sl_film_stream -> JPEG` pipeline. Under `qemu-arm`, `RAW_S2.JPG`
(with halation+bloom) is byte-identical to the host demo's file. The engine test additionally
checks heap-vs-arena equality and rejects a short or unaligned arena.

**Self-review: streaming halation/bloom (2026-12-01)**

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No hardware claim. The 3596x2360 dimensions come from the genuine CR2 fixtures. |
| 2 | Addresses/registers traced | **Pass.** No firmware addresses touched. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass, scoped.** Arena sizes are measured on host and ARM; no throughput claim. |
| 5 | Reversibility/brick safety | **Pass.** Host/emulator only; no firmware, bootflag or persistent change. |
| 6 | Tests exercise real behaviour; mocks labelled | **Pass, scoped.** Real engine code, four genuine 30D CR2s, real files, ARM binary under qemu; platform is a labelled simulation, so `[HOST]`/`[EMU]` only. |
| 7 | Evidence tags match evidence | **Pass.** `[SRC]` `[HOST]` `[EMU]` only. |

Open items:

- Camera fit: a RAW job needs about 296 KB (458 KB with halation+bloom) against the unmeasured
  64 KB target, and the library is ~111 KB of ARM text (R-24).
- Camera storage (R-23).

### RAW-to-JPEG memory reduction (2026-12-01, `perf/raw-jpeg-memory-232k`)

**Scope.** One job arena, full-resolution 3596x2360 output from genuine EOS 30D CR2s. The
target was the unmeasured 64 KB platform budget (R-24). The JPEG change is memory-only; the
JPEG stream is byte-identical. This section measures the component in isolation; the
consolidated job with NR and the film stream is in the table above (296 KB default,
458 KB with halation+bloom).

**What changed.**

- `engine/src/jpeg.c`: the 16-row interleaved RGB band (`16 * width * 3`) became a planar
  4:2:0 band: `Y[16*mcu_w]` + `Cb[8*cw]` + `Cr[8*cw]` as `uint8_t` with a +127 bias, plus a
  `mcu_w*3` even-row RGB scratch, where `mcu_w = (width+15)&~15` and `cw = mcu_w/2`.
  Total `27*mcu_w` bytes. The 8 KB output buffer became 1 KB. The chroma arithmetic, DCT,
  quantization and Huffman path are unchanged; the bias is removed in `process_band` before
  the DCT, so the encoded bytes are unchanged.
- `runtime/sl_cr2src.h`: the compressed-input window is 1 KB (was 4 KB). `REFILL_AT` is 16 B
  and one sample needs at most 8 stuffed bytes plus lookahead, so the smaller window is safe;
  the four fixtures decode identically.
- `runtime/sl_runtime.h`: the profile text cap is 512 B (was 2 KB); every shipped profile is
  under 400 B.
- `runtime/test_runtime.c`: regression gates lock the result in: `sl_jpeg_footprint(3596)` <=
  110000 B, and after the streaming consolidation the whole 30D job <= 304000 B
  (<= 466000 B with halation+bloom). The footprint gate fails against the old 48*width band.

**Measured on genuine EOS 30D fixtures** (`[HOST]`, gcc 13.3.0 `-O2`, 64-bit):

| Fixture | Job arena before | Job arena after | Platform peak before | Platform peak after |
|---|---:|---:|---:|---:|
| IMG_8676.CR2 | 224112 B | 136944 B | 233776 B | 146608 B |
| IMG_9013.CR2 | 224112 B | 136944 B | 233776 B | 146608 B |
| IMG_9955.CR2 | 224112 B | 136944 B | 233776 B | 146608 B |
| IMG_9963.CR2 | 224112 B | 136944 B | 233776 B | 146608 B |

ARM armv5te soft-float under qemu-arm: job arena 224032 B -> 136864 B, platform peak
231816 B -> 144648 B. The ARM demo's three JPEGs are byte-identical to the host demo's.

Breakdown of the 87,168 B reduction: band 75,408 B (172608 -> 97200), encoder header
7,152 B (10576 -> 3424), CR2 window 3,072 B, profile text 1,536 B.

**Output parity.** Before the change, the demo's `RAW_S2.JPG` for each fixture was hashed;
after the change, the same profiles/settings produced the same bytes:

| Fixture | `RAW_S2.JPG` SHA-256 (before = after) |
|---|---|
| IMG_8676.CR2 | `6e3b3233ec35ded6166c9013227662f7ad48251a4192762912f0918eed29ad01` |
| IMG_9013.CR2 | `103d2d4b17ef48dbc272ecf9aa126d5437e68df21f1bcc89dbc3e364136fc42e` |
| IMG_9955.CR2 | `5a86503fd881dafa869656db07c8da51ceaab0de6d2cc5c4c0354e10545d1e3c` |
| IMG_9963.CR2 | `a9b6f052119a2f59888ab3c98334ee85113056d4d889c112e7ef9f6a5657a595` |

A standalone old-vs-new encoder harness also produced identical JPEG files for widths
1, 16, 17, 37, 64, 100 and 3596 with heights 1, 8, 16, 17, 21, 24, 48 and 2360, including
the non-multiple-of-16 right edge and partial final bands. In the consolidated runtime
`test_runtime` compares the job JPEG with the engine reference pipeline for all four
fixtures and reports 473 checks, 0 failed (442 without a fixture). `engine/tests/test_jpeg_stream`
is 654 passed and `test_jpeg_golden` 16/16 (odd width/height and padded MCU cases).

**Why 64 KB is not reached.** Baseline JPEG with 4:2:0 needs the full 16x16 MCU in raster
order. The byte-identical planar band alone is `24*mcu_w` = 86,400 B for Y+Cb+Cr at
mcu_w=3600, before the even-row scratch, the 3-row 12-bit RAW ring (21,576 B), the encoder
state (~3.4 KB), one developed RGB row (10,792 B) and the profile state. The practical
in-memory floor for this stream is therefore about 125 KB. Reaching 64 KB requires a
different JPEG stream (4:2:2 or multiple scans, which changes the bytes) or a
storage-backed band; neither is part of this change. This is recorded as the R-24 floor.

**Build/reproducibility.** gcc 13.3.0, arm-none-eabi-gcc 13.2.1 20231009 and qemu-arm
8.2.2 under WSL (Ubuntu 24.04). Two clean `make arm` runs produced:

- `libslruntime.a` `1a715d321d074daf6867f1b97042b9d18fa5bb989eb42ba9411c83a9c82d4445`
  (text 110649 B, data 4 B, bss 5136 B);
- `runtime_demo.elf` `eb2882ddf1eaba5e3fd305c7da3f00d87df6a520402286bc5b282cbc2fed8995`
  (text 164468 B, data 2016 B, bss 237964 B).

**Self-review (this change).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by evidence | **Pass, scoped.** No new hardware claim; the fixture dimensions and bit depth come from the files. |
| 2 | Function identities/addresses traced | **Pass.** No firmware address or register is used. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass.** Byte figures are measured on host and qemu-arm; no timing claim. The 64 KB target remains unmeasured on the camera. |
| 5 | Reversibility/brick safety | **Pass.** No firmware, bootflag or persistent change. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Four genuine 30D CR2s, the engine pipeline, the real ARM binary under qemu-arm, and an old-vs-new encoder harness. The platform is still labelled SIMULATED. |
| 7 | Evidence tags match evidence | **Pass.** `[HOST]`/`[EMU]` only. |

## Normal-boot architecture feasibility (2026-12-01, master): offline

Method and evidence: `docs/NORMAL_BOOT_FEASIBILITY.md`. No camera access, no deployment, no
firmware change. Nothing was written to a card, the flash, NVRAM or the MPU.

| Claim | How verified | Tag |
|---|---|---|
| Flasher and main firmware both install one flash device at `0xF8000000`. Each builds an 8 × 8 KB / 126 × 64 KB / 8 × 8 KB sector table in code, and the block lookups behind the marker/bootflag RMW walk that list | `recovery_check` R9; 3 controls | `[RE]` |
| The marker and the bootflag share sector 0 (`0xF8000000`–`0xF8001FFF`); board adjustment is in sector 1 | R9, derived from the table | `[RE]` |
| The ROM manager has two stores: `UserSetting` `0xF8004000`–`0xF800FFFF` and `ProductParameter` `0xF8630000`–`0xF87EFFFF` (getters evaluated from code, names from Canon's error strings) | R10; control | `[RE]` |
| Official type-4 items are written into `ProductParameter`, never `UserSetting` | R11; control | `[RE]` |
| `30d00105.fir` carries item types 8, 3 and 4 only; the 20D/20Da 2.0.3 FIRs do not decrypt with the 30D keys | ad-hoc decrypt and directory listing, not in a checker | `[RE]` |
| Public bootloader-update-mode documentation exists only for other generations | web sources listed in the doc | `[COMMUNITY]`, not 30D evidence |
| No candidate starts at normal boot **and** recovers on `[EXEC]` edges. A recovers; B recovers only if recovery is assumed; C has a dead end at any evidence level; D recovers but its goal is `[UNKNOWN]` | `lifecycle_check`; 5 controls | model over cited evidence; no tag above `[RE]` |

### Self-review: normal-boot feasibility (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used for review. Web fetches
went through the fetch helper only.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** R9–R11 are read from the 30D 1.0.6 flasher and main firmware. Bootloader and MPU behaviour stay unknown. Public sources are tagged `[COMMUNITY]`/`[SIBLING]` and carry no weight in the lifecycle verdict. |
| 2 | Addresses traced | **Pass.** Each address is in `docs/NORMAL_BOOT_FEASIBILITY.md` §2 and `RESEARCH.md` §4e, and the checker re-derives it. R7's earlier region pairing is corrected in `FIRMWARE_RECOVERY_ASSESSMENT.md` §4. |
| 3 | No carry-over from related models | **Pass.** The ML wiki's DIGIC 4/5 marker semantics are recorded as consistent with R1, not as 30D behaviour. The card-removal fallback stays `SIBLING`. |
| 4 | Performance estimates | n/a |
| 5 | Reversibility | **Pass.** Nothing is proposed for hardware. The next step is the read-only dump FIR (M1). Any flag or image write stays behind M4. The doc states that the card-removal fallback can be seen only after a flag write. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** `recovery_check` runs on Canon's real image. `lifecycle_check` is a model: it supports no claim above `[RE]`, and its edges cite the record. |
| 7 | Tags | **Pass.** `[RE]` for the new facts. No `[EXEC]` is claimed beyond earlier records. |

Regression and controls (WSL, Python 3.12.3, capstone 5.0.7):

- `python3 tools/recovery_check.py artifacts/recovery/30d106.dec` (input sha256
  `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f`): `positive: PASS`, 13/13
  controls rejected, exit 0. A per-control rerun confirms that each new control trips only its
  target check, except "UserSetting in sector 0", which also trips R7, as expected.
- `python3 -I tools/lifecycle_check.py`: `positive: PASS`, 5/5 controls behave as required,
  exit 0.
- `tools/cf_startup_check.py`, rerun unchanged: `positive: PASS`, 4/4 controls rejected.

Nothing is built, so there is no build hash. Tool hashes are recorded in the commit.

Open: B-R1, B-R2 and B-R3 (R-22). The internals of the ProductParameter property store were not
traced.

## EOS 30D platform adapter, Platform Contract v0.2 (2026-12-01): offline

Method and scope: `runtime/sl_30d.c` implements the v0.2 table over five 30D services;
`runtime/sl_30d_emu.c` provides them offline (packed 4bpp LCD, MPU key queue, 64 KB static
reserve, CF presence). Design, per-fact sources and the disabled list:
`docs/PLATFORM_ADAPTER_30D.md`. No camera access, no firmware change, no deployment, no
write of any kind. Everything below is `[HOST]`.

| Claim | How verified | Tag |
|---|---|---|
| The v0.2 table is implemented for the 30D over display, input, memory and logging, and is accepted by the unified runtime | `runtime/test_30d`: runtime init/step/shutdown over the adapter, GUI redraw into the emulated LCD, 100 init/shutdown cycles | `[SRC]` `[HOST]` |
| All unsupported capabilities are explicitly off: Live View, full-field preview, preview fps, RAW capture, exposure info, timing, every file capability, native LCD format and the MENU/arrow/play/delete/shutter events | exact `SlCapabilitySet` checks; 12/12 adapter mutants rejected | `[SRC]` `[HOST]` |
| Storage is disabled rather than faked: eight file entry points return `SL_ERR_UNSUPPORTED`, no file capability bit, `max_path_bytes = 0`, `storage_flags` = updater context only, and the card service is probed once for `has_cf` | `test_30d` storage and runtime sections; runtime develop and config-save paths make zero file or card calls | `[SRC]` `[HOST]` |
| Memory is only what the service grants: arenas are first-fit in the reserve, released grants are reusable, unknown/double release is ignored, and shutdown refuses (`SL_ERR_BUSY`) while a grant is live | `test_30d` memory section, plus cycles; mutants "released grant stays allocated" and "live grant not counted" rejected | `[SRC]` `[HOST]` |
| Display geometry and packing follow the verified GUI_CTX facts: 320x240, stride 320, 160 B/row, even=low / odd=high nibble, RMW, lock always released, bounds/format/stride/context rejected before writing | `test_30d` display section incl. full-frame packed golden; mutants "bounds dropped", "nibble order swapped", "context never released" rejected | `[SRC]` `[HOST]` |
| Input reuses the hardware-tested decoder and advertises only UP/DOWN/SET; other MPU codes produce no event, and a queue overflow is deterministic | full `0xA0..0xBF` sweep; 32-detent and 48-detent cases; mutants "SET emitted as MENU" and "LEFT advertised" rejected | `[SRC]` `[HOST]` |

Commands (WSL, `runtime/`):

- `make test`: `test_runtime` 224 passed, 0 failed; `test_30d` 188 passed, 0 failed.
- `make controls`: 11/11 runtime mutants and 12/12 adapter mutants rejected. With
  `SL_TEST_CR2` set, the four RAW-path runtime mutants run too (not run here).
- `make arm`: armv5te soft-float build succeeds, including `sl_30d.o`; stack gate OK
  (adapter worst frame 56 B, `a_present_rect`), libc gate OK (adapter undefined symbols:
  `memset`, `sl_input_key`).
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1
  20231009. The whole suite was rerun from a clean export of the staged tree
  (`git checkout-index -a --prefix=...`), with the same counts and an identical
  `sl_30d.o` hash. Hashes from that export: `build/host/test_30d` `c14e3614...c9fe9`;
  `build/arm/sl_30d.o` `90072beb...8c38`; sources `sl_30d.c` `0ad2e8ea...1da0`,
  `sl_30d.h` `e40734ad...95a8`, `sl_30d_emu.c` `63f84d52...161d`, `test_30d.c`
  `53d3ed74...e9eb`.

### Self-review: 30D adapter (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Display: 30D 1.0.6 flasher `[RE]`/`[EMU]`; input: 30D hardware `[EXEC]`/`[FEAT]`; storage absence `[RE]`; no family inference. |
| 2 | Addresses/registers traced | **Pass.** No new address; GUI_CTX fields and MPU key codes are traced in `RESEARCH.md` 4a/4f and `docs/handover/NATIVE_DISPLAY.md`. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** No new performance claim; the 64 KB emulated reserve is labelled the unmeasured target, and the adapter reports 0 when no reserve exists. |
| 5 | Reversibility / brick safety | **Pass.** Offline only; nothing written to camera, flash, NVRAM, MPU or a card. |
| 6 | Tests exercise real behaviour, not only mocks | **Pass, scoped.** Real runtime, GUI, engine, `sl_input.c` decoder and adapter; the body is an explicitly labelled emulator, so no tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-24 (no measured camera RAM/code/stack context), R-26 (nibble-to-colour mapping and
GUI context lifetime unproven), R-23 (no storage), R-17 (MENU code unknown).

## Coexistence with Canon's 30D tasks (2026-12-01, audited): architecture and lifecycle emulation

Method and scope: `runtime/sl_coexist.[ch]` implements the guest policy of
`docs/COEXISTENCE_ARCHITECTURE.md` over the portable runtime; `runtime/test_coexist.c` runs
that policy next to a model of Canon's task set in a 1 ms priority-preemptive scheduler;
`tools/coexist_check.py` re-derives every constant from Canon's 1.0.6 `MAIN_FIRMWARE`. No
camera access, no firmware change, no deployment, no write of any kind. Everything below is
`[RE]`, `[SRC]`, `[HOST]` and, for the ARM run, `[EMU]`.

The audit added three facts the earlier policy assumed without evidence: the power-switch path
(K8/K9), capture as an event flag rather than an MPU key (K10), and the absence of a
file-level interlock with `SRec_Cf` (R-29). It removed the unsupported shutter-key capture
path, made power cleanup synchronous inside Canon's `0x5C` handler, split display presents per
row with a revocation epoch, and withheld storage in concurrent mode.

| Claim | How verified | Tag |
|---|---|---|
| Start-up order, task priorities, queue depth, watchdog period, key path, GUI queue, power dispatch, capture event flag and capture-trigger poll used by the policy are facts of the 1.0.6 image, and the header matches them | `tools/coexist_check.py`: 11/11 facts (K1–K10, P) and 19/19 one-word controls rejected, `RESULT: PASS` | `[RE]` |
| SL touches no platform service before its task exists / Canon's start-up finished, and no display, file or runtime step while Canon exposes, develops or records | `test_coexist` V1/V2: `early_calls == 0`, `shoot_io == 0`, `shoot_steps == 0`; SL's task is created only at `CANON_READY` | `[SRC]` `[HOST]` |
| Canon never draws while SL owns the LCD and SL never draws after Canon took it back; a multi-row present is split and re-checked per row/epoch | V3: `bad_draws == 0`, `canon_drew_over_sl == 0`, `present_calls > 0`; a unit check revokes the display after row 2 of 3 and gets `SL_ERR_BUSY` with exactly two base calls | `[SRC]` `[HOST]` |
| Every shutter press reaches Canon and `MainMessQueue` never overflows; capture starts from Canon's task, not a key | V4: 8 keys passed to Canon, 4 presses requested, 3 shots recorded + 1 in Canon's chain at the cut, `asserts == 0`; a half press alone leaves `shooting == 0` and state `BACKGROUND` | `[SRC]` `[HOST]` |
| Photography is not delayed: shot times equal the baseline | V5 `same_shots(guest, base)`; the priority-20 control changes Canon's timing, so the comparison can fail | `[SRC]` `[HOST]` |
| The watchdog and PowerMgr are not delayed beyond one SL step | V6: watchdog gap 1195 ms both runs; PowerMgr 1195 ms with SL against 1198 ms baseline | `[SRC]` `[HOST]` |
| Power-off is handled synchronously inside Canon's `0x5C` handler, before the cut, with no arena, no open file and no card write while Canon records | V7: `sl_cx_power_off` at +0 ms, cut at +250 ms (modelled handler), `arenas_live == 0`, `open_files == 0`; the deferred-cleanup control leaves `stopped_at` unset and is rejected | `[SRC]` `[HOST]` |
| The lifecycle visits the expected states in order | V8: 12-state trace equal to the expected list | `[SRC]` `[HOST]` |
| Concurrent storage is withheld: no config or job file is created, and every file entry point refuses without reaching the base platform | V9/V10: job request returns `SL_ERR_UNSUPPORTED`, no `SLCFG.*` exists, `file_calls == 0`; a unit `file_open` returns `SL_ERR_UNSUPPORTED` with `storage_refused == 1` | `[SRC]` `[HOST]` |
| The same lifecycle test passes built for the target | `make coexist-arm-run`: armv5te soft-float, 37/37 checks, identical trace, under `qemu-arm` | `[EMU]` |

Commands (WSL, `runtime/`):

- `make coexist`: 37 passed, 0 failed.
- `make coexist-controls`: 5/5 policy mutants rejected (display gate, capture gate, storage
  gate, power cleanup, shutter key).
- `make coexist-arm-run`: 37 passed, 0 failed under `qemu-arm -cpu arm926`.
- `make test`: `test_runtime` 224, `test_30d` 188, 0 failed. `make controls`: 11/11 runtime and
  12/12 adapter mutants rejected.
- `make arm`: armv5te build with `sl_coexist.o` in `libslruntime.a`; stack gate OK (worst frame
  920 B, unchanged), libc gate OK; `libslruntime.a` text 105742.
- `python3 tools/coexist_check.py <item1_MAIN_FIRMWARE.bin> runtime/sl_coexist.h`:
  `RESULT: PASS` (11/11 facts, 19/19 controls rejected).
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1), arm-none-eabi-gcc 13.2.1 20231009,
  qemu-arm. Hashes: `sl_coexist.c` `d6e48322…1483`, `sl_coexist.h` `4ac32836…b03f`,
  `test_coexist.c` `b31c3598…08a7`, `controls_coexist.sh` `94f7e120…b130`,
  `coexist_check.py` `5f829912…1d76`; `build/host/test_coexist` `4703f3df…56cc`,
  `build/arm/test_coexist.elf` `83056e26…edee`, `build/arm/libslruntime.a`
  `cfa673df…5c54`.

### Self-review: coexistence architecture (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Priorities, queue depth, watchdog, key path, start-up order, the 0x5C power dispatch (K8/K9), the capture event flag and the shutter poll (K10) are decoded from the 1.0.6 image on every run; display and key codes come from the 30D traces in §2 of the architecture. |
| 2 | Identities and addresses traced | **Pass.** K1–K10 are CreateTask call sites, queue/table literals, event-flag addresses and emulated code paths, each with a one-word negative control. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used; the priority order is the 30D image's, not a family assumption. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** Task CPU costs and the 250 ms power handler are declared placeholders in `test_coexist.c`; only the emulation's own numbers are measured. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only; nothing written to camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real policy, runtime, GUI model and key decoder; Canon's side is a labelled model and the platform the labelled simulator, so no tag above `[HOST]`/`[EMU]`. Controls: priority 20, deferred power, five policy mutants, 19 firmware-fact mutants. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[SRC]`/`[HOST]`/`[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-27 (the scheduler is a model; costs are placeholders), R-31 (the 0x5C handler's total
duration and nested calls are unmeasured), R-29 (no file interlock, so concurrent storage is
withheld), R-32 (the capture notification hook is an integration point), R-14/R-20 (no MPU
session resume, so concurrent coexistence stays BLOCKED and roadmap U05 with it), R-24 (no
loader, RAM or stack context), R-17 (MENU code unknown).

## Normal-operation memory architecture (2026-12-01, master): offline

Boundaries, allocator interfaces and the resident budget for the EOS 30D in normal
operation (Canon's shooting application running, not the updater). Evidence tags:
`[RE]` for the image facts, `[SRC]` `[HOST]` for the Silver Lantern side. No camera access.

| Claim | How verified | Artifact |
|---|---|---|
| The map from `0x1900` to `0x800000` is contiguous and every range has an owner: image `.data` `[0x1900,0xEEF0)`, `.bss` `[0xEEF0,0x2CE70)`, VxWorks system partition `[0x2CE70,0x180000)`, app-init buffers `[0x180000,0x1C0000)` and `[0x1C0000,0x200000)`, Canon application heap `[0x200000,0x800000)` | `tools/memory_map_check.py` M1-M4, M9: PASS; derived from `kernelInit`/`bzero`/`0xFF8112E4`/`0xFF811158` on every run | `docs/MEMORY_ARCHITECTURE.md` §2, `runtime/sl_30d_memmap.h` |
| The pool end is boot data: `sysMemTop()` = `0x180000` because the boot `.data` words `0x1994`/`0x1998` are 0, so the 128 MB default and `-0x7E80000` cap apply | M1 includes the image word at the `.data` copy source, not just the code | same |
| Canon's application heap is its own allocator (`../Memory/Memory.c`), not VxWorks `malloc`: create `0xFFB17E84`->`0xFFB18174`, allocate `0xFFB17F1C`->`0xFFB18524` (returns 0 when full), free `0xFFB17F38`->`0xFFB186AC` (asserts, lines 0x207/0x210), realloc `0xFFB17EF8`, `AllocateMemory` `0xFFB1E6B0` | M5-M7 decode the thunks, the tail branches and the assert file literal; M8 counts 353/278/10/704 call sites | same §3 |
| The heap is live from init and subdivided (FileCache `0x25800` + `0x15400` sub-heaps via `AllocateMemory`) | M7 decodes `0xFF940250`-`0xFF94028C`; M6 checks `AllocateMemory` allocates through `0xFFB17F1C` | same §3.2 |
| No range is spare: the 8 KB `[0x17E000,0x180000)` reserve is a retired warm-restart `memPoolEnd` patch, documented elsewhere as 64 KB at `[0x170000,0x180000)`; nothing above `0x800000` is attributed | `payload/runtime/boot.c`, `link.ld`, `entry.S`; M9 refuses any gap or header drift | same §3.3, §4 |
| Resident requirement: session 9,664 B; job at `w=3504` 163,800 B (PPM) / 190,848 B (CR2), at `w=3596` 167,856 B / 195,456 B; peak 205,120 B; static bss 5,136 B; worst frame 920 B; text 105,390 B | `test_budget_boundary` in `test_runtime.c` (3596-wide PPM admitted at exactly 177,520 B, refused at 177,519; `sl_cr2src_footprint(3596) = 27,600`); `size -t build/arm/libslruntime.a`; `make arm` stack gate | same §5 |
| The adapter's arena allocator never overlaps live grants and accounts for every byte; with no reserve it grants nothing | `test_30d.c` `test_memory`: range invariant after every operation incl. a 256-step churn, exact fit, slot bound, double/foreign release, no-reserve | same §6.2 |
| A mock-only allocation test would not have caught the overlap defect: the churn test reproduced grants at `[864,1616)` and `[584,1464)` before the fix | the failing control is the churn invariant; `controls_30d.sh` "released grant stays allocated" now trips 270 checks | `runtime/sl_30d.c` `a_arena_init` |

Commands (WSL, `runtime/`):

- `make test`: `test_runtime` 234 passed (224 before), `test_30d` 456 passed (188 before),
  0 failed. `SL_TEST_CR2` unset: the genuine-RAW budget path is skipped.
- `make controls`: 11/11 runtime mutants, 12/12 adapter mutants rejected.
- `make arm`: stack gate OK (worst frame 920 B, limit 1024), libc gate OK,
  `libslruntime.a` text 105390 data 4 bss 5136.
- `python3 tools/memory_map_check.py <item1_MAIN_FIRMWARE.bin> runtime/sl_30d_memmap.h`:
  `RESULT: PASS (9/9 facts, 17/17 controls rejected)`.
- Toolchain: `cc` 13.3.0 (Ubuntu 24.04), `arm-none-eabi-gcc` 13.2.1, capstone 5.0.7.
- Hashes: `sl_30d_memmap.h` `f4ed3b46...2090`, `memory_map_check.py` `7cabd714...7fd3`,
  `MEMORY_ARCHITECTURE.md` `0695e8ce...b570`, `sl_30d.c` `7a924fd5...6f7b`,
  `sl_30d.h` `8b3b1b2e...c6ec`, `test_30d.c` `2375fe40...89b5`,
  `test_runtime.c` `b35f7257...a6c9`, `build/host/test_30d` `42802595...f2fd`,
  `build/host/test_runtime` `402d481e...7475`, `build/arm/libslruntime.a`
  `647b5a6d...0270` (unchanged: the adapter is outside the lib).

### Self-review: normal-operation memory architecture (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every range is an instruction decode or a `.data` word in the 1.0.6 image, re-derived per run; the "pool leftover"/"6 MB free" assumptions are explicitly refused. |
| 2 | Identities and addresses traced | **Pass.** 9 facts, 17 one-word controls; the header is checked against the image, so a stale constant fails the tool. |
| 3 | Related-model carry-over labelled | **Pass, labelled.** VxWorks 5.5.1 is the ROM's own version string; the sentence about what the system partition holds is VxWorks semantics, marked as such and not presented as a 30D trace. No sibling-body value is used. |
| 4 | Performance estimates measured or labelled | **Pass.** Byte counts are measured (`sizeof`, host run, ARM `size`); stack depth is labelled unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Read-only image analysis, host and ARM tests; nothing written to camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real ROM bytes, real adapter, real runtime and contract; the emulated platform is labelled, so no tag above `[RE]`/`[SRC]`/`[HOST]`. The churn test found a real defect, which shows it is not vacuous. |
| 7 | Evidence tags | **Pass.** `[RE]` `[SRC]` `[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-28 (no granted region; Canon heap occupancy unmeasured), R-24 (no loader context; RAM,
code and stack unmeasured on hardware), R-16 (stack depth).

## CF filesystem adapter for normal-operation Canon FIO (2026-12-01): offline

Method and scope: `runtime/sl_fio.c` implements the v0.2 file calls over the Canon FIO wrapper
shape that exists in the 30D main firmware (`[RE]`, `docs/CF_READONLY_ACCESS.md` S2.1) and is
wired into `runtime/sl_30d.c` as an optional service (absent = the updater context, storage
still disabled). `runtime/sl_cf_emu.c` is the emulated CF volume used as the service body.
Design, per-fact sources and open questions: `docs/PLATFORM_ADAPTER_CF.md`, `RESEARCH.md` S4i.
No camera access, no firmware change, no deployment, no card write. Everything below is
`[RE]`, `[SRC]` or `[HOST]`.

| Claim | How verified | Tag |
|---|---|---|
| The contract file calls map onto the eight evidenced FIO wrappers, with a 32-bit positional read implemented as lseek + read + lseek-back and no invented sync | `runtime/test_cf` file-adapter sections; `file_sync` returns `SL_ERR_UNSUPPORTED` and `SL_CAP_FILE_SYNC` stays clear | `[RE]` `[SRC]` `[HOST]` |
| An SL name can never address a Canon card file: names are flat, `/` `\` `:` and a leading `.` are refused before the service call, a bare `A:/` root is refused at init, and SL names map under `A:/SL/` | scope test: a Canon file at `A:/IMG_0001.JPG` is invisible to SL, traversal attempts are `SL_ERR_INVALID_ARG` with zero service calls, and SL create/remove leave the Canon bytes unchanged; mutants "SL prefix dropped" and "leading-dot name accepted" rejected | `[SRC]` `[HOST]` |
| Handles are owned: one Canon fd per SL handle, close releases, a second close is invalid, the handle budget refuses with `SL_ERR_BUSY`, and shutdown refuses while a handle is live | handle/ownership tests and the 30D shutdown check; mutants "close does not release", "shutdown ignores live handles" and "30D shutdown ignores open files" rejected | `[SRC]` `[HOST]` |
| Read/write are bounded to 4 KB per call with short reads/writes legal; read_at preserves the sequential position and refuses offsets beyond 32 bits before any seek | big-file read loop, short-write loop, read_at at 0/5000/4090/EOF/past EOF, position checks after success and after a failed read; mutants "per-call bound dropped", "read_at leaves the position moved", "read_at ignores its offset" rejected | `[SRC]` `[HOST]` |
| Errors are deterministic: missing file, full card, media failure mid-write, bad block and card removal each return the contract status, and a partial write reports the bytes that landed | error tests; mutants "service errors reported as success", "failed write hides the landed bytes" and "exists reports every name present" rejected | `[SRC]` `[HOST]` |
| Capability reporting is exact: file read/write/seek/read-at, `FS_MOUNTED`, `FIO_AVAILABLE`, `WRITE_SAFE`, `max_path_bytes = 32` with a mounted card; no file capability and `storage_flags = 0` with no card; the updater context still says `UPDATER_CONTEXT` and makes no call | `test_cf` adapter section; mutants "filesystem claimed without a mounted card", "filesystem mounted with no card", "updater context reported with a filesystem" and "sync advertised" rejected | `[SRC]` `[HOST]` |
| Configuration persistence works through the card with the dual-slot protocol: first save, reload and GUI reflection, torn write in the non-live slot, and the newer sequence winning | config section: `SLCFG.A` parsed and checked, a 10-byte `SLCFG.B` left by a failed write, the old slot still loaded, then `SLCFG.B` sequence 2 loaded | `[SRC]` `[HOST]` |
| Develop jobs run over the card and never overwrite: PPM input, profile from the card, JPEG output, partial-output removal on I/O failure, missing input reported | develop section; `SL_ERR_EXISTS` on a second write to the same output | `[SRC]` `[HOST]` |
| Genuine 30D RAW decoding reads through the card in 4 KB windows, row 0 equals the engine's stdio pipeline, and positional reads do not disturb decoding | `SL_TEST_CR2=<private 30D CR2>`: probe, arena, rows 0-7, row-0 equality, `max_chunk <= 4096`, continued decode after a `file_read_at` | `[RE]` `[SRC]` `[HOST]` |

Commands (WSL, `runtime/`, from a clean export of the tree):

- `make test`: `test_runtime` 224, `test_30d` 188, `test_cf` 272 passed, 0 failed.
- `SL_TEST_CR2=<30D .CR2> ./build/host/test_cf`: 297 passed, 0 failed (25 extra RAW checks).
- `make controls`: 11/11 runtime mutants, 12/12 30D adapter mutants and 18/18 file-adapter
  mutants rejected.
- `make arm`: armv5te soft-float; stack gate OK (worst frame 920 B; `sl_fio.c` worst frame
  80 B), libc gate OK (`sl_fio.o` needs only `memcpy`/`memset`/`strlen`/`sl_*`);
  `libslruntime.a` text 108310, data 4, bss 5136; `runtime_demo.elf` text 156236, data 2016,
  bss 237924.
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1 20231009.
  Hashes from the clean export: `build/host/test_cf` `d7d0a9bc...57e5c7`;
  `build/arm/libslruntime.a` `3d73c9d4...81a10d`; `build/arm/sl_fio.o` `762d7986...12c1adf`;
  `build/arm/runtime_demo.elf` `a3a88940...047b6c`; sources `sl_fio.c` `82260234...c9f1be0`,
  `sl_fio.h` `ec3cb324...f86f`, `sl_cf_emu.c` `5731e5f8...9f59a`, `sl_cf_emu.h`
  `41411b3d...afafc`, `sl_30d.c` `2c1f3f8c...999a1`, `sl_30d.h` `dae3ec1f...7c847`,
  `test_cf.c` `ac148898...46e05`, `controls_cf.sh` `7ccc0fe8...58fec5`.
- The RAW check used private fixture `IMG_8676.CR2` (git-ignored); tests pass without it.

### Self-review: CF adapter (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** FIO call shape, return conventions, `A:/` paths and the no-lock rule are 30D 1.0.6 `[RE]`; the updater's missing filesystem stays `[RE]`. No family inference. |
| 2 | Identities and addresses traced | **Pass.** No new address; the wrappers are those in `RESEARCH.md` S4b'/S4g and `docs/CF_READONLY_ACCESS.md`. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** No throughput claim; 4 KB per call and 32-bit offsets are documented design limits, and the emulated card's speed is not presented as a measurement. |
| 5 | Reversibility / brick safety | **Pass.** Host only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour, not only mocks | **Pass, scoped.** Real runtime, GUI, config, profile, JPEG and RAW decoder over an emulated card and a modelled service status; the card and the status channel are labelled, so no tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-23 (no normal-operation SL context; the updater still has no filesystem), R-30 (the
service status derivation, the `A:/SL/` root provisioning, catFs case/length rules and
Canon-side locking are untraced), R-24 (a full RAW job still exceeds the unmeasured RAM
budget).

## Storage arbitration against Canon's capture path (2026-12-01): offline

Method and scope: `docs/COEXISTENCE_ARCHITECTURE.md` (audited 2026-12-01, `a2844df`) found
that `SRec_Cf` (priority 25) shares no file-level lock with a guest, so that policy clears
every file capability and refuses every file entry point (R-29). The CF adapter added at the
same base (`runtime/sl_fio.c`) therefore coexisted with the policy but had no answer to a
concurrent writer. `runtime/sl_store.c` is that answer on the SL side: a capture signal stops
every card call, SL's writes are copied whole into a 4 KB queue and drained in order, and
shutdown refuses while Canon records, while bytes are queued or while a handle is live. It is
wired into `runtime/sl_30d.c` (`sl_30d_capture_signal`) and tested in simulation only.
Design and the boundaries of the claim: `docs/PLATFORM_ADAPTER_CF.md` S3.4, S4, S5. No camera
access, no firmware change, no deployment, no card write. Everything below is `[SRC]`,
`[HOST]` or (for the ARM run) `[EMU]`.

| Claim | How verified | Tag |
|---|---|---|
| While the capture signal is set, the adapter makes no card call at all: writes are queued whole (up to 4 KB) and every read, positional read, existence check, remove, open, close and sync is `SL_ERR_BUSY` | arbitration tests: the emulated card refuses and counts every call while it "records", and every counter is unchanged after the blocked operations; mutants "deferred write ignores the handle direction", "queue overflow reported as accepted", "deferred write drops the per-call bound", "drain writes while Canon records" rejected | `[SRC]` `[HOST]` |
| The queue is bounded and atomic per write: one full 4 KB write fits, a second is refused with 0 bytes accepted, and a deferred write keeps the adapter's 4 KB per-call bound | queue tests (pending bytes stay 4096, `*out_written` 0 on refusal, 6000-byte write accepted as 4096); mutant "deferred write drops the per-call bound" rejected | `[SRC]` `[HOST]` |
| Order and position are preserved: queued bytes land in the order accepted, every entry point drains first, and a shot that starts mid-drain stops it between service calls with the remainder still queued | ordering test (1000 + 3000 bytes read back byte-exact), implicit-drain test (`drains == 3`), mid-drain interruption test (1 KB landed, 1 KB queued, `SL_ERR_BUSY`, then complete); mutants "queued bytes skipped by the next call" and "drain writes while Canon records" rejected | `[SRC]` `[HOST]` |
| Failures are explicit and loss is never silent: a removed card keeps the queue, `sl_store_shutdown` returns `SL_ERR_IO`, `sl_store_abandon` reports the discarded bytes, and a handle with queued bytes cannot be closed | failure test; mutants "shutdown ignores buffered bytes" and "shutdown while Canon records" rejected | `[SRC]` `[HOST]` |
| Ownership: a deferred write must come from a live write handle, a second close is invalid, the live count matches the card's open handles, and shutdown refuses while a handle is owned | ownership test; mutant "deferred write ignores the handle direction" rejected | `[SRC]` `[HOST]` |
| Unavailable services stay unavailable: the arbiter refuses to start over a stopped file adapter, returns `SL_ERR_UNSUPPORTED` before init and after shutdown, and the adapter's capture signal is a no-op with no card (no store exists, no card call) | lifecycle and adapter tests | `[SRC]` `[HOST]` |
| Unsupported hardware capabilities stay disabled: with a mounted card the adapter still advertises no sync, no atomic rename, no Live View, preview, RAW capture, exposure or timing, and `max_path_bytes` stays 32 | capability assertions in `test_adapter_capture`; mutants "sync advertised without a sync call" and "capture signal ignored by the adapter" rejected | `[SRC]` `[HOST]` |
| The guest policy is unchanged: concurrent storage stays withheld and the runtime makes zero file calls | `make coexist` V9/V10 (`cx.storage_refused == 0 && sim.file_calls == 0`, no `SLCFG.*` created), `make coexist-controls` rejects the storage-gate mutant | `[SRC]` `[HOST]` `[EMU]` |

Commands (WSL, `runtime/`, from a clean copy of the tree):

- `make test`: `test_runtime` 224, `test_30d` 188, `test_cf` 396 passed, 0 failed. The 124 new
  checks are the arbitration sections; the 272 adapter checks from the previous entry are
  unchanged and still pass.
- `make controls`: 11/11 runtime, 12/12 30D adapter and 26/26 file-adapter mutants rejected
  (8 new arbitration controls, all rejected).
- `make arm`: stack gate OK (worst frame 920 B, the GUI detail screen; `sl_store.c` 56 B),
  libc gate OK (`sl_store.o` needs only `memcpy`/`memmove`/`memset`). Text below.
- `make coexist` 37 checks and `make coexist-controls` 5/5 mutants rejected; `make
  coexist-arm-run` under `qemu-arm` gives identical results.
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1 20231009.
  Hashes from the clean copy: `build/host/test_cf` `1b5cf1ad...f52bc8`;
  `build/arm/libslruntime.a` `77770fc6...0e16a5`; `build/arm/sl_store.o` `1ca0066c...a18074`;
  `build/arm/runtime_demo.elf` `a3a88940...047b6c` (unchanged: the demo links no adapter path);
  sources `sl_store.c` `05839a5c...b9071`, `sl_store.h` `bba885d7...35db8`, `sl_30d.c`
  `b8d67d23...def11`, `sl_30d.h` `9b9518ef...43e3c`, `sl_cf_emu.c` `5194ce7f...405b34`,
  `sl_cf_emu.h` `bd5b6a39...249e8`, `test_cf.c` `d040d79d...29d6f`, `controls_cf.sh`
  `63be2d38...9f746`.

### Self-review: storage arbitration (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The card call shape and the no-lock rule are 30D 1.0.6 `[RE]` from the previous entry; the capture priority (25, `SRec_Cf`) and the absence of a shared lock are the audited `[RE]` facts behind R-29. The arbitration signal is *labelled* an integration point, not a 30D facility (R-32). |
| 2 | Identities and addresses traced | **Pass.** No new address. The only new behaviour is SL-side queueing over the already-evidenced wrappers. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** The 4 KB queue and 4 KB per-call bound are design limits, not measurements; no throughput or timing claim is made. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only; the card is emulated host memory. Nothing is written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour, not only mocks | **Pass, scoped.** The real arbiter, real file adapter, real 30D adapter and real runtime over an emulated card whose "recording" mode refuses and counts calls, so a bypass cannot be silently served. The card is a labelled model: no tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-29 (the arbiter binds SL, not Canon: no file/card interlock is evidenced, so the guest
policy still withholds storage), R-32 (the capture hook is an integration point), R-35 (up to
4 KB of buffered writes can be lost at a power cut; the window is bounded but unmeasured), R-30
(status derivation and root provisioning untraced), R-23 (no normal-operation SL context).

Open: R-27 (the scheduler is a model; costs are placeholders), R-31 (the 0x5C handler's total
duration and nested calls are unmeasured), R-29 (no file interlock, so concurrent storage is
withheld), R-32 (the capture notification hook is an integration point), R-14/R-20 (no MPU
session resume, so concurrent coexistence stays BLOCKED and roadmap U05 with it), R-24 (no
loader, RAM or stack context), R-17 (MENU code unknown).

## Normal-operation GUI services (2026-12-01)

**Question.** When Canon's application is running normally, what display context exists,
how long does it live, what does a 4-bit pixel mean, and what must a guest do to draw
without owning the screen?

**Evidence base.** Canon's 1.0.6 `MAIN_FIRMWARE` (ROM `0xFF810000`), 3,499,456 B,
SHA-256 `0eb3bf7f…88e3`. The GUI core is the flasher's code linked into the application;
the application globals are different: magic `*0x5C18`, flag `*0x5C2C`, ctx `*0x5C34`,
window `*0x5C58`, GUI task `*0x5C5C`, colour magic `*0x5C78`. `gui_redraw 0xFF9309BC`
publishes window/task, clips to the dirty rect, calls `win->draw` at `win+0x20`, then
clears both globals to 7 and restores the clip. `box_fill 0xFF9303A4` returns `0xD` outside
that context. The 4-bit pixel is an index into a live 16-entry palette (`colour&0xF`,
`0x1B908`), programmed as YUV or RGB by `0xFFA1173C` / `0xFFA119B0`, not a luma level.
Full trace: `docs/handover/NATIVE_GUI_NORMAL.md`.

| Claim | Evidence | Tag |
|---|---|---|
| The normal-operation draw context is published only around the window callback and cleared to 7 after it | `gui_redraw` E1: callback got window-local `(10,10,50,15)`, globals were window/0x99 during it and 7/7 after, clip restored | `[RE]` `[EMU]` |
| A guarded primitive refuses after the callback with `0xD` and draws nothing | E2; restoring the two globals makes the identical call draw (paired control) | `[RE]` `[EMU]` |
| `box_fill` translates window-local coordinates and checks task + window | E3: `(3,4)` in window `(20,10)` reached the low fill as `(23,14)`; wrong task/window each returned `0xD` | `[RE]` `[EMU]` |
| The raw fast fill is packed 4bpp, row pitch `stride>>1`, even=low/odd=high, RMW at edges | E5/E6: geometry, stride mutation, `0x35`/`0xA1` nibble preservation | `[RE]` `[EMU]` |
| The nibble selects a palette entry, not a luminance | E7: entry 5 vs 3 produced different paths; the uniform-table control removed the difference | `[RE]` `[EMU]` |
| The palette is 16 × 4 B, YUV/RGB, converted with BT.601 | E9/E10: black/white/red/green/blue round-trip within ±3; the forced-U control makes E10 fail | `[RE]` `[EMU]` |
| A raw fast fill does not clip and faults past the buffer | E8: in-bounds write passes, `y=100` on a one-page mapping faults, same call on a 64 KB mapping passes | `[RE]` `[EMU]` |
| The adapter clips to the window, re-checks ownership per row, refuses on loss, and leaves stock restoration to Canon | `test_30d`: clipping, fully-clipped, edge, loss after 2 rows, take-display, stock redraw byte-for-byte, each with a control | `[SRC]` `[HOST]` |
| The adapter reports the live palette and maps RGB to the nearest entry | `test_display_palette`: red/green/blue/white select entries 1–4; grey-ramp control moves red to 4 | `[SRC]` `[HOST]` |

**Commands and results** (WSL, from `runtime/`; Python from the repository root):

- `make test` — `test_runtime: 224 passed, 0 failed`; `test_30d: 234 passed, 0 failed`.
- `make controls` — `controls: 11/11 mutants rejected`; `controls_30d: 15/15 mutants
  rejected` (new: window clipping ignored, per-row ownership not rechecked, live palette
  ignored).
- `make arm` — armv5te soft-float; stack gate OK (worst frame 920 B ≤ 1024), libc gate OK;
  `libslruntime.a` text 105390, data 4, bss 5136; hashes below.
- `make arm-run` — `ARM == host` for both demo JPEGs.
- `make coexist` and `make coexist-arm-run` — PASS, 0 failing checks (unchanged).
- `python3 tools/verify_native_gui.py <item1_MAIN_FIRMWARE.bin>` — **RESULT: PASS (19/19
  checks, 11/11 controls rejected)**.
- `python3 tools/verify_native_display.py <30d106.dec>` — **PASS: 26 checks** (flasher
  regression, unchanged).

**Hashes.** `tools/verify_native_gui.py` `abc7e7f9…dadc`; `runtime/sl_30d.c`
`e8be6029…d062`; `runtime/sl_30d.h` `45856f8d…ecc3`; `runtime/sl_30d_emu.c`
`7a87b44b…4538`; `runtime/sl_30d_emu.h` `0c4401a4…5073`; `runtime/test_30d.c`
`5d1ca296…ea32`; `docs/handover/NATIVE_GUI_NORMAL.md` `0ac6f722…4d5d`;
`build/arm/libslruntime.a` `647b5a6d…0270`; `build/arm/runtime_demo.elf`
`a3a88940…7b6c`. Toolchain: `cc` 13.3.0 (Ubuntu 24.04), `arm-none-eabi-gcc` 13.2.1,
`qemu-arm`; `unicorn` 2.1.4, `capstone` 5.0.7.

### Self-review: normal-operation GUI services (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every address/global is in the 30D 1.0.6 main image; palette conversion and pixel path are real code under Unicorn. |
| 2 | Identities, addresses and meanings traced | **Pass.** Re-derived by `tools/verify_native_gui.py` on each run; one-word mutations fail the matching check. |
| 3 | Related-model carry-over labelled | **Pass.** No other body used; the flasher comparison is the same 30D image and only corroborates the shared GUI core. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** Nearest-entry mapping is per-pixel, with no frame-rate or timing claim. |
| 5 | Reversibility / brick safety | **Pass.** Host/RAM emulation only; no camera, flash, card or NVRAM write. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real main-firmware code and the real adapter/runtime; the emulated window/palette/stock screen is labelled, so no tag above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[SRC]`/`[HOST]`/`[EMU]`; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-26 (the real palette values and on-camera callback/task/stack are unverified), R-24
(no loader or measured RAM), R-27 (preemption/redraw cadence is modelled).

## Integrated 30D adapter, coexistence policy and GUI ownership (2026-12-01): offline

Method and scope: `runtime/test_integrated.c` runs the real `runtime/sl_30d.c` adapter over
the emulated 30D services (`runtime/sl_30d_emu.c`), the real coexistence policy
(`runtime/sl_coexist.c`) and the real GUI ownership model (`gui/sl_gui_coexist.c`) over one
`sl_gui_display_t` authority (`gui/sl_gui_display.c`). A small in-memory file service is grafted
onto the capability layer, labelled SIMULATED, to prove the policy withholds storage even when
the layer below could serve it (R-29): no file is opened, written or read in concurrent mode.
The adapter's own capability report stays honest, and persistence over a real mounted
filesystem is covered separately by `test_cf` for a sequential context.
`runtime/controls_integrated.sh` mutates each guard. Design and per-check detail:
`docs/INTEGRATION_30D_COEXIST_GUI.md`. No camera access, no firmware change, no deployment, no
write of any kind. Everything below is `[SRC]`/`[HOST]`.

| Claim | How verified | Tag |
|---|---|---|
| Display ownership is one stored value shared by the policy and the GUI model; a repeated grant is a no-op and is not counted | `test_integrated` authority/wiring checks; 64 sessions produce exactly 128 authority changes; mutants "duplicate authority grant counted" and "authority accepts NONE" rejected | `[SRC]` `[HOST]` |
| Canon can revoke the display between two rows: SL writes exactly N rows, the lock is released, no adapter call follows, the session closes and releases memory | `test_integrated` asynchronous-revocation and mid-frame-shutter checks (N = 20 and N = 10); display begin/end paired, lock depth 0, `bad_draws == 0` | `[SRC]` `[HOST]` |
| The per-row gate refuses on the authority alone, before the policy reconciles | after a bare `sl_gui_coexist_revoke`, policy state is still `FOREGROUND`; a direct present returns `SL_ERR_BUSY` and the adapter is not called; the next pass closes the session with no step error | `[SRC]` `[HOST]` |
| A shutter key passes and returns the screen without fabricating a capture; a `SHOOT_BEGIN` notification from Canon's capture path yields; entry is refused busy; `SHOOT_END` leaves the LCD with Canon | policy-only half press (authority returns to STOCK with no routed stock handler), routed full press, `SHOOT_BEGIN`/`SHOOT_END`, steps/presents unchanged while shooting, `SL_GUI_COEX_BUSY`; mutants "shutter key fabricates a capture", "shutter key keeps the display" and "shutter begin keeps the display" rejected | `[SRC]` `[HOST]` |
| Storage is withheld: the grafted filesystem is stripped from the capability set and every file entry point refuses, including at power-off with a dirty configuration | capability check through the policy, `opens == 0`, `writes == 0`, no `SLCFG.*`, power-off drops the pending setting without a write; mutants "storage gate removed" (policy control) rejected | `[SRC]` `[HOST]` |
| Cleanup holds after exit, revocation, display fault and power-off | `clean()` (grants, used, runtime, open files, lock depth/errors, begin==end) after each path; mutants "power-off keeps the display", "no reconcile before the step", "session survives a revoked display" rejected | `[SRC]` `[HOST]` |
| 64 repeated sessions do not grow grants, session memory, locks, file handles or authority transitions | 64 enter/step/change/exit cycles; `sessions/entries == 64`, `forced_exits == 0`, constant `high_water`/session bytes, card probe once, no file opened | `[SRC]` `[HOST]` |
| The GUI model's own render path is gated by the same authority | after revocation `sl_gui_coexist_render_rgb` returns 0 and leaves the buffer untouched; mutant "GUI render ignores the authority" rejected | `[SRC]` `[HOST]` |

Commands (WSL, worktree):

- `runtime: make test`: `test_runtime` 234, `test_30d` 502, `test_cf` 272,
  `test_integrated` 1317; 0 failed (consolidated tree; see the consolidation section below).
- `runtime: make coexist`: PASS, 0 failing checks; `make coexist-controls`: 5/5 mutants
  rejected; `make coexist-arm-run`: PASS under `qemu-arm -cpu arm926`.
- `runtime: make controls`: 11/11 runtime + 15/15 30D adapter + 18/18 file adapter +
  12/12 integrated mutants rejected.
- `runtime: make arm`: stack gate OK (<= 1024 B/frame), libc gate OK.
- `gui: make test`: `test_gui` 279, `test_gui_coexist` 661, 0 failed; `make controls`
  14/14 rejected; screenshot parity 23/23.
- Toolchain: `cc` 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1), `arm-none-eabi-gcc` 13.2.1
  20231009, GNU Make 4.3, `qemu-arm`.

### Self-review: integrated 30D coexistence (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new hardware assumption. Display/input/memory are the existing 30D adapter facts; the body is an explicitly labelled emulator and the storage graft is labelled. |
| 2 | Identities and addresses traced | **Pass.** None added; the policy constants are the existing `[RE]` facts checked by `tools/coexist_check.py`. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used. |
| 4 | Performance estimates measured or labelled | **Pass.** No timing claim; the scheduler costs remain the existing placeholders. |
| 5 | Reversibility / brick safety | **Pass.** Host only; no camera, flash, bootflag, NVRAM or card write. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real adapter, policy, GUI model, runtime and authority; the 30D body, Canon side and storage are labelled models. Twelve integrated mutants demonstrate the guards. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-33 (the integrated storage and Canon side are models, and the shared authority's
two-context ordering is fail-safe rather than atomic), R-29 (concurrent storage is withheld, so
persistence is not claimed here), R-23 (no camera storage), R-24 (no loader/RAM/stack context),
R-26 (palette and callback lifetime), R-27 (scheduler model), R-14/R-20 (no MPU session resume;
concurrent coexistence stays BLOCKED), R-17 (MENU code unknown).

## Normal-operation 30D input interface (2026-12-01, research/30d-normal-input-4f2a): offline

Method and scope: `tools/normal_input_check.py` re-derives the normal-operation MPU key path
from Canon's 1.0.6 `MAIN_FIRMWARE` and runs the real callback, type-2 dispatch, GUI event
handler and command handler under Unicorn; `runtime/sl_input_30d.[ch]` encodes the class map;
`runtime/test_input_30d.c` drives the real coexist policy and GUI model from raw classes. No
camera access, no firmware change, no deployment, no write of any kind. Everything below is
`[RE]`, `[SRC]`, `[HOST]` and `[EMU]`.

| Claim | How verified | Tag |
|---|---|---|
| Normal-operation keys reach MainCtrl as `{2, class, param}` through callback `0xFF81DA68`, ring `0xFA20`, `MainMessQueue` `*0x2AF20`, type 2 -> `0xFF823010` -> `0xFF822E84` -> `0xFF81B8A4` | `tools/normal_input_check.py` F1, re-derived from the image each run | `[RE]` |
| The GUI key map, event table and command handler are the ones the map claims, including the `0xA3` 10-entry table, dial sign, event 4/6/0x0A/2 commands and the MENU/INFO/PLAY mode strings | F2/F3/F4, eight groups; 7/7 one-word controls rejected | `[RE]` `[EMU]` |
| Every class `0xA0..0xBF` and the dial edge parameters produce Canon's measured events through the real callback and type-2 dispatch; the guarded `0xA5`/`0xB0` branches are tested on the handler | E1: 64 class/parameter cases; E2: four guarded cases; RESULT: PASS | `[EMU]` |
| Events map to the expected GUI commands, and commands `0x80F`/`0x829`/`0x10000000` request MENU/INFO/PLAY modes | E3: 16 event -> command cases; E4: 6 command -> mode cases; RESULT: PASS | `[EMU]` |
| MENU/INFO/PLAY/SET and the dials are classified as navigation or Canon-owned as documented; unproven classes are never taken | `runtime/sl_input_30d.c`; `make normal-input` checks every class and the dial edges | `[SRC]` `[HOST]` |
| With SL in `FOREGROUND`, raw QCD/SET/MENU classes move the custom menu; in `BACKGROUND`, MENU, both dials, INFO, PLAY and unknown classes pass to Canon; the shutter always yields | `runtime/test_input_30d.c` against the real coexist policy and GUI model; `PASS: 0 failing checks` | `[SRC]` `[HOST]` |
| The gated `poll_input_event` accepts a NULL timestamp like the other platform implementations | Defect found by the new test; `runtime/sl_coexist.c` now guards the pointer; full regression below | `[SRC]` `[HOST]` |

Commands (WSL, repository root unless noted):

- `python3 tools/normal_input_check.py <item1_MAIN_FIRMWARE.bin>`: `RESULT: PASS` — F1–F4 and
  E1–E4 ok, 7/7 controls rejected. The 64 class cases are groups E1; total emulated cases are
  64 + 4 + 16 + 6.
- `cd runtime && make normal-input`: `PASS: 0 failing checks`.
- `cd runtime && make test`: `test_runtime: 224 passed, 0 failed`; `test_30d: 188 passed,
  0 failed`; `test_input_30d: PASS`. (Genuine RAW job tests skipped: `SL_TEST_CR2` not set.)
- `cd runtime && make controls`: `controls: 11/11 mutants rejected`; `controls_30d: 12/12
  mutants rejected`.
- `cd runtime && make coexist`: `PASS: 0 failing checks` (26 checks). `make coexist-arm-run`:
  `PASS: 0 failing checks` under `qemu-arm -cpu arm926`.
- `cd runtime && make arm`: stack budget OK (worst frame 920 B, unchanged), libc gate OK;
  `libslruntime.a` text 105734, data 4, bss 5136; `runtime_demo.elf` text 156236.
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1), arm-none-eabi-gcc 13.2.1 20231009,
  qemu-arm, Python 3, capstone 5.0.7, unicorn 2.1.4.

Hashes (SHA-256, full):

```
7e9b510fd518d9afab98aa4e0a4239d65464ddb00093f208e9e36157775d6b96  runtime/sl_input_30d.c
a5c7fde9d47b291fe0bbbd3d77c1918bd16c97dba63179e834f6b082fefc8428  runtime/sl_input_30d.h
0112d25879212782d70d87ddfc43726f92c6be0bc6462ea0692f0419fd39d91a  runtime/test_input_30d.c
5611ddb08a8a928ca72d6ce95911b195cb3d3d8b1ab2478ccd58821f1f3a6a52  runtime/sl_coexist.c
53528c9a00a416bfa8f7511595366bf7d0c33932e2d5c4e46720c5d615bd5738  tools/normal_input_check.py
6e163ac07b1b18b8a891db43ef4e3a35828bd60c3e1e569961413e09fed27e2f  build/host/test_input_30d
fc618c844bac5e861550895225bccfd73541ab8a3a640103dbed815eb31bb97c  build/arm/libslruntime.a
a3a88940ca51de66c1740b4960e99e90af647160cc0cfd0358269e9b75047b6c  build/arm/runtime_demo.elf
bdb1b9485dc13aa16de7d69e74be470dc0aec8f45687e4fc74615dbe34c9374a  build/arm/test_coexist.elf
```

### Self-review: normal-operation input (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass with scope.** Every address is from the 30D 1.0.6 image; the only hardware input results are the updater QCD/SET runs (`docs/SL_INPUT.md` §6, §11). Normal-operation names are labelled `[RE]`; no family assumption is used. |
| 2 | Identities and addresses traced | **Pass.** `tools/normal_input_check.py` re-derives the callback, ring, queue, class switch, GUI table, event table, command handler and mode strings on every run, with one-word controls. |
| 3 | Related-model carry-over labelled | **Pass.** No other body is used. |
| 4 | Performance estimates measured or labelled | **Pass.** No performance claim; the new module adds one frame-free switch. |
| 5 | Reversibility / brick safety | **Pass.** Host and Unicorn only; nothing written to camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real Canon code under Unicorn; real policy and GUI model. The Canon side of the host test is a labelled model, so no tag above `[HOST]`/`[EMU]`. The seven mutable-table controls prove the checks can fail. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[EMU]`/`[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-34 (names are `[RE]`, not recorded; a normal-operation key log is the next
hardware step), R-17 (MENU still unknown in the updater), R-14/R-20 (concurrent coexistence
and any MPU experiment remain blocked), R-24 (no loader or RAM/stack context).

## Normal-startup loader evidence (2026-12-01)

Method and scope: `tools/loader_check.py` re-derives every fact below from Canon's decrypted
1.0.6 `MAIN_FIRMWARE` item. Positive run plus one mutation control per fact that can be
mutated, and one logic control for the branch arithmetic. No camera access, no firmware
change, no deployment, no write of any kind. Input sha256 `0eb3bf7f…88e3`. Details:
`docs/LOADER_MECHANISMS_30D.md`.

| Claim | How verified | Tag |
|---|---|---|
| Cold entry: `0xFF810000` `mov r0,#2` -> `0xFF810054`; `0xFF810074` `ldr pc,=0xFF81008C` | L1, word checks; control changes the entry word | `[RE]` |
| `usrInit 0xFF810B6C` starts `usrRoot 0xFF810A10` (0x4000 stack) through `kernelInit 0xFFB3B104` at `0xFF810C28` | L2, literal at `0xFF810C60`; control changes the literal | `[RE]` |
| `usrRoot` -> `0xFF8104B0` (`0xFF810B40`) -> tail branch `0xFF8112E4` | L3, branch-target arithmetic; control covers the enclosing path | `[RE]` |
| The heap `[0x200000,0x800000)` is initialised before the first task | L4 (`mov r1,#0x800000`, `mov r0,#0x200000`, `bl 0xFFB17E84`); control changes the base | `[RE]` |
| `CreateTask("Startup", prio 25, stack 0x2000, entry 0xFF810F9C)` at `0xFF811328` | L5 + L6, exact words and pool literals; controls change the call target and the name | `[RE]` |
| `Startup` installs flash at `0xF8000000`, then creates `ShootMain` and `MainCtrl` | L7 (`0xFF810FB8` -> `0xFFB28A5C`, `0xFF81109C` -> `0xFF811460`, `0xFF8110A8` -> `0xFF81B308`); control changes the flash base | `[RE]` |
| No VxWorks shell task: no `tShell`/`usrShell`/`cmdExec`/`Shell`/`shell`/`spawn` string | L8, full-image string scan; control injects `tShell` | `[RE]` |
| CP15 c9 lockdown exists only in the uncalled warm-reset block `0xFF81017C` (two MCRs, `0x40000006`, no caller, no literal) | L9, opcode scan + exact sequence + reference scan; control injects a c9 word | `[RE]` |
| A `bl` at `0xFF811328` reaches `0x00800000` (delta `0x00FEECD0`) by the 32-bit wrap; `0x02000000` is unreachable | L10; logic control accepts the wrap and rejects `0x02000000` | `[RE]` |
| Only `EnableBootDisk`/`DisableBootDisk` build `0xF8000004`; a third immediate site builds `0xFF810004`; the literal `0xF8000004` appears nowhere | L11, L12; control adds a fourth immediate site | `[RE]` |
| The boot glue `0xFFB4301C` -> `0xFF810408` can continue at `0xFF810004` or `0x00810000`, selected by the ROM-header words at `0x00810000`/`+8`; nothing in the image writes them | L13, exact words + unique shift site; control changes the shift | `[RE]` |

Results, WSL Python 3.12.3, 2026-12-01:

- `positive: PASS`, L1-L13.
- 12/12 mutation controls rejected, each tripping exactly its target (create target, task
  name, heap base, injected `tShell`, injected c9 word, flash base, extra flag immediate,
  `usrRoot` literal, `Startup` entry word, `0x00810000` shift, and the `0xF8000000`+4 flag
  alias in both the `add #4` and `ldr [#4]` forms).
- Branch logic control passes both sides.

### Self-review: normal-startup loader evidence (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** L1-L13 are read from the 1.0.6 image. The `AUTOEXEC.BIN` base, the bootloader's behaviour and the MPU's state on a flagged boot stay labelled unknown. |
| 2 | Identities and addresses traced | **Pass.** Every address is asserted by `loader_check.py`; the branch range is modelled with the 32-bit wrap rather than a signed-only interval. |
| 3 | Related-model carry-over | **Pass.** The 5Dc shell hijack and the `0x00800000` resident base are explicitly sibling templates; no 5Dc address is used as a 30D value. |
| 4 | Performance estimates | **None.** The priority/queue note is a scheduling statement, not a measurement. |
| 5 | Reversibility / brick safety | **Pass.** No flash, NVRAM, bootflag or camera write; only a read-only dump is proposed, behind M1. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** Checks run on Canon's real decrypted image; no mock is validated. |
| 7 | Evidence tags | **Pass.** `[RE]` only for image facts; the route-B design consequence is labelled a hypothesis. |

Open: R-21 (no evidenced instruction-side install path), B-R1/B-R3 (bootloader and per-body
backup), H-6 (`AUTOEXEC.BIN` base), H-7 (MPU state on a flagged boot), M4 authorisation before
any write.

## Consolidated platform branches (2026-12-01): integration milestone

Branch `integration/platform-consolidate-9f21`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/platform-consolidate-9f21`, based on `604b605`.
Branches consolidated (each replaced by its merge commit on this branch):

| Branch tip | Topic |
|---|---|
| `ecb33d7` | 30D normal-operation memory map and allocator interfaces |
| `86d3465` | normal-operation display context, palette and window ownership |
| `c9b5238` | CF filesystem adapter over the evidenced FIO interface |
| `a2844df` | coexistence policy audited against 30D firmware paths |
| `743a8a1` | integrated adapter, coexistence policy and GUI ownership |
| `1da0848` | normal-operation 30D key map and menu routing |
| `f9cd5f2` | normal-operation loader mechanisms scoped to evidence |

### What reconciliation changed, and why

| Area | Before | Consolidated |
|---|---|---|
| Display interface | Two incompatible service shapes: `display_begin(ctx, &fb, &stride)`/`display_end(ctx)` on one branch, a `sl_30d_view_t` (window, bounds, stride, live palette, generation) + `display_owned` on another | One shape: the view struct and per-row ownership check. The adapter clips to the window and the policy splits presents per row, so a preempting Canon task stops SL within one row. |
| Pixel meaning | Luma nibble convention (a guess) | Nearest entry in Canon's live 16-entry palette, supplied per draw; no fixed palette is assumed. |
| Allocator | The arena search moved past grants containing the candidate's *start* only, so a request larger than a hole crossed a live grant | The whole `[off, off+want)` range is tested; a too-small hole is skipped. Regression: the 256-step churn invariant. |
| Storage | Disabled everywhere (R-23) vs. served blindly | Adapter serves the eight file calls when a mounted filesystem service is supplied (updater context: none); the concurrent coexistence policy strips every file capability and refuses every entry point, because Canon's `SRec_Cf` shares no file/card lock (R-29). |
| Shutdown | Refused while an arena grant was live | Also refuses while a file handle is live, releases the file adapter only if it owns one, and stays idempotent/inert. |
| Power-off | Deferred to SL's task, which may never run before the cut | `sl_cx_power_off` runs synchronously in Canon's MPU `0x5C` handler (K8/K9), storage-free, releasing the session arena. |
| Shutter key | Fabricated `SHOOT_BEGIN`/`YIELD` | Passes to Canon and returns the screen; capture starts only from a `SHOOT_BEGIN` notification on Canon's `CaptureEventFlag`/SCap path (K10). |
| Display authority | Policy state and GUI model each held an owner | One `sl_gui_display_t` shared by both (`sl_cx_init_with_display`, `sl_gui_coexist_init_with_display`); 128 real transitions produce exactly 128 writes. |
| Tests | Branch-specific expectations for shutter yield and concurrent config persistence | Adapted to the audited behaviour: a shutter key never sets `shooting`; concurrent mode opens no file and writes no `SLCFG.*`. Persistence over a mounted filesystem stays covered by `test_cf` for a sequential context. All branch tests are retained and still assert their original invariants (authority sharing, revocation, cleanup, repeated sessions, key map, scope, ownership, error mapping). |

No unrelated change was made to the shared checkout, and no uncommitted work there was touched.

### Commands and results (WSL, host x86-64; `runtime/` unless noted)

- `make clean && make test`: `test_runtime` **234**, `test_30d` **502**, `test_cf` **272**,
  `test_integrated` **1317**, `test_input_30d` **PASS (0 failing)** — 0 failures.
  `SL_TEST_CR2` unset, so the genuine-RAW and RAW-over-CF paths are skipped.
- `make controls`: **11/11** runtime, **15/15** 30D adapter, **18/18** file adapter,
  **12/12** integrated mutants rejected.
- `make coexist`: **PASS, 0 failing**; `make coexist-controls`: **PASS** (5/5); 
  `make coexist-arm-run`: **PASS** under `qemu-arm -cpu arm926`.
- `make normal-input`: **PASS (0 failing)**.
- `make demo`: **DEMO OK** — both sessions produced identical JPEGs from the persisted profile.
- `make arm`: stack gate OK (worst frame 920 B <= 1024), libc gate OK; `libslruntime.a`
  text **109870**, data 4, bss 5136; `runtime_demo.elf` text 156236.
- `make arm-run`: **ARM == host** for both demo JPEGs.
- `gui: make test`: **279 + 661 passed**, 0 failed; `gui: make controls`: **14/14** rejected;
  `gui: make cross`: **ARM build OK**.
- Firmware-dependent tools (`loader_check.py`, `memory_map_check.py`,
  `normal_input_check.py`, `coexist_check.py`, `verify_native_gui.py`) **SKIP** cleanly here:
  the git-ignored `item1_MAIN_FIRMWARE.bin` is not in this worktree. Their checks were run on
  the source branches (see the sections above); nothing in this consolidation changes their
  inputs. This is a gap in this environment, recorded, not a pass.

Toolchain: `cc` 13.3.0 (Ubuntu 24.04), `arm-none-eabi-gcc` 13.2.1, GNU Make 4.3, `qemu-arm`.

### Source and binary hashes (SHA-256, full)

```
28893d4d78da48bef086663be0b9dd3e69ca632b140948d744d8d9ccbd2f7866  runtime/sl_30d.c
cc30cfe16a1dd4ecd0b8cfa8bebc581703afb4843cabf8e31964f1791f321f85  runtime/sl_30d.h
5a29ef01bbdc0ae0b4144cb53b05d92c3c38a6746958310816014d1c92671854  runtime/sl_fio.c
396a46420e85a6cfa5f8222d4b6a11786129cf2cb455e8fc0ba79ef1ad0862ed  runtime/sl_coexist.c
647ef5d9d3a6c92ce51bdc60e1677225ce09855bb262a87fd291373446bb8d06  runtime/sl_coexist.h
59647f99221834ffa4a4082237ca51953cc23f7ff49e4dcfe18c5e726a943eb5  runtime/sl_input_30d.c
320b0bad4c9fa4545d6cac10a45f524971dc5f5c820b010e21b624bc6e039ec2  runtime/test_30d.c
a0f8f142a08d2094aaf16a69f44045ee5e4fad8bf595d03dd9baf15a22a97242  runtime/test_cf.c
08a677f97c5b10966a773f899a0cc49d35f4bc1dc5100ed376002734a4bee635  runtime/test_integrated.c
c9b1c1d037d0fb8911be34ac79829824f0807595232474ada3f391632e146544  runtime/test_input_30d.c
3b9941e2138c3f2cf2603357a0d896a0262bd236c97316a5f197d9a1c41b5d01  runtime/Makefile
e7b78a57fc12ffd196d9d1756129a677b8c3b33e5c7b0466d7340f54c613fd8d  gui/sl_gui_display.c
8b94ebc6834bb6f47c324542aabc4bd02b878f1849dca076e8ab3cf8063aff50  build/host/test_runtime
7d46e8f34cac4dc13e7fb75d3edf1945822101dcaa435b5d8bc910ad12577e8b  build/host/test_30d
adda625c3749b05e543650f45de8fa4b0db9a017987c43ac2c23c73ea1f72e1d  build/host/test_cf
fc95e9281c058cca2a8fee6be9a38ab8f5996d79caa598a725e0597aea8ed8dc  build/host/test_integrated
b76cdc65a5b90ac54575147dd5829853491f549e8abee15772f1806c1885035d  build/arm/libslruntime.a
```

Rebuild with `make clean && make test && make controls && make arm` to reproduce.

### Self-review: consolidated platform branches (AGENTS.md checklist)

Lead self-review; no subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Every 30D constant used by the merged code is from the 1.0.6 image, re-derived by the branch tools: `coexist_check.py` (K1–K10), `memory_map_check.py` (M1–M9), `normal_input_check.py` (F1–F4/E1–E4), `verify_native_gui.py` (E1–E10). No family or sibling value was introduced by the merge. |
| 2 | Function identities, addresses and register meanings traced | **Pass.** The merge adds no address. It joins traces already recorded in `RESEARCH.md` §4g–§4l and re-checked by the tools above. |
| 3 | Related-model carry-over labelled | **Pass.** The only sibling references are the 5Dc loader templates, explicitly labelled in `docs/LOADER_MECHANISMS_30D.md`; the 30D hook site is the 30D's own `CreateTask`. |
| 4 | Performance estimates measured or labelled | **Pass.** Frame/stack numbers are the measured stack gate; task CPU costs and the 250 ms power handler remain declared placeholders in `test_coexist.c`. |
| 5 | Reversibility / brick safety | **Pass.** Host and `qemu-arm` only; no firmware, bootflag, NVRAM, card or camera write. The loader findings are read-only and stay behind B-R1/B-R3 and M4. |
| 6 | Tests exercise real behaviour, not only mocks | **Pass, scoped.** Real adapter, policy, runtime, GUI model, config/profile/JPEG/RAW code and the hardware-tested key decoder run against labelled emulated services and a labelled Canon model, so no tag above `[HOST]`/`[EMU]`. Negative controls exist for every merged guard; two real defects surfaced while merging (a shutter test that assumed the withdrawn key-capture path, and a capability check that read the base platform instead of the policy) and both were fixed in the tests, not masked. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[SRC]`/`[HOST]`/`[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open after consolidation: R-23 (no storage in a proven SL context), R-24/R-28 (no loader and no
granted memory), R-26 (palette values and callback lifetime on hardware), R-27/R-31/R-32/R-33
(models and integration points), R-29 (concurrent storage withheld), R-30 (CF service boundary),
R-34 (normal-operation control names), R-14/R-20 (no MPU session resume; concurrent coexistence
and U05 stay BLOCKED).

Open: R-27 (the scheduler is a model; costs are placeholders), R-14/R-20 (no MPU session
resume, so concurrent coexistence stays BLOCKED and roadmap U05 with it), R-24 (no loader,
RAM or stack context), R-17 (MENU code unknown).

## Native GUI in the volatile diagnostic context (2026-12-01): host assessment and preview

Scope: the canonical GUI in `gui/` against the demonstrated EOS 30D flasher session, not
normal camera operation. No camera access, no firmware change, no candidate, no deployment,
no persistent modification. All new results are `[SRC]` `[HOST]`; the display and input facts
they use are the existing `[RE]`/`[EMU]`/`[EXEC]`/`[FEAT]` records cited in
`docs/GUI_DIAGNOSTIC_FEASIBILITY.md` §2.

| Claim | How verified | Tag |
|---|---|---|
| The canonical model/renderer can express every pixel through the one evidenced rectangle fill, with no RGB span primitive and no framebuffer | `gui/diag_preview.c` sets `blit_span = NULL`; the canonical `be_blit_span` fallback runs; 16/16 checks, including "render used the per-pixel fill fallback" and "diagnostic surface == canonical RGB render, luma-quantised" | `[SRC]` `[HOST]` |
| A 320×240 GUI inside the evidenced 560×200 window clips 40 rows and never writes 240 columns | preview check scans columns 320–559 and finds `DIAG_UNTOUCHED`; the three preview images show the cut footer and the grey unused area | `[SRC]` `[HOST]` |
| UP/DOWN/SET alone cannot return Home from a tile or detail screen | 64 mixed UP/DOWN/SET events on each screen leave `screen != HOME`; the control shows one BACK returns | `[SRC]` `[HOST]` |
| Packed 4bpp nibble order, `stride>>1` row pitch, row-200 and column-560 clipping | positive checks plus two negative controls that require no primitive call | `[SRC]` `[HOST]` |
| ARM armv5t footprint: 48,591 B reachable interactive image (27,604 `.text` + 18,323 `.rodata` + 2,664 `.bss`), 2,304 B worst render stack, 2,664 B state | `arm-none-eabi-gcc 13.2.1 -march=armv5t -mfloat-abi=soft -O2 -ffunction-sections -fdata-sections`, `--gc-sections` link, `arm-none-eabi-size -A`, `-fstack-usage`; the whole-object bound is 47,351 B text+rodata | `[SRC]` `[HOST]` |
| Reachable externals are `snprintf`, `strlen`, `strcmp`, `memcpy`, `memset`, `__aeabi_idivmod`; no libm, VFP or heap | `arm-none-eabi-nm -u` on the interactive link; the ellipse helper is dead code; host PPM `malloc`/`fopen` are dropped by GC | `[SRC]` `[HOST]` |
| A home redraw makes 3,183 guarded fill calls; tile 2,795; detail 3,267 | backend counter in the three preview renders | `[SRC]` `[HOST]` |
| Canonical GUI suites still pass after the addition | `make test`: 279 + 636, 0 failed; `make cross`: ARM build OK | `[SRC]` `[HOST]` |

Commands (WSL, from `gui/`):

- `make diagnostic` -> `16 passed, 0 failed`; writes three PPMs and PNGs.
- `make test` -> `279 passed, 0 failed`; `636 passed, 0 failed`.
- `make cross` -> `ARM build OK`.
- ARM footprint/dependency probe: `arm-none-eabi-gcc` as above, then
  `arm-none-eabi-size -A` / `arm-none-eabi-nm -u` on the linked interactive image.

Hashes (SHA-256): `diag_preview.c` `7f32e070…6c4fa`, `Makefile` `d5209e50…1e355d`,
`ppm_to_png.py` `bc733eab…2b5b`, `00_home_diag.ppm` `8a2ac7eb…7493`,
`01_emulsion_tile_diag.ppm` `58cdf579…19f6`, `02_emulsion_grain_detail_diag.ppm`
`5865e58c…be4b8`.

Open findings, recorded as R-28 and R-29: the 560×200 window versus the adapter's assumed
320×240 `GUI_CTX`; no BACK; freestanding string/format and divide helpers; the 2.3 KB render
chain on a 4,096 B message-task stack; and unmeasured palette, geometry and redraw timing.
No `[EXEC]`, `[FEAT]` or `[PHOTO]` is added. Concurrent coexistence remains BLOCKED.

### Self-review: native GUI diagnostic feasibility (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Window, fill, packing and keys are existing 30D facts; the 320×240 panel size is `[DOC]` and is not used as proof of `GUI_CTX` geometry (R-28). |
| 2 | Firmware identities/addresses traced | **Pass.** No new address; the report uses existing traces. |
| 3 | Related-model carry-over labelled | **Pass.** The 5D panel note is `[DOC]`; no 5D code or geometry is carried over. |
| 4 | Performance measured or labelled | **Pass.** Code, stack, state and fill-call counts are measured; camera timing is labelled unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Host-only; no firmware, flash, NVRAM, bootflag or CF access. |
| 6 | Tests exercise real behaviour | **Pass with scope.** Real canonical model/renderer; the Canon surface is a labelled host model; clipping and the BACK gap have controls. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` only. |

## Reconciled ARM alpha executable for offline emulation (2026-12-01): `[SRC]` `[HOST]` `[EMU]`

> Historical record: superseded by "Embedded alpha architecture" below (82 checks per
> architecture, 17/17 controls). The 66-check and 10-control counts here are the counts at that
> commit and are not current.

**Scope.** Two alpha builds on sibling branches were reconciled into one authoritative target:
the standalone ARM executable at `fd9ea6a` and the embedded integration target at `6447c89`,
both descending from `master` `604b605`. `arm_alpha/` now links the portable runtime, the
portable GUI, the EOS 30D platform adapter over its emulated services, the simulated storage
platform and the MPU key decoder into one static armv5te ELF run under `qemu-arm` user mode.
The second build system (`runtime/` alpha targets, its harness, its gate runner and
`release/alpha/`) was removed; its acceptance gates were ported into `sl_alpha.c` and its
dependency gates into `tools/arm_alpha_build.py`. It is a normal executable, not a firmware
image and not a payload: nothing is flashed and no Canon code is loaded or modified. Details:
`docs/ARM_ALPHA.md`, `docs/EMBEDDED_ARCHITECTURE.md`.

Recorded build: branch `integration/arm-alpha-reconcile-43aa`, commit
`45945b245b5a1e182219f8473e79e832d67a9c8e`, clean tracked tree, source tree digest
`c5bfd8ec8008cb7fbdf724484d4d09a367d49fe6d01081b01856bf80e68fe090`. Toolchain:
arm-none-eabi-gcc 13.2.1 20231009, qemu-arm 8.2.2, gcc 13.3.0 (Ubuntu 24.04), Python 3.12.3.

| Claim | Tag | Evidence |
|---|---|---|
| One image integrates runtime, GUI, adapter, simulated platform and acceptance gates. 66 checks, 0 failures, `ALPHA OK`; the second emulated run reproduces the transcript and every artifact exactly. | `[EMU]` | `make -C arm_alpha check`; `tools/arm_alpha_build.py` |
| Static link completed: `ET_EXEC` at `0x8000`, entry `_start` at `0x8a78`, no dynamic section, no `DT_NEEDED`, no interpreter, no relocations, no undefined symbols, EABI5 `v5TE`, soft-float with no `Tag_ABI_VFP_args`. | `[SRC]` | ELF gates in `tools/arm_alpha_build.py` |
| Initialisation is exercised, not assumed: `.data` copied, `.bss` zeroed, `.rodata` readable and an indirect call through a const function table all pass inside the image; `_start` is the entry and `__libc_init_array` is linked. | `[EMU]` | startup self-check in the run transcript |
| Contract surface: all 15 table entries non-NULL, version 0.2, capabilities exactly display + input + logging, 320x240 RGB888 with partial present, no Live View/preview/fps, nominal 3504x2336 geometry, card slot present with updater context only and no path, RAM budget exactly the SIMULATED reserve, input exactly UP/DOWN/SET, no timing service. | `[SRC]` `[EMU]` | executable `CONTRACT`/`CAPS` checks |
| Station 1 over the 30D adapter: CF probed once, session arena granted inside the reserve, no storage capability, dial input selects Portra 400, present calls accepted with 0 rejects, draw lock balanced, packed LCD equals the GUI frame under the documented packing, develop refused with 0 file calls, arena released, adapter shutdown idempotent. | `[EMU]` | run transcript; emulated services, not camera evidence |
| Input gate: one dial detent moves focus once, emits one event and forces one redraw; SET opens the focused tile screen through the adapter. | `[EMU]` | run transcript |
| Fail-closed: incomplete service table, reserve one byte short, zero reserve and missing draw context are each refused (`SL_ERR_INVALID_ARG`, `SL_ERR_NOMEM`, `SL_ALLOC_NONE`, `SL_ERR_BUSY`) with no grant or lock leaked. | `[SRC]` `[EMU]` | executable `FAIL-CLOSED` checks |
| Lifecycle: eight init/step/shutdown cycles accumulate no grants, memory or locks; session size is bounded by the reported reserve. | `[EMU]` | executable `CYCLES` checks |
| Station 2 over the simulated platform develops the chart to a 20,742 B JPEG through the contract and releases every arena and file. | `[EMU]` | `share/silver-lantern/run/ALPHA_CHART.JPG` |
| The ARM image and the same sources built for the host produce byte-identical JPEG and LCD exports. | `[HOST]` `[EMU]` | `make -C arm_alpha check` artifact comparison |
| Budgets, from loadable sections: text 166,408 B (ceiling 196,608), data 2,024 B (4,096), BSS 348,528 B (360,448), static total 516,960 B (557,056); worst stack frame 920 B (1,024) over the 165 linked functions with a `.su` record. | `[SRC]` | `arm_alpha/budgets.json`, `BUDGETS.json` |
| Size report separates emulated platform memory from portable runtime memory: portable runtime 5,132 B of data+BSS (text 75,354), emulated platform 334,792 B of data+BSS (text 3,488), harness 7,617 B, C library 2,672 B, unattributed 339 B; groups plus residual equal the section totals exactly. The emulated 334,788 B of device state is charged to the emulated platform, not the harness that hosts it. | `[SRC]` | memory report in `tools/arm_alpha_build.py`, `BUDGETS.json` |
| The whole image is 63x the 8 KiB camera image reserve and is explicitly not deployable; no camera fit is claimed. R-24 stays open. | `[DOC]` | `BUDGETS.json`, `docs/ARM_ALPHA.md` §5 |
| Two independent builds in different directories are byte-identical: ELF sha256 `48e122a249e46026171c82b4af89b4038cfa541fb254395dafa8ba69379929f6`. Source tree digest recorded so the image can be checked without the commit id. | `[HOST]` | `tools/arm_alpha_build.py`, `BUILD_INFO.json` |
| Dependency gates: 20 linked modules classified and documented; 35 frozen photography files match; 7/7 services implemented by the emulated body with 0 camera bodies and 15/15 contract entries assigned; 7 camera-facing sources carry no flash/bootflag/file token; the core objects reference the contract and allowlisted libc only. | `[SRC]` `[HOST]` | `docs/EMBEDDED_ARCHITECTURE.md`, driver output |
| Image symbol surface: no process-spawn, mount, chmod, truncate, symlink or unlink symbol; the host-only PPM helper is not linked. `remove`/`rename` appear only through the SIMULATED storage platform and the unreachable JPEG file developer, and the core-object gate proves camera-side code does not reference them. | `[SRC]` | ELF gates |
| Negative controls: 10/10 rejected — text ceiling, stack limit, host PIE against the static gate, `-O1` against reproducibility, mischarged device state, forged freeze hash, unclassified module, planted `fopen(`, injected `system` reference, removed service assignment. | `[HOST]` | `make -C arm_alpha controls` |

Release artifacts: `release/arm/v0.1.0-alpha/` holds `MANIFEST.json`, `SHA256SUMS`,
`BUILD_INFO.json` and `BUDGETS.json`; the staged tree (ELF, link map, profiles, emulated run
artifacts, `EMU_RUN.json`, `RUN_LOG.txt`, docs) is produced under `dist/`, which is excluded
from Git. The manifest records `deployable_firmware: false`, the memory split, the dependency
result and the emulator used.

Commands (WSL, worktree root; the clean run is the recorded one):

```
python3 tools/arm_alpha_build.py --require-clean   # gates, two builds, emulated + host runs
make -C arm_alpha controls                         # 10/10 negative controls rejected
make -C runtime test                               # existing runtime regressions, unchanged
```

### Self-review: reconciled ARM alpha (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** No new hardware claim: the adapter's display/input facts keep their `[RE]`/`[EXEC]` sources in `docs/PLATFORM_ADAPTER_30D.md`; the memory split is a property of the emulator, not a camera statement. |
| 2 | Identities and addresses traced | **Pass.** No new firmware call site; the `0xA6`/`0xAA` decode keeps its `docs/SL_INPUT.md` trace. |
| 3 | Related-model carry-over labelled | **Pass.** None used; the emulated body is explicitly not a 30D model. |
| 4 | Performance estimates measured or labelled | **Pass.** Sizes, the memory split and stack frames are measured from the built ELF, its symbol table and `.su` files; no timing is claimed. |
| 5 | Reversibility / brick safety | **Pass.** No install, flash, bootflag or NVRAM step exists; the duplicate build that wrote into `runtime/build/` is removed. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** A real ARM ELF under a real emulator against real profile files, compared byte for byte with the host build, plus executable acceptance gates; the 30D services are emulated, so this supports `[EMU]` only. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]` only; no `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

Open: R-23 (no storage in any SL camera context), R-24 (no proven camera RAM/code/stack
context; this image is not sized for the 8 KiB reserve), R-26 (the packed 4bpp nibble-to-colour
mapping is still an unverified adapter convention), R-37/R-38/R-39 (installer confusion, freeze
bypass, emulated body mistaken for camera code).
## Offline FIR release pipeline (2026-12-01, master): host, release withheld

Method and scope: `tools/fir_release.py`; stages, inputs and limits in `docs/FIR_RELEASE.md`.
Release request `release/fir/v0.1.0-alpha/RELEASE.json`; loading evidence
`release/fir/v0.1.0-alpha/LOADING_EVIDENCE.json`; verdict `release/fir/v0.1.0-alpha/GATE.json`.
No camera access, no firmware change, no deployment; nothing was written to a card, the flash,
NVRAM or the MPU. Every result below is offline.

| Claim | How verified | Tag |
|---|---|---|
| The stock 1.0.6 container decrypts, re-encrypts and re-checksums byte-identically through the published fw2 key tables, and Canon's own FIR check accepts it while rejecting a corrupted copy | `stock_checks`: pinned SHA-256 for both files, ModelID, `~sum`, `fir_build.roundtrip_ok` (both flags), derived keystream equal to `k1[i%512]^k2[i%513]`, `cfw_fir.emulate_check` on the stock image (`r0&1 == 0`) and on a one-byte mutant (`r0&1 == 1`) | `[RE]` `[HOST]` |
| The FIR load base is re-derived from the image, not assumed, and the payload's execution base follows from it | flasher cstart decoded at file 0x54: entry `mov r0,#2`, `SP=0x1900`, `ldr pc,[pc,#-4]` with literal `0x008000BC`; derived base `0x00800000`, payload run base `0x00800030` | `[RE]` |
| The runtime identity gate matches the loaded firmware | 4/4 `payload/src/stubs_30d_106.h` fingerprint words equal in the `MAIN_FIRMWARE` item (`0xE3A00002`, `0xE92D40F0`, `0xE1A0C00D`, `0xE92D4070`), one-word mutant rejected; gate ModelID equals the header | `[RE]` `[HOST]` |
| The built container carries the payload byte-exactly and violates no rule except `S` | decrypt again: ModelID, checksum, header fields, `data_offset == 0x30 + payload`, payload region, self-re-encryption, no image-absolute literal, size within the stock flasher region; `transition_audit` facts 10/10, fact controls 10/10, synthetic controls 10/10; emulated run: 0 flash writes, no boot entry | `[HOST]` `[EMU]` |
| Container and ARM executable builds are reproducible | two clean payload+container builds byte-identical; the container equals the archived hardware-verified diagnostic `dfb5dc6f…9dbf`; `make -C runtime arm` twice identical (`libslruntime.a 647b5a6d…0270`, `runtime_demo.elf a3a88940…7b6c`); `armv5te`, soft-float, Version5 EABI; stack and libc gates passed | `[HOST]` |
| The committed release records reproduce byte-for-byte | two full runs at the same commit produce identical `GATE.json`, `MANIFEST.json`, `BUILD_INFO.json`, `SHA256SUMS` | `[HOST]` |
| No loading route is an evidenced normal-operation architecture, so the release is withheld | `evaluate_gate`: A fails the entry requirement and both prerequisites; B's seven prerequisites are all non-`EXEC` (three `UNKNOWN`, two `SIBLING`, one `BLOCKED`, one `RE`); C is rejected on structure; D is `FAILED`; the container also carries the reference diagnostic, not the alpha payload. 6/6 gate controls behave as required, including one where a synthetic route B with all prerequisites at `EXEC` **does** pass, and one where that route still does not publish the reference container | model over cited evidence; no tag above `[RE]` |
| Each container control trips its own check | `tools/test_fir_release.py`: 12 mutants (wrong ModelID, changed checksum, version not greater, altered payload, wrong data offset, changed header size, image-absolute literal, oversized container, boot handover, flash store, altered stock, wrong key table) each rejected for the named reason; the unmodified container is accepted | `[HOST]` |

Commands (WSL, repository root; toolchain Python 3.12.3, unicorn 2.1.4, capstone 5.0.7,
arm-none-eabi-gcc 13.2.1 20231009, GNU Make 4.3):

- `python3 tools/fir_release.py --official-fir artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir --official-dec artifacts/recovery/30d106.dec`
  → exit **2**: every check passed, verdict `WITHHELD`. `GATE.json` sha256
  `9a979348…7b6b`, `MANIFEST.json` `c0e891ca…40c9`, container `dfb5dc6f…9dbf`.
- `python3 tools/test_fir_release.py` (same inputs) → 12/12 container mutants rejected for the
  named reason, the unmodified container accepted, and 6/6 gate controls behaved as required;
  the real record is `WITHHELD`.
- Rerun of the pipeline at the same commit: records byte-identical (reproducibility).

### Self-review: offline FIR release pipeline (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every constant used as a check (load base, cstart, fingerprint words, ModelID, version) is read from the operator's 1.0.6 files on each run, not hardcoded, and the values are cited in `HARDWARE_MAP.md`/`RESEARCH.md`. Sibling- and community-derived facts appear only as `LOADING_EVIDENCE.json` prerequisites, where they count as *missing*, never as support. |
| 2 | Identities, addresses and register meanings traced | **Pass.** The load base is derived from the flasher's own literal; the fingerprint header is parsed and matched against `MAIN_FIRMWARE`; the container directory is parsed and cross-checked against its declared sizes. |
| 3 | No carry-over from related models | **Pass.** No other body's value is used as a check. The ML/400plus bootflag facts stay `SIBLING` in the evidence record and cannot satisfy the gate. |
| 4 | Performance estimates measured or labelled | n/a (no performance claim; emulation step counts are reported as emulation). |
| 5 | Reversibility / brick safety | **Pass.** Nothing is deployed, flashed, written to NVRAM, written to a card or sent to the MPU. The pipeline's only outputs are host files. The one artifact it builds is the already-recorded volatile diagnostic, reproduced bit-for-bit. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real Canon images, real payload build, real ARM cross-compilation, real container crypto and emulation of the payload and of Canon's own FIR check. The camera side is never exercised, so no tag above `[HOST]`/`[EMU]` is claimed. Controls: 12 container mutants + 1 acceptance check + 6 gate controls, each with a demonstrated failing case. |
| 7 | Evidence tags | **Pass.** `[SRC]` for the pipeline, `[HOST]`/`[EMU]` for the results, `[RE]` for the derived addresses. No `[EXEC]`/`[FEAT]`/`[PHOTO]` is claimed or implied; the release is recorded as withheld. |

Open: R-40 (the alpha is blocked by the loading architecture), R-24 (no loader context for the
runtime: code space, RAM and stack), R-22 (no evidenced recovery for an unbootable image).
`release/fir/v0.1.0-alpha/` contains no deployable artifact by design.

## Embedded alpha architecture (2026-12-01, integration/alpha-architecture-d41c): offline

**Scope.** Integrate the accepted `4b97028`, `9fed738`, `b2f22cb`, `1dffbcf`, `e8c015d` and
`3f84941` from `604b605`; establish one embedded application architecture; produce one
reproducible offline integrated executable with explicit acceptance gates; review
`ISSUES.md` (`audit/pending-issues-20261201`). Photography feature set frozen. Isolated
worktree, lead only, no subagent.

**Integration.** Merged in the order `b2f22cb`, `4b97028`, `9fed738`, `1dffbcf`, `e8c015d`,
`3f84941`. Code conflicts were resolved toward `4b97028`'s single display authority with
`sl_store` and `sl_denoise_stream` kept in the portable set, stack gate and libc gate. Colliding
risk IDs were renumbered with a recorded map (`RISK_REGISTER.md`, SL-005). `9fed738` had
rewritten other dated entries in this file and dropped four sections; those are kept as recorded
and its own results are a separate dated section. `.gitattributes` makes every text file LF in
every checkout (SL-037), and a tracked host test binary was removed.

**Defects found and fixed.**

| Defect | Reproducer before the fix | Fix | Controls |
|---|---|---|---|
| SL-016: `sl_cx_power_off` left the display owned by SL | `test_integrated` W7 direct power-off: `FAIL owner == STOCK` | power-off grants the display to Canon before returning | `direct power-off keeps the display`; alpha A6 behavioural |
| SL-015: power-off freed the session under a suspended `sl_rt_step` | W7 power-off injected between two rows: **segfault** | one lifetime owner: release in the handler only when SL is outside a step, otherwise on SL's next iterate (`in_step`, single writer) | `power-off frees under a suspended step` (crashes), `deferred release never runs`; alpha A6 behavioural |
| budget-boundary test pinned pre-`9fed738` arenas | `test_runtime` 4 failures | measured figures: 271,304 B PPM job, 280,968 B peak, 305,496 B CR2 at 3596 wide | one byte less is still refused |
| startup payload stopped linking after `4b97028` | `payload/startup/check.sh`: undefined `sl_gui_display_*` | link `gui/sl_gui_display.c` | its 7 controls |

**Architecture.** `docs/EMBEDDED_ARCHITECTURE.md` (replaces `docs/ALPHA_INTEGRATION.md`):
product vs emulator vs harness, entry surface, ownership rules, module inventory, product
closure and its external dependencies, unavailable physical services, disposition of competing
implementations (`runtime_demo` removed; `sl_simpf` test-only; `host_alpha` host reference;
historical payloads frozen), photography freeze, acceptance gates.

**Results (WSL Ubuntu 24.04; gcc 13.3.0, arm-none-eabi-gcc 13.2.1, qemu-arm 8.2.2).**

| Suite | Result |
|---|---|
| engine `make test` | 158, 654, 392, 154, 16 passed, 0 failed |
| GUI `make test` / `controls` | 279 + 661 passed; 14/14 mutants rejected |
| runtime `make test` | test_runtime 452, test_30d 502, test_cf 396, test_input_30d PASS, test_integrated 1342; 0 failed |
| runtime `make test SL_TEST_CR2=` each of IMG_8676/9013/9955/9963 | test_runtime 483, test_cf 421, others as above; 0 failed (12-bit 30D files; no 14-bit claim, SL-036) |
| runtime `make controls` | 18/18, 15/15, 26/26, 15/15 mutants rejected |
| runtime `coexist` / `coexist-controls` / `normal-input` / `coexist-arm-run` | PASS / 5/5 rejected / PASS / PASS |
| runtime `make arm` | stack <= 1 KB/frame (worst 920 B), libc gate OK; `libslruntime.a` `2226fbe3…79664f` |
| RE checks with the 1.0.6 MAIN_FIRMWARE (git-ignored) | coexist 11/11 + 19/19, memory map 9/9 + 17/17, loader PASS + 11 controls, normal input 8 + 7/7, native GUI 19/19 + 11/11 |
| `payload/startup/check.sh` | 14 checks, 7/7 controls; image 5,560 B in the 8 KB reserve |
| `arm_alpha` check (+ CR2) | 82 (89) checks, 0 failures, ARM == host artifacts |
| `tools/arm_alpha_build.py --require-clean` (commit `0f7207e`) | all gates pass; `sl_alpha.elf` `8edbcfa55c30f0c310ff66695eae4ae9e081c3023e0a2967ed22606a523cdaae`, two builds identical |
| `arm_alpha` controls | 17/17 rejected |
| `tools/fir_release.py` (operator's 1.0.6 files, read-only) | stages 1–6 pass, container `dfb5dc6f…b9dbf` matches the archived reference, verdict WITHHELD (exit 2); `test_fir_release.py` all controls behave |

**ISSUES.md status on this branch** (states as in the audit; nothing is promoted beyond its
evidence):

| Issue | Status here |
|---|---|
| SL-001, SL-040, SL-041 | Integrated and run together on one clean tree (table above); master integration remains the coordinator's step |
| SL-003 | One display authority and one session-lifetime owner; `c98235c`/`743a8a1` superseded |
| SL-004 | Queue now cites contract v0.2, the one versioned header `runtime/sl_contract.h`; no new structure-size test |
| SL-005 | Reconciled with a cross-reference map |
| SL-006 | Photography freeze re-recorded for exactly the `9fed738` files and the NR stage; state/roadmap updated |
| SL-015, SL-016 | CONFIRMED by reproducers, fixed, controlled |
| SL-017, SL-018 | Open: the one-row in-flight window stays documented (R-33); no full field inventory yet |
| SL-019, SL-008–SL-013 | BLOCKED, unchanged; every missing service and hook is listed in `docs/EMBEDDED_ARCHITECTURE.md` §5 |
| SL-022 | Allocator churn and boundary tests pass on the consolidated tree |
| SL-023 | Code, closure, product state, emulator state, harness and job arenas reported separately |
| SL-026 | Fail-closed storage preserved and now gated in the executable (A1/A4) with a behavioural control |
| SL-027–SL-033 | Open; concurrent storage stays withheld, the arbiter runs only in the sequential A7 context |
| SL-034 | Canonical offline build from the accepted baseline; harness, emulator and product separated; semihosting and host-libc dependencies enumerated (R-41) |
| SL-035 | Open; the host-alpha records are untouched on this branch |
| SL-036 | Unchanged; 12-bit 30D fixtures only |
| SL-037 | Resolved: tracked LF normalization; this Windows `autocrlf=true` worktree builds with no workaround |
| SL-038 | Behavioural mutants must compile and hit the named gate line, or crash |
| SL-014, SL-039 | FIR records regenerated, release still withheld; ARM records `deployable_firmware: false` |
| SL-002, SL-020, SL-021, SL-024, SL-025, SL-042–SL-046 | Not addressed here |

Those states are the states on the branch that recorded them. `audit/pending-issues-20261201`
resolves SL-002–SL-007 and imports the SL-015–SL-018 resolutions; see "Pending-issue
resolutions" at the end of this file.

### Self-review: embedded alpha architecture (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new hardware assumption; services absent on a camera are listed as unavailable, not modelled as present. |
| 2 | Identities and addresses traced | **Pass.** No address added; the five RE checks re-derive every constant the product uses. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** Arena peaks, image sizes and the closure are measured; no timing claim. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only; the Canon files were read, never written; nothing touched a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real product code end to end over labelled emulations; every new gate has a failing control, including behavioural mutants. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` (and existing `[RE]`); no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open at that record: R-41 (host stdio in the frozen engine's closure; **closed below**), R-24/R-28
(no granted memory; 305 KB per RAW job), R-29/R-35 (storage), R-31/R-32/R-33 (hooks and the
one-row window), R-36/R-40 (no loader; FIR withheld).

## R-41 product closure (2026-12-01, integration/product-dep-closure-6728): offline

**Scope.** Close R-41: remove the unnecessary FILE, host stdio and host allocator symbols from
the portable product closure while preserving the desktop engine, with no new feature and no
deployable firmware. Branch `integration/product-dep-closure-6728`, an isolated worktree from
`6728c57`; lead only, no subagent.

**Change.** One build profile and two guarded shared functions, no arithmetic, table, band
layout or emitted byte changed:

| File | Change |
|---|---|
| `arm_alpha/Makefile` | `PRODUCT_DEFINES := -DSL_ENGINE_NO_HOST_IO` for the alpha's objects (ARM and host comparison); documented inline and in `docs/EMBEDDED_ARCHITECTURE.md` §4 |
| `engine/src/jpeg.c` | the FILE branch and the heap-buffer branch of `jpeg_flush`, and the FILE close/fflush block of `sl_jpeg_end`, are compiled only without the profile; the sink path returns first, and a product build with no sink fails closed (`j->ok = 0`) |
| `engine/src/lj92.c` | `bs_ensure_byte` refills from a FILE only without the profile; the product bitstream is memory mode only |
| `docs/PHOTOGRAPHY_FREEZE.sha256` | re-frozen for exactly `jpeg.c` and `lj92.c` (37 files), rationale in `docs/PHOTOGRAPHY_STATE.md` and `docs/EMBEDDED_ARCHITECTURE.md` §7 |
| `tools/arm_alpha_build.py` | host stdio/allocator symbols are no longer a product class; they fail as host-IO dependencies, and the closure gate states "needs no host stdio or allocator". New controls: a synthetic `fwrite`/`realloc`/`malloc` closure and an engine build without `SL_ENGINE_NO_HOST_IO` must both be rejected |

The desktop engine is untouched by behaviour: `engine/Makefile`, `host_alpha/Makefile` and the
engine tests do not define the macro, so every FILE and heap mode still compiles and runs.

**Results (WSL Ubuntu 24.04; arm-none-eabi-gcc 13.2.1, gcc 13.3.0, qemu-arm 8.2.2, Python
3.12.3).**

| Check | Result |
|---|---|
| product closure, before | 104,568 B text, 0 B data, 5,132 B bss; `fclose fflush fread fseek fwrite realloc` (`host-stdio-alloc 6`) |
| product closure, after | **103,680 B text, 0 B data, 5,132 B bss**; `compiler-runtime 12`, `libc-memory-string 8`, `libc-format 2`, `libm 1` (`pow`); **0 host stdio/allocator** |
| `tools/arm_alpha_build.py --no-release-copy` | all ELF, budget, stack, memory, inventory, freeze, service, persistence, core-dependency and closure gates pass; two independent ARM builds byte-identical (`sl_alpha.elf` `cdc19f24df5bb4c1258551b7f3225a147e3d970914edf91a264fc388afa36b03`); two identical emulated runs; ARM == host artifacts; 82 checks, 0 failures each |
| photographic identity | `ALPHA_CHART.JPG` `bc7a4af20b9919930dd0b9cc92e3102d571022703663b59a28a2573935b51ba8` and `ALPHA_30D_LCD.PPM` `ae54b8282801b024b66730d3a625f2fdf786e729c035da39ce89cd157fae3c71` — **identical to the pre-change build of `6728c57`** (hashes captured before the edit); ARM and host equal; the optional CR2 job was not run, no CR2 fixture is present in this checkout |
| `arm_alpha` image | text 193,364 B (was 194,292), the 928 B being the removed FILE/heap branches and the newlib allocation support they pulled in; budgets still pass (196,608 B ceiling); memory attribution reconciles |
| `make -C arm_alpha controls` | **19/19 rejected**, including closure-host-stdio and closure-without-profile |
| engine `make test` | 158, 654, 392, 154, 16 passed, 0 failed; the JPEG golden binary is byte-identical ("legacy-identical bytes") |
| GUI `make test` / `controls` | 661 passed, 0 failed; 14/14 mutants rejected |
| runtime `make test` | test_runtime 452, test_30d 502, test_cf 396, test_integrated 1342 passed, 0 failed; test_input_30d PASS |
| runtime `controls` / `coexist` / `coexist-controls` / `normal-input` / `arm` | 18/18, 15/15, 26/26, 15/15 rejected; PASS / PASS / PASS; stack gate OK |

**Self-review (AGENTS.md checklist).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** No hardware assumption added; the change is a build profile and two compile-time guards. |
| 2 | Identities and addresses traced | **Pass.** No address or register touched. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance estimates measured or labelled | **Pass.** Closure and image sizes are measured on this build; the 928 B reduction is a measurement, not an estimate of camera performance. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only; nothing written to a camera, card, flash or NVRAM; no firmware produced or packaged. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real ARM and host binaries, real artifacts compared byte for byte against the pre-change build, real desktop engine suites; the platform and Canon's side remain labelled emulations. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only; no `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

**Open after this record.** R-24/R-28 (no granted memory; 305 KB per RAW job), R-29/R-35
(storage), R-31/R-32/R-33 (hooks and the one-row window), R-36/R-40 (no loader; FIR withheld).
`pow` remains the one libm dependency of the closure; the camera target must supply it.

## Pending-issue resolutions (2026-12-01, `audit/pending-issues-20261201`): `[DOC]`

**Scope.** Base `6728c57b0649114f1fb4862fe30eba120b57c7ec`; isolated worktree and branch;
documentation only — no product, test or build input changed. This closes SL-002–SL-007 from
`ISSUES.md` and imports the SL-015–SL-018 resolutions recorded at `334ce91` (`bc12fb5`, written
on `4b97028`).

| Issue | Resolution | Evidence in this commit |
|---|---|---|
| SL-002 | Isolated worker branches required; `master` reserved for the coordinator | `AGENTS.md`, "Branches and worktrees": fresh unique worktree and branch per assignment, explicit base SHA, owned paths; obsolete shared-master and fixed `photography/engine` worktree rules removed |
| SL-003 | One display authority and one lifecycle owner recorded; competing implementations superseded | `gui/sl_gui_display.c`, `runtime/sl_coexist.c`; `docs/EMBEDDED_ARCHITECTURE.md` §6; `runtime/test_integrated.c` 1342 checks (re-run below) |
| SL-004 | Contract v0.2 declared canonical; v0.1 doc superseded; queue reconciled | `runtime/sl_contract.h` (0.2, normative), design rationale `docs/handover/PLATFORM_CONTRACT_V2.md`; `docs/PLATFORM_CONTRACT.md` now non-normative with a v0.1→v0.2 mapping; `docs/INTEGRATION_QUEUE.md` |
| SL-005 | Unique risk IDs R-01–R-43, namespaces separated, cross-reference map incl. 334ce91 R-41/R-42 → R-42/R-43 | `RISK_REGISTER.md`, "Risk ID reconciliation" and "Identifier namespaces" |
| SL-006 | State, roadmap, verification, freeze manifest and release hashes reconciled with `6728c57` | `ROADMAP.md` (82 checks, 17/17 controls, current memory figures, queue), `PROJECT_STATE.md` (duplicated block removed, superseded 66-check record qualified), `docs/CAPABILITIES.md` 82/17, `docs/PHOTOGRAPHY_STATE.md` 37 files and contract v0.2; freeze 37/37 no drift; `release/arm/v0.1.0-alpha` 6/6 record hashes match `SHA256SUMS` |
| SL-007 | Clean-tree audit recorded | `ISSUES.md` appendix D: 454 tracked files, clean worktree, static checks and suites below; no new issue reproduced |

**Imported SL-015–SL-018.** The rows and their residuals are now in `ISSUES.md`, with the risk
IDs remapped to R-42/R-43. `bc12fb5` is not in this baseline: `5f2d170` already fixes SL-015 and
SL-016 here, while SL-017's `sl_30d_bind_display` and SL-018's field inventory remain to be
integrated from `fix/runtime-lifetime-sl015-018-4b97`. No code was taken on this branch.

**Re-run in this audit** (clean tree, WSL Ubuntu 24.04, gcc 13.3.0, 2026-12-01).

| Suite | Result |
|---|---|
| runtime `make test` | `test_runtime` 452, `test_30d` 502, `test_cf` 396, `test_integrated` 1342, `test_input_30d` PASS; 0 failed |
| runtime `make controls` | 18/18, 15/15, 26/26, 15/15 mutants rejected |
| runtime `make coexist` / `coexist-controls` / `normal-input` | PASS / 5/5 rejected / PASS |
| GUI `make test` / `controls` | 279 + 661 passed; 14/14 mutants rejected |
| engine `make test` | 158 + 654 + 392 + 16 passed; 0 failed |
| `arm_alpha` `make check` / `make controls` | 82 checks, 0 failures; 17/17 controls rejected; ARM == host for both artifacts. Run from a `git archive` of `6728c57`; artifacts hash to the release record (`bc7a4af2…`, `ae54b828…`) |
| static | `python3 -m compileall -q tools` OK; `bash -n` OK on every script; no conflict markers; six release-record hashes match `SHA256SUMS` |

The offline FIR release pipeline and the firmware RE checks were not re-run here (they need the
operator's 1.0.6 files or git-ignored firmware dumps). Their `6728c57` records stand and none is
re-claimed.

### Self-review: audit reconciliation (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** No hardware claim added, changed or promoted. |
| 2 | Identities and addresses traced | **Pass.** No address or identity added; the rows cite constants already traced by the RE checks. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** 305,496 B host / 303,416 B qemu-arm are the recorded `9fed738` measurements; no timing claim. |
| 5 | Reversibility / brick safety | **Pass.** Documentation only; no build input, FIR, bootflag, flash or NVRAM path touched. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The suites and alpha gates run real product code, but they remain `[HOST]`/`[EMU]`; items not re-run are named as not run. |
| 7 | Evidence tags | **Pass.** `[DOC]` for this change; imported rows keep the `[HOST]` tag earned at `bc12fb5`. |

Residual after this change: R-42 (per-row check under a modelled GUI lock) and R-43 (grant live
across a mid-step power cut) stay open until `fix/runtime-lifetime-sl015-018-4b97` is
integrated; R-33's fail-safe split-update window is unchanged.


## Storage ownership, interrupted jobs and exclusive output (2026-12-01, audit/storage-sl026-033-20261201): offline

Base `6728c57`. Resolves SL-026-SL-033 (storage and image preservation) on a unique
isolated branch. Method: reproduce each defect first over the emulated CF card and the
simulated platform, then fix at the ownership layer, then keep the reproducer as a regression
test plus a negative control. No camera access, no card write, no deployment; every result is
`[SRC]`/`[HOST]`. The capture signal is still an integration point (R-32), so the claim is
offline only.

### Reproduced before the fix

At `6728c57`, the new tests added to `runtime/test_cf.c` gave **14 failing checks**:

| Defect | Observation at the base commit |
|---|---|
| SL-028 interrupted cleanup | A shot starting inside the first output write left `idle=1 live=2 pending=0`, `last_job_status=-9`, the partial `RACE.JPG` on the card, two store handles and Canon's card still owned; `sl_rt_shutdown` proceeded as if clean. |
| SL-029 output creation race | A competitor creating `RACE.JPG` between the runtime's exists check and its `SL_FILE_WRITE` open was truncated: `develop` returned `SL_OK` and the sentinel bytes were gone. |
| SL-031 failed close | A service close failure returned `SL_ERR_IO` while the SL handle and the service fd were both lost: `sl_store_files_live == 0`, one open emulator handle, no possible retry (`SL_ERR_INVALID_ARG` on the second close). |
| SL-027 in-call signal | A capture signal delivered inside a service write left no record; the bytes landed and the close reported success. |

### After the fix

| ID | State | Resolution and evidence |
|---|---|---|
| SL-026 | P0 RESOLVED `[SRC]` `[HOST]` (7fa3388) | The fail-closed path is preserved and extended: `sl_coexist.c` clears `SL_CAP_FILE_CREATE_EXCL` and every storage property (namespace, capture arbitration, exclusive create, durable sync, atomic rename), keeps `max_path_bytes = 0`, and every file entry point still refuses without a platform call. `test_integrated` asserts the cleared set; `make coexist` V9/V10 still show `storage_refused == 0 && file_calls == 0`. |
| SL-027 | P0 RESOLVED for detection `[SRC]` `[HOST]` (7fa3388); residual R-44 | Every card call is bracketed; a signal inside the bracket is reported by `sl_store_set_capture` (return 1), counted in `exclusion_lost`, and marks the write handle suspect. Its close releases the handle and returns `SL_ERR_UNTRUSTED`; the runtime fails the job and removes the output. A signal between calls remains exact (next entry blocks, card counters unchanged). Tests: in-call and between-call handshake; controls "capture handshake ignored", "raced output reported clean" rejected. The write cannot be recalled: R-44. |
| SL-028 | P0 RESOLVED `[SRC]` `[HOST]` (7fa3388) | Teardown is resumable and owns the handles and output name until confirmed: `sl_rt_idle` is 0 while cleanup is pending, no new job starts, `sl_rt_shutdown` returns `SL_ERR_BUSY` and keeps the runtime alive, and later steps finish the closes and remove the failed output. Test: `test_repro_interrupted_job` (idle 0, live 2 while Canon records; after the shot: 0 handles, 0 pending bytes, no `RACE.JPG`, `last_job_status == SL_ERR_UNTRUSTED`). Controls "interrupted job forgotten", "retained close forgotten" rejected. |
| SL-029 | P0 RESOLVED `[SRC]` `[HOST]` (7fa3388); residual R-46 | `SL_FILE_CREATE_EXCL` plus the optional `create_excl` service and `SL_CAP_FILE_CREATE_EXCL`. The runtime removes the exists+open path and opens outputs exclusively; the mode is never emulated with exists+create, and a platform without the wrapper refuses the job. Tests: competitor wins at the create instant -> `SL_ERR_EXISTS`, sentinel intact; control "exclusive create falls back to truncate" rejected. The evidenced FIO shape has no wrapper: R-46. |
| SL-030 | P1 RESOLVED `[SRC]` `[HOST]` (7fa3388) | One bit per property: `SL_STORAGE_NAMESPACE_SAFE`, `SL_STORAGE_CAPTURE_ARBITRATED`, `SL_STORAGE_EXCLUSIVE_CREATE`, `SL_STORAGE_DURABLE_SYNC`; `SL_STORAGE_WRITE_SAFE` is only the legacy conjunction of the first two and is no longer set by any producer. The adapter advertises namespace + modelled arbitration + exclusive create, never sync or rename; the simulator advertises namespace + exclusive create only. Assertions in `test_cf` and the "sync advertised" control. |
| SL-031 | P1 RESOLVED `[SRC]` `[HOST]` (7fa3388); residual R-45 | Retained/spent semantics defined and implemented in `sl_fio.c` and `sl_store.c`: `SL_OK`, `SL_ERR_NOT_FOUND` and `SL_ERR_INVALID_ARG` spend the handle; any other close failure retains it for a retry, keeps `files_live` and refuses shutdown. The config slot uses the same rule. Test: transient close failure -> live 1, service fd still open, retry -> `SL_OK`, 0 handles; control "failed close consumes the caller's handle" rejected. |
| SL-032 | P1 RESOLVED for the modelled faults `[SRC]` `[HOST]` (7fa3388); residual R-47 | Saves are resumable: a retained slot handle keeps the runtime running until it closes; a handle-free torn/blocked save is abandoned at shutdown so the previous valid slot stays live; the pending sequence is retained so a retry never invents a new one. Tests: save blocked by capture writes nothing, torn write falls back to the live slot, close failure commits on the retry, each record CRC-validated on load. No durability claim: the adapter has no sync (`SL_STORAGE_DURABLE_SYNC` clear). |
| SL-033 | P1 RESOLVED for the covered paths `[SRC]` `[HOST]` (7fa3388) | Card removal after output creation: handles close, the output removal fails and is retained until the card returns, then completes; no handle leaks and no stale output survives. Existing short-I/O, read_at position/offset, stale-handle and path-confinement tests still pass, including their controls. |

### Commands and results (clean rebuild)

- `make clean && make test`: `test_runtime` 452, `test_30d` 502, `test_cf` 542 passed, 0
  failed; `test_input_30d` PASS 0 failing; `test_integrated` 1342 passed, 0 failed.
- `make controls`: runtime 18/18, 30D adapter 15/15, file adapter 34/34 (11 new) and
  integrated 15/15 mutants rejected; `make coexist` PASS including V9/V10.
- `make arm`: stack gate OK (worst frame 920 B, GUI detail screen), libc gate OK
  (`sl_store.o`/`sl_runtime.o` need only `mem*`/`str*`/`snprintf`), `libslruntime.a` text
  119,473 B.
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1 20231009.
- Hashes from the clean rebuild: `build/host/test_cf`
  `8d88e6e892b218898d029dfe64d61b70c90697a73eaab6c7ca525247834e3c09`;
  `build/arm/libslruntime.a`
  `823c02f89b87359e674094bbbd624c8f205d0ea018c41bdaabb36c4096757a5d`;
  `build/arm/sl_store.o`
  `90a642d0e10bb703f571b18b371292f66d9001c3a5d988e2c8e41508b97349a6`;
  `build/arm/sl_runtime.o`
  `acf8d10efbe7a8b88d6537ea1e4d31b45934587d9eca58ccc7542febcba30ecb`.
  Sources: `sl_store.c` `406507f872bde3e78cd820a3fb0b299624c36270cc36c115a4ab0c1d2ba0a02e`,
  `sl_store.h` `06235ddbed1d20aa82670be39980bb7ad5760a31e6f6ba19085d603eb3080e83`,
  `sl_fio.c` `604a556236e3485afbe15cb6d7a692dd0b077bcf1d8653be5fcbf6aaf7f4a965`,
  `sl_fio.h` `37ace6a55bdbb32522ce8f6a22f9a5bb06d95b09ddd51acad12af91643500271`,
  `sl_runtime.c` `015e970980c73dc7a575afc11a09d67e503379352388fecd46714e148523b9dc`,
  `sl_runtime.h` `a3944bff1c18d73345615e0ebcc683db933ef9980fd5bcaa12c21f1cc7d01a50`,
  `sl_contract.h` `19c57239f8a01036283d023dcaf521de93f689497b5023d3ec555346bd196984`,
  `sl_30d.c` `999dd0355bddf18d428b9bb0142ac34abd7903839b7b12945857d19e2ccb09f5`,
  `sl_coexist.c` `e308dfb55a2dfbf5616c83409d4921b3c1ce34bdca353a02513c087ede39e0a5`,
  `test_cf.c` `1aa24816faad3ff15d1f76b8197b3d9fd779bddba1d7ceb7b9c5f224e5abf314`,
  `controls_cf.sh` `f1aa0259d923260985c01c9da06e4d759f7c21f98bc6f9e7e1bc8d4c4385142f`.

### Self-review: storage ownership (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The FIO shape, the absence of a lock and `SRec_Cf` priority 25 are the existing 30D `[RE]` facts (R-29/R-30). The capture signal stays labelled an integration point (R-32). `FIO_CreateFile` behaviour on an existing file is *not* evidenced, so exclusive create is capability-gated and absent on the 30D adapter over a real service (R-46), not assumed. |
| 2 | Identities and addresses traced | **Pass.** No new address; the change is SL-side ownership over the already-evidenced wrappers. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** No timing or throughput claim; the 4 KB queue and handle bounds are design limits. ARM stack and link size measured. |
| 5 | Reversibility / brick safety | **Pass.** Host and arm-none-eabi compile only; the card is emulated host memory. Nothing writes a camera, card, flash, NVRAM or bootflag. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real adapter, arbiter, runtime and policy run over an emulated card that refuses and counts calls; the defect reproducers failed at the base commit and every new behaviour has a rejected mutant. The card and the services remain labelled models. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-44 (a write inside a card call is detected, not prevented; the capture hook is an
integration point), R-45 (a retained failed close can leak a bounded fd and blocks shutdown),
R-46 (no evidenced create-if-absent in the FIO shape, so a camera build refuses outputs), R-47
(no sync, so durability is unproven), plus R-29 (no file/card interlock: concurrent storage is
still withheld) and R-30 (status derivation untraced).

## Coexistence preemption inside a step: SL-015..SL-018 (2026-12-01, fix/runtime-lifetime-sl015-018-4b97): offline

Base 4b97028. Status `[SRC]` `[HOST]` (`[EMU]` for the unchanged qemu coexist run). No camera, card or flash was
touched; no claim above `[HOST]` follows. Design and field inventory: `docs/COEXISTENCE_ARCHITECTURE.md` §4.2.

| Claim | How verified | Artifact |
|---|---|---|
| SL-015 reproduced at 4b97028: power-off while SL is suspended in `sl_rt_step`/`sl_rt_init` releases the session under SL | `make interleave-repro`: 173/188 power-off replays end in an ASan use-after-poison on the released arena; 15 leak or double-release; 9 reach Canon after power-off | `runtime/repro_4b97028.sh`, `runtime/test_cx_interleave.c` |
| SL-015 fixed: one lifetime owner (`rt_busy`), deferred release by SL, fenced platform after power-off | `make interleave`: 0 violations in 2570 replays (10 Canon event kinds x 257 points covering all 49 phase/site classes of 80302) | same |
| SL-016 reproduced / fixed: direct `sl_cx_power_off` left the authority naming SL | directed test code 18 and OWNER/FROZEN 13 at 4b97028; clean after; mutant rejected | same |
| SL-017 reproduced / fixed: revocation between row check and base call wrote over Canon's redrawn screen | STALE 86/188 replays per revoking event at 4b97028; 0 with the adapter re-checking the bound authority inside the GUI lock | `runtime/sl_30d.c` `guest_permitted`, `sl_30d_bind_display` |
| SL-018 reproduced / fixed: SL's close path overwrote a Canon re-grant; ring fields not volatile | DECISION 2 at 4b97028; after: one writer per field, compile-time volatile checks, ring wrap/overflow/preempted-consumer tests, two-event fault give-back test | same |
| Compiler-level ordering | replays clean at -O0, -O1, -O2, -O3, -Os (`make interleave-opt`); armv5te -O2 `sl_coexist.o` inspected: `cx_poll` loads the slot before storing the tail, `sl_cx_iterate` stores `rt_busy` before reading `power_off`; the tail-recursive deferred release compiles to a loop | `objdump -d build/arm/sl_coexist.o` |

### Commands and results (WSL, `runtime/`)

| Command | Result |
|---|---|
| `make test` | PASS (154 `ok`, all five binaries) |
| `make controls` | 11/11, 15/15, 18/18, 12/12 mutants rejected (mutant texts retargeted to the new policy and adapter lines; same behaviours removed) |
| `make coexist` / `make coexist-controls` / `make coexist-arm-run` / `make normal-input` | PASS / 5/5 rejected / PASS under qemu-arm / PASS |
| `make interleave` | PASS, 2570 replays clean, ASan on |
| `make interleave-opt` | PASS at -O0, -O2, -O3, -Os |
| `make interleave-repro` | REPRODUCED (expected failure at 4b97028) |
| `make interleave-controls` | 11/11 correction mutants rejected |
| `make arm` | stack budget OK (<= 1024 B/frame), libc gate OK |

Not exhaustive by default: each (phase, site) class is replayed at its first three and last occurrences plus every
499th point (`SL_CX_EXHAUSTIVE=1` replays all 80302 points per event; not run for this record). Only single
preemptions are explored, plus one directed two-event case.

### Hashes (SHA-256; sources LF-normalized)

| Artifact | SHA-256 |
|---|---|
| `runtime/sl_coexist.c` | `2aca2620838a2f9efac0f15871c47616f3a89a91e6d514bac52b8f151acdbfe9` |
| `runtime/sl_coexist.h` | `3ef91132e496493d885c526e622abc50bef9f226b55723ca540e837c5ee754fd` |
| `runtime/sl_30d.c` | `7767dd905732cf095bac649768de895433a9306b46f422e8d05880525e140b88` |
| `runtime/sl_30d.h` | `85ae59bad2382f6b6a44af1fddc6fda6285b4ecc9939169ee2308e4b4484cd0f` |
| `runtime/test_cx_interleave.c` | `577b0fb2390a34582baed2631f306d3443f8ca272a5db87f3a02140f0586d8b0` |
| `build/arm/libslruntime.a` (two clean builds, identical) | `2bbcc2355ec8d4fbe52cac39e7bc6cecca0c8ab94142c2df3767a6b86037184b` |
| `build/arm/sl_coexist.o` | `9a4722240d484802b87714c8acb7f281000482b3001a3af5d639a5dbd4bd09db` |

Toolchain: `cc` 13.3.0 (Ubuntu 24.04, AddressSanitizer), `arm-none-eabi-gcc` 13.2.1 20231009, `qemu-arm`.

### Self-review: SL-015..SL-018 (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Priorities (K2) are `[RE]`; single core with Canon outranking SL and no policy call from an interrupt are stated assumptions (R-16, R-43). That Canon's redraw needs the GUI lock the adapter holds is modelled, not observed (R-42). |
| 2 | Identities/addresses traced | **N/A.** No new firmware address or register. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** No timing claim; the fence adds O(1) checks. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu only. |
| 6 | Tests exercise real behaviour | **Pass, `[HOST]`.** Real policy, runtime and 30D adapter over the labelled emulated services; each positive check has a demonstrated failing control (4b97028 reproduction and 11 mutants). |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` (`[EMU]` unchanged). |

Unresolved findings are logged as R-42 and R-43; R-33's earlier "never an SL write after revocation" was wrong and is
annotated.

## Offline resource budget (2026-12-01, perf/resource-budget-sl020-023): `[SRC]` `[HOST]`

**Scope.** Resolve the offline portions of SL-020–SL-023 from `6728c57` in an isolated
worktree: measure the portable application's complete code, static memory, dynamic arenas and
worst-case stack chains; separate emulator/harness overhead; identify the menu-only and
photographic configurations. No physical memory availability is assumed and nothing is
deployed. Lead only, no subagent. Full write-up: `docs/OFFLINE_RESOURCES.md`; machine-readable
results: `docs/OFFLINE_RESOURCE_REPORT.json`.

**Method.** `tools/resource_report.py` reads the ARM objects from `arm_alpha/build` (`size`,
`nm`, `objdump -dr`, `.su`), a second `-fno-inline` build (`arm_alpha/build-analysis`) for the
source-boundary call graph, and the linked product closure from `tools/arm_alpha_build.py`.
Arenas are measured by `tools/resource_probe.c`, which drives the real `sl_runtime` over the
SIMULATED platform and prints the runtime's own counters. The probe's composition of each job
peak from its parts is checked, and a 1-byte mutation of the arena slack must be rejected.

**Results (WSL Ubuntu 24.04; arm-none-eabi-gcc 13.2.1, cc 13.3.0).**

| Measurement | Value |
|---|---|
| Product code, linked closure | 104,568 B text, 0 B data, 5,132 B bss; plus 7,508 B product instances = 12,640 B static |
| Product code, archive (all functions) | 122,708 B (text 101,144 + rodata 21,564), 5,152 B static |
| Emulated platform (never ships) | 8,100 B linked text (9,120 archive), 148,384 B device state |
| Harness (never ships) | 9,737 B linked text (14,659 archive), 44,144 B state |
| C library in the image | 66,193 B text, 2,672 B static; unattributed linker output 17,088 B text |
| Menu-only configuration (analysis build) | 53,105 B code, 146 functions, 13 modules, 5,128 B module static |
| Photographic configuration (analysis build) | 82,771 B code, 272 functions, 20 modules, 5,140 B module static |
| Session arena (menu-only) | 9,664 B |
| PPM job 3504 / 3596 / 8192 wide | 264,376 / 271,304 / 611,288 B; peaks with session 274,040 / 280,968 / 620,952 B |
| CR2 job at 3596 (fixture IMG_8676) | 295,832 B; peak with session 305,496 B |
| Worst static stack chain | 2,160 B from `sl_cx_iterate` (GUI draw path); per entry point, power-off 720 B, init 48 B, notify/filter/display 0–24 B |
| Per-step work bound | 8 input events, 16 image rows, queue 4; ≤ 146 steps for a 2,336-row job |
| Allocator behaviour (SL-022) | test_runtime 452, test_30d 502, test_cf 396, test_input_30d PASS, test_integrated 1342, 0 failed; controls 18/18, 15/15, 26/26, 15/15 rejected |
| Build gate (`--gate-only`) | OK: closure, budgets, 920 B worst frame, 27/27 modules classified, attribution reconciles, freeze 37/37 |

**Ticket disposition.** SL-020: the offline bounded-work portion is measured (8 events/16 rows/
146 steps); wall-clock, blocking and scheduler costs stay unknown. SL-021: the static chain is
2,160 B, a lower bound that excludes platform callees, libc frames and interrupt nesting; the
920 B frame was never a chain bound, and physical headroom stays unknown. SL-022: the churn,
alignment, overflow, double/foreign-release and failure-unwind tests pass on the consolidated
tree with all mutants rejected. SL-023: code, static data, simulator bytes, job peaks and stack
are reported separately, and no heap capacity is assumed; the 8192-wide image is now measured.

**Controls.** The arena composition is rejected when `ARENA_SLACK` is changed by one byte; the
menu-only set (53,105 B) is smaller than the same roots without the develop cut (82,451 B), and
the uncut control is larger than menu-only, so the cut is what separates the configurations.
The 74 runtime mutants above include the allocator churn and budget-boundary negatives.

**Not established.** No granted memory or free heap on a camera (R-28); no camera task stack or
interrupt nesting (R-16, R-24); no wall-clock or scheduler measurement (R-27); no menu-only
build (the sources have no switch; it is a reachable-set measurement); libc and platform frames
are outside the chain. The CR2 peak uses a private 12-bit 30D fixture copied to a temporary
directory; nothing from it is committed (SL-036).

### Self-review: offline resource budget (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** No new hardware assumption; every arena is stated as a requirement to be granted, and the absence of a grant is retained (R-24, R-28). |
| 2 | Identities, addresses, register meanings traced | **Pass.** No address is used; bytes come from the build artefacts and the runtime's own counters. |
| 3 | Related-model carry-over labelled | **Pass.** None. The 4,096 B message-task stack is a 30D `[RE]` figure used only to show what is not proven. |
| 4 | Performance estimates measured or labelled | **Pass.** Byte counts, peaks and step bounds are measured; timing, blocking, scheduler cost and physical stack headroom are explicitly unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Host builds and host execution only; the fixture is read and copied to a temporary directory; no camera, card, flash or NVRAM access. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real ARM objects, real linked closure, real runtime and allocator suites, real adapter; the platform below the contract is SIMULATED and labelled. Controls: composition mutation rejected, configuration-cut control, 74 runtime mutants. |
| 7 | Evidence tags | **Pass.** `[SRC]` for the tool, `[HOST]` for the results, `[RE]` for referenced firmware facts; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-24 (no loader or granted memory; camera stack unmeasured), R-27 (timing is a model),
R-28 (heap occupancy unmeasured). R-41 (host stdio in the frozen engine's closure) is closed by
this baseline's product-dep-closure work, so the alpha's dependency set no longer depends on it.

## Minimal-alpha acceptance suite (SL-024, SL-025) `[SRC]` `[HOST]` `[EMU]`

**2026-12-01, branch `test/alpha-acceptance-sl024-025`, base `6728c57`, isolated worktree.**
Lead only, no subagent. The suite is `arm_alpha/accept_minimal.c`: a second executable over
the **same** PORTABLE and EMULATED objects as `sl_alpha.elf` (`arm_alpha/Makefile`), with its
own Canon-side driver, stock-event accounting and LCD oracle. No new runtime, platform or
product code was added, and no product source was changed.

**What it accepts.** INIT (18 checks), MENU (39), STOCK (35), CAPS (39), MEMORY (19),
SHUTDOWN (22): 172 checks. MENU checks the LCD per pixel against the nearest live palette
entry after every draw, and distinguishes the normal-operation map (MENU = `0xA0`) from the
updater map (MENU silent, R-17). CAPS proves the policy's file capability set is empty and
every gated entry refuses without a card call, that Live View and Fusion are disabled with a
reason and no platform operation, and that only the dials produce UP/DOWN (no LEFT/RIGHT, no
physical UP/DOWN). MEMORY accepts exactly the measured session size and refuses one byte
short or no reserve as `SL_ERR_NOMEM` faults that return the display and leak nothing.
SHUTDOWN covers synchronous power-off, deferred release under a suspended step, no draw or
key after `STOPPED`, no card write during a shot, and an adapter that refuses to close with a
live grant.

**Results (WSL Ubuntu 24.04; gcc 13.3.0, arm-none-eabi-gcc 13.2.1, qemu-arm 8.2.2).**

| Run | Result |
|---|---|
| `make -C arm_alpha accept` | 172 checks, 0 failures (host) |
| `make -C arm_alpha accept-check` | ARM (qemu-arm) and host transcripts identical; 172 checks each |
| `make -C arm_alpha accept-controls` | 12/12 behavioural mutants rejected, each in its named area (display gate, key filter, logical Canon event, storage gate, power-off display, deferred release, failed-session fault, entry gesture, MENU-as-BACK, Fusion capability, disabled item, packed nibble order) |
| `make -C arm_alpha check` | unchanged: 82 checks, 0 failures each; `sl_alpha.elf` `8edbcfa55c30f0c310ff66695eae4ae9e081c3023e0a2967ed22606a523cdaae`; artifacts `ALPHA_CHART.JPG` `bc7a4af2…35b51ba8`, `ALPHA_30D_LCD.PPM` `ae54b828…7fae3c71`, ARM == host |
| `make -C arm_alpha controls` | 17/17 rejected (the alpha's own gates are unaffected) |
| `make -C arm_alpha gate` | gate result OK: ELF, budgets, stack, memory attribution, inventory, freeze, service boundary, persistence, core dependencies and product closure |
| `make -C runtime test` | test_runtime 452, test_30d 502, test_cf 396, test_input_30d PASS, test_integrated 1342; 0 failed |

**Disposition of the assigned issues.**

| Issue | State here |
|---|---|
| SL-024 (P1 BLOCKED: normal-context display lifetime and controls unverified) | **Addressed offline.** Acceptance now covers normal-context initialisation, entry from Canon's item, per-pixel expected LCD under the live palette, dial/SET/MENU-as-BACK navigation, exit, stock-event preservation, and the normal-vs-updater map distinction, with 12 controls. Physical controls remain `[RE]`/`[EMU]` (R-34) and the integrated exit is the entry-hook gesture, not a physical key (R-49). |
| SL-025 (P1 CANDIDATE: GUI may expose operations the platform refuses) | **Addressed offline.** The policy withholds storage and all eight file entry points refuse without a card call; develop is refused before the card; Live View and Fusion are disabled with an explicit reason, accept no adjustment, and reach no platform operation; no LEFT/RIGHT or physical UP/DOWN is mapped. The GUI capability flags remain product-local and are pinned unavailable (R-48). |

**Self-review (AGENTS.md checklist).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No hardware assumption added; every service is emulated and remains listed as unavailable (`docs/EMBEDDED_ARCHITECTURE.md` §5). |
| 2 | Identities and addresses traced | **Pass.** No address or register added. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** The session size is measured and used as the MEMORY boundary; no timing claim. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only; the suite writes no file and touches no camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real product code through its entry points over labelled emulations; every positive area has mutants that fail in the named area (12/12). |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open after this suite: R-24/R-28 (no granted memory; job arenas), R-29/R-35 (storage),
R-31/R-32/R-33 (hooks and the one-row window), R-34 (control names `[RE]` only), R-48 (GUI capability flags are product-local), R-49 (no
physical exit control in the integrated path), R-36/R-40 (no loader; FIR withheld).

## CF startup compatibility, independent assessment (2026-12-01, `research/30d-cf-startup-assess-a91e`): offline

Method and matrix: `docs/CF_STARTUP_ASSESSMENT.md`. No camera access, no deployment, no
firmware change. Nothing was written to a card, the flash, NVRAM or the MPU. No new `[RE]` fact
is claimed. The assessment reclassifies existing claims by evidence strength and adds one gap
in the plan (G1, canonical R-50; numbered R-28 on that branch).

| Claim | How verified | Tag |
|---|---|---|
| The only established CF startup route is the menu-launched FIR. No card autoload in the main firmware (scoped) | reruns of `cf_startup_check` and `cf_readonly_check`, plus the hardware record | `[EXEC]` / `[RE]` (existing) |
| The Canon manual documents CF Type I/II and Microdrive. Canon's update notes require a full battery or ACK-E2 and warn that power loss during the write may disable the camera. No Canon document describes autoload | public sources, §5 of the doc (manual read through a search summary; the update notes through a mirror) | `[DOC]` |
| The planned dump FIR has no output channel in the flasher | E7 (`cf_readonly_check` C1–C7) against the plan in `CF_STARTUP_LOADING.md` §7 | analysis over `[RE]` |

### Self-review: CF startup assessment (2026-12-01)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Sibling and community claims are kept apart, as I1–I6. |
| 2 | Addresses traced | **Pass.** Each address cites its existing doc and checker. |
| 3 | No carry-over from related models | **Pass.** The `AUTOEXEC`, card-marker and fallback claims stay "inferred". |
| 4 | Performance estimates | Does not apply. U7 is recorded as unmeasured. |
| 5 | Reversibility | **Pass.** Nothing is proposed for hardware. N8 (the flag write) stays behind M4. |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The checkers run on Canon's real 1.0.6 images. `lifecycle_check` is a model and supports nothing above `[RE]`. |
| 7 | Tags | **Pass.** No new `[EXEC]`, `[FEAT]` or `[RE]` claim. |

Regression and controls were run in WSL with Python 3.12.3 and capstone 5.0.7. The inputs are
read from the main checkout's git-ignored `artifacts/`:

- `cf_startup_check`: PASS, 4/4 controls rejected.
- `cf_readonly_check`: PASS, 6/6 controls rejected.
- `recovery_check`: PASS, 13/13 controls rejected. Input sha256 is
  `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f`. The script fails under
  `-I` (sibling import) and passes without it.
- `coexist_check`: PASS, 8/8 facts, 12/12 controls rejected.
- `lifecycle_check`: PASS, 5/5 controls behave as required.

Every checker exited 0. Nothing is built, so there is no build hash.

## Release readiness audit (2026-12-01, `audit/release-readiness-3f84941`): host, release withheld

Authoritative record: `docs/RELEASE_READINESS_LEDGER.md`. Base `3f84941`. Offline only. No
camera, card, flash, NVRAM or MPU access, and no subagent. Toolchain (WSL): Python 3.12.3,
`arm-none-eabi-gcc` 13.2.1 20231009, GNU Make 4.3, Unicorn 2.1.4. Canon inputs read in place:
FIR `1108426e…3722`, decryption `2f6c14d6…1a5f`.

| Claim | Evidence | Tag |
|---|---|---|
| The `3f84941` pipeline reproduces | exit 2 WITHHELD. Container `dfb5dc6f…9dbf`, payload `7d228a38…9533` and the three ARM artifacts equal the committed hashes, and `GATE.json` is byte-identical. `BUILD_INFO`/`MANIFEST`/`SHA256SUMS` did **not** reproduce: they named `604b605`, which lacks the pipeline (ledger C-7) | `[HOST]` |
| The gate had three bypasses | Probes against `evaluate_gate`: an empty route-B prerequisite list, all prerequisites `required:false`, and dropped recovery prerequisites each gave `deployable=True`; so did a `runtime-arm` payload label over a `sl_diag` container | `[HOST]` |
| The bypasses are closed | `ALPHA_CRITERIA` floor and `check_request_matches_build` (`adb21b7`). 3/4 probes now rejected. The 4th (an `EXEC` label citing an unrelated file) is a residual limit, controlled by process (ledger §4.3) | `[HOST]` |
| The new controls have failing cases | With `ALPHA_CRITERIA = {}`, gate control "a dropped alpha criterion is rejected" raises. With the request check removed, a relabelled request is accepted | `[HOST]` |
| Controls after the fix | `tools/test_fir_release.py`: 12/12 container mutants and 2/2 relabel mutants rejected, the acceptance check passes, 8/8 gate controls pass, real record WITHHELD | `[HOST]` |
| The records reproduce across checkouts | Built at `ecdeb19` (`git_tree_clean: true`) in this worktree and in a separate detached checkout. `GATE.json`, every artifact and both logs are identical. `BUILD_INFO` differs only in `git_branch` (`HEAD` when detached), and `MANIFEST`/`SHA256SUMS` only by that file's hash. `--gate-only` exits 2 and agrees | `[HOST]` |
| Runtime suites at `3f84941`, clean checkout | `make -C runtime test controls coexist`: 224 + 188 pass, 11/11 + 12/12 mutants rejected, coexist PASS, with `sl_runtime.c` checked out CRLF | `[HOST]` |

### Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** No new hardware claim. Every tier II–IV criterion stays at its recorded non-`EXEC` level |
| 2 | Identities and addresses traced | **Pass.** None added. The ledger cites existing `[RE]` facts (L1–L13, R1–R11) by source |
| 3 | No carry-over from related models | **Pass.** `SIBLING` and `COMMUNITY` facts are listed only as missing evidence. C-6 keeps R-14's cause from being read as evidence for route B |
| 4 | Performance estimates measured or labelled | **Pass.** None claimed. RAM and code figures are quoted with their tags |
| 5 | Reversibility and brick safety | **Pass.** Nothing deployed or written. The ledger states that IV-1 and IV-2 need an M4 write, which is not authorized here |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real Canon images, real builds and real containers. Gate probes run against the real records. No camera, so nothing above `[HOST]`/`[EMU]` |
| 7 | Evidence tags | **Pass.** `[RE]` and `[HOST]` only. Release recorded WITHHELD |

Open: R-40 (FIR loading gate), R-24, R-22. SL-001/SL-040 (no consolidated baseline). SL-035 (host alpha record).
SL-036 (14-bit untested). SL-037 (no tracked eol rule for C sources).
## Freestanding ARM runtime (2026-12-01, `platform/freestanding-arm-runtime-7d2c`): `[SRC]` `[HOST]` `[EMU]`

**Scope.** One isolated worktree and branch from `47bde7f`, consolidating the accepted
`d14546c` baseline (SL-015..SL-018 concurrency, R-41 dependency closure, SL-020..SL-023
offline resources, SL-024/SL-025 acceptance, the CF-startup assessment and the release-
readiness corrections), then one freestanding ARM runtime that links the canonical Silver
Lantern GUI with unsupported features disabled. Offline only; no camera, card, flash, NVRAM
or MPU access; no subagent, no deployment. The accepted alpha artifacts and the FIR records
are unchanged; the alpha record was regenerated for the harness reconciliation.

**What was built.** `arm_alpha/freestanding/` builds `sl_rt_ft.elf` with `-nostdlib`: no
crt0, libc, libm, `rdimon`, semihosting or dynamic linking. The image is the portable
product (policy, runtime, 30D adapter, file adapter/arbiter, key decoders, canonical GUI,
frozen engine) over the emulated 30D service body, plus a target-support layer
(`ft_libc.c`, `ft_math.c`, `ft_console.c`, `start.S`) and a verification entry. There is no
CF backend and no card, so storage is not simulated; the policy clears every file
capability and Live View/Fusion stay disabled in the canonical GUI. No updater-specific GUI
and no photography feature was added. Full write-up: `docs/FREESTANDING_RUNTIME.md`.

**Results (WSL Ubuntu 24.04; arm-none-eabi-gcc 13.2.1, cc 13.3.0, qemu-arm 8.2.2,
Python 3.12.3).**

| Gate | Result |
|---|---|
| ELF | ELF32 ARM ET_EXEC, EABI5 soft-float, `_start` entry, no dynamic section/interpreter/relocations, v5TE, no `__libc_init_array` |
| Dependency closure | `nm -u` empty; only `libgcc.a`; no libc/libm/rdimon/semihosting/stdout/allocator symbol; support ownership per object; product closure (PORTABLE objects only) 106,656 B text / 0 B data / 5,132 B bss, external classes only compiler runtime, memory/string, format, `abs`, `pow`; never reaches the console |
| Memory | text 128,568 B, data 4 B, bss 197,400 B, static total 325,972 B, stack 8,192 B + 64 B guard; no allocator; `g_emu` 142,752 B (device state), `g_expect` 38,400 B (harness); 64 KiB SIMULATED reserve |
| Stack | worst linked frame 912 B (`draw_detail_screen`); direct-call chains: `_start` 2,152 B, `sl_rt_step` 1,688 B, `sl_cx_iterate` 1,712 B, chain + 256 B margin ≤ 4,096 B and ≤ 8,192 B; guard canary intact |
| Behaviour | 49 checks, 0 failures on qemu-arm and host; transcript and frame byte-identical; frame `ae54b828…fae3c71` equals the accepted `ALPHA_30D_LCD.PPM`; two emulated runs identical |
| Unsupported features | no `sl_cf_emu_*`, no card, no file capability, no `sl_alpha`/`accept_minimal`, no `sl_gui_render_ppm`; Live View and Fusion disabled with a reason; canonical GUI linked |
| Reproducibility | two builds in separate directories byte-identical: `sl_rt_ft.elf` `927bfaa6fb90f71bf0294e3494b12c155b0ff8b325fbdba903024edf79e7848c` |
| Negative controls | 11/11 rejected: hosted allocator, libc/rdimon link, product closure reaching the console, text budget, 64 B frame ceiling, 512 B chain ceiling, changed image, card present, corrupted LCD, Live View advertised, Fusion advertised |

**Product closure** is the same accepted gate over PORTABLE objects alone (§4 of
`docs/EMBEDDED_ARCHITECTURE.md`). Its only new classification is `abs`; `pow` remains the
one math dependency and is now supplied by `ft_math.c` rather than libm. The colour and
film table digests of the ARM image and the host reference (which uses the platform's libm)
are identical for the measured inputs.

**Toolchain and commands.**

```
python3 tools/freestanding_check.py --gate-only
python3 tools/freestanding_check.py --controls
make -C arm_alpha/freestanding check
```

**Self-review (AGENTS.md checklist).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new hardware assumption; every service is emulated and listed unavailable. |
| 2 | Identities/addresses traced | **Pass.** None added; the image uses the contract only. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** Section sizes, frames, chains and reproducibility are measured; the chain is labelled a direct-call lower bound; timing and physical headroom are unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real product code through its entry points over labelled emulations; 11/11 mutants rejected. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only; no camera claim. |

Residuals: R-51 (target `pow` accuracy measured, not proven for every input), R-52 (direct-
call stack lower bound; indirect/platform frames and interrupt nesting excluded), R-53 (the
console is a qemu-only verification channel), R-54 (no loader/service body; not deployable).
**Accepted-harness reconciliation (2026-12-01).** The accepted concurrency correction
(`37021bd`, SL-015..SL-018) changed two policy semantics that the pre-existing alpha and
acceptance harnesses had not adopted:

1. a session-open fault leaves the raw `state` at FOREGROUND while the public
   `sl_cx_state()` reports BACKGROUND (the authority already names Canon); the harnesses now
   assert the public view, not the stale internal field;
2. a power-off that preempts `sl_rt_step` releases the session and returns **-1 from the
   same `sl_cx_iterate`**, not from the next one; the harnesses now assert that accepted
   contract.

The behavioural mutation seams in `arm_alpha/controls_accept.sh` and
`tools/arm_alpha_build.py` were retargeted to the consolidated policy (`cx_foreground`, the
deferred `cx_release` and the power-off owner write) because their old source patterns no
longer existed. No product source and no freestanding source changed.

| Run after reconciliation | Result |
|---|---|
| `make -C arm_alpha check` | 82 checks, 0 failures, ARM == host; `ALPHA_CHART.JPG` `bc7a4af2…`, `ALPHA_30D_LCD.PPM` `ae54b828…` (the recorded artifacts) |
| `make -C arm_alpha controls` | 19/19 rejected |
| `make -C arm_alpha gate` | gate result OK |
| `make -C arm_alpha accept-check` | 172 checks, 0 failures, ARM == host |
| `make -C arm_alpha accept-controls` | 12/12 rejected |

The alpha ELF hash recorded in `docs/ARM_ALPHA.md` §2 is the `6728c57` build; rebuilding from
this branch's harness source gives a different ELF hash because the harness object is part of
the image, while the generated photographic and LCD artifacts remain the recorded hashes.

## Normal-operation lifecycle (2026-12-01, `runtime/normal-lifecycle-a1c7`): offline

Base `47bde7f` (audit branch with the SL-015-SL-018 lifetime corrections and the SL-026-SL-033
storage corrections). Completes the normal-operation lifecycle on the existing policy
(`runtime/sl_coexist.c`) and runtime (`runtime/sl_runtime.c`) over the normal-operation 30D
adapter (`runtime/sl_30d.c`). No camera, card, flash or NVRAM access; no deployment. Every
result is `[SRC]`/`[HOST]`.

### Defects found and fixed

Two ordering defects were found. The readiness defect was reproduced with a scratch build
against the base policy before the fix; the init-preemption defect is reproduced by the
control that removes the post-init re-check (the L5 checks then fail). The regression checks
are now `runtime/test_lifecycle.c` L2/L5:

| Defect | Observation at `47bde7f` |
|---|---|
| Readiness inferred from a shot | `SHOOT_BEGIN` -> `SHOOT_END` before `CANON_READY` left the policy in `BACKGROUND` (not `WAIT_CANON`). A following `TOGGLE` opened `FOREGROUND` and the next `sl_cx_iterate` ran `sl_rt_init` (contract, capability and arena platform calls) before Canon's start-up was known complete, violating R1.1. |
| Preemption inside `sl_rt_init` | A `SHOOT_BEGIN`, `CANON_GUI` or synchronous `POWER_OFF` delivered from the session arena grant set `YIELD`/`BACKGROUND`/`STOPPED`, but the resumed `cx_iterate` went on to `sl_rt_step`: a runtime step while Canon shoots, after a display revocation, or after power-off. |

| Fix | Behaviour |
|---|---|
| Latched readiness | `sl_cx_t.canon_ready` is set only by `SL_CX_EV_CANON_READY`; `TOGGLE` requires it; `SHOOT_END` before readiness returns to `WAIT_CANON`; `CANON_READY` during a shot keeps `YIELD`. |
| Post-init re-check | After `sl_rt_init`, a pass whose state is no longer `FOREGROUND`, or that is shooting or powering off, does not call `sl_rt_step`, draws nothing, and lets the next pass release the session (SL-015). |
| Capture services withheld | The guest capability gate clears `SL_CAP_FRAME_ACQUIRE`, `SL_CAP_RAW_CAPTURE`, `SL_CAP_EXPOSURE_INFO`, live view/full-field preview, preview fps and RAW dimensions, in addition to every file bit and storage property. |

### `runtime/test_lifecycle.c` (normal-operation adapter, real policy and runtime)

Host: `cc` 13.3.0. **84 checks, 0 failing**, and `make lifecycle-controls` rejects **6/6**
mutants: readiness latch removed, post-init re-check removed, capture services not withheld,
session held while hidden, power-off keeps the display, hidden shutter opens a session.
The test links the 30D adapter over the emulated LCD/keys/reserve plus the emulated CF volume
(a mounted card below the withholding policy), the real `sl_coexist.c` and `sl_runtime.c`.

| Gate | Result |
|---|---|
| L1 capability gate | 30D base reports display/input and a mounted card; the policy reports no file bit, no storage property, no capture/frame/exposure flag, zero live view/fps/RAW size; a hostile base claiming all of them is stripped; four direct file calls return `SL_ERR_UNSUPPORTED` with zero card calls. |
| L2 event order | Pre-ready iterate makes no platform call; a pre-ready shot returns to `WAIT_CANON` and a toggle is refused; readiness during a shot stays `YIELD`; duplicate `READY`/`SHOOT_END`, a hidden shutter key and a duplicate `CANON_GUI` change nothing that matters; a stray `SHOOT_END` while open reconciles to `BACKGROUND` and releases on the next pass. |
| L3 hidden idle | 50 `BACKGROUND` steps: zero base platform calls, no arena, no draw, no authority transition. |
| L4 resource ownership | 32 open/step/exit cycles: one session arena (constant `session_bytes` and high-water), zero grants/handles/lock depth after each exit, exactly two display transitions per visit, no faults; a develop job with a mounted card is refused with zero card calls. |
| L5 init preemption | `SHOOT_BEGIN`/`CANON_GUI`/`POWER_OFF` inside the arena grant: no `sl_rt_step`, no draw, display returned, and `clean()` after the following pass; `POWER_OFF` leaves `STOPPED` and the task exits at `-1`. |
| L6 termination | Foreground, recording and hidden power-off: synchronous `STOPPED`, arena released, display `STOCK`, idempotent `-1`, no later event/key/draw/file reaches Canon; adapter shutdown idempotent. |
| L7 photography | Open + job request + shoot + exit: no card call, no write, no create. |

### Regression (clean rebuild, same worktree)

- `make clean && make test`: `test_runtime` 452, `test_30d` 502, `test_cf` 542,
  `test_integrated` 1342, `test_lifecycle` 84 passed, 0 failed; `test_input_30d` PASS.
- `make controls`: runtime 18/18, 30D adapter 15/15, file adapter 34/34, integrated 15/15,
  lifecycle 6/6 mutants rejected.
- `make coexist`: PASS (V1-V10); `make coexist-controls`: 5/5 rejected.
- `make arm`: stack gate OK (worst frame 920 B), libc gate OK, `libslruntime.a` text
  119,609 B. `make -C arm_alpha check`: 82 checks, 0 failures; ARM == host for
  `ALPHA_CHART.JPG` (`bc7a4af20b991993`) and `ALPHA_30D_LCD.PPM` (`ae54b8282801b024`).
- Hashes: `build/host/test_lifecycle`
  `4b5be5d98f0f2dd79b099ebdbf2c8e4c138b7abb4bd5fd4a1e75d2f117e8de75`;
  `build/arm/libslruntime.a`
  `84a61be15b4e5d79fa4c6bdf3730b63f3e7fbcb61e642761ddd944b8cfd2b04b`;
  `build/arm/sl_coexist.o`
  `65de5a955d589c71af31c475cab277942dfe3dd902e2baf8981ae5998959c69f`;
  `build/arm/sl_30d.o`
  `9a69a37359f03f7e0e562a653f37e8238d5990ab25b0e28442e6019792faa92f`.
  Sources: `sl_coexist.c`
  `eb8f961c6d79e4ce6c088a1cd8e04620b7a98a2989de030dfef77ccc1d0adc24`,
  `sl_coexist.h`
  `76948389dffea4979d5e2e7165426f4bdbe076c4eb9f134fe4b9e69a42512108`,
  `test_lifecycle.c`
  `31d7aaea748a86b967f2f329513f8656c313d141bdf13c8845c7ab0e1ca2add5`,
  `controls_lifecycle.sh`
  `59dc542ed69b6b3a5007bff574ecd375469cd9ec9dadd36926f5f3ee44606214`.
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1 20231009.

### Self-review: normal-operation lifecycle (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The lifecycle uses the existing 30D facts (task priorities, `MainCtrl` key path, capture event flag, `0x5C` power handler; K2/K5/K8/K10) and the normal-operation display/input/FIO boundary. The adapter is still `[SRC]` over emulated services; no new hardware claim. |
| 2 | Identities and addresses traced | **Pass.** No new address. `tools/coexist_check.py` still re-derives K1-K10 from the same 1.0.6 header constants. |
| 3 | Related-model carry-over labelled | **Pass.** None used; the readiness/key/capture/power hooks remain labelled integration contracts (SL-019, R-32). |
| 4 | Performance estimates measured or labelled | **Pass.** No new timing claim; the lifecycle test uses modelled costs only in `test_coexist`. The L3 idle result is a call/ownership count, not a measurement. |
| 5 | Reversibility / brick safety | **Pass.** Host and arm-none-eabi compile; emulated card and services; no camera, flash, NVRAM, bootflag or card write. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real policy, runtime, adapter, file adapter, arbiter and emulated card; the two defects were reproduced at the base and each new behaviour has a rejected mutant. The Canon side and services remain labelled models, so the result is `[SRC]`/`[HOST]` only. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: no loader for a normal camera context (P09/P10/U05 remain BLOCKED); the readiness, key,
capture and power hooks remain integration contracts (SL-019/R-32); concurrent storage stays
withheld (R-29); the RAM/code budget is still the emulated target (R-24).

## MENU+SET visibility chord (2026-12-01, `input/menu-set-chord-90f0`): offline

Method and scope: `runtime/sl_input_30d.[ch]` grows a MENU+SET chord recogniser in the
normal-operation input layer; `runtime/test_input_30d.c` drives it, the real coexist policy
and the real GUI model; `runtime/controls_input_30d.sh` mutates the recogniser. No camera
access, no firmware change, no deployment, no write of any kind. Everything below is
`[SRC]`/`[HOST]`; the press/release source is a host model, not a 30D measurement.

| Claim | How verified | Tag |
|---|---|---|
| MENU+SET toggles SL visibility exactly once per overlap, whichever key goes down first | `runtime/test_input_30d.c`: both orders through the recogniser; `PASS: 0 failing checks` | `[SRC]` `[HOST]` |
| Auto-repeat while both keys stay down does not toggle again; a release arms the next overlap and releases in either order are inert | 64 repeat presses counted to zero extra toggles; both release orderings and a re-press of the second key | `[SRC]` `[HOST]` |
| A lone MENU or SET press, a dial, a button, a hardware/status or unknown class never activates the chord, and non-chord classes do not disturb an overlap | 32 lone-key cycles, six non-chord classes mid-overlap, unpaired releases | `[SRC]` `[HOST]` |
| The chord is gated on a MENU/SET held-state source; the evidenced default is unavailable, an unknown source fails closed, and a gated detector touches no state | `SL_30D_KEY_STATE_UNAVAILABLE`, value 7 and a zeroed detector all report nothing; `c.held == 0 && c.fired == 0` | `[SRC]` `[HOST]` |
| Ordinary MENU, SET, dial and shutter behaviour is unchanged | existing class/routing/menu checks stay green: `test_runtime` 452, `test_30d` 502, `test_cf` 542, `test_integrated` 1342, 0 failed; `test_input_30d` 259 checks, 0 failing | `[SRC]` `[HOST]` |
| The recogniser's toggle drives the real policy: `WAIT_CANON` ignores it, `BACKGROUND`/`FOREGROUND` flip once per overlap, a half shutter returns the screen and release does not undo it | `chord_apply` calls `sl_cx_notify(SL_CX_EV_TOGGLE)`; policy state checked at each step | `[SRC]` `[HOST]` |
| Seven chord mutants are rejected: gate ignored, first key alone, held repeat, no re-arm, MENU-first-only, unrelated class clearing the overlap, unknown source opened | `make normal-input-controls`: `7/7 mutants rejected` | `[SRC]` `[HOST]` |
| The new code adds no ARM stack frame | `make arm`: `sl_30d_chord_init/enabled/update` 0 B; stack budget still 920 B worst case (GUI render) | `[SRC]` `[HOST]` |

Commands (WSL, `runtime/` unless noted): `make normal-input` → `PASS: 0 failing checks`;
`make normal-input-controls` → `7/7 mutants rejected`; `make test` → the four suites above;
`make controls` → 18/18, 15/15, 34/34, 7/7 and 15/15 mutants rejected; `make coexist` → `PASS`;
`make arm` → stack and libc gates OK, `libslruntime.a` text 119,657 B. Toolchain: gcc 13.3.0
(Ubuntu 13.3.0-6ubuntu2~24.04.1), arm-none-eabi-gcc 13.2.1 20231009.

Hashes (SHA-256, full):

```
a9aeea06780acd0e32277ecb647461267eab4a4a40938993dbd1019b5100df8d  runtime/sl_input_30d.c
410b7a641e6a7a9eb1888399054b365bab6916d2f80020bc0bc0d8d2868c3c25  runtime/sl_input_30d.h
b72a975742df4ff969c2a73f17fd380a979203f01b9b1614680c7901628c1256  runtime/test_input_30d.c
62c507d0ddc1d45d4b0ed10bab0ca91047a93410b073c94b93104ba51a5fac56  runtime/controls_input_30d.sh
fb56cfd07c75d4fec22d30177b9ac82e3d522058c83fd12c0712c32b5efb1540  runtime/Makefile
4ba0343d7a6d75fdf90babacf3ba3ada6bb089fd0e02ce40b4d593760b7a0834  runtime/build/host/test_input_30d
1eb02478a8ab3732aaea8f0ea0c70aab4e918aec0b8902675b9c6e120a386af9  runtime/build/arm/libslruntime.a
```

### Self-review: MENU+SET chord (AGENTS.md checklist)

Lead self-review; no subagent used.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass with scope.** MENU `0xA0` and SET `0xA6` are Canon's own normal-operation map (`[RE]`/`[EMU]`, `docs/NORMAL_INPUT_30D.md`); SET is hardware-tested in the updater. No release state is assumed: the gate is closed by default. |
| 2 | Identities and addresses traced | **Pass.** No new address; the chord uses the already-traced classes. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** No timing claim; ARM frames measured at 0 B. |
| 5 | Reversibility / brick safety | **Pass.** Host and cross-compile only; no camera, card, flash, NVRAM or bootflag access. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real recogniser, policy and GUI model; the Canon side and the press/release source are labelled models. Seven mutants prove each chord guard can fail. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-56 (no evidenced MENU/SET held-state source; the chord stays gated off on the 30D),
R-34 (normal-operation names are `[RE]`, not recorded), R-17 (MENU still unknown in the
updater), R-14/R-20 (no loader or MPU session resume), R-24 (no RAM/stack context).

## Normal-operation GUI display adapter (2026-12-01, `gui/normal-display-adapter`): offline

Base `47bde7f`, unique isolated branch `gui/normal-display-adapter`. The callback-side display
adapter for the canonical GUI (`runtime/sl_gui_d30.c`) is implemented over the 30D
normal-operation display evidence, with the shared packed-4bpp mapping moved into
`runtime/sl_30d_pixel.c`. It preserves Canon ownership (single authority, window-only draws,
per-row re-check), refuses to draw during a capture (before the frame and per row), restores
stock by stopping and leaving the repaint to Canon's own `gui_redraw`, and fails closed where
the physical interface is unverified (no callback installation, no window lifecycle, no
palette writes, no Canon draw primitives, no non-320x240 context, no missing capture signal).
The updater dialog is not targeted or used. Details, controls and the self-review:
`docs/GUI_DISPLAY_30D.md`.

### Commands and results (WSL, clean rebuild)

- `cd runtime && make test`: `test_runtime` 452, `test_30d` 502, `test_cf` 542,
  `test_integrated` 1342 and `test_gui_d30` **203** passed, 0 failed; `test_input_30d` PASS.
- `cd runtime && make controls`: 18/18 runtime, 15/15 30D adapter, 34/34 file adapter,
  15/15 integrated and **12/12 GUI display** mutants rejected.
- `cd runtime && make arm`: stack gate OK (worst frame 920 B), libc gate OK,
  `libslruntime.a` text 121,709 B.
- `cd gui && make test && make controls`: 279 + 661 checks passed, 14/14 mutants rejected.
- `python3 tools/arm_alpha_build.py`: 82 checks on armv5te and on the host, 0 failures;
  reproducible second run; ARM and host artifacts byte-identical; text 196,508 B,
  data 2,024 B, BSS 206,284 B (within 196,608 / 4,096 / 360,448); 29/29 linked modules
  classified and documented; ELF SHA-256 `debe1ee00f28556f973f3e3f6045142177374aac9c8f2f49e0f812c5129d86a3`.
- `python3 tools/arm_alpha_build.py --controls`: 17/17 gate controls rejected, including the
  module-inventory, core-dependency, persistence and product-closure controls.
- Toolchain: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1); arm-none-eabi-gcc 13.2.1 20231009;
  qemu-arm 8.2.2.

`sl_gui_d30.o` and `sl_30d_pixel.o` are in the product link set; the adapter entry points are product-closure roots and pull the pixel module in.
The alpha harness does not yet invoke a Canon callback, so the linker drops them from the
emulated image and its budget is unchanged. Source hashes are recorded in
`docs/GUI_DISPLAY_30D.md` section 7.

### Self-review: normal-operation GUI display adapter (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Context lifetime, window ownership, packed 4bpp addressing and the live-palette interpretation are 30D 1.0.6 `[RE]`/`[EMU]` facts; the capture signal is the `CaptureEventFlag`/SCap path and stays an integration point (R-32). |
| 2 | Identities, addresses, register meanings traced | **Pass.** No new address; the adapter consumes the already-traced service view. |
| 3 | Related-model carry-over labelled | **Pass.** None used; the updater dialog is out of scope. |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** No timing claim; ARM stack measured, worst frame 920 B. |
| 5 | Reversibility / brick safety | **Pass.** Host and ARM compile only; the LCD is emulated memory; no flash, bootflag, card or NVRAM write. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real adapter, renderer, model, authority and coexistence model over the SIMULATED service body; every guard has a rejected mutant. No tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-26 (the callback installation, the live palette values and the blit cost remain
unverified on hardware), R-27 (window size/redraw frequency unmeasured). No camera claim.

## Canonical normal-operation runtime (2026-12-01, `integration/normal-operation-5e21`): `[SRC]` `[HOST]` `[EMU]`, offline

**Scope.** One isolated worktree and branch from `a725b25` (the freestanding ARM runtime)
integrating four branches that each started at `47bde7f`: `19435b1` route-B autoload
(`70f1fa7`, `a8fc88d` here), `1bf179b` normal-operation lifecycle (`7387861`, `263c801`),
`146029d` MENU+SET chord (`39bc29e`) and `a293fa3` callback-side GUI display adapter
(`376d05f`), followed by `bf36de4` (integration fixes) and the regenerated records `461e479`
(ARM alpha) and `153866e` (freestanding). Target: MENU+SET activation with stock photography
preserved. Offline only; no camera, card, flash, bootflag, NVRAM or MPU access; no subagent,
no new feature, no deployment.

**Interface conflicts and how each was resolved.**

| Conflict | Resolution |
|---|---|
| `sl_coexist.c`: the lifecycle branch wrote `state` from SL's task and used `in_step`; `a725b25` has one lifetime owner (`rt_busy`), SL never writes `state` except STOPPED, and the public view is `sl_cx_state()` | Kept the `a725b25` ownership design. Added the lifecycle's readiness latch (`canon_ready`; TOGGLE needs it; SHOOT_END before READY returns to WAIT_CANON), the capture-service withholding in `fw_caps`, and the post-`sl_rt_init` re-check expressed as `if (!cx_foreground(cx)) return` (no state write). |
| `test_lifecycle.c` asserted the lifecycle branch's semantics | The same two reconciliations `a725b25` made for the alpha harnesses: assert `sl_cx_state()` (not the raw field) after a reconcile, and a power-off inside the arena grant releases the session in the same `sl_cx_iterate` (returns -1, `deferred_releases == 1`, `clean()`). 84 checks, unchanged count. |
| Mutation seams that named moved code | `controls_lifecycle.sh` (post-init re-check, hidden session release), `controls_accept.sh` (entry gesture now names the latched toggle; nibble order now mutates `sl_30d_pixel.c`), `tools/arm_alpha_build.py` A1 (anchors before the capture-service gate). Each retargeted control is rejected again. |
| `sl_30d.h` included `sl_gui_display.h` (base) vs `sl_30d_pixel.h` (GUI) | Both. `controls_30d.sh` keeps the base's per-row `guest_permitted` mutant and the GUI branch's pixel-module mutants. |
| Freestanding PORTABLE list (drift-gated against `arm_alpha/Makefile`) | Gains `sl_30d_pixel.c` and `sl_gui_d30.c` with their headers. |
| Risk ID collisions (both new rows were R-48) | Autoload risk is **R-55**, chord risk is **R-56**; references in `PROJECT_STATE.md`, `VERIFICATION.md`, `docs/NORMAL_INPUT_30D.md` and `runtime/README.md` follow. |
| `runtime/controls_integrated.sh` committed as UTF-16 in `37021bd` | `make controls` stopped there with Error 126 at `a725b25`; re-encoded UTF-8/LF, now runs (12/12). |

One attempted change was reverted: making `sl_cx_notify` read the effective state broke the
alpha's exit protocol (the harness hands the authority back, then sends TOGGLE, and relies on
TOGGLE closing a raw FOREGROUND). The behaviour it targeted is recorded as R-58.

**Results (WSL Ubuntu 24.04; arm-none-eabi-gcc 13.2.1 20231009, cc 13.3.0, qemu-arm 8.2.2,
Python 3.12.3).**

| Run | Result |
|---|---|
| `make -C runtime test` | runtime 452, 30d 502, cf 542, input PASS, integrated 1342, lifecycle 84, gui_d30 203; 0 failed |
| `make -C runtime controls` | 18 + 15 + 34 + 7 + 12 + 6 + 12 mutants, all rejected |
| `make -C runtime interleave` / `interleave-opt` / `interleave-controls` | PASS at -O1, -O0, -O2, -O3, -Os (ASan); 11/11 rejected |
| `make -C runtime coexist` / `coexist-controls` / `coexist-arm-run` | PASS / all rejected / PASS under qemu-arm |
| `make -C runtime normal-input-controls` / `lifecycle-controls` | 7/7 / 6/6 rejected |
| `make -C runtime arm` | stack budget OK, worst frame 920 B (`draw_detail_screen`) |
| `make -C arm_alpha check` | 82 checks, 0 failures, ARM == host; `ALPHA_CHART.JPG` `bc7a4af2…`, `ALPHA_30D_LCD.PPM` `ae54b828…` (recorded artifacts unchanged) |
| `make -C arm_alpha controls` / `gate` | 19/19 rejected / gate result OK |
| `make -C arm_alpha accept-check` / `accept-controls` | 172 checks, 0 failures, ARM == host / 12/12 rejected |
| `python3 tools/arm_alpha_build.py --require-clean` (at `bf36de4`) | `sl_alpha.elf` `2ff966a8d1df0eecaa0f80b12eab4717ce376a604e6f7de1816a3faeab01c6b3`, identical to the `make check` build; record `release/arm/v0.1.0-alpha/` |
| `python3 tools/freestanding_check.py --gate-only` / `--controls` / `--record --require-clean` (at `461e479`) | 49/49, two builds byte-identical, `sl_rt_ft.elf` `0de3efba08f424c02169e720e2fa858007ec8c93684f2a2d5c6a8b1b8091d6e8`, text 128,672 B / bss 197,400 B; 11/11 rejected |
| `make -C arm_alpha/freestanding check` | ARM freestanding == host reference (transcript and LCD frame) |
| `payload/autoload/check.sh` (local decrypted 1.0.6 ROM) | RESULT: PASS, **artifact deployable: False**; 7/7 gate controls; seven prerequisites still UNKNOWN/SIBLING/RE/BLOCKED |
| `tools/test_fir_release.py` | **Not run**: needs the operator-owned official FIR and its decryption. FIR files unchanged by this branch; the FIR gate stays WITHHELD. |

**RAM-only operation, recovery and release gates.** No source in this branch writes the
bootflag, flash, NVRAM or the card in concurrent mode: the persistence gate covers the two new
camera-facing sources (`sl_30d_pixel.c`, `sl_gui_d30.c`), storage stays withheld (A1, R-29),
the autoload gate stays `deployable: false`, and the M4 flag step, R-18 and R-22 recovery
requirements are unchanged.

**Physical-readiness verdict: NOT READY. No physical test of this runtime is authorised by
this evidence.** Each blocker is specific and none is closed offline:

1. **MENU+SET cannot activate SL on a 30D.** The chord needs MENU/SET held state; the evidenced
   key path delivers one event per press and no MENU/SET release (R-56), so the detector is
   gated `SL_30D_KEY_STATE_UNAVAILABLE` and is not wired into either image's key hook. Both
   images enter SL through an emulated "Silver Lantern" item in Canon's stock menu, which a
   stock 30D does not have. There is therefore no physically available entry gesture, and no
   physical exit either (R-49).
2. **Even with a held-state source, the chord interferes with stock behaviour.** In
   BACKGROUND the key filter passes MENU and SET to Canon, so the gesture opens Canon's menu
   and acts on it before SL takes the screen (R-57), and the first gesture after an SL fault
   is swallowed (R-58).
3. **No load path.** Route B is `deployable: false` (R-55; bootloader load base, entry and
   pre-Canon RAM state unknown, R-50); the FIR route is WITHHELD; there is no loader or
   camera service body (R-54).
4. **No draw context.** On a camera `display_begin` succeeds only inside Canon's window
   callback; the SL-task present path works only in the emulator, and `sl_gui_d30` fails
   closed because callback installation and window creation are unverified (R-26).
5. **No granted memory** for 305,496 B of CR2-job arenas, or for the session (R-28).

Stock photography is preserved **in emulation only**: the shutter always passes, a capture
revokes the display before the next row, and capture services are withheld (A4, L-series,
interleave). That is `[HOST]`/`[EMU]` evidence, not `[EXEC]`.

**Self-review (AGENTS.md checklist).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new assumption; the chord gate stays closed for lack of 30D evidence. |
| 2 | Identities/addresses traced | **Pass.** None added. |
| 3 | Related-model carry-over labelled | **Pass.** The autoload load base remains `[SIBLING]` (R-55). |
| 4 | Performance estimates measured or labelled | **Pass.** Sizes, frames and hashes measured; no timing claim. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real product code over labelled emulations; every retargeted control rejected. The FIR tests were not run (operator inputs absent). |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open: R-26, R-28, R-49, R-50, R-54, R-55, R-56, R-57, R-58. No camera claim.

## JUMP toggles Silver Lantern (2026-12-01, `input/jump-toggle-7a31`): `[RE]` `[EMU]` `[SRC]` `[HOST]`, offline

**Scope.** Isolated worktree and branch from `80fb681`. MENU+SET activation is replaced by
one JUMP press that opens Silver Lantern and the next that closes it; the emulated "Silver
Lantern" stock-menu item and the directionless `SL_CX_EV_TOGGLE` are removed. Offline only:
no camera, card, flash, bootflag, NVRAM or MPU access; no subagent; no deployment (the
release records under `release/` are not regenerated).

**JUMP identification `[RE]` `[EMU]`.** Investigated only JUMP's event mapping in the
decrypted 1.0.6 `MAIN_FIRMWARE` (details: `RESEARCH.md` §4k, `docs/NORMAL_INPUT_30D.md` §3.1).
Canon's playback command switch `0xFF82D6A8` starts its jump dialog (`0xFF854920(1)`,
`[GUI] StartPlJumpNApp`) on command `0x810`; only event 8 sends `0x810` (all events
`0x00..0x61` emulated) and only class `0xA2` posts event 8 (all classes `0xA0..0xBF`, params
0/1, emulated). `0xA2`'s handler `0xFF81B9C4` ignores the parameter and posts one event per
message, so no held state is needed.

**Change.**

| Layer | Change |
|---|---|
| `runtime/sl_input_30d.[ch]` | `0xA2` classifies as `SL_30D_KEY_JUMP` (count 1, any parameter); the chord recogniser, its gate and its types are deleted |
| `runtime/sl_coexist.[ch]` | `sl_cx_jump(cx, canon_playback)`: closes SL when it is on screen, opens it from any Canon screen except playback when Canon is up, not shooting and not powering off; returns 1 when SL used the press (Canon never sees it). Decides from `sl_cx_state()` (R-58). `SL_CX_EV_TOGGLE` removed; `consumed`/`passed` stay navigation-key counters |
| `gui/sl_gui_coexist.[ch]` | no stock SL item; `playback`/`jumps` Canon state; `SL_GUI_COEX_JUMP` (guest: exit; stock: Canon's JUMP); `enter` refuses `PLAYBACK` instead of requiring the stock menu |
| harnesses | alpha, acceptance, freestanding and `test_integrated` route `0xA2` through `sl_cx_jump` and enter/exit with JUMP; a passed JUMP goes to the stock model |
| gates | `sl_cx_jump` added to the product roots (`tools/arm_alpha_build.py`) and the freestanding stack roots; `tools/normal_input_check.py` gains F5/E5 and two controls |

**Results (WSL Ubuntu 24.04; cc 13.3.0, arm-none-eabi-gcc 13.2.1 20231009, qemu-arm 8.2.2,
Python 3.12.3, capstone 5.0.7, unicorn 2.1.4).** Baseline: the same commands on an export of
`80fb681` all passed.

| Run | Result |
|---|---|
| `python3 tools/normal_input_check.py <item1_MAIN_FIRMWARE.bin>` | F1..F5, E1..E5 ok; 9/9 controls rejected (was 7/7) |
| `make -C runtime test` | runtime 452, 30d 502, cf 542, input 377 ok / 0 failing, integrated 1508, lifecycle 84, gui_d30 204; 0 failed |
| `make -C runtime controls` | 18 + 15 + 34 + 7 + 13 + 6 + 12, all rejected |
| `make -C runtime normal-input-controls` | 7/7 JUMP mutants rejected (classified as hardware, read from another class, playback JUMP taken, raw state decides, used JUMP passed to Canon, close keeps / open does not take the screen) |
| `make -C runtime interleave` / `interleave-opt` / `interleave-controls` | PASS at -O1, -O0, -O2, -O3, -Os (ASan); all rejected |
| `make -C runtime coexist` / `coexist-controls` / `coexist-arm-run` / `lifecycle-controls` | PASS / all rejected / PASS under qemu-arm / 6/6 |
| `make -C runtime arm` | stack budget OK; `sl_cx_jump` 16 B static frame; `libslruntime.a` text 122,137 B |
| `make -C gui test` / `controls` | 279 + 674 passed / 16/16 rejected (new: entry during playback, JUMP does not close, playback JUMP not Canon's) |
| `make -C arm_alpha check` / `gate` / `controls` | 83 checks, 0 failures, ARM == host, `ALPHA_CHART.JPG` `bc7a4af2…`, `ALPHA_30D_LCD.PPM` `ae54b828…` (unchanged) / OK / 19/19 |
| `make -C arm_alpha accept-check` / `accept-controls` | 173 checks, 0 failures, ARM == host / 13/13 (new: playback JUMP taken) |
| `make -C arm_alpha/freestanding check`; `tools/freestanding_check.py --gate-only` / `--controls` | ARM == host / 50 checks, two builds byte-identical / 11/11 |

`runtime/controls_integrated.sh`'s "GUI entry does not claim the display" mutated
`sl_gui_coexist_enter`, which the integrated test no longer uses for entry; it was accepted,
and is retargeted to the real entry path ("JUMP entry does not claim the display", on
`sl_cx_jump`) plus "playback JUMP opens SL". Both are rejected.

Reproducible builds (SHA-256): `arm_alpha/build/sl_alpha.elf`
`dc128f4f993e4832505c22571a16f9067739fa9f2f22a1025b2d6098459350e9` (rebuilt in a separate
directory: identical); `sl_rt_ft.elf`
`40f1fb63062394e7a0f96949c778c04859f6d53854aac14d3eebf6874c5cf998` (two directories identical;
text 128,652 B, bss 197,400 B).

**Verified behaviour (host/emulator).** Activation: one `0xA2` opens SL from the shooting
screen or over Canon's open menu, the stock handler sees no key and its menu state is
unchanged; MENU+SET opens nothing. Navigation: QCD, SET and MENU-as-BACK reach SL in order
while it is open. Exit: the next JUMP closes SL, the session and arena are released on SL's
next step, and every key is Canon's again; 64 presses alternate exactly. Playback: JUMP
always passes and Canon's model counts its image jump. Shutter priority: a half or full
press closes SL and passes; during a shot JUMP is Canon's; SHOOT_BEGIN between rows stops
SL (A4). R-58: after a bare authority grant the first JUMP opens SL.

**Self-review (AGENTS.md checklist).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** `0xA2` = JUMP is derived from the 30D 1.0.6 image's own playback jump path, not from another body or from memory. It is not hardware-logged; press count, playback source and hook placement are R-59. |
| 2 | Identities/addresses traced | **Pass.** Every new address is re-derived on each run by `tools/normal_input_check.py` F5/E5 and noted in `RESEARCH.md` §4k. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** `sl_cx_jump` is O(1), no platform call, 16 B frame (measured). |
| 5 | Reversibility / brick safety | **Pass.** Host, Unicorn and qemu only; nothing written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Canon's real code under Unicorn for the mapping; the real policy, runtime, adapter and GUI over labelled emulations; every positive test has a rejected mutant. |
| 7 | Evidence tags | **Pass.** `[RE]`/`[EMU]`/`[SRC]`/`[HOST]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Closed: R-49 (physical exit), R-56, R-57, R-58. Open: R-59 (JUMP on the camera), and the
physical-readiness blockers of the previous entry other than the entry gesture: R-26, R-28,
R-50, R-54, R-55. No camera claim.

## Bootloader fact probe: the R-50/R-55 loading prerequisite (2026-12-01, `platform/normal-load-prereq-4d1a`): `[SRC]` `[HOST]` `[EMU]`, offline

**Scope.** Isolated worktree and branch from `728d0aa`. The task was to establish the missing
normal-operation loading prerequisite in R-50/R-55 and to investigate only the exact missing
bootloader compatibility facts. Offline only: no camera, card, flash, bootflag, NVRAM or MPU
access; no subagent; no deployment. GUI, input, photography engine and runtime sources are
unchanged (`sl_text.c` and `sl_input.c` are compiled as they are). The release records and
`FIR_MANIFEST.md` are not touched.

**Result.** R-50's channel is chosen and built. A route-A, write-free `30D00107.FIR` shows route
B's go/no-go facts on 32 pages stepped with the QCD. It reads only `[0xF87F0000, 0xF8800000)`,
the window Canon's flasher digests in its type-5 handler (`0x8029D4`, called at `0x8045E4`;
`0x8029F4`–`0x802A00`). The probe reads nothing before the first SET or dial event, so Canon's
`{0x61,1}` handshake is not delayed. The fact-to-page map, safety case and M1 hand-off are in
`docs/BOOTLOADER_PROBE_30D.md`.

**Commands and results** (WSL Ubuntu; arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3,
unicorn 2.1.4, capstone 5.0.7; inputs `30d00106.fir` `1108426e…3722`, decrypted
`2f6c14d6…591a5f`, `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`, all outside the repository).

| Run | Result |
|---|---|
| `bash payload/text/build_bootprobe.sh` | links without libgcc; blob 4,580 B; static frames: draw chain 136 B to Canon's text call (the same as the hardware-run key-log client), read chain 104 B |
| `python3 -I tools/bootprobe_fir.py <fir> <dec> build/bootprobe/bootprobe.bin <out>` | window fact ok and its moved-window control rejected; `selfcheck` 6 flasher bytes (`0x801C60`, `0x806280`), error-dialog path; Canon relay control ok; ROMs A (sibling-shaped, hand-written facts), B (erased), C (random), D (edges), E (`NFF` cap, `USED 10000`): 32/32 pages == host model each, zero ROM reads before the first key, navigation through Canon's real dispatcher and case 7, confined, glyphs fit; **controls 10/10 rejected**; `RESULT: PASS` |
| Instruction count (Unicorn, measured) | first read 6.0–7.7 M; later draw 1,512; key 85. Wall time on the camera not measured |
| `python3 -I tools/transition_audit.py <fir> <dec> <main> <probe FIR>` | P1–P10 and audit controls ok; probe FIR hosted, 2 words, **fails=F** (proxy on the search keys `0xF0000004`/`0xF8000000`/`0xF8000004`; no store, see below); `RESULT: PASS` |

Reproducible build: two fresh output directories gave the same blob
`640954d4d914d971eec5d807f803e6112c8d29a7a0b1e0a091e33ba16614761a` and the same FIR
`cb04b836f96191bf56aa3a750e0643654e7c06fba6f0a53d9e604ac41695fbc6` (1,072,100 B).

Rule F. The audit's hosted-build check is a static proxy: it flags any guest literal at or
above `0xF0000000`. Here it flags the probe's search keys, which are compared against ROM
words and never dereferenced. It does not see the read base, which is built from immediates.
The no-store evidence is the emulated write confinement (stack and blob only, every page of
five ROMs), the ROM mapped read-only, and the rejected `strb` mutant. The keys are not
disguised to pass the proxy; the M1 reviewer has to accept F explicitly (R-60).

**Self-review (AGENTS.md checklist, M1 design).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The window (Canon's type-5 digest), the 30D card loader (`[EXEC]` FIR runs plus `[RE]` P2–P4) and the I/O paths (`[EXEC]` `[FEAT]`) are 30D evidence. Protection-unit coverage of the window on the error path is inferred from Canon's own read, not traced (R-60) |
| 2 | Identities/addresses traced | **Pass.** New: `0x8045E4`, `0x8029D4`, `0x8029F4`–`0x802A00` (checked on every run), the PU setters `0x8D96AC`/`0x8FE9D8` (noted, not relied on); `RESEARCH.md` §4o |
| 3 | Related-model carry-over labelled | **Pass.** The sibling markers, the mirror base and `0x00800000` are search targets; nothing is read through the mirror |
| 4 | Performance measured or labelled | **Pass.** Instruction counts measured in emulation; wall time not claimed |
| 5 | Reversibility / brick safety | **Pass.** Read-only, route A, Canon's write-free error path, no MPU message, no card write. The worst case is a frozen dialog, recovered by a battery pull (`[EXEC]` E4) |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real blob runs through Canon's real dispatcher and case 7 under Unicorn and is compared with an independent model and zlib. The ROMs are synthetic, so this is `[EMU]`/`[HOST]`; 10 controls plus the window-fact control |
| 7 | Evidence tags | **Pass.** No new `[EXEC]`/`[FEAT]`/`[PHOTO]` |

R-50: mitigated offline, open until the M1 run. R-55: narrowed and open; B-R1/B2 close only
after the probe has run on the camera. New: R-60. The physical run needs the user's
authorization (AGENTS M1).

## M1 review of `b32e147`: bootloader fact probe (2026-12-01, `platform/normal-load-prereq-4d1a`): `[RE]` `[EMU]` `[HOST]`, offline

**Scope.** The lead's self-review of `b32e147` for M1 physical readiness only (AGENTS M1).
- It resolves R-60's static-audit item with an independent read/write access analysis.
- It checks the memory-protection assumptions against Canon's 1.0.6 flasher.
- Nothing else changed: no new feature, and the probe source, the FIR and every safety gate
  are as committed.
- Offline only: no camera, card, flash, bootflag or MPU access; no deployment; no subagent.
- New: `tools/bootprobe_m1_review.py` (sha256
  `2eda771929c69a0a08b6f47f709e9f3ae90c3cbef0a1ef5196e3984514ae2f59`, as committed). It shares no code with
  `tools/bootprobe_fir.py`.

**Verdict: GO for the M1 physical run (`docs/BOOTLOADER_PROBE_30D.md` §7), on the user's
explicit go-ahead.**
- No persistent write is possible. Every store resolves to the probe's own variables or
  stack, and the probe contains no flash command, CP15 access, SWI or MPU message.
- The worst case is still a frozen dialog that a battery pull clears (`[EXEC]` E4).
- This clears M1 only. It is no `[EXEC]` claim and does not release the FIR. It does not
  touch M4, the bootflag or `release/autoload/v0.1.0-alpha/GATE.json` (still `WITHHELD`).

**Commands and results.** WSL Ubuntu; arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3,
unicorn 2.1.4, capstone 5.0.7. The inputs are those of the probe section above, and the
decrypted flasher is pinned at `2f6c14d6…591a5f`.

| Run | Result |
|---|---|
| Two clean rebuilds into fresh directories (`OUT=<dir> bash payload/text/build_bootprobe.sh`), then `python3 -I tools/bootprobe_fir.py <fir> <dec> <dir>/bootprobe.bin <dir>/30D00107.FIR` on each | blob `640954d4d914d971eec5d807f803e6112c8d29a7a0b1e0a091e33ba16614761a` and FIR `cb04b836f96191bf56aa3a750e0643654e7c06fba6f0a53d9e604ac41695fbc6` (1,072,100 B) both times; `cmp` identical, and equal to the hashes recorded in `b32e147`. Each run: `RESULT: PASS`, 10/10 controls rejected |
| `python3 -I tools/transition_audit.py <fir> <dec> <main> <rebuilt FIR>` | P1–P10 and the 10 audit controls ok. Probe FIR: hosted, 2 flasher words, `fails=F` (the three search keys); `RESULT: PASS` |
| `python3 -I tools/bootprobe_m1_review.py <dec> <dir>/bootprobe.elf` on both rebuilt ELFs | identical output; `RESULT: PASS (A: access audit + 5 controls; B: PU trace + 2 controls; offline)` |

**R-60 item 2, the static audit's F: resolved, and F is accepted.**

Part A is a flow-sensitive, interprocedural taint analysis of the linked blob: 697 code words
and 54 literal words. Every `.text` word is exactly one of the two. It tracks four taints:

- W: a window address, formed only by `+0xF8000000` then `+0x7F0000`.
- F: any other flash-space value.
- D: data loaded through W.
- K: a word loaded from the key table.

Findings:
- **Stores.** All 67 stores resolve. 44 go to 22 RW objects of the blob
  (`0x9056C4`–`0x905BE0`), and 23 go to the function's own stack frame. No store has a
  tainted base or index, and none goes to code, rodata or Canon memory.
- **Flash reads.** Flash space is dereferenced at exactly six loads, all with a W base:
  `0x904CD0` (`ldr_target`), `0x904D94` and `0x904EB8` (the `scan` byte reads), `0x905020`
  (the `scan` word read), and `0x9050D8`/`0x9050FC` (`window`). No load has an F, D or K base.
  The keys `0xF0000004`/`0xF8000000`/`0xF8000004` are loaded once (`0x904F44`) and only
  compared.
- **Forbidden instructions.** There is no CP15, PSR, SWI, BKPT, coprocessor or swap
  instruction.
- **Indirect branches.** They reach only the six known externals: the five SL text
  primitives and Canon's relay `0x806420`. All of them are `[EXEC]` with `sl_text.c`/`sl_input.c`.
- **Controls.** Five binary mutants are each rejected: a store into the window, a load
  through ROM data, a CP15 c6 write, a store through a key, and a branch to ROM data.

So F is the proxy reacting to compared constants, as `b32e147` stated. The reviewer accepts
it on this evidence, and the keys stay undisguised.

**Window bound, from `payload/text/bootprobe.c`.**
- `scan` reads `RD8(o)` with `o < 0x10000`, `RD8(o + j)` with `j < n` and `o + n ≤ 0x10000`,
  and `RD32(i)` with `i ≤ 0xFFFC`.
- `find_ldr` reads up to `0xFFFC`.
- `window()` reads `start + 0x18·part + 8·l (+4)`. `start` is either 0 (the vectors, up to
  `0x44`) or `around()`, which clamps any value other than `NONE` into `[0, 0xFFD0]`. Its
  maximum is `0xFFFC`, even for a corrupt `page`.

So every flash read stays in `[0xF87F0000, 0xF87FFFFF]`. Edge ROM D in `bootprobe_fir.py`
checks this dynamically.

**R-60 item 1, the protection unit: traced, and narrowed to the card loader's entry state.**
Part B uses Canon's 1.0.6 flasher. Every address below is asserted on every run.

- **B1 `[RE]`: who can write c6 and set the PU bit.**
  - c6 is written only by `0x8D96AC`, called from the vm library (`0x8FEA24`, `0x8FEB78`).
  - The PU bit is set only by `0x8D9684`. It is called from stateSet, gated on the "PU already
    on" flag `0x11234` (`0x8FE938`), and from `vmEnable(TRUE)` (`0x8FEC00`).
  - The flasher's only `vmEnable` call passes FALSE (`0x8005B4`). It sits in the restart stub,
    which flushes, clears the PU and caches (`0x8D9698`) and jumps to `+0x30`/`+0x34`.
  - The masked setter `0x8D6C7C` runs only with bit 0 already set.
  - All seven valid `c1` writes are classified. `0x8D9354`, `0x8D945C` and `0x8D9698` only
    clear bits.
  - The `c1 = 0x78` routine `0x8001E8` and the shadow setter `0x8D6CA4` have no branch, no
    literal and no fall-through.
  - The loader's `+0x30` entry (`0x800030 → 0x800084 → 0x8000BC → usrInit 0x800F98`) never
    touches c1.
  - **Correction:** `docs/SKEPTIC_REVIEW_SL_TEXT.md` F3 assumed that `0x8001E8` runs first. On
    this path it does not run (`RESEARCH.md` §4o).
- **B2 `[RE]`:** `sysPhysMemDesc` maps `[0xF8000000, 0xF8800000)` as valid, but
  `globalMapInit` ignores it.
- **B3 `[EMU]`: the boot path, emulated.**
  - Start: `0x800030` with the ARM946E-S reset value `c1 = 0x78`.
  - Canon's code passes `usrMmuInit` with no c1/c6 write and sets `0x11234 = 0`.
  - Task `tStartup` reads flash `0xF8004002` (pc `0x8CD918`) before the FIR check and the
    error dialog.
  - Control: an inherited `c1 = 0x79` gives `0x11234 = 1`. The flasher then reads all eight
    c6 regions back (`0x8D96DC`) before its first c6 write. It fills the first free region
    (`0x1F8019`, 8 KB at `0x1F8000`) and re-enables the PU. So it extends the inherited map
    and never establishes one.
  - A further control shows that the reference check does find a `bl` and a literal.

What this means for the probe's read:
- **PU off at entry:** the PU stays off for the flasher's lifetime, so no protection check can
  fault the read.
- **PU on at entry:** the PU state is set by the 30D card loader and is unknown offline.
  Coverage of the window is then the loader's map, extended only for flasher RAM buffers.
  Three facts support coverage:
  - Canon's flasher reads the same 8 MB bank before the dialog on this path. This is the B3
    trace, and the dialog was reached on hardware in every SL FIR run (`[EXEC]`).
  - Its type-5 handler digests exactly this window.
  - Canon's restart stub turns the PU off before entering an image at `+0x30`.
- **Fallback:** if the map still excluded the window, the first key would data-abort. That is
  the §7 freeze stop rule: a battery pull, with nothing written.

**Residuals (R-60, open).** None of these can cause a write; they only affect how informative
the pages are.
- The loader's PU state at entry is unknown.
- Only literal-pool references are followed.
- Flash is assumed to be in read-array mode. Canon's own read at `tStartup` and the
  write-free error path support it.
- The read's wall time on DIGIC II is unmeasured (6.0–7.7 M emulated instructions). A long
  read only delays page 00.

**Self-review (AGENTS.md checklist, M1).**

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The flasher's PU behaviour is traced in the 30D 1.0.6 image (`[RE]`/`[EMU]`). The loader's entry state cannot be known offline. Canon's own reads on the same path support it, and if it is wrong the result is a recoverable freeze |
| 2 | Identities/addresses traced | **Pass.** Every address above is asserted by the tool on each run against the pinned image, and noted in `RESEARCH.md` §4o |
| 3 | Related-model carry-over labelled | **Pass.** Nothing from a sibling model is relied on |
| 4 | Performance measured or labelled | **Pass.** Wall time is not claimed |
| 5 | Reversibility / brick safety | **Pass.** No persistent write is possible (A). Route A; battery-pull recovery is `[EXEC]` |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real linked blob and Canon's real flasher image; the ROMs are synthetic. Every positive check has a rejected control (5 + 2 here, 10 + 1 in `bootprobe_fir.py`) |
| 7 | Evidence tags | **Pass.** `[RE]` `[EMU]` `[HOST]`; no `[EXEC]`/`[FEAT]`/`[PHOTO]` claim |

**Gates preserved.**
- The physical run needs the user's authorization.
- The FIR is not in `FIR_MANIFEST.md` and is not a release (R-40).
- The autoload `GATE.json` stays `WITHHELD`.
- No M4, bootflag or flash step.

## EOS 30D bootloader fact probe on hardware (2026-12-01)

The operator ran `b32e147` on the physical EOS 30D through Canon's Firmware update menu.
The [M1 record](https://github.com/NVCLOC/silver-lantern/blob/3be0c17f84fabd4c18389cb4a7b2ec04ed201615/docs/BOOTLOADER_PROBE_30D.md#10-m1-review-of-b32e147-2026-12-01)
pins the candidate. The CompactFlash read-back matched the reviewed 1,072,100-byte FIR and
SHA-256 `cb04b836f96191bf56aa3a750e0643654e7c06fba6f0a53d9e604ac41695fbc6`.

- `[EXEC]` The initial screen prompted for SET or dial input (`IMG_6005`). The ROM scan
  then completed. `IMG_6006` and `IMG_6039` show the same page `00`: CRC-32 `F2139226` and
  `0E496` non-`FF` bytes in `0xF87F0000`–`0xF87FFFFF`. The eight per-block counts in
  `IMG_6007` and `IMG_6040` sum to the displayed `0E496` (58,518 bytes).
- `[FEAT]` The rear Quick Control Dial advanced through the probe and wrapped. `IMG_6038`
  shows page `1F` by its starting offset `01E8`, and `IMG_6039` shows page `00` again.
  The operator reported a full loop. Page `1B` is photographed during a redraw (`IMG_6033`)
  and page `1E` has no usable photo. Ten pages contain the four-dash placeholder on each
  row because the probe found no matching reference for those windows.
- `[EXEC]` The operator reported that the power switch shut down the diagnostic, no battery
  pull was needed, Canon 1.0.6 booted normally, and a test photo saved. This is recovery
  from the volatile diagnostic session on this body. Recovery after a failed or modified
  normal boot remains open.

### Readouts and limited disassembly

All offsets are relative to the 64 KiB bootloader window. The original photos are retained
locally. The two CRC frames are identified by SHA-256
`1739f7d15029fb304b32f396a14d0e59cfdb8b54c41eba2152e46f13e18fa5dc` and
`0c7404e8a45abae5dc49b145b6c1d9ab7c30a51b55c065de9515db24a8310c9e`.

| Evidence | Result |
|---|---|
| Pages `02`–`04` (`IMG_6008`–`6010`) | The reset entry `E59FF018` reads the word at `0x0020` into PC. That word is `FFFF0044`, consistent with the bootloader linked at `0xFFFF0000`. |
| Pages `05`, `08`, `0B` (`IMG_6011`, `6014`, `6017`) | `AUTOEXEC.BIN` at `0x2AB8`, `EOS_DEVELOP` at `0x4614`, `BOOTDISK` at `0x4620`. Each shows `N01 R00`. The string search succeeded. The limited aligned absolute-pointer search gives no callers or card offsets. |
| Page `0E` (`IMG_6020`) | The exact uppercase byte string `.FIR` had no match. The planned extension-string anchor was inconclusive. |
| Pages `11`–`13` (`IMG_6023`–`6025`) | `0x00800000` first operand hit at `0x0234`. `E3A00502 E1A0F000` decodes as `mov r0, #0x800000` then `mov pc, r0`. The window shows a branch to that address. It does not identify what provided the code there. |
| Pages `14`–`16` (`IMG_6026`–`6028`) | The `0x00810000` operand hit at `0x2BA0` decodes as `mvn r5, #0x810000`. The following add gives `0xF87EFFFF` modulo 32 bits. This hit gives no evidence of a write to `0x00810000`. |
| Pages `17`, `1A`, `1C` (`IMG_6029`, `6032`, `6034`) | No exact `0xF0000004` match. There is an immediate `0xF8000000` at `0x020C`, with a nearby `cmn r1, #1` and conditional branch at `0x0214`–`0x0218`. The update-mode conditions remain open. |
| Pages `1D`, `1F` (`IMG_6037`, `6038`) | One literal `0xF8000004` at `0x0518`, with a reported literal load at `0x01E0`. The photographed second window shows `cmn r1, #1` and `bne` at `0x01E8`–`0x01EC`. The missing first window and the downstream branches leave flag polarity and fallback unresolved. |

### Self-review: physical bootloader fact probe

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass.** The physical LCD shows a reset table, ROM strings, a nonzero byte count, and matching CRC readouts across wrap. |
| 2 | Address provenance | **Pass.** Photo numbers and offsets are listed above. Capstone 5.0.9 decoded the transcribed ARM words. `RESEARCH.md` §4g records the results. |
| 3 | Related model assumptions | **Pass.** The FAT marker offsets and no-card fallback still require 30D evidence. |
| 4 | Timing and performance | **Deferred.** No camera timing was taken and no performance claim is made. |
| 5 | Reversibility | **Pass for this session.** The operator shut down using the switch and saved a stock photo after restart. The bootflag, forced recovery and backup gates remain separate (R-22). |
| 6 | Regression and negative controls | **Pass for the tested FIR.** The M1 review records two matching builds, 10/10 probe mutants, and 7/7 access/protection controls. The independent local rebuild and CompactFlash read-back matched the same SHA-256. |
| 7 | Evidence scope | **Pass.** `[EXEC]` and `[FEAT]` cover the ROM read, LCD navigation, and the observed recovery from the diagnostic. The partial disassembly is `[RE]`. The saved stock photo is a recovery check. |

### Bootloader dump validation `[HOST]`

`tools/bootrom_verify.py` checks the existing physical probe evidence when a complete capture
becomes available. WSL Python 3.12.3 passed seven `tools/test_bootrom_verify.py` tests. Synthetic
inputs exercise the 64 KiB, 8 MiB and 16 MiB layouts. Controls include a byte change, erased
and truncated windows, matching-CRC windows with wrong sector counts or recorded landmarks,
and two differing ROM1 windows with the same fingerprint. CLI checks rejected the archived
rescue FIR and Canon's decrypted FIR and main firmware as unsupported capture sizes. No full
camera dump has been acquired, and the result adds no hardware claim or release gate change.

## 2026-12-02 — R-78 normal-operation alpha task [SRC] [RE] [EMU] [HOST]

The ARM fixture runs the smallest coexistence policy from
`docs/R78_COEXISTENCE_30D.md`. It is exercised with the pinned EOS 30D 1.0.6
main image. The private task enters Canon's sleep API between polls. Canon's
stock dispatch, playback JUMP, window composition, capture flag and shutdown
state paths run in Unicorn. The required scheduler, allocator, queue, semaphore
and LCD boundaries are modelled.

| Check | Result |
|---|---|
| `tools/r78_check.py` | 10 scenario groups passed and 11 controls rejected. The task executes stock JUMP dispatch, window and modal lifetime, display restoration, capture and shutdown suppression, and ownership races. |
| `tools/normal_input_check.py` | 10 groups passed and 9 controls rejected. |
| `tools/verify_native_gui.py` | 19 groups passed and 11 controls rejected. |
| Host GUI and runtime | 279 GUI, 636 GUI coexistence, 224 runtime and 188 adapter checks passed. GUI mutations rejected 9/9. The runtime coexistence model passed. |
| `4c8408f` compatibility | The photography freeze manifest's 37 hashes matched in an archive. The R-78 task and panel produced identical fixture bytes with the startup review's baseline sources. |
| Startup and package controls at `4c8408f` | Startup passed 18 checks and rejected 9 controls. The FIR regression controls passed and the real record stayed WITHHELD. The autoload gate alone stayed WITHHELD with 9 unmet prerequisites and 7 controls. |
| Reproduction | ARM GCC 13.2.1 (13.2.rel1-2), Python 3.12.3, Unicorn 2.1.4 and Capstone 5.0.9 on WSL. Two builds matched at 3,359 bytes and a 3,392-byte span including BSS. SHA-256 `879ad713ea070ac8565a25c46edcd554329929ca64913c7f803bda145e8c987a`. |

### Self-review

| # | Check | Result |
|---|---|---|
| 1 | 30D assumptions | **Pass for the offline scope.** The Canon 1.0.6 image supplies the command paths, window services and state readers. Physical LCD-on eligibility and shooting behaviour are deferred to R-78. |
| 2 | Address provenance | **Pass.** `RESEARCH.md` §4h and the R-78 trace link each interface to the 1.0.6 image and its callers. |
| 3 | Related-model assumptions | **Pass.** The slice uses the EOS 30D image directly. |
| 4 | Timing and headroom | **Deferred to R-78.** Sleep intervals are policy. Scheduler latency, heap occupancy and combined stack usage need qualification. |
| 5 | Recovery and persistent changes | **Pass for the offline scope.** The fixture's ROM mapping is read/execute. The task stays outside the loader and package builds. Canon firmware, photography sources and release gates were kept out of the change. |
| 6 | Real behaviour and controls | **Pass at [EMU].** Canon routines and compiled guest code execute with clearly identified service boundaries. Mutants cover command pass-through, window repaint, capture, shutdown, stock modal ownership and registration and teardown races. |
| 7 | Evidence scope | **Pass.** Physical alpha execution, stock shoot/save while resident, and R-78 clearance remain pending. |

## Bootloader video capture, offline (2026-12-02) `[SRC]` `[HOST]` `[EMU]`

Branch `platform/bootrom-video-capture-8e3d` (from `3be0c17`, with `8b6480e`'s probe record and
`tools/bootrom_verify.py`). `payload/text/bootcap.c` shows the whole 64 KB window
`0xF87F0000`–`0xF87FFFFF` as 2,428 CRC-16-checked pages that run in bursts for filming, in the
probe's container and through its `[EXEC]` text/input paths. `tools/bootcap_decode.py` rebuilds
the image from video. Details and the full result table: `docs/BOOTLOADER_CAPTURE_30D.md` §5.

| Check | Result |
|---|---|
| `bootcap_fir.py` | 6 synthetic ROMs: every page through Canon's real dispatcher/case 7 equals the model, the drawn frames decode byte-exact; ROM F passes `bootrom_verify`; zero ROM reads before the first key and in draws; STEP mode; **13/13 controls rejected** |
| `bootcap_m1_review.py` | one window load (`rom8`, bounded by construction), 41/41 stores resolved, six `[EXEC]` externals only, 5/5 mutants rejected; flasher PU trace as for the probe; SL stack share 184 B (+48 B over the probe's camera path) |
| `transition_audit.py` | hosted, 2 flasher words, `fails=-`, `RESULT: PASS` |
| `test_bootcap_decode` 18/18, `test_bootrom_verify` 7/7 | incl. every single-digit error detected, torn/smeared frames rejected, missing pages listed, full-window OCR byte-exact, two-pass x264 video byte-exact |
| Reproducible build | blob `bf06d118bad816cf0e66a042e849fb2b7eae4361d44c661a8a82a1eba6e12f00` from three fresh builds; FIR `e82674754a6663fae07e5d52d83051a4af4ee484f5f5f03acfb1fc62321bdb49` (1,069,648 B) twice; arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7, numpy 1.26.4, Pillow 10.2.0, ffmpeg 9.1 |

All ROMs and footage are synthetic: no camera evidence. The physical run is prepared (§6 of the
document) and not executed.

### Self-review: bootloader video capture (M1 design)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped.** All paths are the probe's `[EXEC]` ones; LCD presentation and watchdog service during a burst are unevidenced (R-61) |
| 2 | Address provenance | **Pass.** No new Canon address |
| 3 | Related model assumptions | **Pass.** None |
| 4 | Timing and performance | **Deferred** (R-61): emulated read counts only; wall time per MODE unmeasured |
| 5 | Reversibility | **Pass.** Read-only, write-free error path, statically bounded window read; every worst case is recovered by power switch or battery pull |
| 6 | Regression and negative controls | **Pass.** 13 build controls, 5 binary controls, decoder negatives; reproducible hashes above |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` `[EMU]` only |

M1 verdict: **GO** for the physical run once the operator authorizes it. Release gates unchanged.
*Superseded by the R-61 review below: `7369929`'s FIR is NO-GO; the corrected FIR is GO.*

## R-61 review of the bootloader video capture `7369929` (2026-12-02) `[RE]` `[SRC]` `[HOST]` `[EMU]`

Branch `platform/bootrom-video-capture-8e3d`. Independent review of `7369929` for R-61: burst
scheduling, LCD presentation, watchdog service and power-switch latency. Traces:
`RESEARCH.md` §4p. Findings, fix and residuals: `docs/BOOTLOADER_CAPTURE_30D.md` §9. Nothing
ran on the camera.

**Baseline.** `7369929` rebuilt in a fresh directory gives blob
`bf06d118bad816cf0e66a042e849fb2b7eae4361d44c661a8a82a1eba6e12f00` and FIR
`e82674754a6663fae07e5d52d83051a4af4ee484f5f5f03acfb1fc62321bdb49`, as recorded.

| Area | Result |
|---|---|
| Watchdog service | `[RE]` No flasher code addresses Canon's watchdog block `0xC0410000`; no periodic ICU→MPU send. `[EXEC]` (probe run): the dialog stays up and shuts down by the power switch. **Resolved: nothing to starve** |
| LCD presentation | `[RE]` Canon's flush `0x88F6D0` posts to no queue and finishes in the caller; its waits are GUI mutexes and a timer-given semaphore on its GPIO branch. **Narrowed**; the panel itself is untested |
| Burst scheduling | `[RE]` The task holds no Canon semaphore while it paces; interrupts (MPU, timers) run; CtrlSrv and PowerMgr are starved but reach no display or MPU code. No defect |
| Shutdown latency, D1 | **Defect in `7369929`.** `TERMINATE` (message 5) and the MPU's `SHUT_DOWN` (message 6) wait behind the burst and every queued key, and each waiting SET runs a full burst. `[EMU]` same harness and container, MODE 5, SET + SET + `TERMINATE` during page 1: `7369929` draws **383** more pages (803,209,216 pace iterations) before `TERMINATE` is received; the fixed blob draws **0** |
| Queue overflow, D2 | **Defect in `7369929`.** `[RE]` + `[EMU]` (Canon's code on the booted kernel): the 40-entry queue refuses a 41st post (`0xD`), and Canon's `TERMINATE` poster then asserts (`0x8D286C`, line `0x73A`) in the SIO3 interrupt. `7369929` never drained the queue during a burst |
| Fix | `payload/text/bootcap.c`: `pending()` reads the queue's waiting count as Canon's accessor `0x8C0DB4` does (type 4, `+0x18`; pointer bounded to word-aligned RAM `[0x1000, 0x1FFFE0)`, else "waiting"); `run()` checks it before every page in an automatic MODE. STEP never reads it. Page format, control page and decoder unchanged |
| `bootcap_fir.py` | 6 synthetic ROMs byte-exact end to end; STEP; queue checks on ROM A (bursts end after the page in progress; waiting SETs show no page; dial; 6 unusable queues stop bursts, not STEP; 35 randomly interrupted bursts decode byte-exact); **19/19 controls** (13 previous + queue ignored as in `7369929`, checked only after a page, STEP depends on the queue, type not checked, capacity as count, pointer not bounded) |
| `bootcap_m1_review.py` | A: 452 code words, one window load in `rom8`, 42 stores resolved, `0x1BDC` the only added Canon variable, six `[EXEC]` externals, **6/6** binary mutants (new: store into Canon's queue). B unchanged. C: 72 B + 120 B = 192 B SL share (+56 B over the probe's camera path, +8 B over `7369929`). **D**: queue layout and error-path creation asserted; Canon's create/post/accessor agree with `+0x18`; blob `pending()` equals Canon's count for 0..0x28 and reads only `0x1BDC`, `+0`, `+0x18` (control: `+0x1C` disagrees); 6 unusable queues return 1; `TERMINATE` poster posts `{5,0,0}` or asserts into a full queue |
| `transition_audit.py` | new FIR: hosted, 2 flasher words, `fails=-`, `RESULT: PASS` |
| `test_bootrom_verify` 7/7, `test_bootcap_decode` 18/18 (including the two-pass H.264 video test) | decoder unchanged |
| Reproducible build | blob `5502a172541c0677d9e65c86bf040441e47ecefb11d97c076811f77911971803` (2,228 B) from three fresh builds; FIR `85eb1a4e34dec9c08bf418201571ae8937fc084a45dbc63cd450898879a2b2b8` (1,069,748 B) twice; the control build inside `bootcap_fir.py` matches. arm-none-eabi-gcc 13.2.1 20231009, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7, numpy 1.26.4, Pillow 10.2.0, ffmpeg 9.1 |

### Self-review: R-61 review and fix (M1 design)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped.** Input, redraw and power-switch shutdown paths are `[EXEC]`; one message per SET press is `[EXEC]` (key log). Panel presentation during a busy burst stays unevidenced (R-61 (1)) |
| 2 | Address provenance | **Pass.** New: `0x1BDC`, queue object layout, `0x8C01A8`/`0x8C0C4C`/`0x8C0568`/`0x8C0DB4`, posters `0x805C14`/`0x805CC8`, assert `0x8D286C`; traced in `RESEARCH.md` §4p and asserted by `bootcap_m1_review.py` D |
| 3 | Related model assumptions | **Pass.** None |
| 4 | Timing and performance | **Deferred** (R-61 (4)): latency stated in emulated pages and pace iterations; wall time unmeasured |
| 5 | Reversibility | **Pass.** Still read-only and write-free: the queue is read, never written (static audit + store mutant). Power-off now waits at most one page; every worst case is recovered by power switch or battery pull |
| 6 | Regression and negative controls | **Pass.** 19 build controls, 6 binary controls, D's control, decoder negatives; the `7369929` behaviour is itself a rejected control |
| 7 | Evidence scope | **Pass.** `[RE]` `[SRC]` `[HOST]` `[EMU]` only |

**Final M1 verdict: GO** for the §6 physical run of FIR `85eb1a4e…a2b2b8`, once the operator
authorizes it. `7369929`'s FIR `e8267475…` is **NO-GO**: its bursts can hold the power switch
for many bursts and let the queue overflow into Canon's assert. Release gates unchanged.

## Bootloader video capture: physical run and hand-held decode (2026-12-02) `[EXEC]` `[FEAT]` `[HOST]`

Branch `platform/bootrom-video-capture-8e3d`. Details: `docs/BOOTLOADER_CAPTURE_30D.md` §10.
Read-only run of the M1-reviewed FIR; nothing was written to the camera. The video, the decoded
image, the frame logs and the by-eye readings are Canon data and stay outside git.

| Item | Evidence |
|---|---|
| Card | PioneerPad `/dev/sdb` (ICSI IC1210 **CF** slot, `usb-ICSI_IC1210_CF_0000001-0:0`, 1.9 GB, one vfat partition `EOS_DIGITAL`; the other slots empty). The previous `30D00107.FIR` (probe, `cb04b836…fbc6`, 1,072,100 B) was backed up and hash-checked. FIR `85eb1a4e34dec9c08bf418201571ae8937fc084a45dbc63cd450898879a2b2b8` (1,069,748 B) copied, synced, and read back from a read-only remount after cache drop: hash equal. Only that file changed (inventory diff); no format, partition or boot-marker change |
| Run `[EXEC]` | The FIR ran under *MENU → Firmware update* on the 30D (1.0.6). Video `IMG_6046.mov` (hand-held phone, 1280×720 H.264, ~55 fps, 342.3 s, SHA-256 `f3bd1b48c3466178c88a4e5e98b10371ce440c20b042a8bd9b7487329e738916`). One full pass at `MODE 5`, 19 bursts |
| Camera checksum `[EXEC]` | Control page `CRC F2139226 USED 0E496` in 5,254 of 5,264 control frames (the rest are OCR misreads of the same digits): the camera's own CRC-32 over the window equals the 2026-12-01 probe |
| Burst presentation `[EXEC]` | Pages advance throughout every burst (R-61 (1)); median **0.091 s** per page at MODE 5 (p10 0.055, p90 0.109; 1,905 transitions, ±0.018 s) |
| Full window `[FEAT]` | 2,428/2,428 pages; image CRC-32 `F2139226`, USED `0E496` (= camera control page, = `--expect-crc`); probe fingerprint match in `bootcap_decode.finish` and in `tools/bootrom_verify.py` (PASS). Image SHA-256 `8b0ec62dd00315d2e4050389e5e2700b884872fd77d9513c125f6e4c62b1080e` (65,536 B) |
| Page sources | 2,166 direct CRC-16-valid readings (5,903 frames, no two disagreeing); 250 pages from CRC-guided repairs (unique valid candidate; used only for pages with no direct reading); 7 from targeted re-reads; 5 (`001B 0056 018B 04B6 04CF`) by eye, each the unique CRC-16-valid combination of the uncertain digits (30–6,912 combinations) |
| Decoder finding `[EXEC]` | The 30D LCD shows each flasher glyph row twice; `bootcap_decode.py` (20-row templates) reads 0 valid pages from this video. Its luma input also loses the text (white vs pale yellow ≈ 10 levels). Recorded in `HARDWARE_MAP.md` |
| New tools `[SRC]` | `tools/bootcap_track.py` (`a06f99d8…`), `tools/bootcap_recover.py` (`2294129e…`), `tools/bootcap_transcribe.py` (`1a058fe0…`). All readings go through `bootcap_decode.Assembler` and `finish` unchanged, except that the control-page comparison uses the ≥ 99 % majority reading (control pages have no check digits) |
| Tests `[HOST]` | `test_bootcap_track` **13/13**: doubled-glyph LCD frames read byte-exact at pages 0, 0x123, 0x97B; box detection; `GLYPH_H` restored. Controls: no box → none; 20-row templates → `Reject`; repair without the true digit as a candidate → none; transcription typo → 0 valid; over-limit search refused; unresolved block not written; control page without the majority rule → `finish` fails; 90 %/10 % split kept and fails. With `test_bootcap_decode` 18/18 and `test_bootrom_verify` 7/7 in the same process: **38/38** |
| Reproduction | Re-run with the committed tools into a fresh directory: frame log, repair log, transcriptions and image byte-identical; image SHA-256 `8b0ec62d…1080e`. Python 3.12.3, numpy 1.26.4, Pillow 10.2.0, ffmpeg 9.1 (Windows, from WSL) |
| Not recorded | Power-switch time during a burst; the boot back into 1.0.6 after the run |

### Self-review: physical run of the capture (M2/M3 evidence)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass.** Every claim is from this camera: the filmed run, its control page and the decoded window. The glyph doubling is measured on this LCD; its cause is not traced (labelled) |
| 2 | Address provenance | **Pass.** No new Canon address. The window, FIR and container are the M1-reviewed ones |
| 3 | Related model assumptions | **Pass.** None |
| 4 | Timing and performance | **Pass, scoped.** Page time measured for MODE 5 from video timestamps; other MODEs and the power-switch latency remain unmeasured (R-61) |
| 5 | Reversibility | **Pass.** Read-only FIR; the card change was one file, backed up, verified; no bootflag, flash, NVRAM or partition change |
| 6 | Real behaviour and controls | **Pass.** Real camera, real footage; the new tools are tested on LCD-shaped synthetic frames with 9 negative controls; the image is cross-checked against the camera's own CRC-32 and the independent probe fingerprint. The 5 by-eye pages and the control-page majority rule are human/heuristic steps; a wrong byte would break the CRC-32 match with the camera |
| 7 | Evidence tags | **Pass.** `[EXEC]` (FIR ran, control page, burst presentation, glyph doubling), `[FEAT]` (full window read), `[HOST]` (tools) |

Release gates unchanged (WITHHELD). R-61 updated in `RISK_REGISTER.md`.

## Bootloader image assessment (2026-12-02) `[RE]` `[EMU]` `[SRC]` `[HOST]`

Offline analysis of the image the capture read from this 30D. There was no camera, card,
flash, NVRAM or MPU access, and no gate changed. The record is
`docs/BOOTLOADER_ASSESSMENT_30D.md`; traces are in `RESEARCH.md` §4q, and the map is in
`HARDWARE_MAP.md` § Bootloader.

| Item | Evidence |
|---|---|
| Input | `30D_F87F0000_64K.bin`, SHA-256 `8b0ec62d…1080e`, CRC-32 `F2139226`. This is the `[EXEC]` `[FEAT]` capture above; it was not re-acquired. Canon inputs: `30d00106.fir` `1108426e…`, `30d106.dec` `2f6c14d6…`, `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…` (outside git) |
| Tool | `tools/bootloader_check.py` (SHA-256 of the committed file `a1a49b5e…f15f1f5`). Canon's code runs under Unicorn 2.1.4 (ARM946) for BL3–BL6 and BL11; the other checks are static |
| Results | `positive: PASS`, 12/12: identity; layout; power-on decision (64/64 combinations, 0 reads of an erased main image); card markers (8/8 cards, no CF write); file loader (`AUTOEXEC.BIN` `0x00800000`, no ID or checksum; FIR decrypts == `30d106.dec`; ModelID vs `[0xF8002014]`); update mode (unconditional sector-0 rewrite, entry `0x10800030`, screens 1/2); automatic writes (only `FLAG_WRITE(0)` in mode 5); no MPU SIO; bootflag polarity; handoff CP15; `AUTOEXEC.BIN` handoff (entry state; missing file or no CF power → UART menu; `0x00810000` formed nowhere); reset PU map |
| Controls | 12/12, each tripping only its target: `identity`, `stage-2-size`, `flag-polarity`, `marker-offset`, `board-id-ignored`, `fir-retry`, `erase-in-mode-1`, `sio3`, `enable-writes-0`, `pu-reset-in-mode-1`, `autoexec-name`, `flash-cacheable`. `RESULT: PASS` (about 35 s). Three earlier controls were replaced because they also tripped a second, legitimately dependent check (assessment §9) |
| Lifecycle | `tools/lifecycle_check.py` (committed file `050069f7…e027fab5`), with edges re-labelled from the bootloader evidence and route A's launch rewrite of sector 0 added. `positive: PASS`, 9 assertions; 7/7 controls; exit 0. B is still not supported (no `[EXEC]` card path); no state in A or B is a brick |
| Environment | WSL Ubuntu, Python 3.12.3, unicorn 2.1.4 |

Findings, each `[RE]` `[EMU]`:

- B-R1, B2 and F3–F8 closed; F9 negative.
- The card-removal fallback is Canon code.
- Every update-mode entry erases sector 0 and reprograms 16 bytes. This is new risk R-62:
  route A's launch is not write-free at Canon's level.
- No image check and no key trigger, so B-R5 is confirmed.
- The bootloader sends nothing to the MPU, so B-R2 stays open.

### Self-review: bootloader image assessment (offline RE)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass.** The analysed bytes were read from this body; no other model is used |
| 2 | Address provenance | **Pass.** Every address is traced in `RESEARCH.md` §4q and re-derived by a named check |
| 3 | Related-model assumptions | **Pass.** Earlier `[SIBLING]` loader facts are replaced by this body's code |
| 4 | Timing and performance | **Pass.** No timing claimed; R-62's window length is unmeasured |
| 5 | Reversibility | **Pass.** Nothing ran on the camera. D-FLAGS and the M4 steps are specified, not built or authorized |
| 6 | Real behaviour and controls | **Pass, scoped.** Canon's real code runs in emulation with named stubs (CF sectors, files, flash primitives, LCD screens), so this is `[EMU]`. Every check has an isolated control |
| 7 | Evidence tags | **Pass.** `[RE]` `[EMU]` `[SRC]` `[HOST]`; no new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

Release gates unchanged (WITHHELD). Risk changes: R-62 added; R-14, R-18, R-22, R-36, R-50,
R-55 and R-60 updated.

## D-FLAGS review, R-62 tears and loader-contract reconciliation (2026-12-02) `[RE]` `[EMU]` `[SRC]` `[HOST]`

This is an offline, independent review of `543d1a1`. There was no camera execution, no card,
flash, NVRAM, bootflag or MPU access, no persistent configuration change and no deployment. No
gate code was edited. The record is `docs/DFLAGS_REVIEW_30D.md`, the traces are in
`RESEARCH.md` §4r, and the risks are R-62 (revised) and R-63 (new).

| Item | Evidence |
|---|---|
| Inputs (outside git) | bootloader window `8b0ec62d…1080e`; `30d00106.fir` `1108426e…`; `30d106.dec` `2f6c14d6…`; `item1_MAIN_FIRMWARE.bin` `0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3` |
| Tools (SHA-256 of the committed files, LF) | `tools/dflags_check.py` `5f1377a7…dcd9701` (new); `tools/loader_contract_check.py` `509c05cc…a99be30` (new); `tools/lifecycle_check.py` `b73a03d2…cfceeeb` (updated); `tools/bootloader_check.py` `a1a49b5e…f15f1f5` (unchanged) |
| Build | `OUT=<dir> bash payload/autoload/build.sh`, arm-none-eabi-gcc 13.2.1 (13.2.rel1-2) → `sl_autoload.bin` 4,156 B, SHA-256 `15d6b55f251e8dee5f592fc0cb7eb88a5a47bc5e51eac2ea0943f8cdee65edf6`, footprint 5,936 B; identical in two separate builds. Not recorded before this entry |
| `dflags_check` | DF1–DF6 PASS: launch rewrite (11 flash ops before any screen, CF power or FIR access); write checking (erase status unread, 8-of-16-byte verify, result ignored); tears (erase phase → also RAM_EXEC; update mode copies the word); criteria (AC5/AC6 true for 32/32 pre-states; AC3/AC4 for 8/8 stock-booting states; AC7 set = FIR acceptance); zero-write check (4 power-on runs, 0 flash and 0 card writes); no write-free FIR |
| `dflags_check` controls | `no-erase` → DF1, DF2, DF3, DF4 (all rest on the erase; declared); `verify-16-bytes` → DF2; `no-ram-exec` → DF3, DF4; `no-plus-c` → DF4; `marker-offset` → DF5; `autoexec-fir` → DF5, DF6. 6/6 as declared, `RESULT: PASS`, about 6 s |
| `lifecycle_check` | tears now go to SECTOR0_TORN, SECTOR0_RAMEXEC, FLAGGED_OFF or STOCK. `positive: PASS`; 9/9 controls, including two new ones: the erased-only (543d1a1) tear model never reaches SECTOR0_RAMEXEC; without the repair-image edge, SECTOR0_RAMEXEC has "no path at any evidence level". Exit 0 |
| `loader_contract_check` | LC1 handoff `c1 = 0xC005107D` and mode 6 entering the built image; LC2 cold path (no CP15 operation, 2 MMIO writes, `sp = 0x1900`, `r0 = 0xC0000000`, block `0xFF81017C` unreferenced); LC3 PU never set up (static: 7 c1 writers, gates, `vmEnable` route; emulated `mmuLibInit` + `cacheEnable` at c1 = `0x78` / `0xC005107D` / `0x79`); LC4 reconciliation equal to the documented set (DIVERGES: start type, c1, MMIO; BY DESIGN: `usrInit` clone; MATCH: the rest). All PASS |
| `loader_contract_check` controls | `entry-keeps-c1` → LC4; `vmenable-true` → LC3; `cold-path-cp15` → LC2; `cache-gate-removed` → LC3; `bootline-zero-kept` → LC4; `stage1-pu-map` → LC1. 6/6, `RESULT: PASS`, about 17 s |
| Gates rerun, unchanged | `bootloader_check`: 12/12 controls, `RESULT: PASS`. `payload/autoload/check.sh`: self-test 14/14, gate controls 7/7, **gate: WITHHELD**, `RESULT: PASS (artifact deployable: False)`. `tools/test_fir_release.py`: exit 0, 25 controls behaved, "all FIR release controls behaved as required" |
| Environment | WSL Ubuntu, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7 |

Findings:

- R-62 is confirmed `[RE]` `[EMU]`. Its recovery claim is corrected: an erase-phase tear can set
  the RAM-exec state, which bypasses update mode and has no Canon way back. Severity is raised.
  The erase behaviour itself is `[DOC]`.
- No write-free FIR route exists. The zero-write D-FLAGS-0 is designed, not built.
- The D-FLAGS acceptance criteria are revised (`docs/DFLAGS_REVIEW_30D.md` §5).
- The route-B runtime diverges from Canon's cold path at `usrInit` (R-63): c1 = `0x78` leaves
  Canon's session with no PU, cache or TCM; there are 18 extra MMIO writes; the start type
  differs (emulated as having no effect on route B).
- Corrected record: Canon's cold path passes `0xC0000000`, not 2, to `usrInit`.

### Self-review: D-FLAGS review and loader-contract reconciliation (offline)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped.** Code facts come from this body's bootloader and the 1.0.6 main image. NOR erase behaviour and the ARM946E-S c1/c9/c15 meanings are `[DOC]` and labelled |
| 2 | Address provenance | **Pass.** `RESEARCH.md` §4r; each address is re-derived by a named check |
| 3 | Related-model assumptions | **Pass.** None. The flasher's matching PU pattern (R-60 (1)) is cited as a parallel, not as evidence |
| 4 | Timing and performance | **Pass.** No timing claim; the R-62 window and the uncached-session cost are unmeasured |
| 5 | Reversibility | **Pass, with a correction.** Nothing ran on the camera. "No state is a brick" is withdrawn for R-62. D-FLAGS-0 writes nothing; D-FLAGS and any route-A launch are now explicit R-62-accepting decisions. M4 steps are unchanged and not authorized |
| 6 | Real behaviour and controls | **Pass, scoped.** Canon's real code runs in emulation against stated models (NOR command model, register-level CP15, DMA stub, plain MMIO), so this is `[EMU]`. Every positive check has a control that trips it |
| 7 | Evidence tags | **Pass.** `[RE]` `[EMU]` `[SRC]` `[HOST]` `[DOC]`; no new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

Release gates unchanged (WITHHELD). Risk changes: R-62 revised (severity 🟥), R-63 added; R-14,
R-18 and R-22 updated.

## CF boot configuration reassessment (2026-12-02) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Branch `research/cf-boot-config-reassess`, base `cf7a033`.

**Scope.**
- The revised requirement: the bootflag enable is acceptable in principle as the sole persistent
  change, and SL stays RAM-resident.
- Offline only. No camera execution; no card, flash, NVRAM, bootflag or MPU access; no persistent
  write; no deployment. No gate was relaxed.
- The record is `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md`. The traces are in `RESEARCH.md` §4s.
- Risks: R-62 (reassessed), R-63 (reconciled, 🟨) and R-76 (new).

| Item | Evidence |
|---|---|
| Inputs (outside git) | The same as the previous entry: bootloader window `8b0ec62d…`, `30d00106.fir`, `30d106.dec`, `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3` |
| Payload change | `payload/autoload/entry.S`: keeps c1 and c9; only the cold path's two MMIO writes; D-clean by line over the relocated image, drain, I-invalidate; `sp = 0x1900`. `payload/runtime/boot.c` under `SL_NATIVE_ENTRY` (set only by `payload/autoload/build.sh`): cleans the clone the same way and passes `ROM_START_TYPE` (`payload/runtime/rom30d.h`, `0xC0000000`) |
| Build | `OUT=<dir> bash payload/autoload/build.sh`, arm-none-eabi-gcc 13.2.1 (13.2.rel1-2) → `sl_autoload.bin` 4,044 B, SHA-256 `ce81516a37b9c066668977d58abf4091dab7efb4fa4110b1b43ffb0f33683c2e`, footprint 5,824 B; identical in two separate builds |
| Unchanged builds | `payload/runtime` `sl_rt.bin` `cf3c9c4d6333aa5074d1dac1ada42e1e12d00a4fec5529ea8b399433f065ed55` and `payload/startup` `sl_startup.bin` `d8d0f7c9cbcc55f0bf3371fd3f2451c559eece0469a04464a7dc73006dee0d05`, each twice, equal to `cf7a033` |
| Tool | `tools/loader_contract_check.py` `32a6d9b5e7b9dc40c725497c122dc83c0585caed92aea4d4b619e6fb5ff5dea5` (LF). New checks: LC5 (write-back coherence rules) and LC6 (flag-set fallback). LC1 now checks stage 2's jump routine. LC4's documented set is all MATCH except `usrInit` BY DESIGN |
| `loader_contract_check`, new image | LC1–LC6 PASS. LC4: entry, mode, start type, stack, `.data` copy, c1, TCM regions, IO before `usrInit` (2 writes, in order), memory MATCH; `usrInit` BY DESIGN (clone at `0x17EFE0`, 16 branches, 2 changed words). LC5: 135 lines cleaned, 2 I-invalidates, 11 linked lines executed, the DMA target `[0x1900, 0xEEF0)` holds no line. LC6: flag set + no card → modes (1) → `0xFF810000` with c1 `0xC005107D`; mode 1 writes only `0xC02200A0` ×2, `0xC0220084`, `0xC0220088` |
| Controls | 15/15 rejected as declared: `entry-pu-off`, `start-type-2` and `extra-io` → LC4; `no-image-clean`, `no-icache-invalidate`, `no-drain` and `no-clone-clean` → LC5; `stack-in-data` → LC4 + LC5; `vmenable-true` and `cache-gate-removed` → LC3; `cold-path-cp15` → LC2; `bootline-zero-kept` → LC4; `stage1-pu-map` and `jump-keeps-v` → LC1; `mode1-io` → LC6. `RESULT: PASS` |
| Negative (old image) | `cf7a033`'s `sl_autoload.bin` rebuilt (`15d6b55f…edf6`): `FAIL LC4` (start type, c1 and IO before `usrInit` DIVERGE), `FAIL LC5` (instruction fetches from uncleaned, un-invalidated lines in the clone), `RESULT: FAIL` |
| Gates rerun, unchanged | `bootloader_check`: positive PASS, 12/12 controls. `dflags_check`: PASS, 6/6. `lifecycle_check`: PASS, 9/9. `payload/autoload/check.sh` on the new image: exit 0, self-test 14/14, gate controls 7/7, **gate: WITHHELD** (`alpha_payload_startup` UNKNOWN), `RESULT: PASS (artifact deployable: False)`. `payload/startup/check.sh`: 14 positive checks, 7/7 controls. `tools/test_fir_release.py` (with `--keys` pointing at the out-of-git key directory): exit 0, "all FIR release controls behaved as required", real release record WITHHELD |
| Re-derived citations | A read-only scan of both images confirms the cited routines. Stage 2's `c7` operations exist only at `0x10BA54`–`0x10BAF4`. The main image's are in `0xFFB2FE60`–`0xFFB2FF60`, at `0xFFB299C0`, and at `0xFF810188`–`0xFF810190`. Stage 2's MMIO literals are `0xC0201000`, `0xC0203000` and `0xC022F000`. `0xC0203054` sits at `0xFFB63BFC` in the main image |
| Environment | WSL Ubuntu 24.04, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7 |

**Findings.**
- R-63 is reconciled offline. The runtime enters `usrInit` in Canon's cold-path state. Only the
  two clone words and the 8 KB reserve differ.
- The flag-set fallback is Canon's code with no write and no CP15 change.
- R-62's exposure is confined to the configuration transition: two erase windows to enable, none
  if the flag is already set, none in daily use.
- The RAM-exec repair image and the erase-free clear are designs only.
- `release/autoload/v0.1.0-alpha/GATE.json` measures an older payload (`11b78a43…`). It is a
  record, left unchanged. Its verdict is structural and still holds.
- An earlier scripted `test_fir_release` run in this session failed on argument parsing and
  proved nothing. The rerun above is the evidence.

### Self-review: CF boot configuration reassessment (offline)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped.** Code facts come from this body's bootloader and the 1.0.6 main image. ARM946E-S cache semantics and NOR program and erase behaviour are `[DOC]` and labelled |
| 2 | Address provenance | **Pass.** `RESEARCH.md` §4s; LC1/LC6 and a read-only scan re-derive each one |
| 3 | Related-model assumptions | **Pass.** None |
| 4 | Timing and performance | **Pass.** No timing claim. The cost of the card check, the runtime's boot time and the R-62 window are unmeasured |
| 5 | Reversibility | **Pass.** Nothing ran on the camera and nothing was written. The flag write, the repair image and the clear are M4 steps, ordered and not performed (`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` §7) |
| 6 | Real behaviour and controls | **Pass, scoped.** The built image and Canon's real code run in emulation. LC5 is a rule model (unicorn has no cache), and CF/FAT/DMA are stubbed, so this is `[EMU]`. Every new check has a control that trips it, and the old image fails as a negative |
| 7 | Evidence tags | **Pass.** `[SRC]` `[RE]` `[EMU]` `[HOST]` `[DOC]`; no new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

Release gates unchanged (WITHHELD). Risk changes: R-62 reassessed, R-63 reconciled (🟨, open
until route-B `[EXEC]`), R-76 added.

## Native startup runtime vs Canon's stock environment (2026-12-02) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Branch `review/native-startup-stock-env-6a2f`, base `f7e872d`.

**Scope.**
- An offline review of the reconciled route-B runtime against Canon's stock environment:
  startup, recovery, the normal-context services and the qualification criteria.
- Offline only. No camera execution; no card, flash, NVRAM, bootflag or MPU access; no persistent
  write; no deployment. No gate was relaxed.
- The record is `docs/NATIVE_STARTUP_REVIEW_30D.md`. The traces are in `RESEARCH.md` §4t.
- Risks: R-14 and R-63 annotated; R-77 and R-78 new.

| Item | Evidence |
|---|---|
| Inputs (outside git) | Unchanged: bootloader window `8b0ec62d…`, `30d00106.fir`, `30d106.dec`, `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3` |
| Defects fixed | D1 `CreateTask` result read as Canon reads it (`CANON_TASK_CREATED`). D2 no `sl_task` fallback in the priority-0 root task. D3 native refusal: lamp held lit, `b .`, IRQ/FIQ masked. D4 lamp after Canon starts only through `0xFFACD70C`/`0xFFACD6D0` with hold 0; the integrity gate checks both routines' first words and hold literals. D5 the autoload entry replays mode 1's exit `0x101CA8` (`[0xC0220084] = 0`, `[0xC0220088] = 0x40`) before the cold path's two writes |
| Payload change | `payload/autoload/entry.S` (D5); `payload/runtime/boot.c` (D1–D4; D3 only under `SL_NATIVE_ENTRY`); `payload/runtime/rom30d.h` (result convention, lamp routines, integrity words) |
| Builds (each twice, identical) | arm-none-eabi-gcc 13.2.1 (13.2.rel1-2). `sl_autoload.bin` 4,008 B, `345a66ffe36cb06f734d3ee97c01d263471abbfd1df444d18c92f9ec5ca05a56`, footprint 5,788 B. `sl_startup.bin` 4,116 B, `e2310fa8d1f5244721b3629275cb05536f41525b0c97ec6bc81772058c92b56a`, footprint 5,896 B. `sl_rt.bin` 2,070 B, `b41dc98767ae57cfe0918da05529ff1f7eede3c0861800ea6e11409a12c5c59c` (changed from `cf3c9c4d…` because `boot.c` is shared; its `task.c:74` sign-compare warning predates this branch) |
| Tools (LF) | `tools/loader_contract_check.py` `575e35ba…5128`: LC4's IO reference is the flag-set handoff; new LC7 (CF interface at `usrInit` on both flag-set paths, `CF_POWER` executed) and LC8 (native refusal). `tools/startup_lifecycle_emu.py` `c03632e2…1111`: the `CreateTask` intercept returns Canon's success value; new `createtask-result`, `root-created`, `root-not-created`, `root-honours-hold`. `tools/autoload_check.py` `f75d086f…bbf6`: runs the two root controls at every base |
| `loader_contract_check`, new image | LC1–LC8 PASS. LC4 all MATCH except `usrInit` BY DESIGN; IO before `usrInit` 4 writes, in order. LC5 134 lines cleaned, 2 I-invalidates, 14 linked lines. LC7 5 registers equal at `usrInit`: `[0x84] = 0`, `[0x88] = 0x40`, `[0xA0] = 0x44`, `[0xA4] = 0x44`, `[0xC0400008] = 0x430005`; mode 6 enters the image with `0x46`/`0x48`. LC8 one write `[0xC02200A0] = 0x2`, then `b .` at `0x17E1C8`. Controls 17/17 as declared (new: `no-cf-power-down` → LC4 + LC7, `refusal-lamp-dark` → LC8; `mode1-io` now also trips LC4 and LC7). `RESULT: PASS` |
| `payload/startup/check.sh` | 18 positive checks; `createtask-result` finds 7 bit-0 callers; `root-created` 1 blink, `root-not-created` 2 blinks, neither runs `sl_task` in the root task, both return; `root-honours-hold` lamp lit at the end. 9/9 controls rejected (new: `createtask-returns-0`, `rom-lamp-ignores-hold`). `RESULT: PASS` |
| Negative (`f7e872d` builds, rebuilt: `ce81516a…3c2e`, `d8d0f7c9…0d05`) | `loader_contract_check`: `FAIL LC4` (IO before `usrInit` 2 writes against 4), `FAIL LC7` (`0x46`/`0x48` against `0`/`0x40`), `FAIL LC8` (`pc 0x17E10C`, not `b .`); LC1–LC3, LC5, LC6 pass. `startup_lifecycle_emu`: `FAIL root-created` (handle `0x3F2A8`: 2 blinks, `sl_task` run in the root task, root did not return), `FAIL root-not-created` (the same), `FAIL root-honours-hold` (lamp dark at the end); `RESULT: FAIL` |
| Gates rerun | `payload/autoload/check.sh`: 18 checks at each of 6 bases, 8 payload controls rejected at each, card 32 checks, self-test 14/14, 7/7 gate controls, **gate: WITHHELD** (9 prerequisites missing), `RESULT: PASS (artifact deployable: False)`. `bootloader_check`: positive PASS, 12/12 controls. `dflags_check`: DF1–DF6 PASS, 6/6 controls. `lifecycle_check`: positive PASS, 9/9 controls. `tools/test_fir_release.py` (`--keys` at the out-of-git key directory): exit 0, 25 ok, "all FIR release controls behaved as required", real release record WITHHELD |
| Re-derived citations | A read-only disassembly of the 1.0.6 main image confirms: `tRootTask` (`0xFFB31620`) created at `0xFFB3B22C` with priority `r8 = 0` (`0xFFB3B158`) and options 6; the lamp routines' first words and hold literals; the hold test `0xFFACD6F4`; the wrappers `0xFFACD7E8`/`0xFFACD7F8` (`mov r0, #0`); MainCtrl's `0x72` send `0xFF822FD4`–`0xFF822FE0`, then `0xFF822FE8` `bl 0xFF81B8A4`; the jump table `0xFF81B8FC` |
| Environment | WSL Ubuntu 24.04, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7 |

**Findings.**
- D1/D2 have been in every committed `boot.c` since `c2257ed`. The old emulation hid them because
  its `CreateTask` intercept returned 0. Test A's "2-blink failure signal" fits a successful
  creation under that source; which source test A ran is not recorded (R-14).
- After the fixes the runtime matches Canon's flag-set handoff at `usrInit` on every compared
  item except the two clone words, and uses `CreateTask` and the lamp as Canon's callers do.
- Route B reaches the sequential services (task, lamp, storage from the SL task, readiness by
  polling). It cannot reach the key filter, power-off or capture-start hooks with the evidenced
  hook points (R-78). Display needs an untraced window installation (R-26).
- Recovery: the refusal is timing-free, but the signals stay ambiguous and early failures need a
  battery pull (R-77).
- Qualification stages Q0–Q5 with fixed pass and stop rules are in the review's §8. None is
  authorized.

### Self-review: native startup runtime review (offline)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped.** Every fact comes from this body's bootloader or the 1.0.6 main image. Cache semantics are `[DOC]`; the cached blink rate of the old refusal is labelled an estimate |
| 2 | Address provenance | **Pass.** `RESEARCH.md` §4t; the integrity gate, the emulated checks and a read-only disassembly re-derive each one |
| 3 | Related-model assumptions | **Pass.** None |
| 4 | Timing and performance | **Pass.** No timing claim. Q4's 0.5 s bound is a chosen acceptance threshold, labelled as one |
| 5 | Reversibility | **Pass.** Nothing ran on a camera and nothing was written. Q1, Q3 and Q4 write no flash; Q2 is M4 and unchanged |
| 6 | Real behaviour and controls | **Pass, scoped.** The built images run with Canon's real code. Every new check fails on `f7e872d` and has a control. LC5 is a rule model and CF/FAT/DMA are stubbed, so this is `[EMU]` |
| 7 | Evidence tags | **Pass.** `[SRC]` `[RE]` `[EMU]` `[HOST]` `[DOC]`; no new `[EXEC]`, `[FEAT]` or `[PHOTO]` |

Release gates unchanged (WITHHELD). Risk changes: R-14 and R-63 annotated, R-77 and R-78 added.

## 2026-12-02 R-78 normal-operation read-only panel [SRC][RE][EMU]

The EOS 30D 1.0.6 command observer, native owned window, capture guard and
storage-free shutdown policy are implemented in the offline fixture based on
`4c8408f`. Canon's post-MPU command routing remains in control. The panel
requires the shooting screen and an already-on stock LCD.
See `docs/R78_COEXISTENCE_30D.md` and `RESEARCH.md` §4u.

| Offline check | Result |
|---|---|
| `tools/r78_check.py` | 7 scenario groups passed and 8 controls rejected. The groups cover JUMP and clipped repaint, stock playback including command hold, native capture transitions, capture during a draw, stock shutdown, foreign ownership and late takeover. |
| Reproducible ARM fixture | Two identical builds with arm-none-eabi-gcc 13.2.1 (15:13.2.rel1-2). 3,175 file bytes and 3,212 bytes including zeroed state. SHA-256 `85abcb9eae3e78b038cf59af1e28ec96c3dad2913e0b8e2fbbbde59015328e73`. |
| Firmware regressions | Native GUI 19/19 with 11/11 controls. Normal input 10 groups with 9/9 controls. Coexistence ROM checks 11/11 with 19/19 controls. Startup lifecycle 18/18 with 9/9 controls. |
| Host regressions | `make -C gui test controls` passed 953 checks and rejected 16/16 controls. `make -C runtime test controls` passed with its default fixtures. With a genuine 30D RAW, the runtime and CF positive suites passed (483 and 567 checks) and the runtime controls passed 22/22. The extended RAW CF control run reached its timeout. |
| Autoload regressions | The 4,008-byte image passed at all six load bases with eight startup controls rejected at each base. The branch-to-self control used a shorter instruction cap. The in-memory 16 MiB card exercise passed 32 checks with 14/14 controls rejected. |
| Preservation | Photography freeze checksums passed. No change to `engine/`, `payload/` or `release/`. The rebuilt autoload and startup image hashes match the base. The autoload gate remained WITHHELD with 7/7 gate controls. The FIR test exercised the actual gate record and returned WITHHELD. |

### Self-review

1. **Camera assumptions:** Pass for 1.0.6 static evidence and the offline boundary.
   The eligibility guards use stock software states.
2. **Identities and addresses:** Pass. The command, event flag, LCD state and
   compositor paths are traced against the pinned image in §4u and its companion.
3. **Model transfer:** Pass. All four mechanisms use the 30D 1.0.6 main image.
4. **Performance:** Deferred under R-26/R-78. The draw checks each of at most 48
   dirty rows. The measured artifact sizes carry no camera timing claim.
5. **Install and flash:** The fixture runs in Unicorn only. Loading and camera
   installation retain the existing qualification gates. M1 and M4 stay withheld.
6. **Real behavior and boundaries:** Pass at [EMU]. ARM fixture code and selected
   Canon routines execute. Scheduling, kernel service boundaries and device I/O
   use the harness. Each scenario group rejects a paired negative control.
7. **Evidence:** Pass for [SRC], [RE], [HOST] regressions and [EMU]. R-78 stays open
   for the live attach, LCD and palette, memory pressure, capture and shutdown tests.

## 2026-12-02 — Unified offline native startup + R-78 integration (`integration/offline-native-r78`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Reconciles `master` (`9539dd3`), the reviewed route-B native startup architecture
(`4c8408f`, D1–D5), and the R-78 prototype (`d652b86`) on one offline integration
branch. No physical deployment, camera execution, or persistent write. All release
gates remain `WITHHELD` and the photography freeze remains untouched.
Details: `docs/R78_COEXISTENCE_30D.md`, `payload/r78/README.md`, `RESEARCH.md` §4u.

| Check | Result |
|---|---|
| Unified native R-78 build (`payload/r78/build.sh`) | Two independent builds with `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009` reproduced byte-for-byte: **4,881 B**, load + BSS **5,176 B** (`[0x0017E000, 0x0017F438)` inside the 8,192 B reserve). SHA-256 `ddd68047cd3923bcaca1e80e6b046a0197dc1fefd54858413e7d0df8aa282f98`. |
| `tools/r78_check.py` (end-to-end startup-to-JUMP-panel) | **12/12 scenario groups passed** (`jump_and_restore`, `playback`, `capture`, `draw_preemption`, `shutdown`, `guards_and_ownership`, `registration_race`, `background_replacement`, `stock_modal`, `interleaving`, `native_session`, `failed_start`) and **14/14 negative controls rejected** (including `recycled_handle_token`, `fatal_allocator`, `show_failure_leak`, `dispatch bypasses the observer`, `window deletion skips stock repaint`). Single Unicorn session runs native relocation from `0x00800000`, `usrInit` clone, `kernelInit` reserve, `Startup` (`ShootMain`/`MainCtrl`), `SilverLantern` prio 30, real Canon heap exhaustion (`0xFFB17E84`/`0xFFB17F1C`/`0xFFB18640` with zero calls to `0xFFB1E6B0`/`0xFFB1E270`), post-create `SHOW_WINDOW` failure reclaim, 8 open/close cycles (JUMP + capture dismissal) returning the heap to baseline with zero leak, stale recycled-handle callback rejection, and stock shutdown retirement. |
| `tools/loader_contract_check.py` on `r78.bin` | **PASS LC1–LC8**, **17/17 negative controls rejected**. Matches Canon's flag-set handoff (`c1 = 0xC005107D`, 4 IO writes in order, 161 D-cache lines cleaned, 2 I-cache invalidates, clone at `0x17F320`, timing-free refusal `b .` at `0x17E1C8`). |
| Native startup preservation (`payload/autoload`, `payload/startup`) | `sl_autoload.bin` SHA-256 `345a66ffe36cb06f734d3ee97c01d263471abbfd1df444d18c92f9ec5ca05a56` and `sl_startup.bin` SHA-256 `e2310fa8d1f5244721b3629275cb05536f41525b0c97ec6bc81772058c92b56a` match `4c8408f` byte-for-byte. `tools/startup_lifecycle_emu.py`: **18/18 positive, 9/9 controls** on both. `tools/autoload_check.py`: **6/6 load bases (18 checks each), 8/8 payload controls, 32 card checks, 14/14 card controls, gate WITHHELD (`deployable: False`), 7/7 gate controls**. |
| Firmware RE & emulation regressions | `tools/normal_input_check.py`: **10/10, 9/9 controls**; `tools/verify_native_gui.py`: **19/19, 11/11 controls**; `tools/memory_map_check.py`: **9/9, 17/17 controls**; `tools/dflags_check.py`: **DF1–DF6 PASS, 6/6 controls**; `tools/bootloader_check.py`: **BL1–BL12 PASS, 12/12 controls**; `tools/coexist_check.py` & `tools/lifecycle_check.py`: **PASS**. |
| Host & ARM regressions | `make -C gui test controls cross`: **279 + 674 passed, 16/16 controls**, ARM build OK (`sl_gui_render_r78_panel_row` 48 B frame). `make -C runtime test controls coexist coexist-controls arm`: **PASS** (`controls_cf` 34/34, `controls_input_30d` 7/7, `controls_integrated` 13/13, `controls_lifecycle` 6/6, `controls_gui_d30` 12/12, `coexist-controls` 5/5; ARM stack <= 1,024 B and libc gate OK). |
| Photography freeze & release gates | `tools/arm_alpha_build.py --no-release-copy`: **PASS** (2 byte-identical builds `dc128f4f…50e9`, **37/37 frozen photography files match**, 83/83 checks on both qemu-arm and host, artifacts byte-identical). `tools/freestanding_check.py --gate-only`: **FREESTANDING GATE OK** (50/50 checks, `40f1fb63…f998`). `tools/fir_release.py --gate-only`: **WITHHELD (`deployable: false`)**, committed record matches gate; `tools/test_fir_release.py`: **25/25 ok**, real record WITHHELD. |
| Environment | WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7. |

### Self-review: unified offline native startup + R-78 integration

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped offline.** Every firmware interface, allocator entry (`0xFFB17F1C`/`0xFFB17F38`), window lock (`0xFF930AE0`/`0xFFB16B44`), and startup sequence comes from this body's bootloader and the pinned 30D 1.0.6 main image. Physical LCD-on eligibility, live palette values, heap occupancy, and shooting behaviour remain deferred under R-78/R-26. |
| 2 | Address provenance | **Pass.** `RESEARCH.md` §4h, §4t, §4u and `docs/R78_COEXISTENCE_30D.md` trace every address to the 1.0.6 image; `memory_map_check.py` and `r78_check.py` re-verify them directly against the pinned ROM. |
| 3 | Related-model assumptions | **Pass.** No sibling-model code, addresses, or geometry carried over; all traced code is EOS 30D 1.0.6. |
| 4 | Timing and performance | **Deferred under R-78/R-26.** Sleep intervals and row bounds are design policy; camera scheduler latency, heap occupancy, and combined stack headroom are unmeasured. |
| 5 | Reversibility / brick safety | **Pass (offline only).** No physical run, no card/flash/NVRAM/bootflag/MPU writes, ROM mapped read/execute in emulation, release gates unchanged (`WITHHELD`). |
| 6 | Real behaviour and controls | **Pass at `[EMU]` / `[HOST]`.** Built ARM image and real Canon 1.0.6 routines execute end-to-end in one Unicorn session with labelled kernel/device boundaries. Paired negative controls reject fatal-allocator regression, post-create `SHOW_WINDOW` leak, recycled-handle callback reuse, and all startup/coexistence regressions. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[RE]` `[EMU]` `[HOST]` only; no `[EXEC]`, `[FEAT]`, or `[PHOTO]` claim added. R-78 remains open for camera qualification. |

## 2026-12-02 — Offline R-78 hardening, qualification & recovery payloads, and readiness verdict (`platform/r78-offline-qual-7be2`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Continuing from `f526457` (`integration/offline-native-r78`), this resolves all remaining
offline-verifiable qualification blockers on the integrated native R-78 runtime:
concurrency races, window/heap/framebuffer/ROM ownership, static + dynamic stack headroom,
cross-tree reproducible ELF + BIN builds, word-aligned card packaging, Q1 D-FLAGS-0 card
tooling, Q3 route-B passthrough, and M4 RAM-exec tear repair & erase-free bootflag clear
images. Stopped at the physical qualification boundary. No hardware run, no persistent
write, no deployment. All release gates remain `WITHHELD` and the 37-file photography
freeze remains intact.

Details: `docs/R78_COEXISTENCE_30D.md`, `docs/RECOVERY_PAYLOADS_30D.md`, `RESEARCH.md` §4v.

### Toolchain & environment
- WSL Ubuntu 24.04
- `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`
- `gcc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0`
- `Python 3.12.3`, `unicorn 2.1.4`, `capstone 5.0.7`
- Pinned Canon inputs (git-ignored): bootloader 64 KiB window `8b0ec62dd003…1080e`, 1.0.6 `MAIN_FIRMWARE` `0eb3bf7f0138…88e3`, official 1.0.6 FIR `1108426ed538…`, official 1.0.6 DEC `2f6c14d66333…`

### Cross-tree clean-export reproducibility matrix (2 independent source trees & output dirs)

Every image was exported without `.git`/artifacts to two independent source paths (`tree_alpha`, `tree_beta`) and built to separate output directories (`out_a`, `out_b`). **6/6 payloads match byte-for-byte in BOTH `.bin` and `.elf`:**

| Payload | Build script | `.bin` size | `.bin` SHA-256 (MATCH) | `.elf` size | `.elf` SHA-256 (MATCH) |
|---|---|---|---|---|---|
| `r78` | `payload/r78/build.sh` | 6,316 B (load+BSS 6,808 B / 8,192 B) | `e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9` | 12,884 B | `38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89` |
| `passthrough` | `payload/recovery/passthrough/build.sh` | 216 B | `e4142c40667e713e15821b28a3703508fba4b81684a649efd3d30cbe3a3f9b3b` | 5,016 B | `c7a2bdb43f7901e5fd19485d77a2d99e3f2da132fe72326fc3ccf2ad1a0c6bdd` |
| `repair_ramexec` | `payload/recovery/repair_ramexec/build.sh` | 508 B | `36be4ad062898fedf73369d9b2a4f3d81f69266511dbf568027b996ce09b320f` | 5,604 B | `a19dc330e185ba0e1b73535b60fa46f5f5d3af196cfa24d7c3daf4266815200c` |
| `clear_bootflag` | `payload/recovery/clear_bootflag/build.sh` | 524 B | `73bd05a1e5f262f894df8e52fce7c730ea6d9619e69709a5640a5071b8fd83cc` | 5,616 B | `c4591eae383529e1878f4b5ec271aaecff41796a7d094855edb651be6c810a1e` |
| `autoload` (unchanged) | `payload/autoload/build.sh` | 4,008 B (footprint 5,788 B) | `345a66ffe36cb06f734d3ee97c01d263471abbfd1df444d18c92f9ec5ca05a56` | 11,680 B | `ff9fac789803e731b0a558525b915fdce0bcfdcd4020b0e5f469c6c8a68d5b17` |
| `startup` (unchanged) | `payload/startup/build.sh` | 4,116 B (footprint 5,896 B) | `e2310fa8d1f5244721b3629275cb05536f41525b0c97ec6bc81772058c92b56a` | 11,688 B | `899678301a8daadcf45928b3cf32edbab9d2d3f0182f48ff47a703a35a783b31` |

### Verification suite results

| Check | Result |
|---|---|
| `tools/r78_check.py` | **PASS: 15/15 scenario groups, 20/20 negative controls rejected.** Reproducible BIN (`6,316 B`) & ELF (`12,884 B`), load + BSS `6,808 B / 8,192 B`. Static `.su` worst frame **64 B** (`draw_panel=64 B`, `sl_task=40 B`, `observe_command=16 B`, `sl_gui_render_r78_panel_row=36 B`, all `<= 128 B` static). Dynamic Unicorn `0xEE` stack peaks: `sl_task` **292 B / 4,084 B** (3,792 B = 92.8% headroom), `observe_command` **72 B** (`CtrlSrv` 16 KiB), `draw_panel` **128 B** (`GuiMainTask` 8 KiB). New passing groups: `delete_recycled_window_race`, `framebuffer_and_rom_guards`, `stack_headroom_audit`; new rejected controls: `stack_frame_budget`, `window_free_leak`, `draw_blocked_not_recorded`, `delete_recycled_race`, `fb_guard_bypass`, `rom_fingerprint_bypass`, `publication_order`. |
| `tools/loader_contract_check.py` (`r78.bin`) | **PASS LC1–LC8, 17/17 controls rejected.** 206 D-cache lines cleaned, 2 I-cache invalidates, clone at `0x17F8C0`, refusal `b .` at `0x17E1C8`, 4 IO writes matching flag-set fallback. |
| `tools/loader_contract_check.py` (`sl_autoload.bin`) | **PASS LC1–LC8, 17/17 controls rejected.** 134 D-cache lines cleaned, 2 I-cache invalidates, clone at `0x17EFC0`. |
| `tools/recovery_payloads_check.py` | **PASS RP1–RP5, 12/12 source-mutation controls rejected.** RP1: reproducible BIN+ELF & card verify; RP2: D-FLAGS-0 24 card checks + 9/9 card controls + stage-1/2 zero-write runs; RP3: passthrough 100% match to stock fallback (`c1=0xC005107D`, 0 CP15 ops, 0 coherence violations, 0 flash writes) + 4/4 ROM mismatch refusals; RP4: 4/4 RAM-exec patterns repaired to clean `{0,0,-1,-1}`, 5/5 0-write refusals, 3/3 DF2/erase failure detections, 11-op tear classes `{FLAGGED_STOCK, RAM_EXEC, STOCK, UPDATE}`, DTCM stack peak **104 B**; RP5: 0 erases, 4 ops, bytes `16..8191` preserved, marked card boots `STOCK` (0 card reads), 4/4 0-write refusals, 3/3 silent/DQ5(+`0x00F0` reset) detections, exhaustive tear proof `{FLAGGED_STOCK, STOCK}` (**0 `RAM_EXEC`, 0 `SECTOR0_TORN`**), DTCM stack peak **56 B**. |
| `tools/lifecycle_check.py` | **PASS, 10/10 controls ok.** `RAMEXEC_REPAIR` and `CLEARING_ERASEFREE` (torn `{FLAGGED_OFF, STOCK}`) at `PREDICTED`; `recoverable(EXEC only) = False`, `supported = False` preserved. |
| `tools/autoload_card.py` | `self-test-dflags0`: **PASS (24 checks, 9/9 controls rejected)**; `self-test --payload r78.bin`: **PASS (32 checks, 14/14 controls rejected)**. |
| Bootloader & firmware regressions | `tools/dflags_check.py`: **DF1–DF6 PASS, 6/6 controls**; `tools/bootloader_check.py`: **BL1–BL12 PASS, 12/12 controls**; `tools/normal_input_check.py`: **10/10, 9/9 controls**; `tools/verify_native_gui.py`: **19/19, 11/11 controls**; `tools/memory_map_check.py`: **9/9, 17/17 controls**; `tools/coexist_check.py`: **11/11, 19/19 controls**. |
| Native startup & autoload scripts (no skips) | `ROM=<main> bash payload/startup/check.sh`: **18/18 positive, 9/9 controls**; `ROM=<main> bash payload/autoload/check.sh`: **6/6 bases x 18 checks, 8/8 payload controls, 32 card checks, 14/14 card controls, gate `WITHHELD` (`deployable: False`), 7/7 gate controls**. |
| Host & ARM suites | `make -C gui test controls cross`: **279 + 674 passed, 16/16 controls**, ARM build OK; `make -C runtime test controls coexist coexist-controls arm`: **PASS** (`test_integrated` 1,508, `test_lifecycle` 84, `test_gui_d30` 204, `controls` 18/18, `controls_30d` 15/15, `controls_cf` 34/34, `controls_input_30d` 7/7, `controls_integrated` 13/13, `controls_lifecycle` 6/6, `controls_gui_d30` 12/12, `coexist-controls` 5/5, ARM stack <= 1,024 B & libc gate OK). |
| Photography freeze & release gates | `tools/arm_alpha_build.py --no-release-copy`: **PASS** (2 byte-identical builds `dc128f4f…50e9`, **37/37 frozen photography files match**, 83/83 checks on qemu-arm & host, 13 camera-facing sources persistence-free). `tools/freestanding_check.py --gate-only`: **FREESTANDING GATE OK** (50/50 checks, `40f1fb63…f998`). `tools/fir_release.py --gate-only`: exit 2 **`WITHHELD` (`deployable: false`)**, committed record matches gate; `tools/test_fir_release.py`: **all controls ok**, real record `WITHHELD`. |

### Self-review (AGENTS.md 7-item checklist — offline qualification boundary)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped offline.** Every firmware interface, lock (`0xFF930AE0`/`0xFFB16B44`), repaint helper (`0xFF92F8CC`), task stack size, and stage-2 NOR flash primitive (`0x101BAC`..`0x103B40`) is traced directly to this body's bootloader and pinned 30D 1.0.6 `MAIN_FIRMWARE`. NOR 1→0 programming and erase-preprogram physics are `[DOC]` and labelled. Live LCD/palette/heap/timing/MPU ack remain open under R-26/R-62/R-76/R-78/B-R2. |
| 2 | Addresses traced | **Pass.** `RESEARCH.md` §4h, §4t, §4u, §4v, `docs/R78_COEXISTENCE_30D.md`, and `docs/RECOVERY_PAYLOADS_30D.md` trace every address; `r78_check.py`, `recovery_payloads_check.py`, `loader_contract_check.py`, and `memory_map_check.py` re-verify them directly against the pinned Canon images. |
| 3 | No unlabelled related-model carry-over | **Pass.** Zero sibling-model addresses or guesses carried into 30D code; all bootloader and main-firmware interfaces are EOS 30D 1.0.6 `[RE]`. |
| 4 | Performance & stack bounds measured or labelled | **Pass, scoped.** Static `.su` frames (`<= 64 B` in R-78, `<= 40 B` in recovery) and dynamic Unicorn `0xEE` stack peaks (`292 B`/`72 B`/`128 B` R-78, `104 B`/`56 B` recovery) are measured in emulation; live camera scheduler timing, combined Canon callee depth, and free application-heap capacity are labelled unmeasured (Q3–Q5). |
| 5 | Reversibility & brick safety | **Pass (offline boundary enforced).** Zero hardware runs, zero persistent writes, zero card deployment. Both release gates stay `WITHHELD`. `repair_ramexec` and `clear_bootflag` are explicitly classified **M4** (withheld from hardware execution without user authorization), fail closed with 0 flash writes on precondition or stage-2 fingerprint mismatch, and `clear_bootflag` uses 0 sector erases. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]` / `[HOST]`.** Real compiled ARM binaries execute alongside real Canon 1.0.6 ROM and bootloader code in Unicorn against real Canon heap routines and a controller-gated AMD/JEDEC NOR flash model. Every check is backed by demonstrated failing negative controls (20 R-78 + 17 LC + 12 RP + 10 lifecycle + 9 D-FLAGS-0 + 14 card + existing suites). Kernel scheduler, CF DMA, and analogue NOR voltage transients remain labelled emulation boundaries. |
| 7 | Evidence tags & definitive verdict | **Pass.** Strictly `[SRC]` `[RE]` `[EMU]` `[HOST]` (`[DOC]` for NOR/ARM946 rules); zero new `[EXEC]`/`[FEAT]`/`[PHOTO]` claims. **Definitive verdict:** offline qualification COMPLETE; physical deployment NOT READY / WITHHELD at the Q1–Q5 + B-R2 physical boundary. |

## 2026-12-02 — Independent offline qualification review of `96176b6` (`review/r78-offline-qual-11aa`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

This is an independent review of the hardened native R-78 runtime and the recovery images
at `96176b6` (`platform/r78-offline-qual-7be2`). It reproduced every reported result from a
clean `git archive` export, challenged the emulator assumptions against Canon's own
routines, and separated firmware-derived evidence from modelled behaviour. It found **one
recovery-model defect**, corrected it with a paired negative control, and made several
documentation corrections. `runtime/sl_r78_30d.c` and the R-78 hashes are unchanged. Nothing
ran on hardware, nothing persistent was written, and nothing was deployed. Both release
gates remain `WITHHELD`, and the 37-file photography freeze is intact.

Details: `docs/RECOVERY_PAYLOADS_30D.md` §8, `docs/R78_COEXISTENCE_30D.md` (*Independent
qualification review*), `RESEARCH.md` §4w, `RISK_REGISTER.md` R-62 and R-78.

### Toolchain & inputs
- WSL Ubuntu 24.04
- `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, `Python 3.12.3`, `unicorn 2.1.4`, `capstone 5.0.7`
- Pinned Canon inputs (git-ignored, unchanged): bootloader 64 KiB window `8b0ec62dd003…`, 1.0.6 `MAIN_FIRMWARE` `0eb3bf7f0138…`, official 1.0.6 FIR and DEC as recorded at `96176b6`
- Baseline tree: Windows `git archive 96176b6` extracted to `/tmp/sl-base-96176b6`. Corrected tree: the same export with the nine changed paths overlaid (`/tmp/sl-mod-11aa`). Its copy `/tmp/sl-mod-11aa-b` was used for the cross-tree rebuild.

### Defect found and corrected: the RAM-exec repair closed every non-main exit (R-62)
- **Before (`96176b6`):** `repair_ramexec` wrote `{0, 0, -1, -1}`, clearing the update marker and the bootflag together.
- **Why it is wrong:** an erase-phase tear leaves the flag words indeterminate (DF3, `[DOC]` NOR pre-program), so the repair cannot know the pre-tear marker. Canon's flasher arms the marker for the whole write and clears it only after every item succeeds (`RESEARCH.md` §4d, `[RE]`). A RAM-exec tear on a marker-armed body is Canon's own update-mode launch rewrite (BL6, DF1) failing after an interrupted official update, when the main firmware may be torn. Under Canon's real stage 1, `{0,0,-1,-1}` sends every power-on, with or without a marked card, to `0xFF810000` with 0 card reads and no update mode. With a torn main image that is a dead end at every evidence level.
- **After:** the repair writes flagged stock `{0, -1, -1, -1}`. A plain card or no card boots Canon's main firmware after the card check, and a marked card still boots (`CARD_BOOT`). Pristine stock is the existing erase-free `clear_bootflag` (0 erases), run only after a card-less power-on has reached Canon. The common case (a healthy main firmware) gains no erase window.
- **New evidence (RP4):** 4/4 RAM-exec patterns repair to `FLAGGED_STOCK` (plain card → `MAIN` after the card check, marked card → `CARD_BOOT`). Running `clear_bootflag` on each result gives `STOCK` `{0,0,-1,-1}` with 0 erases. Four marker-armed launch tears are generated with Canon's own `FLAG_WRITE` from `{-1,0,-1,-1}` and `{-1,-1,-1,-1}`; each is repaired and keeps the card path.
- **Paired controls:** `repair_clears_bootflag` restores the `96176b6` target (the resulting image is byte-identical to the old BIN) and is rejected by RP4. `lifecycle_check.py` gains `repair_keeps_card_path`, whose control (a repair edge straight to `STOCK`) is rejected.
- **New hashes:** `repair_ramexec.bin` 508 B `82072183ac47e4e07607382a3f277dab35716c263d6dbf45fe02047d82791875` (was `36be4ad0…320f`); `repair_ramexec.elf` 5,604 B `364de7d8ccac7277440b880f4bf753304d0f812030556555596006c2911aaaf3` (was `a19dc330…200c`). DTCM stack peak unchanged at **104 B**.

### No defect: R-78 runtime (`runtime/sl_r78_30d.c`, unchanged)
- `open_panel`/`destroy_panel` match Canon's `CreateWindow`/`ShowWindow`/`DeleteWindow` step for step, including the window-list lock `0x5C54`, unlink and the repaint (`RESEARCH.md` §4w, `[RE]`).
- Lock order is window → heap → context. The context semaphore is taken and given inside `0xFF928A3C`/`0xFF928AE0` and is not held across the draw callback, so there is no nested-lock inversion.
- The recycled-address `DeleteWindow` race stays closed: the unlink and the identity check happen under the same lock as Canon's.
- Flash is uncached for the recovery verify reads (BL12 PU map), and the bootloader never arms the watchdog, so the refusal `b .` cannot become a WDT reset into update mode (`[RE]`).

### Documentation corrections (no code change)
- R-78 ROM fingerprint: the documented 16-address list now matches the source. The doc notes that first-word checks are weak and that version identity comes from the startup gate (Q9).
- Draw context: callbacks run synchronously in whichever task repaints, under that task's window lock. That includes `sl_task` itself during `open_panel`, 156 B deep. The 128 B `draw_panel` peak is callback-relative; the combined depth in Canon tasks is unmeasured.
- Heap evidence: Canon's real heap routines run only in `native_session` and `delete_recycled_window_race`. Every other scenario uses a fixture heap. The `96176b6` self-review row 6 wording ("against real Canon heap routines") applies only to those two scenarios.
- `RESEARCH.md` §4v: `DeleteWindow` installs `0xFF930E18`, not `0xFF92F1BC`.
- `payload/recovery/README.md`: removed a `--fir` argument that `recovery_payloads_check.py` does not accept.

### Firmware-derived vs modelled (emulator assumptions challenged)
| Element | Evidence | Basis or boundary |
|---|---|---|
| Stage-1 flag decision and card-check order | `[RE]` `[EMU]` | Canon stage 1 executed. Every test is an exact compare with `-1`, so a partially programmed word is decision-equivalent to `0`. |
| Stage-2 modes 1/6, `FLAG_READ`/`FLAG_WRITE`, unlock-bypass primitives | `[RE]` `[EMU]` | Canon stage 2 executed from this body's window. |
| Window manager, repaint, draw callbacks, heap pairing | `[RE]` `[EMU]` | Canon 1.0.6 routines executed; real heap in two scenarios only. |
| Semaphores, scheduler, preemption | modelled | Take/give never block (the fixture asserts no double-take and no leak). `GetTaskSelf` returns `0x99` for every task. Preemption happens only at chosen points. |
| NOR program/erase physics, DQ5, tear values, timings | `[DOC]` modelled | Part not identified. Operations complete at once, and erase tears are enumerated by decision class. |
| CF I/O, TCM, `0xFF926070` fill | modelled / stubbed | The file read writes the payload directly, c9 writes are NOP'd, and the fill is stubbed. |
| CF lamp GPIO after stage 2's mode 6 | not observed | `[EXEC]` only in the main-firmware context. |

### Verification results
| Check | Baseline `96176b6` (reproduced) | Corrected tree |
|---|---|---|
| `payload/r78/build.sh` | BIN 6,316 B `e345096c…cec9`, ELF 12,884 B `38f99b1f…bd89` (match `96176b6`) | unchanged source, same hashes |
| `tools/r78_check.py` | **PASS 15/15 groups, 20/20 controls** | unchanged source |
| `tools/loader_contract_check.py` (`r78.bin`) | **PASS LC1–LC8, 17/17 controls** | unchanged |
| `tools/loader_contract_check.py` (`sl_autoload.bin`) | **PASS LC1–LC8, 17/17 controls** (rerun after `payload/autoload/check.sh` built `sl_autoload.bin` `345a66ff…5a56`; the first run failed only because the image did not exist yet) | unchanged |
| `tools/recovery_payloads_check.py` | **PASS RP1–RP5, 12/12 controls**, RP4 → `{0,0,-1,-1}` | **PASS RP1–RP5, 13/13 controls**, RP4 → `FLAGGED_STOCK` then `STOCK` via `clear_bootflag` (0 erases); 4 marker-armed Canon tears keep `CARD_BOOT` |
| `tools/lifecycle_check.py` | **PASS, 10/10 controls** | **PASS, 11/11 controls**; `RAMEXEC_REPAIR` → `FLAGGED_OFF` → `CLEARING_ERASEFREE` (`PREDICTED`); `recoverable(EXEC only) = False`, `supported = False` unchanged |
| Cross-tree rebuild (2 trees, 2 output dirs) | — | `repair_ramexec` `82072183…1875` / `364de7d8…aaf3`, `clear_bootflag` `73bd05a1…83cc` / `c4591eae…a1e`, `passthrough` `e4142c40…9b3b` / `c7a2bdb4…bdd`: **3/3 match in BIN and ELF** |
| `tools/autoload_card.py` | `self-test-dflags0` **PASS (9/9 controls)**; `self-test --payload r78.bin` **PASS (14/14 controls)** | unchanged |
| Bootloader & firmware | `dflags_check` **DF1–DF6, 6/6 controls**; `bootloader_check` **BL1–BL12, 12/12 controls**; `normal_input_check` **10 groups, 9/9 controls**; `verify_native_gui` **19/19, 11/11**; `memory_map_check` **9/9, 17/17**; `coexist_check` **11/11, 19/19** | unchanged |
| `payload/startup/check.sh` | **18 positive, 9/9 controls** | unchanged |
| `payload/autoload/check.sh` | **6/6 bases × 18 checks, 8/8 payload controls, 32 card checks, 14/14 card controls, gate `WITHHELD` (`deployable: False`), 7/7 gate controls** | unchanged |
| `make -C gui test controls cross` | **279 + 674 passed, 16/16 controls**, ARM build OK | no `gui/` change |
| `make -C runtime test controls coexist coexist-controls arm` | **PASS**: every control suite rejected all mutants (one `controls_integrated` mutant is rejected by a segmentation fault, which counts as a failing mutant), stack budget ≤ 1,024 B, libc gate OK | no `runtime/` change |
| `tools/arm_alpha_build.py --no-release-copy` | **PASS**: 2 byte-identical builds `dc128f4f…50e9`, **37/37 frozen photography files match**, 83 checks on ARM and host, ARM = host artifacts | **PASS**: 2 byte-identical builds `dc128f4f…50e9`, **37/37 frozen photography files match**, 83 checks on ARM and host, ARM = host artifacts |
| `tools/freestanding_check.py --gate-only` | **FREESTANDING GATE OK** (50/50, `40f1fb63…f998`) | **OK** (50 checks) |
| `tools/fir_release.py --gate-only` | exit 2, **`WITHHELD`**, `deployable: false`, record matches gate | same |
| `tools/test_fir_release.py` | **all controls ok**, real record `WITHHELD` | same |

The photography build needs a commit time. A `.git`-less export has none, so the first run in each tree stopped at the manifest step, after the freeze check had already passed. Both were rerun with `SOURCE_DATE_EPOCH=1796262436` (`96176b6` commit time). `test_fir_release.py` needs `--official-fir`, `--official-dec` and `--keys` from the git-ignored `artifacts/`.

### Self-review (AGENTS.md 7-item checklist)
| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped offline.** The defect was found and fixed using this body's bootloader (stage 1/2 executed) and Canon's `FLAG_WRITE` tears. NOR physics stays `[DOC]` and labelled. The physical questions are listed below. |
| 2 | Addresses traced | **Pass.** The window-manager lock, repaint, per-window draw and context-semaphore routines are traced in `RESEARCH.md` §4w. §4v's `DeleteWindow` address is corrected. |
| 3 | No related-model carry-over | **Pass.** Every address used is from EOS 30D 1.0.6. |
| 4 | Performance and stack measured or labelled | **Pass, scoped.** Stack peaks are re-measured in emulation (repair 104 B). The combined `draw_panel` depth in Canon tasks and `GuiMainTask` latency are now explicitly labelled unmeasured (Q5). |
| 5 | Reversibility & brick safety | **Pass; the review strengthened it.** The repair no longer closes the card path, so an interrupted-update RAM-exec tear stays recoverable through a marked card or update FIR. The return to stock adds 0 erase windows. Nothing ran on hardware or was written persistently. Both gates stay `WITHHELD`, and both recovery images stay M4 (authorization required). |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`, with the boundaries stated.** The new positive check has a demonstrated failing control in both checkers (`repair_clears_bootflag`, `stock_repair`). The emulator's non-blocking semaphores, single task ID, chosen preemption points and fixture heap are recorded as boundaries, not evidence. |
| 7 | Evidence tags & verdict | **Pass.** Only `[SRC]` `[RE]` `[EMU]` `[HOST]` (`[DOC]` for NOR). No new `[EXEC]`/`[FEAT]`/`[PHOTO]` claim. |

### Definitive readiness verdict
- **Offline qualification: COMPLETE.** After the repair-target correction, no offline-verifiable defect remains in `runtime/sl_r78_30d.c`, `passthrough`, `repair_ramexec` or `clear_bootflag`.
- **Physical deployment: NOT READY / WITHHELD.** No `[EXEC]` exists for route B or R-78. Both release gates remain `WITHHELD`.
- **Questions only supervised hardware can answer:**
  1. **Q1 (zero-write):** with the D-FLAGS-0 card, does flag-set give a blank LCD and flag-clear a stock boot? Precondition: a card-less stock boot immediately before, which excludes the RAM-exec and marker-armed states that also give a blank or update screen.
  2. **Q3 (zero-write):** after stage 2's mode 6 and CF power-down, is the lamp bit visible? Does the `b .` halt stay halted with no watchdog reset? Does a battery pull return to a normal boot?
  3. **M4 (only on explicit authorization):** the NOR part's identity and its unlock-bypass programming of `0xFFFF`/`0x0000`; DQ5 and `0x00F0` behaviour inside bypass; erase and program durations (the tear window); the `[0xC0000000]` bit 24 / `[0xC0000010] = 0xD9C50000` write gate.
  4. **B-R2:** the MPU's acknowledgement in bootloader-entered update mode (`UPDATE` tear class and Canon FIR recovery).
  5. **Q5 (R-78, zero-write):**
     - the live framebuffer pointer and geometry, and the palette;
     - application-heap occupancy and the 48 B allocation;
     - `draw_panel` stack depth above Canon's repaint frames in each repainting task;
     - `GuiMainTask` latency while priority-30 `sl_task` holds the window lock, and whether that lock has priority inheritance;
     - the `CaptureEventFlag` `0xD` idle sample across drive modes, CF write-back and power-off;
     - the LCD-state words `0x8D68`/`0x8E78`.

## 2026-12-02 — Final readiness assessment: Q1 D-FLAGS-0, the earliest supervised non-writing physical diagnostic (`review/q1-readiness-e5d2`, from `87a235c`) `[RE]` `[EMU]` `[HOST]`

This is the M1 review of Q1. General development was stopped for it. Its scope was to find
Q1's outstanding prerequisites, check them against the existing artifacts, and resolve only
the deficiencies that prevented qualification. Nothing ran on the camera, nothing persistent
was written, and nothing was deployed. No release gate was edited.

Record: `docs/Q1_DFLAGS0_READINESS_30D.md`, which holds the verdict, the prerequisites
P1–P11, the deficiencies Q1-D1 to Q1-D4, the operator sheet (§8), the results (§9) and the
self-review (§10). See also `RESEARCH.md` §4x and `RISK_REGISTER.md` R-79.

### Toolchain & inputs
- WSL Ubuntu 24.04: `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7. Windows Python 3.12.10 was used for the cross-interpreter card build.
- Pinned Canon inputs (git-ignored, unchanged):
  - bootloader window `8b0ec62dd00315d2e4050389e5e2700b884872fd77d9513c125f6e4c62b1080e`;
  - 1.0.6 `item1_MAIN_FIRMWARE.bin` 3,499,456 B `0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3`;
  - `30D00106.FIR` `1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722`.

### Deficiencies found at `87a235c` and resolved
| # | Deficiency | Resolution and evidence |
|---|---|---|
| Q1-D1 | No M1 review or operator sheet for Q1 | `docs/Q1_DFLAGS0_READINESS_30D.md` §8 (sheet) and §10 (self-review) |
| Q1-D2 | The card had no pinned hash, and "card hash unchanged" could not be checked on a real card | `build-dflags0` is deterministic: 67,108,864 B, `22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669`, identical across 2 processes, 2 directories, and WSL vs Windows Python. New `autoload_card.py check-dflags0-card` / `self-test-readback`: **7 positives, 10/10 controls** |
| Q1-D3 | "Blank LCD" does not discriminate on this body, and the card-hash stop also fired on the stock branch | The branch is decided by Canon's MENU response (MENU at 3 s and 5 s, a half-press at 4 s, classify at 6 s). The card rule is per branch |
| Q1-D4 | Stray UART input in the flag-set branch's `FROMUTILITY` menu was unbounded | New `tools/q1_readiness_check.py` QR3–QR5 enumerates it (below). The shortest write-capable input is 3 bytes. The dwell is now ≤ 15 s with nothing connected. New R-79 |

### `tools/q1_readiness_check.py` (full scan, 13 min 48 s): **PASS, 5 checks, 8/8 controls**
- **QR1:** the card is pinned and reproducible; `verify-dflags0` 24 checks; `self-test-dflags0` 9/9; `self-test-readback` 7 positives, 10/10.
- **QR2:** over all 8 flag classes, a card-less stock boot happens only for {marker ≠ −1, RAM-exec = −1}. There the card gives `CARD_BOOT` iff the bootflag is −1. Control: without the precondition, 2 flag-clear classes also go dark.
- **QR3:** `0x100570` rejects any line longer than one character before dispatch.
- **QR4:**
  - **One line (510):** 0 flash writes, 0 card writes, 0 sinks, 0 exits; `1` is the only state change.
  - **Two lines (4,335):**
    - `B`/`C`/`D`/`b`/`c`/`d` write sector 0 after any line (255/255).
    - `3`/`4`/`5`/`9` write only after `Y`/`y`.
    - `0` leaves the menu after 127/255 lines: `F`/`f` → `FACTORY`, `T`/`t` → `TORNADO`, `C`/`c`/`X`/`x` → blocks, and 119 of the 128 bytes ≥ `0x80`.
  - A 127-byte unterminated line answers; a 126-byte one does not.
  - No emulation boundaries.
- **QR5:** the detector sees `B`/`Y`, `3`/`y`, `5`/`Y` and `9`/`Y`. Model control: with the program area erased, `5` is hidden. A patched one-line write and a patched TORNADO exit are caught.

### Regression suite (rerun on this tree)
| Check | Result |
|---|---|
| `autoload_card.py self-test-dflags0` | **PASS 9/9** |
| `autoload_card.py self-test-readback` (new) | **PASS 7 positives, 10/10** |
| `payload/autoload/check.sh` | **PASS** (`deployable: False`), `sl_autoload.bin` `345a66ffe36cb06f734d3ee97c01d263471abbfd1df444d18c92f9ec5ca05a56` |
| `payload/startup/check.sh` | **PASS 18 positive, 9/9 controls**, `sl_startup.bin` `e2310fa8d1f5244721b3629275cb05536f41525b0c97ec6bc81772058c92b56a` |
| `tools/loader_contract_check.py` (autoload) | **PASS** |
| `tools/bootloader_check.py` | **PASS** |
| `tools/dflags_check.py` | **PASS** |
| `tools/recovery_payloads_check.py` | **PASS, 13/13 controls** |
| `tools/lifecycle_check.py` | **PASS, 11/11 controls** |
| `tools/fir_release.py --gate-only` | exit 2, **`WITHHELD`**, record matches gate |
| `tools/test_fir_release.py` | **all controls ok**, real record `WITHHELD` |
| `release/`, `payload/`, `runtime/` | unchanged against `87a235c` |

### Self-review (AGENTS.md 7-item checklist, M1)
| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with one deferral.** The flag decision, the zero-write branches and the menu's write conditions are traced from this body's bootloader and executed with the 1.0.6 main firmware. The rear-LCD behaviour is not used to decide. **Deferred as R-79:** the RX line's idle state. |
| 2 | Addresses traced | **Pass.** `RESEARCH.md` §4x covers: the menu, the line reader, the guard, the dispatch, the flag prompts and `Y`/`N` stores (`C`/`Y` stores RAM-exec 0), `FLAG_WRITE` from `0x100AAC`, stage 1's `COMMAND MENU`, the prefix matcher, the 128-entry case table, the TORNADO jump, and the 1.0.6 blocks starting `C`/`X`. |
| 3 | No related-model carry-over | **Pass.** All addresses are from 30D 1.0.6. Related-model bootflag-hang experience is named and not used. |
| 4 | Performance measured or labelled | **Pass.** The sheet's 3, 6 and 15 s are operator bounds. The power-on time is measured on the day (step 2). |
| 5 | Reversibility and brick safety | **Pass, residual recorded.** Q1 asks for no write. Both branches end with the switch or a battery pull, and nothing is M4. R-79 needs serial input that nothing in Q1 supplies. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Canon's stage 1, stage 2 and main firmware run on the real card image. Controls: QR 8/8, read-back 10/10, card 9/9. Modelled: the UART, flash physics, CF I/O and the file reader. |
| 7 | Evidence tags | **Pass.** `[RE]` `[EMU]` `[HOST]` only. No `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

### Definitive verdict
- **GO for Q1 (D-FLAGS-0)** as a supervised, non-writing physical diagnostic. The user runs it from `docs/Q1_DFLAGS0_READINESS_30D.md` §8. Reasons:
  1. P1–P9 are met with the evidence above. P10 is checked by the sheet on the day.
  2. No input the procedure gives makes Canon's code write, on either branch.
  3. The one residual, R-79, needs ≥ 3 framed serial bytes that nothing supplies, on a line with no known access. The dwell is bounded to ≤ 15 s. R-79 is conditional, unlike R-62's deterministic sector-0 erase, which every route-A `[EXEC]` already accepted.
  4. The result (AC8) is needed to decide whether the M4 enabler exists in the plan at all.
- **NO-GO for everything after Q1:** Q2 (M4), Q3 (its own M1 review), Q4, Q5, `repair_ramexec`, `clear_bootflag`. Both release gates stay `WITHHELD`.

## 2026-12-02 — Q2 bootflag enabler FIR, marker-disarm recovery image, physical qualification package (`platform/q2-bootflag-fir-c4e1`, from `a5430bf`)

Offline only. Nothing was run on a camera, no card was written, nothing was deployed. No
release gate was edited. The Canon inputs are those of the Q1 entry below:
- bootloader window `8b0ec62d…080e`;
- `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`;
- `30d00106.fir` `1108426e…3722`;
- decrypted `30d106.dec`.

### Milestones
- **M4 design for the bootflag write (Q2).** `docs/Q2_BOOTFLAG_ENABLER_30D.md`. Its operator
  sheet is the M1 hand-off.
- **M1 for Q3 and Q4.** `docs/QUALIFICATION_PACKAGE_30D.md` §4–§5.

### New artifacts (two independent `tools/qual_package.sh` runs, separate processes and output directories: `SHA256SUMS` identical)
| Artifact | SHA-256 |
|---|---|
| `payload/text/bootflag.c` blob `bootflag.bin` (2,384 B) | `704acb706f7527a479ccbe9c144abe1d01ecbc719c49fbede9fca1e7504203f7` |
| `bootflag.elf` | `f06eaa0d23724c69e03c06377fbef731e3996d5af1013b4b6db7e6b2f7412142` |
| **Q2 `30D00107.FIR`** (1,069,904 B) | **`64bb6cd9bcebfcd19811c68e624b7d0b609de3522c96d207fa577fceda0ded66`** |
| `disarm_marker.bin` (500 B) / `.elf` (5,596 B) | `25799d5d4bb798c934b77e65a66295ca4c5cba87a4f2e76e65f26af985e35f8f` / `6259bca277b8f55ef52f9e787692fe7c22631cbfc40a6ac782792641d0cbf7b7` |
| Q1 card | `22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669` (unchanged) |
| R1 `repair_ramexec` card | `c884cd2838f8b824c88f51fadd548a6a0a1d9b444db3cacec4b5217bf8df4746` |
| R2 `disarm_marker` card | `c649d2af21275d131a59ed5a9a2f87c345f40b94c1d07fa3780f23b63602be30` |
| C `clear_bootflag` card | `393aeed87bb38e44cef6b2fdd5cba64abcf738ffc1e589a4d8fb9586fcfec12f` |
| Q3 passthrough card | `19380792e896db77833616ef4c64b2ef21d901ba9d62a7a073d416fce633a19b` |
| Q4 autoload card | `c1134ea76ddacb7829335e1fbe8ee3f8d2faeab3bd5bea640c830fcec6465a85` |
| payloads unchanged | passthrough `e4142c40…9b3b`, repair `82072183…1875`, clear `73bd05a1…83cc`, autoload `345a66ff…5a56` |

Toolchain: WSL Ubuntu 24.04, arm-none-eabi-gcc 13.2.1 (13.2.rel1-2), GNU ld 2.42, Python 3.12.3,
unicorn 2.1.4, capstone 5.0.7. The images are kept outside git, under
`artifacts/candidates/qual_package/`.

### `tools/bootflag_fir.py` (new): **PASS EN1–EN8, 17/17 controls**, about 17 s
- **EN1:** 6 flasher bytes changed (words `0x801C60` and `0x806280` only); the FIR check takes
  the error path.
- **EN2:** the entry's flash key; the MTD install at `0x80117C` on a straight-line path to the
  FIR check; case 2's RMW calls and `{0x61,2}`/`{0x61,3}`; the RMW's lookup, store, erase and
  program calls. Control: the removed install is rejected.
- **EN3:** 7 precondition cases and 3 changed-before-write cases equal the host model; refusals
  make 0 writes.
- **EN4:** one `0x8022A8(0xF8000004, -1)`, rc 0; erase plus 4096 programs; `{0,-1,-1,-1}`;
  rest and sectors 1–7 unchanged; 0 ungated or stray writes. The bootloader model gives
  `FLAGGED_STOCK` / `CARD_BOOT`. A real cut equals the replay.
- **EN5:** 8 no-write and 5 single-write arming sequences; 0 flash reads before the first event
  or in a draw.
- **EN6:** 6/6 `WRITE FAILED`: rc `0x1B` for the four driver-reported cases; rc 0 for silent
  misses in word 0 and in the rest.
- **EN7:** 87 torn states in 8 classes; 5 card exits run end to end; the only class without a
  card exit is `{-1, ≠-1, -1}` (R-62's).
- **EN8:** 32 machines confined; message-task stack peak 332 of 4,084 B; glyphs fit.
- **Controls:** 15 source mutations and 2 packaging mutations, each rejected by its target
  check.

### `tools/recovery_payloads_check.py`: **PASS RP1–RP6, 17/17 controls**
- RP1: the four images are reproducible (disarm su max 24 B).
- RP6 (new):
  - erased sector → flagged stock with 0 erases, rest preserved;
  - 6/6 refusals; 3/3 detections;
  - tears give card-less `{FLAGGED_STOCK, UPDATE}` and marked always `CARD_BOOT`;
  - DTCM peak 56 B;
  - controls `disarm_skip_guard`, `disarm_wrong_word`, `disarm_skip_flash_en` and
    `disarm_skip_verify` are rejected.
- RP1–RP5 are unchanged.

### Regression suite (this tree)
| Check | Result |
|---|---|
| `tools/bootflag_fir.py` (with controls) | **PASS EN1–EN8, 17/17** |
| `tools/recovery_payloads_check.py` | **PASS RP1–RP6, 17/17** |
| `tools/qual_package.sh` (×2) | **PASS**; `SHA256SUMS` identical; `loader_contract_check` (autoload) PASS |
| `tools/q1_readiness_check.py --quick` | **PASS, 5 checks, 8/8 controls** |
| `autoload_card.py self-test-readback` | **PASS, 7 positives, 10/10** |
| `autoload_card.py self-test-dflags0` | **PASS 9/9** |
| `tools/dflags_check.py` | **PASS** |
| `tools/bootloader_check.py` | **PASS** |
| `tools/lifecycle_check.py` | **PASS** (all controls ok) |
| `payload/startup/check.sh` | **PASS, 18 positive, 9/9 controls** |
| `payload/autoload/check.sh` | **PASS** (`deployable: False`), `sl_autoload.bin` `345a66ff…5a56` unchanged |
| `tools/test_fir_release.py` | **all controls ok**; real record `WITHHELD` |
| `release/` | unchanged; both gates `WITHHELD` |

### Self-review (AGENTS.md 7-item checklist; M4 design, M1 for Q2, Q3 and Q4)
| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with one deferral.** The flasher facts come from Canon's 1.0.6 flasher, and the stage-1 decision from this body's bootloader. NOR erase pre-programming and timings are `[DOC]` family behaviour, labelled. The MPU's behaviour during the write is **deferred as R-80**. |
| 2 | Addresses traced | **Pass.** `RESEARCH.md` §4y; `HARDWARE_MAP.md` flasher write path. EN2 re-reads them each run, with a control. |
| 3 | No related-model carry-over | **Pass.** None. |
| 4 | Performance measured or labelled | **Pass.** The write's duration is an estimate, labelled; it is measured in Q2 §8.4. |
| 5 | Reversibility and brick safety (M4) | **Pass, residual recorded.** One write, made by Canon's routine; nothing can write twice; reversible by C with 0 erases (RP5). Every power-loss class has an exit run end to end, except R-62's own `{-1, ≠-1, -1}` (R0 + B-R2). Q3 and Q4 write no flash. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Canon's real flasher code runs for boot, MTD, dispatcher, case 7 and RMW. Flash, MPU and CF are modelled. Controls: 17/17 and 17/17, plus the EN2 control. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[RE]` `[EMU]` `[HOST]` `[DOC]`. No `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

### Definitive verdicts
- **Q1 GO** (unchanged).
- **Q2 GO, conditional on Q1 showing a stock boot.** If Q1 shows the flag set, Q2 is skipped
  entirely. The M4 authorization is the user's acceptance of the bootflag as the sole persistent
  change, confirmed on the day.
- **R0, R1, R2: ready, recovery only** (from Q2 §8.5).
- **C: ready, only on a decision to revert.**
- **Q3 GO once the flag is evidenced set.**
- **Q4 GO after Q3 passes.**
- Both release gates stay `WITHHELD`. No camera write or deployment was made.

## 2026-12-02 — One-card qualification logistics; package rebuilt at `014cfbf` (`platform/q2-bootflag-fir-c4e1`) `[HOST]`

Logistics only: no payload, FIR, image, acceptance criterion or stop rule changed. Nothing was
written to a card, a camera or a physical disk; the CF card on `wintop` was only listed
(`Get-Disk`, `Get-Volume`, a root listing). Details: `docs/QUALIFICATION_SINGLE_CARD_30D.md`.

| Check | Result |
|---|---|
| `tools/qual_package.sh` at `014cfbf` (WSL, same toolchain as the Q2 entry) | EN1–EN8 PASS, 17/17 controls; LC PASS; RP PASS. `SHA256SUMS` identical to the recorded run; `sha256sum -c` PASS again after the copy to `D:\SilverLantern_Qual_014cfbf\package` |
| Q1 image on `D:` (Windows Python 3.12.10) | `verify-dflags0` PASS (24); `check-dflags0-card --stage before` on the image: `IDENTICAL`, `OK`; `self-test-readback` 7 positives, 10/10; `self-test-dflags0` 9/9 |
| `q1_readiness_check --quick` (WSL, 4 min 20 s) | PASS, 5 checks (QR1–QR5), 8/8 controls |
| `tools/card_readback_check.py --self-test` (new; reads files only) | R1, R2, C, Q3, Q4: 2/2 positives (exact; Windows `SYSTEM~1` added) and 10/10 controls rejected each (marker, BPB, MBR entry, gap, payload byte, entry renamed, FAT dirty bit, FAT chain, short read, whole-card read). Wrong-card control (Q4 read as Q3): `STOP` |
| R0 file on the PC | `30D00106.FIR` `1108426e…3722` |

Self-review: `docs/QUALIFICATION_SINGLE_CARD_30D.md` §9 (all pass at `[HOST]`; new R-81, no
spare card). Verdicts unchanged: Q1 GO with one card; Q2–Q4 and R0–R2, C feasible with on-demand
rewrites, a second card recommended before Q2. Both release gates stay `WITHHELD`.

## 2026-12-03 — Physical qualification ladder S0, Q1–Q4 executed on EOS 30D 1.0.6 (`platform/q2-bootflag-fir-c4e1`) `[EXEC]` `[FEAT]`

Supervised single-card physical qualification run on the operator's Canon EOS 30D (firmware 1.0.6)
using the staged package at `D:\SilverLantern_Qual_014cfbf\` (from `014cfbf`/`9dcb6e0`) and USB
reader `ICSI IC1210 CF` (2,004,516,864 B CF card). Local card backups, read-backs, and
`CARD_LOG.txt` stay outside Git under `D:\SilverLantern_Qual_014cfbf\card\`. Both release gates
(`release/fir/v0.1.0-alpha/GATE.json` and `release/autoload/v0.1.0-alpha/GATE.json`) remain
`WITHHELD` pending formal gate review and Q5.

### Stage-by-stage hardware evidence

| Stage | Artifact / Hash | Verification & Observation | Verdict / Tag |
|---|---|---|---|
| **S0** (PC setup & B0 backup) | `B0_card.img` (2,004,516,864 B) `eea8a6026077dc8d5054546034e88ad925b9337b0afc2e0af335bb17545a0935` | Win32 Disk Imager 1.0.0 installed. Two independent raw reads (`B0_card.img`, `B0_check.img`) matched byte-for-byte (`read1=1182.0 s`, `read2=1391.3 s`, ~1.6 MiB/s). Verified Canon layout: MBR `55aa`, FAT16 (`0x6`), `p1_lba=63`, `oem=CanonEOS`, `vol_label=EOS_DIGITAL`. `B0_check.img` deleted. | **PASS** `[HOST]` |
| **Q1** (D-FLAGS-0 zero-write) | `Q1_dflags0.img` `22d5f55c…1669`; read-backs `Q1_before.img` `897ccf5e…f0e8`, `Q1_after.img` `ab8c139f…568c` | `check-dflags0-card --stage before`: `OK` (boot region byte-identical `532d6ca8…98`, root `['SYSTEM~1']`). On camera: loaded Canon MENU cleanly with no errors (stock boot). `check-dflags0-card --stage after-stock`: `OK` (boot region byte-identical, root `['SYSTEM~1', 'DCIM']`). Result: bootflag initially clear → unlocked Q2. | **PASS** `[EXEC]` |
| **Q2** (M4 bootflag enabler) | `E:\30D00107.FIR` (1,069,904 B) `64bb6cd9bcebfcd19811c68e624b7d0b609de3522c96d207fa577fceda0ded66` on restored `B0` (`EOS_DIGITAL`) | Operator authorized M4 bootflag write and ran `30D00107.FIR`. Reported clean write without errors or freeze, clean shutdown, and stock operation. **Acceptance (e) Q1 re-run:** `Q1_postq2_before.img` `4538c169…bdc9` (`before: OK`). On camera: no MENU response with card in (note: half-shutter caused AF lens twitch, no shutter release); battery pull + card removal restored normal stock Canon menus. `Q1_postq2_after.img` `4538c169…bdc9` was **byte-for-byte identical across all 67,108,864 B** (`after-blank: OK`, root `['SYSTEM~1']`, zero `DCIM`). Proves bootflag `-1` is active and 30D accepts `EOS_DEVELOP`/`BOOTDISK` VBR markers. | **PASS** `[EXEC]` `[FEAT]` |
| **Q3** (route-B passthrough) | `Q3_passthrough.img` `19380792…a19b` (`passthrough.bin` 216 B `e4142c40…9b3b`); `Q3_readback.img` `c9e73737…7193` | `card_readback_check`: `OK` (`FS_ONLY`). On camera: booted stock Canon cleanly through `AUTOEXEC.BIN`, menus/playback/shooting/power-switch shutdown and card-less stock boot all worked without error. Post-run: `E:\AUTOEXEC.BIN` exact match (`216` B, `e4142c40…9b3b`, untouched). **Finding (R-82):** `E:\DCIM` showed garbled names in Windows because the 64 MiB/32-spc image has `4,029` clusters (`< 4,085` FAT12/FAT16 boundary), so Windows mounted as FAT12 and wrote `IndexerVolumeGuid` into cluster 5 while Canon mounted as FAT16 and allocated `DCIM` at cluster 5. Raw read-back `Q3_after.img` parsed as FAT16 confirmed **9/9 full-res (`3504×2336`) JPEGs** (`_MG_2723.JPG`–`_MG_2731.JPG`, `957 KB`–`1.07 MB`, `ffd8`…`ffd9`) decoded cleanly via Pillow. | **PASS** `[EXEC]` (with R-82 finding) |
| **Q4** (native runtime `sl_autoload.bin` at `WAIT_CANON`) | `Q4_autoload_72m_fat16.img` (75,497,472 B, 4,541 clusters strict FAT16) `096e0be7ce62cb7951364172d1983f87442d2fbd8558e795cdbdfb613669f22b` (`sl_autoload.bin` 4,008 B `345a66ff…5a56`); `Q4_readback.img` `ee30e835…41e9` | Built with unmodified `autoload_card.py build --size-mb 72` (`32/32` checks PASS, `4,541` clusters `>= 4,085`). `card_readback_check`: `OK`; `FAT1` entries verified clean 16-bit FAT16 (`0xfff8, 0xffff, 0xffff, 0xffff, 0xffff, 0x0...`). On camera: 2 quick startup CF flashes (bootloader + Canon mount) followed by the **delayed single CF-lamp blink** (`sl_root` `msleep(1000)` → `CreateTask("SilverLantern", prio 30, 4096)` succeeded); MENU, shooting, playback, power-switch shutdown, and card-less stock boot all succeeded. Post-run: `E:\AUTOEXEC.BIN` exact match (`4,008` B, `345a66ff…5a56`), clean root (`AUTOEXEC.BIN`, `DCIM`, `System Volume Information`), and **6/6 full-res (`3504×2336`) JPEGs** (`E:\DCIM\101CANON\_MG_2732.JPG`–`_MG_2737.JPG`) opened and decoded directly in Windows via Pillow. | **PASS** `[EXEC]` |

### Offline preparation of Q5 (`R-78` JUMP status panel, `[SRC]` `[RE]` `[EMU]` `[HOST]`)

Rebuilt and verified `payload/r78/build.sh` on `platform/q2-bootflag-fir-c4e1` (WSL Ubuntu 24.04, `arm-none-eabi-gcc 13.2.1`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7):
- Double build byte-identical to reviewed baseline `87a235c`: `r78.bin` `6,316` B SHA-256 `e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9`, `r78.elf` `12,884` B SHA-256 `38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89` (`6,808 B / 8,192 B` reserve; worst static frame `64 B`; dynamic stack peak `292 B / 4,084 B`).
- `tools/r78_check.py`: **PASS 15 scenario groups, 20 controls rejected**.
- `tools/loader_contract_check.py`: **PASS LC1–LC8, 17/17 controls rejected**.
- Packaged strict-FAT16 72 MiB card image `D:\SilverLantern_Qual_014cfbf\card\Q5_r78_72m_fat16.img` (`75,497,472` B, `4,541` clusters, SHA-256 `e2400508a748f97cc3d3cd7470370bc7e6a4d8a4c8965e4c9543c9f9b955774e`, `32/32` verify PASS). Physical execution pending.

### Self-review (AGENTS.md 7-item checklist, M2/M4 physical qualification Q1–Q4)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every stage ran on the operator's physical EOS 30D (fw 1.0.6). The Q3 run uncovered a real FAT12/FAT16 host/camera boundary defect (`R-82`: 4,029 `< 4,085` clusters), proven from raw `Q3_after.img` forensics and resolved for Q4/Q5 at 72 MiB (4,541 clusters). |
| 2 | Addresses traced | **Pass.** No new firmware addresses introduced; all Q2/Q3/Q4/Q5 binaries match their previously traced and hash-pinned builds. |
| 3 | No related-model carry-over | **Pass.** All results are observed directly on this EOS 30D 1.0.6 body. |
| 4 | Performance measured or labelled | **Pass, open item.** Card reader throughput measured (~1.6 MiB/s from S0). Exact Q2 write duration and Q3/Q4 median boot-to-first-shot timings from the operator's video are not yet extracted and are not claimed. |
| 5 | Reversibility and brick safety (M4) | **Pass.** Q2's single bootflag write succeeded cleanly under operator authorization and remains reversible with 0 erases via `C_clear_bootflag.img`. Q1, Q3, Q4, and Q5 write zero flash; card-less stock boot was confirmed after every stage. |
| 6 | Real behaviour and negative controls | **Pass.** Physical hardware execution with real read-backs (`check-dflags0-card`, `card_readback_check`) and real Pillow JPEG decoding of captured frames (9/9 on Q3, 6/6 on Q4). Offline Q5 verification rejected 20/20 R-78 and 17/17 loader-contract controls. |
| 7 | Evidence tags and scope | **Pass.** `[EXEC]`/`[FEAT]` scoped strictly to S0/Q1–Q4 observations; Q5 stays `[SRC]`/`[RE]`/`[EMU]`/`[HOST]` until physical run; operator photos/videos are retained locally (not committed); both release gates stay `WITHHELD`. |

## 2026-12-03 — Q5 hardware observation, ROM root-cause fix (`Q5b`), and R-82 strict-FAT16 fix (`platform/q2-bootflag-fir-c4e1`) `[EXEC]` (initial Q5 no-crash) / `[SRC]` `[RE]` `[EMU]` `[HOST]` (Q5b & R-82)

### Initial Q5 physical observation (`r78.bin` `e345096c…cec9`)
- Flashed `Q5_r78_72m_fat16.img` (`e2400508…774e`, 4,541 clusters strict FAT16); pre-run read-back `Q5_readback.img` (`32dcc1bf…f774`) passed `card_readback_check` (`OK`, `FS_ONLY`, clean 16-bit FAT16 entries).
- On the physical EOS 30D (fw 1.0.6): camera booted cleanly through `AUTOEXEC.BIN`, menus, shooting, playback, and vanilla Canon MENU `JUMP` all worked with zero crashes or freezes (`[EXEC]` no-crash), **but pressing `JUMP` never opened the Silver Lantern status panel**.

### ROM-proven root cause (`RESEARCH.md` §4z, `[RE]`) and Q5b fixes (`runtime/sl_r78_30d.c`, `tools/r78_check.py`)
1. **`0x8E78` polarity inverted:** `0xFF8496F4` (`[DISPPOW] DisableTurnOnDisplay`) sets `[0x8E78] = 1` (forces LCD off during capture); `0xFF849740` (`[DISPPOW] EnableTurnOnDisplay`) sets `[0x8E78] = 0`. Q5 checked `WORD(0x8E78) == 1 && WORD(0x8D68) == 1` (mutually exclusive). Q5b checks `WORD(LCD_DISABLED) == 0`.
2. **`CaptureEventFlag` (`0x286E0`) polarity inverted:** `0xFF816A08` creates it as `0x10C`; `SCap_Power` (`0xFF8164B0`) waits on `0x01` (start) then `0x0E` (end); `0xFF816B70` sets `0x10D` (**capture active**); `0xFF816B98` sets `0x10E` (**capture idle**). Q5 required `(bits & 0x0F) == 0x0D`. Q5b checks `(bits & 0x0D) == 0x0C` (accepts `0x10C` and `0x10E`; rejects `0x10D` and active workers).
3. **Rear LCD asleep in EOS 30D IDLE (`GUI_MODE == 0`):** `start IDLE mode` (`0xFF824D64`) calls `RequestTurnOffDisplay` (`0xFF8497E4`), leaving `LCD_ON (0x8D68) == 0` while `LCD_DISABLED (0x8E78) == 0` (and `GOT_TOP_OF_CONTROL` `0xFF824BAC` clears `0x5C74` and `0x5C6C` so `REPAINT_HELPER` blits `[0x5C34]` to `[0x5C30]`). Q5b expands `r78_rom_verified()` to 18 entries (adding `REQUEST_LCD_ON` `0xFF8497BC` and `REQUEST_LCD_OFF` `0xFF8497E4`, both `0xE92D4010`), allows IDLE observer install and `JUMP` with `LCD_ON == 0 && LCD_DISABLED == 0`, wakes the rear LCD from `sl_task` via `0xFF8497BC` (guarded by `ram_object(WORD(0x1175C), 0x14)`) with a 15-poll (1.5 s) timeout before `open_panel()`/`may_draw()` (which still require `LCD_ON == 1 && LCD_DISABLED == 0`), and sleeps it back via `0xFF8497E4` only on clean IDLE close (never after MENU/INFO/PLAY/capture/shutdown or an already-on LCD).

### R-82 permanent strict-FAT16 fix (`tools/autoload_card.py`)
- Added `MIN_FAT16_CLUSTERS = 4085` and `_choose_fat16_geometry()` selecting the largest power-of-2 `sectors_per_cluster <= 32` yielding `4085 <= clusters < 0xFFF5` (64 MiB → `spc=16`, **8,057 clusters**; 72 MiB → `spc=32`, **4,541 clusters**).
- Added `vbr-fat16-clusters` to `verify_image()` (33 checks) and `vbr-fat12-cluster-count` negative control to `self_test()` (15/15 controls rejected). `build-dflags0` keeps `spc=32` so the pinned Q1 hash (`22d5f55c…1669`) and `q1_readiness_check.py` remain byte-identical.

### Offline verification & reproducible build results (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7.

| Check | Result |
|---|---|
| `payload/r78/build.sh` (×2 independent out dirs) | Byte-identical: `r78.bin` **6,872 B** SHA-256 `25ffc1460e9352267c668d860c29850dfed0e1805fdeeedb28e544d429dc6e8b`; `r78.elf` **13,740 B** SHA-256 `0c949bd5d48564a89c956b87edd43d14a777a49f994292aa517aaa52dc714e9d`; load + BSS **7,360 B / 8,192 B** reserve (832 B spare); worst static frame `64 B` (`draw_panel` 64 B, `sl_task` 32 B, `observe_command` 16 B) |
| `tools/r78_check.py` | **PASS 16 scenario groups, 24 controls rejected** (incl. `idle_lcd_wake_and_sleep` + controls `q5_capture_polarity_inverted`, `q5_lcd_disabled_inverted`, `missing_lcd_wake`, `spurious_lcd_off_after_capture`); dynamic stack peaks: `sl_task` **284 B / 4,084 B** (3,800 B / 93.0% headroom), `ctrl_observer` **72 B**, `gui_draw` **128 B** |
| `tools/loader_contract_check.py` (on Q5b `r78.bin`) | **PASS LC1–LC8, 17/17 controls rejected** (223 D-cache lines cleaned, 2 I-cache invalidates) |
| `tools/autoload_card.py self-test` (on Q5b `r78.bin` & `sl_autoload.bin`) | **PASS 33/33 checks, 15/15 controls rejected** (incl. `vbr-fat12-cluster-count`) |
| `tools/autoload_card.py self-test-dflags0` & `self-test-readback` | **PASS 24/24 + 9/9 controls**; **7 positives + 10/10 controls** |
| `tools/bootloader_check.py` | **PASS BL1–BL12, 12/12 controls rejected** |
| `tools/recovery_payloads_check.py` | **PASS RP1–RP6, 17/17 controls rejected** |
| `tools/q1_readiness_check.py --quick` | **PASS QR1–QR5, 8/8 controls** (pinned Q1 hash `22d5f55c…1669` preserved) |
| `tools/normal_input_check.py` & `tools/verify_native_gui.py` | **PASS 10/10 + 9/9 controls**; **PASS 19/19 + 11/11 controls** |
| Staged local Q5b card image (outside Git) | `D:\SilverLantern_Qual_014cfbf\card\Q5b_r78_fat16.img` (**67,108,864 B**, `spc=16`, **8,057 clusters** strict FAT16, SHA-256 `7e214a2df9d219f6013c5dfa19cad784d20391283c29f217d8d251d5951c9f1c`, `verify`: 33/33 PASS, `card_readback_check`: `IDENTICAL` / `OK`) |

### Self-review (AGENTS.md 7-item checklist, M1 prep for Q5b & R-82)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** All three Q5b fixes (`0x8E78`, `CaptureEventFlag`, `TurnDisplayTask`/`0xFF8497BC`/`0xFF8497E4`, `0x5C74`/`0x5C6C`) are disassembled directly from EOS 30D 1.0.6 `item1_MAIN_FIRMWARE.bin`; R-82 was observed on real Q3/Q4 hardware. |
| 2 | Addresses traced | **Pass.** Every address and instruction trace is recorded in `RESEARCH.md` §4z and checked by `r78_rom_verified()` (18 ROM words). |
| 3 | No related-model carry-over | **Pass.** All addresses and semantics are 30D 1.0.6 specific. |
| 4 | Performance measured or labelled | **Pass.** 15-poll (1.5 s) LCD wake timeout is a conservative poll count; actual rear-LCD turn-on latency on hardware is unmeasured until Q5b physical run. |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN`; zero flash, bootflag, NVRAM, or MPU writes; reversible by removing the CF card. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Real Canon 1.0.6 code executes in Unicorn for startup, JUMP dispatch, window manager, compositor, flags, and heap; `TurnDisplayTask` transitions and LCD hardware are modelled. 24/24 R-78 controls, 17/17 loader controls, 15/15 card controls rejected. |
| 7 | Evidence tags and scope | **Pass.** Initial Q5 no-crash is `[EXEC]`; new Q5b binary and R-82 code fix carry `[SRC]` `[RE]` `[EMU]` `[HOST]` only (no `[EXEC]`/`[FEAT]`/`[PHOTO]` until Q5b runs on hardware). Both release gates remain `WITHHELD`. |

## 2026-12-03 — Q5b hardware observation and Q5c: Canon display geometry + live on-screen diagnostic (`platform/q2-bootflag-fir-c4e1`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

### Q5b physical observation (user report)
- The Q5b card (`Q5b_r78_fat16.img` `7e214a2d…9f1c`, `r78_q5b.bin` `25ffc146…6e8b`) booted stock on the EOS 30D 1.0.6, and JUMP never showed the Silver Lantern panel (as with Q5).
- The user's read-back `D:\SilverLantern_Qual_014cfbf\card\Q5b_readback.img` (`59a84550…deb5`) passes `tools/card_readback_check.py` against the Q5b image and payload: `class FS_ONLY`, `OK` (payload intact). The card was correct; the cause is in the code.

### ROM root cause (`RESEARCH.md` §4aa, `[RE]`, executed in `[EMU]`)
1. `[0x5C2C]` (half-height flag) is set to 1 once by GUI init (`0xFF8250A0` `mov r0,#1`, `0xFF8250B4` `bl 0xFF92921C`; only store `0xFF929220`). Q5b's `eligible_stack()` refused any non-zero value, so the observer was never installed on the camera.
2. Canon's GUI is 720×480 window space over 720×240 4bpp surfaces: back context `0xFF925F88(720, 480)` = `+4/+8/+0xC` 721/720/240, 360-byte rows, uncached alias buffer from `0xFFB28BE8`; front surface `0xFF925E7C` = 720/720/240 and its buffer is the scan-out pointer `[0x1B900]`; IDLE background is 720×480. Q5b required 320/320/240 and wrote 160-byte rows.
3. The palette flag byte is an opacity level for encoder `0xFFA112F8` (`<= 0x3F` transparent, `> 0xEF` top level). Q5b accepted flag-0 entries as ink.

### Q5c changes
- `runtime/sl_r78_30d.c`: accepts `[0x5C2C] <= 1` and uses it as the window/buffer shift; requires the 721/720/240 back context; panel window (72, 192, 576, 44) = buffer rows 96–117, whole 360-byte rows, framed `SILVER LANTERN` title from a local 5×7 font (`gui/sl_gui_render.c` no longer linked); ink from the darkest/lightest top-level palette entries (fallback: any non-transparent pair); observer installed once Canon's window manager and IDLE background exist; 13-bit guard mask recorded per JUMP; three-line diagnostic strip painted into rows 213–239 of the scan-out buffer while the LCD is lit, capture idle, power-off not started, and the front surface matches Canon's; LCD wake wait 30 polls; ROM fingerprint 20 words (adds `0xFF8250B4`, `0xFFA11CC8`); CF lamp no longer driven by the runtime.
- `tools/r78_check.py`: the fixture runs Canon's `0xFF92921C(1)` and GUI init `0xFF92EDD4` (allocators, semaphores and display-register helpers stubbed) instead of synthesizing a 320×240 context; panel title and diagnostic strip are decoded back from pixels; new groups `canon_gui_geometry`, `diag_overlay`; new controls `q5b_half_height_guard`, `q5b_320_context`, `full_height_rows`, `q5b_palette_rule`, `lower_level_ink`, `overlay_front_unchecked`, `overlay_without_lcd`, `overlay_format_drift`, `guard_report_lost`; `registration_race` made one-shot (the diagnostic takes the IRQ lock again later in the pass, which made the old repeating preemption vacuous); `stack_frame_budget` mutation moved to the overlay.
- Operator sheet: `docs/Q5C_LIVE_DIAGNOSTIC_30D.md`. New risks R-83 (strip writes the scan-out buffer without a lock), R-84 (camera-only display facts).

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7. ROM `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`.

| Check | Result |
|---|---|
| `payload/r78/build.sh` (×2 independent out dirs, plus ×2 inside `r78_check.py`) | Byte-identical: `r78.bin` **7,740 B** SHA-256 `1445ac9d38f601d5d514d7e3e6182ad93827e921ae051a2c6fab82378444a4aa`; `r78.elf` **14,944 B** SHA-256 `e130827dd177808650494465d945ba36e1c2e0884ac2e0f87c8e25a2de6d8bd3`; load + BSS **8,132 B / 8,192 B** (60 B spare); worst static frame **72 B** (`sl_task`, `diag_step`; `draw_panel` 64 B, `observe_command` 24 B) |
| `tools/r78_check.py` | **PASS 18 scenario groups, 33 controls rejected**; dynamic stack peaks `sl_task` **316 B / 4,084 B** (3,768 B headroom), `ctrl_observer` **80 B**, `gui_draw` **128 B** |
| `tools/loader_contract_check.py` (Q5c `r78.bin` + `r78.syms`) | **PASS LC1–LC8, 17/17 controls rejected** (LC5: 250 D-cache lines cleaned, 2 I-cache invalidates; image entered at `0x800000`, 7,740 B) |
| `tools/autoload_card.py self-test --payload r78.bin` | **PASS, 15/15 controls rejected** |
| `tools/normal_input_check.py`, `tools/verify_native_gui.py` (unchanged; imported by `r78_check.py`) | `normal_input_check` **PASS 10 groups, 9/9 controls**; `verify_native_gui` **PASS 19/19 checks, 11/11 controls** |
| Staged Q5c card (outside Git) | `D:\SilverLantern_Qual_014cfbf\card\Q5c_r78_fat16.img`: **67,108,864 B**, `spc=16`, **8,057 clusters** strict FAT16, SHA-256 `a63037ed3b76493f9516ec6b4e5fa329b9d665a11209164b27f859e85244eb47`; `verify` 33/33 PASS; `card_readback_check` against itself `IDENTICAL` / `OK`; payload copies `r78_q5c.bin` / `r78_q5c.elf` beside it. Nothing was written to `E:` or any disk device. |

Not re-run (no input changed): `bootloader_check.py`, `recovery_payloads_check.py`, `q1_readiness_check.py`, `autoload_card.py self-test-dflags0` / `self-test-readback` (Q5c changes only `runtime/sl_r78_30d.c`, `tools/r78_check.py` and docs; the loader, card tool and recovery payloads are untouched).

### Self-review (AGENTS.md 7-item checklist, M1 for the Q5c physical test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with R-84.** Half-height, both surface geometries, the scan-out pointer and the background size come from 1.0.6 code that `r78_check.py` executes. The meaning of palette levels 0x40–0xEF, the any-command panel dismissal and the IDLE values of `0x5C74`/`0x5C6C` are not measured; the strip reports each (R-84). |
| 2 | Addresses traced | **Pass.** `RESEARCH.md` §4aa; two of the facts are in the 20-word ROM fingerprint, and a mismatch keeps Q5c passive (`I:2`). |
| 3 | No related-model carry-over | **Pass.** All addresses are 30D 1.0.6. |
| 4 | Performance measured or labelled | **Labelled.** The strip is ~10 k byte stores plus ~1 k glyph cells per 100 ms pass (estimate, not measured on DIGIC II). The 3 s LCD wake bound is a poll count, not a measured latency. |
| 5 | Reversibility and brick safety | **Pass.** RAM-only `AUTOEXEC.BIN`; no flash, bootflag, NVRAM, card or MPU writes; the strip writes only display RAM under the gates in R-83. Card removal restores stock. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Canon's GUI init, window manager, compositor, CtrlSrv dispatch, key path, flags and heap run in Unicorn; 33/33 R-78 controls rejected, including one per corrected Q5b assumption. Display hardware and `TurnDisplayTask` remain modelled. |
| 7 | Evidence tags and scope | **Pass.** Q5c carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only; no `[EXEC]`/`[FEAT]` until it runs on the camera. Both release gates remain `WITHHELD`. |

## 2026-12-03 — Q5c physical run PASSED on EOS 30D 1.0.6 (`platform/q2-bootflag-fir-c4e1`) `[EXEC]` `[FEAT]`

Supervised physical run of `Q5c_r78_fat16.img` (`a63037ed3b76493f9516ec6b4e5fa329b9d665a11209164b27f859e85244eb47`, `r78_q5c.bin` `1445ac9d…a4aa`, `7,740` B, strict FAT16 64 MiB `spc=16` / 8,057 clusters) on the operator's Canon EOS 30D (fw 1.0.6). Flashed to `/dev/sdb` (`ICSI IC1210 CF`, `2,004,516,864` B) on `pioneerpad` with direct physical read-back (`iflag=direct`, 67,108,864 B) matching `Q5c_r78_fat16.img` byte-for-byte (`IDENTICAL / OK`).

### Hardware observations & photographic strip readouts (`[EXEC]` `[FEAT]`)

| Photo | Camera state | Transcribed diagnostic strip | Verified hardware facts |
|---|---|---|---|
| `IMG_6061.jpg` | Canon **MENU** | `SL Q5C T:011E I:1 J:01/01 C:0011 K:10000007 R:5`<br>`G:0804 Q:0000 M:2 L:10 S:00 H:1 F:10C N:0F`<br>`X:2D1/2D0/0F0 B:1033F7C0 V:1032A578 D:01/00/0` | Observer installed (`I:1`), clean MENU coexistence (`M:2`, `G:0804`), prior panel closed cleanly (`R:5`, `D:01/00/0`), white-on-charcoal MENU palette (`N:0F`). |
| `IMG_6062.jpg` | Canon **INFO.** | `SL Q5C T:013C I:1 J:01/01 C:0019 K:10000008 R:5`<br>`G:0804 Q:0000 M:4 L:10 S:00 H:1 F:10C N:0F`<br>`X:2D1/2D0/0F0 B:1033F7C0 V:1032A578 D:01/00/0` | Clean INFO coexistence (`M:4`), zero blocked draws (`D:01/00/0`), INFO palette loaded (`N:0F`). |
| `IMG_6063.jpg` | **IDLE** (`JUMP` pressed) | Framed **`SILVER LANTERN`** panel centered on LCD<br>`SL Q5C T:0168 I:1 J:03/02 C:0020 K:00000810 R:1`<br>`G:0000 Q:0000 M:0 L:10 S:00 H:1 F:10C N:0F`<br>`X:2D1/2D0/0F0 B:1033F7C0 V:1032A578 D:02/00/0` | **First `[EXEC]` `[FEAT]` normal-operation Silver Lantern UI on EOS 30D 1.0.6:** IDLE LCD woke cleanly via `0xFF8497BC` (`L:10`), `G:0000`, `Q:0000`, `M:0`, `S:00`, `H:1` (`[0x5C2C]=1`), `F:10C` (`CaptureEventFlag`), `X:2D1/2D0/0F0` (721/720/240), `B:1033F7C0`, `V:1032A578`, `K:00000810` (`JUMP`), `R:1` (opened), `D:02/00/0` (2/2 completed draws, 0 blocked draws). Operator reported all steps worked cleanly. |

### Palette finding (`R-26`, hardware `[EXEC]`)
- Operator observed that opening Silver Lantern after closing Canon **MENU** rendered crisp white-on-charcoal/grey, whereas opening Silver Lantern after closing Canon **INFO.** rendered white-on-bright-green.
- **Cause (`[RE]` `0xFFA112F8`):** Canon retains whichever palette was last loaded in `0x1B908` upon returning to IDLE, and its `U`/`V` bytes (`entry[2]`, `entry[3]`) are signed `int8_t` (`0` = neutral). Q5c's `pick_ink()` selected only by lowest `Y` (`entry[1]`) without checking chroma `|int8_t(U)| + |int8_t(V)|`, so the INFO palette's bright green entry won over neutral dark grey/black. Next step (**Q6**): prefer neutral-chroma dark/light indices across all palettes.

### Self-review (AGENTS.md 7-item checklist, M3 first `[FEAT]` normal-operation UI claim)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Every Q5c display and guard assumption (`H:1`, `X:2D1/2D0/0F0`, `B:1033F7C0`, `V:1032A578`, `S:00`, `F:10C`, `L:10`, `N:0F`, `K:00000810`, `R:1`/`R:5`) is directly read back from live hardware photographs. |
| 2 | Addresses traced | **Pass.** Exact Q5c binary `1445ac9d…a4aa` (`33ba477`) executed; all 20 ROM words verified on hardware (`I:1`). |
| 3 | No related-model carry-over | **Pass.** All evidence is from this physical EOS 30D 1.0.6 body. |
| 4 | Performance measured or labelled | **Pass.** No performance claim beyond observed interactive wake/draw (`T:0168`, `D:02/00/0`); exact LCD wake ms latency not timed. |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN`; zero flash, bootflag, NVRAM, card, or MPU writes. |
| 6 | Real behaviour and negative controls | **Pass.** Real EOS 30D hardware execution (`IMG_6061`–`IMG_6063`) backed by 18/18 Unicorn groups + 33/33 controls + LC1–LC8 17/17 controls. |
| 7 | Evidence tags and scope | **Pass.** `[EXEC]` `[FEAT]` scoped strictly to Q5c R-78 IDLE status panel & coexistence; interactive multi-page menu, heap capacity (`R-28`), and on-camera photography (`[PHOTO]`) remain open; both release gates stay `WITHHELD`. |

## 2026-12-03 — Q6 interactive 4-tab menu, neutral-chroma palette fix, and modal CtrlSrv controller (`platform/q2-bootflag-fir-c4e1`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

### Changes (`runtime/sl_r78_30d.c`, `payload/r78/build.sh`, `tools/r78_check.py`)
- **Neutral-chroma YUV ink selection (`R-26`, `RESEARCH.md` §4ab):** Disassembly of Canon `0xFFA114AC` (`0xFFA114FC`–`0xFFA11510`) proved `[0x1B908]` stores `U`/`V` as unsigned offset-128 bytes (`0x80` = neutral; `0x00, 0x00` = `U=-128, V=-128` neon green), refining the earlier Q5c note. `visible_inks()` now prefers top-level (`> 0xEF`) neutral entries (`|U - 0x80| + |V - 0x80| <= 24`), rendering crisp charcoal/white after both Canon MENU and Canon INFO.
- **Modal `CtrlSrv` controller stack (`[0x5958]` under `[0x5950]`):** While open, `ctrl_stack_op(1)` links `S.ctrl` (`menu_controller`) ahead of Canon's `IDLEHandler` (`0xFF8249E8`) under recursive semaphore `[0x5950]`. Consumes (returns `0`) `DIAL` (`0x82B`/`0x82C`), `SET` (`0x812`/`0x10000034`), `INFO.` (`0x829` = switch tab), `MENU` (`0x80F` = close cleanly), and `JUMP` (`0x810` = close cleanly); forwards non-menu commands (`PLAY` `0x10000000`, etc.) to Canon while dismissing the menu. Unlinks cleanly on every close/retirement path.
- **Four interactive tabs inside Canon's native window `(64, 48, 592, 384)`:** `FILM` (`STOCK`, `GRAIN`, `HILIGHT`, `CONTR`, locked `KEEP CR2`), `EXP` (`HDR`, `MULTI-EXP`, `NR`, `ISO`), `SYS` (live read-only Canon app-heap free RAM `[0xDFA8]+0x20` for `R-28`, `B:`/`V:` buffers, mode/LCD/capture/command counters), and `PAL` (all 16 live `[0x1B908]` swatches + `AAYYUUVV` hex). Q5c's lock-free scan-out strip (`R-83`) is removed completely.
- **ARMv5TE ROM-boundary gate (`payload/r78/build.sh`):** Pure-C UI/validation helpers compile as Thumb (`-mthumb-interwork -Wl,--use-blx`) to fit the 8 KiB reserve, while every Canon entry point (`sl_root`, `sl_boot_c`, `sl_task`, `observe_command`, `menu_controller`, `draw_panel`) and every ROM-calling wrapper (`ARM_ROM`) stays ARM with `no-optimize-sibling-calls` so Canon ROM never observes a Thumb `lr`. Enforced by a disassembly gate in `build.sh` and negative control `arm_rom_boundary_gate`.

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7. ROM `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`, bootloader `30D_F87F0000_64K.bin` `8b0ec62d…`.

| Check | Result |
|---|---|
| `payload/r78/build.sh` (×2 independent out dirs `/tmp/q6a`, `/tmp/q6b`, plus ×2 inside `r78_check.py`) | Byte-identical: `r78.bin` **7,556 B** SHA-256 `23896a15b6c98d862e3bba166964f54ae9f2a1750ba266d6872dcd7cd9d2a137`; `r78.elf` **15,960 B** SHA-256 `51a5ca039144f560d98fbb1bf31b28f88e1f865689deae807ef5fe8080eccf79`; load + BSS **7,968 B / 8,192 B** (224 B spare); worst static frame **56 B** (`paint_panel_row`; `draw_panel` 48 B, `observe_command` 16 B, `menu_controller` 16 B, `sl_task` 8 B, `sl_r78_30d_step` 32 B); zero undefined symbols, zero linker veneers, ARMv5TE ROM-boundary gate PASS |
| `tools/r78_check.py` | **PASS 19 scenario groups, 34 controls rejected** (incl. `neutral_chroma_palette`, `interactive_menu`, `q6_green_info_palette`, `q6_ctrl_leaks_menu_to_canon`, `q6_ctrl_not_detached_on_close`, `q6_keep_cr2_mutable`, `arm_rom_boundary_gate`); dynamic stack peaks `sl_task` **388 B / 4,084 B** (3,696 B headroom), `ctrl_observer` **80 B**, `gui_draw` **160 B** |
| `tools/loader_contract_check.py` (Q6 `r78.bin` + `r78.syms`) | **PASS LC1–LC8, 17/17 controls rejected** (LC5: 245 D-cache lines cleaned, 2 I-cache invalidates; entered at `0x800000`, 7,556 B) |
| `tools/autoload_card.py self-test --payload r78.bin` | **PASS 33/33 checks, 15/15 controls rejected** |
| Staged & flashed Q6 CF card (outside Git, authorized by operator) | `D:\SilverLantern_Qual_014cfbf\card\Q6_menu_fat16.img` (**67,108,864 B**, `spc=16`, **8,057 clusters** strict FAT16, SHA-256 `f5a3899221ad64c9126c653004e8f52db84e6258c1f2d2ba5a57f9682bee7965`, `verify` 33/33 PASS, `card_readback_check` `IDENTICAL / OK`). Flashed to `/dev/sdb` (`ICSI IC1210 CF`, 2,004,516,864 B) on `pioneerpad` (`oflag=direct conv=fsync` + `blockdev --flushbufs`) with direct physical read-back (`iflag=direct`, 67,108,864 B) byte-identical (`READBACK_IDENTICAL_OK`). |

### Self-review (AGENTS.md 7-item checklist, M1 for Q6 physical test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Offset-128 YUV palette encoding (`0xFFA114AC`), `CtrlSrv` controller list (`0xFF90ECA4`, `[0x5958]`/`[0x5950]`), `MainCtrl` key map (`0xFF81B968`/`0xFF81BA44`), and app-heap free-bytes field (`[0xDFA8]+0x20`) are all traced on EOS 30D 1.0.6 ROM (`RESEARCH.md` §4ab). Note: `SET` in IDLE (`0xFF81BA44`) is gated by Canon C.Fn-01 = 2 unless `[0x1C7C]` is 2 or 5; documented for operator test. |
| 2 | Addresses traced | **Pass.** Every ROM entry point is traced in `RESEARCH.md` §4z–§4ab and verified by the 23-word `ROM_WORDS` fingerprint before installing the observer. |
| 3 | No related-model carry-over | **Pass.** All addresses and semantics are 30D 1.0.6 specific. |
| 4 | Performance measured or labelled | **Labelled.** Full 192-row menu repaint executes in ~1M instructions in Unicorn (~10 ms estimate on 100 MHz ARM946E-S; not yet timed on physical hardware). |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN`; zero flash, bootflag, NVRAM, CF card, or MPU writes; reversible by removing the CF card. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Real Canon 1.0.6 startup, GUI init, window compositor, `CtrlSrv` dispatch (`0xFF90F424` → `0xFF90ECA4`), app heap (`0xFFB17E84`/`0xFFB17F1C`/`0xFFB17F38`), and ARM↔Thumb interworking executed in Unicorn; 34/34 R-78 controls, 17/17 loader controls, and 15/15 card controls rejected. |
| 7 | Evidence tags and scope | **Pass.** Q6 carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only until tested on physical hardware; both release gates remain `WITHHELD`. |

## 2026-12-03 — Q6 physical run (`[EXEC]` `[FEAT]`) and Q6b (`MENU`+`DELETE` + half-shutter `0x286C0`) (`platform/q2-bootflag-fir-c4e1`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

### Q6 hardware observations (operator report, `[EXEC]` `[FEAT]`)
- `Q6_menu_fat16.img` (`f5a38992…7965`, `r78_q6.bin` `23896a15…a137`) ran cleanly on the physical EOS 30D 1.0.6 (confirming the ARMv5TE ARM↔Thumb ROM boundary and modal `[0x5958]` controller on real hardware):
  - **`INFO.` (`0x829`):** switched tabs cleanly without opening Canon INFO.
  - **`MENU` (`0x80F`):** closed Silver Lantern cleanly without opening Canon MENU.
  - **`PLAY` (`0x10000000`):** closed Silver Lantern and entered Canon Playback.
  - **Findings:** wheel/dial and `SET` did not respond in IDLE (`GUI_MODE == 0`), and half-shutter (`SW1`) did not close the menu.

### Q6b fix & offline verification (`[SRC]` `[RE]` `[EMU]` `[HOST]`, `RESEARCH.md` §4ab.5)
- Added **`MENU` (`GUI_MODE == 2`) → `DELETE` (`0x10000001`)** entry on top of Canon's Menu window (`0xFF85123C` swallows `0x10000001` as a no-op in Menu while Canon itself unlocks both dials and `SET` via `0xFF81CB20(2)`, zero MPU writes from Silver Lantern), preserving `JUMP` in IDLE, `JUMP` in Canon Menu, and `DELETE` in Playback.
- Added **`(WORD(0x286C0) & 7u) == 0`** half-shutter guard (`0xFF822F14`/`0xFF822F30`/`0xFF822F54`) so half-shutter (`SW1`) dismisses Silver Lantern immediately in both IDLE and MENU modes, plus live `W:` readout on `SYS`.

| Check | Result |
|---|---|
| `payload/r78/build.sh` (×2 independent out dirs `/tmp/q6ba`, `/tmp/q6bb`, plus ×2 inside `r78_check.py`) | Byte-identical: `r78_q6b.bin` **7,732 B** SHA-256 `776f9cd324581a776494ee4ec91c77bc9ddebbe5c8fa26ec42aa9e234419bde1`; `r78_q6b.elf` **16,140 B** SHA-256 `a0a88f1868f2583a8b7f4b17cf1a9b71049b97e9812208e92b8fb6663efc7046`; load + BSS **8,136 B / 8,192 B** (56 B spare); worst static frame **56 B** (`paint_panel_row`); ARMv5TE ROM-boundary gate PASS |
| `tools/r78_check.py` | **PASS 20 scenario groups, 36 controls rejected** (adds `menu_mode_and_half_shutter`, `q6b_half_shutter_ignored`, `q6b_jump_opens_in_menu`); dynamic peaks `sl_task` **388 B / 4,084 B**, `ctrl_observer` **80 B**, `gui_draw` **160 B** |
| `tools/loader_contract_check.py` (Q6b `r78.bin` + `r78.syms`) | **PASS LC1–LC8, 17/17 controls rejected** (LC5: 250 D-cache lines cleaned, 2 I-cache invalidates) |
| `tools/autoload_card.py self-test --payload r78.bin` | **PASS 33/33 checks, 15/15 controls rejected** |
| Staged Q6b card image (outside Git, not yet flashed) | `D:\SilverLantern_Qual_014cfbf\card\Q6b_menu_fat16.img` (**67,108,864 B**, `spc=16`, **8,057 clusters** strict FAT16, SHA-256 `0fd767571048fd1e4d5bcb0c7e1769e48a49d93372ce751cb696a34828b5aef9`, `verify` 33/33 PASS, `card_readback_check` `IDENTICAL / OK`) |

### Self-review (AGENTS.md 7-item checklist, M1 for Q6b physical test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** `0xFF81CB20`, `0xFF81BA44`, `0xFF850C60`→`0xFF85123C` (`DELETE` no-op in Menu), and `0x286C0` bits `0..2` (`0xFF822F14`/`0xFF822F30`/`0xFF822F54`) are traced directly on EOS 30D 1.0.6 ROM (`RESEARCH.md` §4ab.5). |
| 2 | Addresses traced | **Pass.** Every address traced in `RESEARCH.md` §4z–§4ab and gated by `ROM_WORDS`. |
| 3 | No related-model carry-over | **Pass.** 30D 1.0.6 specific. |
| 4 | Performance measured or labelled | **Labelled.** Same ~1M-instruction menu paint as Q6 (~10 ms estimate); unmeasured on hardware. |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN`; zero flash, bootflag, NVRAM, card, or MPU writes (`R-20` clean). |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** 20/20 Unicorn scenario groups and 36/36 controls rejected; LC1–LC8 17/17; card 33/33 + 15/15. |
| 7 | Evidence tags and scope | **Pass.** Q6 observed controls carry `[EXEC]` `[FEAT]`; Q6b carries `[SRC]` `[RE]` `[EMU]` `[HOST]` until tested on hardware. Both release gates stay `WITHHELD`. |

## 2026-12-03 — Q6b physical run PASSED on EOS 30D 1.0.6 (`platform/q2-bootflag-fir-c4e1`) `[EXEC]` `[FEAT]`

Supervised physical run of `Q6b_menu_fat16.img` (`0fd767571048fd1e4d5bcb0c7e1769e48a49d93372ce751cb696a34828b5aef9`, `r78_q6b.bin` `776f9cd3…9bde1`, `7,732` B) on the operator's Canon EOS 30D (fw 1.0.6). Flashed to `/dev/sdb` (`ICSI IC1210 CF`, `2,004,516,864` B) on `pioneerpad` (`oflag=direct conv=fsync` + `blockdev --flushbufs`) with direct physical read-back (`iflag=direct`, 67,108,864 B) byte-identical (`READBACK_IDENTICAL_OK`).

### Hardware observations & `IMG_6066.jpg` live readout (`[EXEC]` `[FEAT]`)
- **Full interactive menu via `MENU` → Trash (`DELETE`):** Operator confirmed the interactive menu works fully when opened from inside Canon's Menu (rear Quick Control Dial, top Main Dial, `SET` editing, `INFO.` 4-tab switching, clean close back to Canon Menu, crisp white-on-charcoal neutral-chroma palette over Canon's Menu). Standalone `JUMP`-from-IDLE remains read-only for dial/SET by Canon MPU design (`GUI_MODE == 0`).
- **Transcribed `IMG_6066.jpg` (`SYS` tab live readout):**
  - Header: `SILVER LANTERN Q6B`, active tab `SYS` (white-on-charcoal, centered over Canon Menu)
  - `HEAP 0020F714 KB:083D` → **`2,160,404 bytes` (`2,109 KiB` / `2.06 MiB`) free in Canon's live application heap `[0xDFA8] + 0x20`** (`R-28` measured on physical hardware; >5× the ~402 KiB frozen photography engine code+arena footprint!)
  - `B:1033F7C0 V:1032A578` (Canon back/front surfaces)
  - `M:2 W:0 L:10 H:1 F:10C C:0038` (`GUI_MODE=2`, `SHUTTER_STATE=0`, `LCD_ON=1/LCD_DISABLED=0`, `HALF_HEIGHT=1`, `CaptureEventFlag=0x10C`, 56 `CtrlSrv` commands)
  - `K:00000829 T:0115 D:0016` (last command `INFO.`, 277 ticks, 22 completed panel repaints, 0 blocked draws)

### Self-review (AGENTS.md 7-item checklist, M3 interactive UI + `R-28` live heap measurement)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Full interactive UI, `MENU`→`DELETE` control routing, neutral-chroma palette, and `2,160,404 B` free Canon app heap are directly observed on physical EOS 30D 1.0.6 (`IMG_6066.jpg`). |
| 2 | Addresses traced | **Pass.** Exact Q6b binary `776f9cd3…9bde1` (`ddc1689`) executed; all 23 ROM words verified on hardware. |
| 3 | No related-model carry-over | **Pass.** All evidence is from this physical EOS 30D 1.0.6 body. |
| 4 | Performance measured or labelled | **Pass.** Interactive menu navigation and 22 repaints (`D:0016`) confirmed responsive on hardware; exact ms repaint latency and Q7 CR2-develop runtime remain to be timed in Q7. |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN`; zero flash, bootflag, NVRAM, card, or MPU writes. |
| 6 | Real behaviour and negative controls | **Pass.** Real EOS 30D hardware execution (`IMG_6066.jpg`) backed by 20/20 Unicorn groups + 36/36 controls + LC1–LC8 17/17 controls + 33/33 card checks. |
| 7 | Evidence tags and scope | **Pass.** `[EXEC]` `[FEAT]` scoped strictly to Q6b interactive menu coexistence and live free-heap readout (`2,160,404 B`); on-camera photography engine execution (`Q7`, `[PHOTO]`) and CF interlock (`R-29`/`R-32`) remain open; both release gates stay `WITHHELD`. |

## 2026-12-03 — Q7 staged photography engine: CR2 → JPEG develop on the card inside Canon's CF permit (`platform/q7-staged-develop-3f7c`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Base: `1758512` (Q6b `[EXEC]` `[FEAT]`, 2,160,404 B free app heap with `MENU` open). Not run on a camera. Design and evidence: `payload/q7/README.md`, `docs/R78_COEXISTENCE_30D.md` (Q7), `RESEARCH.md` §4ac.

### Changes
- **Route-B pair, RAM-only.**
  - **Resident (`runtime/sl_r78_30d.c`):** the 8 KiB `AUTOEXEC.BIN` keeps coexistence, CtrlSrv, the window, the LCD, the card session, SHA-256 pairing, and relocating and freeing the module. The ROM fingerprint grows to 39 words.
  - **Module (`payload/q7/`):** `A:/SL/ENGINE.BIN` holds the menu commands, rendering, DCF discovery and the frozen engine: `lj92`/`raw_dev`/`sl_cr2src`, 13 `.film` stocks + `STD`, grain, `sl_hdr`, bracket/multi-exposure blending, streaming NR and JPEG. Its own ROM table (20 words) is fingerprinted.
  - **No persistent writes:** no flash, bootflag, NVRAM or MPU writes. The only card writes are exclusive `A:/SL/Snnnn_kk.JPG` creates.
- **Heap (R-28).**
  - **Allocation:** only through `0xFFB17F1C`/`0xFFB17F38`. A request is refused unless `[0xDFA8]+0x20` stays at or above 512 KiB afterwards. Canon's `NULL` path (`0xFFB18640`) is handled as a refusal.
  - **Lifetime:** the module is loaded on menu open and freed on close. The job arena is freed when the job ends.
  - **Size:** the worst-case arena is 655,192 B over all 1,008 option combinations.
- **Card session (R-29, R-32).**
  - **Lock:** Canon's `CfProtectOn` is taken only with `SRec_Cf` proven parked (IRQ-locked re-check), and with protect generation `[0x1BEC]` recorded.
  - **Per-call check:** `check()` runs before every card call and every row and returns `GO`/`CANCEL`/`LOST`. Half-shutter, capture, MENU/JUMP/DELETE/PLAY and menu close cancel the job and remove the partial output. A generation move or power-off makes no further card call.
  - **Unlock:** `CfProtectOff` is called only with the generation unchanged.
  - **Scheduling:** the job sleeps one tick every 8 rows for `PowerMgr` (32).
- **DEV tab:** `> DEVELOP LATEST`, state, code, row and output name. `KEEP CR2` stays locked on.
- **Tools.**
  - `tools/q7_rom_check.py`: Canon kernel objects and the `SRec_Cf` body in Unicorn.
  - `tools/q7_photo_check.py`: `ENGINE.BIN` under qemu-arm on real CR2s.
  - `tools/q7_card.py`: FAT16 card with `SL/ENGINE.BIN`.
  - `tools/r78_check.py`:
    - new `develop_session`;
    - `native_session` on a single partition, with reserve and fragmentation refusals;
    - a fake card filesystem behind Canon's FIO and dirLib wrappers;
    - app RAM aliased at `|0x10000000`;
    - module mutants.

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7, qemu-arm 8.2.2. ROM `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`, bootloader `30D_F87F0000_64K.bin` `8b0ec62d…`.

| Check | Result |
|---|---|
| `payload/q7/build.sh` (×2 independent out dirs `$HOME/sl-q7f1`, `$HOME/sl-q7f2`) | Byte-identical. `AUTOEXEC.BIN` **7,680 B** SHA-256 `64976dc0c48df5902a8b59197c52d568071a89032a662e70b5a31d2cd2695c20`; `r78.elf` **16,040 B** `62203c609464d7da6cfefa124a7eb6f02519d9d1dc10021d6c3a8e8566235c3d`; load + BSS **8,104 B / 8,192 B**; `SL/ENGINE.BIN` **48,636 B** `9584084b5a3748ad6861b21c9a98e93f9c3fa0ff36b1bbc947af0f58697ed392`; `pair.inc` pins that hash. Static frames ≤ 128 B gate and ARMv5TE ROM-boundary gate PASS (`q7_check` ARM). |
| `tools/r78_check.py` | **PASS 21 scenario groups, 42 controls rejected.** Adds `develop_session` (half-shutter, MENU-preempts-job, card-lost and no-CR2 modes through Canon's FIO/dirLib wrappers; every card call asserts bit 0 clear) and controls `q7_menu_does_not_cancel`, `q7_lost_session_released`, `q7_module_io_after_loss`, `q7_partial_output_kept`. Dynamic peaks `sl_task` **776 B / 4,084 B** (3,308 B headroom; here the module stops at the synthetic CR2, so the full-develop stack is the qemu figure below), `ctrl_observer` **104 B**, `gui_draw` **192 B**; worst static frame **88 B** (`draw_panel_body`; `q7_check` 8 B, `q7_check_body` 16 B). The first `q7_module_io_after_loss` mutant (cleanup's outer `!g_io.lost` guard) was accepted: it was an equivalent mutant, because `session_alive()` re-checks before each close/remove. The control now targets the per-call loss latch in `poll_session()` and is rejected (`card call read after the session was lost`). |
| `tools/q7_rom_check.py` | **PASS `recorder_gate` + 6 scenarios** (`parked_gate`, `mid_write`, `preempted_lock`, `canon_takes_card`, `already_protected`, `refusal_restores_bit`) on Canon's real `SRec_Cf`, `CreateEventFlag`/`CreateMessageQueue`, Receive/Post/Wait/Set and protect handler `0xFF812570`; **6/6 resident mutants rejected** |
| `tools/q7_photo_check.py` (`ENGINE.BIN` `9584084b…d392` under qemu-arm, two private EOS 30D CR2s) | **PASS 15 modes, 11 controls rejected**. Covers: STD, Tri-X, HP5, CineStill + NR, NR, 2X ADD/AVG/LIGHTEN/DARKEN with order invariance, 4X, 4X CineStill + NR, and HDR 1 EV/2 EV with order invariance. Controls: HDR spacing, same exposure, `KEEP CR2` unlocked, HDR+multi, low arena, fewer inputs, unpaired module, short original, cancel mid-row, loss mid-row, full slots. Peak arena **647,000 B**, peak stack **1,848 B / 4,084 B**, original CR2 hashes unchanged. |
| `tools/loader_contract_check.py` (final `r78.bin` + `r78.syms`) | **PASS LC1–LC8, 17/17 controls rejected** (LC5: 248 D-cache lines cleaned, 2 I-cache invalidates; mode 6 enters the 7,680 B image at `0x800000`) |
| `tools/autoload_card.py self-test --payload AUTOEXEC.BIN` | **PASS 33/33 checks, 15/15 controls rejected** |
| `tools/q7_card.py self-test` / `build` + `verify` | **self-test PASS, 35 checks, 5/5 controls rejected** (`engine-byte`, `engine-size`, `fat-copy`, `fat-both`, `sl-name`). Card image `D:\SilverLantern_Qual_014cfbf\card\Q7_staged_fat16.img` (outside Git, not flashed; `r78_q7.bin`/`r78_q7.elf`/`ENGINE_q7.BIN` staged beside it): **67,108,864 B**, SHA-256 `410a2db84319e03caad88bde85cf88da9eed6290bef1d761cbcfe04a61c68813`. `verify` **35/35**: 33 strict-FAT16 boot checks, plus `AUTOEXEC.BIN` and `SL/ENGINE.BIN` read back byte-identical through the FAT chains. |

### Self-review (AGENTS.md 7-item checklist, M1 for the Q7 physical test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with labelled estimates.** The CF permit, park points, priorities, FIO/dirLib and cache routines are traced on the 1.0.6 ROM (`RESEARCH.md` §4ac). The 2,160,404 B free heap was measured on this body (Q6b). Labelled estimates: develop duration, `sl_task` stack with a nested repaint (~2.4 KiB of 4,084 B), and Canon's tolerance of a deferred write (R-85, R-32). |
| 2 | Addresses traced | **Pass.** Every address is traced in §4ac and fingerprinted at run time: 39 resident words (`ROM_FP_H1`/`H2`) and 20 module words. A mismatch refuses to load or develop (`Q7_E_ROM`). |
| 3 | No related-model carry-over | **Pass.** All addresses and object layouts come from the 30D 1.0.6 ROM and its own creators. |
| 4 | Performance measured or labelled | **Labelled.** Arena and stack figures are measured under qemu-arm (ARM926). On-camera develop time is unmeasured (R-85). |
| 5 | Reversibility and brick safety | **Pass.** RAM-only route-B `AUTOEXEC.BIN` + module. No flash, bootflag, NVRAM or MPU writes. Card writes are confined to new `A:/SL/Snnnn_kk.JPG` files, with exclusive create, and originals are opened read-only. Removing the card restores stock. A `LOST` session can leave an orphaned directory entry in `A:/SL` (R-85). |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Canon's real kernel, `SRec_Cf`, CtrlSrv, GUI, heap, FIO and dirLib code runs in Unicorn, and the real module runs on real CR2s under qemu-arm. Each check has paired controls (42 + 6 + 11 + 17 + 15 + 5). Hand-built fixtures are limited to the `r78_check` recorder objects; their layout is proven by `q7_rom_check` with Canon's creators. |
| 7 | Evidence tags and scope | **Pass.** Q7 carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only. No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim until the physical test. Both release gates stay `WITHHELD`. |

## 2026-12-03 — Q7 first physical run FAILED (develop cancelled at row 0x80–0xC0, `ERR 0107`) and Q7b diagnostic + in-panel VIEW (`platform/q7-staged-develop-3f7c`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Base: `65321f7` (Q7). Branch `platform/q7-staged-develop-3f7c`. Analysis: `RESEARCH.md` §4ad. Risk: R-86 (new) and R-85.

### Q7 hardware observations (operator report via the lead; **no `[EXEC]`, `[FEAT]` or `[PHOTO]` claim for develop**)

| Item | Observation |
|---|---|
| Card | `Q7_staged_fat16.img` (`410a2db8…8813`): `AUTOEXEC.BIN` 7,680 B and `SL/ENGINE.BIN` 48,636 B, both as built. `DCIM/101CANON` has `_MG_2755.CR2` (6,975,466 B) and `_MG_2756.CR2` (6,961,847 B). |
| Run | `MENU` → Trash, then `DEV` → `SET` (`DEVELOP LATEST`). The progress counter reached `ROW:0080`, and then the menu closed with no key pressed. Reopening the menu showed `STATE:ERR CODE:0107` (`Q7_E_CANCEL`). A repeat run stopped at the same row. |
| Card afterwards | No JPEG and no partial file in `SL/`. Both CR2s are byte-unchanged. |
| Camera | No crash, no freeze. Menus and shooting are normal. Cleanup is clean. |

What this run does show on hardware, as recorded by the lead: the paired module loaded, and the
develop started inside the card session and ran for more than 128 rows. The cancel then cleaned up
and kept the originals. That is an observation of the safety path, not evidence that develop works.
The only status claimed here is that develop **failed**.

### Root cause status

- **Proven from the code (`[SRC]`):**
  - `0107` comes only from a `check()` result that is neither `GO` nor `LOST`. So the card session
    was held at that check, and the partial output was removed as designed.
  - The hex display and the 64-row repaint place the failing check between rows 129 and 192, or at
    the first check after the row-192 repaint.
- **Excluded offline:**
  - Silver Lantern's own I/O does not change in that window (`[HOST]`: qemu I/O log, uniform reads
    and writes).
  - Starvation (`[RE]`: every Canon task outranks `sl_task` except the idle loop `PowerMgr`).
  - A long Canon GUI timer (`[RE]`).
  - A completed auto power-off: that gives `LOST` and a reboot, and `ERR 0107` survived.
- **Not proven:** which of the four conditions failed. The ranked Canon-driven hypotheses and the
  signature each leaves in the Q7b record are in `RESEARCH.md` §4ad.4. No fix is applied, because
  none is proven (AGENTS scope rule; brief: "Fix only if proven").

### Q7b changes

- **Resident (`runtime/sl_r78_30d.c`):**
  - `q7_check_body` returns every failed condition as `Q7_WHY_*` bits on top of `Q7_CANCEL`. Any
    non-zero value still cancels, so cancel behaviour is unchanged.
  - `ctx.ui = &S.ui`.
  - A compile-time layout assert pins the read-only resident head that the module reads.
  - The 39-word ROM fingerprint is unchanged.
- **Module (`payload/q7/main.c`, `ui.c`, `develop.c`/`.h`, `q7.h`, ABI `0x51370005`):**
  - **Diagnostic record:** 14 words in `S.ui.sys[]`, recorded at the first non-`GO` check.
  - **Card log:** the next job saves the record as `A:/SL/Q7DIAGkk.TXT`.
  - **Clock:** Canon's millisecond clock `[0xE01C]`; module fingerprint now 23 words.
  - **Preview:** a 288×170 luma preview built from the final rows, written beside the JPEG as
    `A:/SL/Snnnn_kk.THM`. A name slot is free only if neither the `.JPG` nor the `.THM` exists.
  - **VIEW:** `DEV` → `VIEW LAST` shows the in-session preview, or else loads the newest `.THM`
    (read-only, inside the card session). It is ordered-dithered over the live neutral inks.
  - **DEV/SYS readout:** the DEV tab shows 12 record words and SYS shows 2. Display values moved to
    module BSS.
- **Tests:**
  - `payload/q7/test_develop.c`: emulated resident head plus UI state, a deterministic clock, job
    sequences `D`/`V`/`R`/`X`, and reads of the preview BSS through `engine.syms`.
  - `tools/q7_photo_check.py` and `tools/r78_check.py`: the cases and controls below.

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, `arm-linux-gnueabi-gcc` (runner), Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7, Pillow 10.2.0, qemu-arm 8.2.2. ROM `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`, bootloader `30D_F87F0000_64K.bin`.

| Check | Result |
|---|---|
| `payload/q7/build.sh` (×2 independent out dirs `$HOME/sl-q7b1`, `$HOME/sl-q7b2`) | Byte-identical (`AUTOEXEC.BIN`, `r78.bin`, `r78.elf`, `r78.syms`, `engine.elf`, `SL/ENGINE.BIN`, `pair.inc`). `AUTOEXEC.BIN` **7,716 B** SHA-256 `db97a35c15a733d7e6f2a95b580eb7a0c21f089e1ca137ce509e8fe04e966f15`; `r78.elf` **16,076 B** `2f37d8e1d95b042396bb9887d50fb4f1795806cfa0db22b5b712aa6a66c2cd37`; load + BSS **8,168 B / 8,192 B** (`_bss_end` `0x17FFE8`); `SL/ENGINE.BIN` **54,060 B** `336aca60a5b6b43268bd30bb5d15412a6064b0be29c48248b3ea5c16384e7690` (image 53,480 B, memory 111,000 B, storage 111,016 B, 141 relocations); `pair.inc` pins that hash. Static-frame ≤ 128 B gate and ARMv5TE ROM-boundary gate PASS. |
| `tools/r78_check.py` | **PASS 22 scenario groups, 48 controls rejected.** `develop_session` now also checks each mode's record. Half-shutter gives STOCK with `[0x286C0]` = 4. MENU gives REQUEST with `K` = `0x80F`, `Q` = `V`+1 and 2 commands. Loss gives the `LOST` flag. No-CR2 gives no event, and its next `SET` writes `A:/SL/Q7DIAG00.TXT`, equal to the record, before its own `opendir`. The new `view_session` loads the newest of two `.THM`s through Canon's FIO and paints it through the real resident draw path. The checks: caption `VIEW S0003-01`, black is `0x22`, white is `0xEE`, and the mid grey dithers exactly 8/16 between levels 8 and 9. The test then returns to `DEV`, closes, and leaves no heap leak and no card write. New controls: `q7b_why_bits_dropped`, `q7b_diag_not_recorded`, `q7b_card_log_not_saved`, `q7b_view_not_painted`, `q7b_view_not_dithered`, `q7b_view_takes_oldest`. `q7_menu_does_not_cancel`, `q7_partial_output_kept` and `q5b_palette_rule` keep the same mutations, retargeted at the new source text. Dynamic peaks: `sl_task` **848 B / 4,084 B**, `ctrl_observer` **104 B**, `gui_draw` **224 B** (the VIEW palette table; gate 256 B). Worst static frame **88 B** (`draw_panel_body`). The internal rebuild reproduces `ENGINE.BIN` `336aca60…7690`. |
| `tools/q7_rom_check.py` | **PASS `recorder_gate` + 6 scenarios, 6/6 resident mutants rejected** (unchanged card session; the resident's Q7b change is only the `why` bits). |
| `tools/q7_photo_check.py` (`ENGINE.BIN` `336aca60…7690` under qemu-arm, two private EOS 30D CR2s) | **PASS.** All 15 Q7 modes and 11 Q7 controls as before, and every developed JPEG now has its `.THM`. The 16 previews are within **0.80** mean absolute luma of the JPEG box-downscaled to 288×170, and each differs from the vertically flipped JPEG by **≥ 12.23** (the control). New Q7b runs, 7 positive: `diag-menu-cancel` (record `D:10000107`, `R` = 40/40, `Q` = `V`+1, `K` = `0x80F`, `N` = 1 command; then `Q7DIAG00.TXT` equal to the record), `diag-lost` (`D:00800108`, no card call after loss, log saved by the next job), `view-in-session` (preview from memory equals the `.THM` payload), `view-by-scan` (fresh module BSS loads the newest `.THM`), `view-no-card-copy` (in-session VIEW needs no card copy), `view-newest` (newest by number and slot), `stale-preview` (a stale `.THM` keeps its name; the develop takes the next slot). 6 refusals: `diag-stock-cancel` (`D:40000107`, a differential control), `view-none-control` (`0x10C`), and `view-bad-magic`/`dims`/`name`/`short` (each `0x10C`, card unchanged). Jobs without `ctx.ui` write no log. Peak arena **647,008 B**, peak stack **1,920 B / 4,084 B**, original CR2 hashes unchanged. |
| `tools/loader_contract_check.py` (final `r78.bin` + `r78.syms`) | **PASS LC1–LC8, 17/17 controls rejected**. LC1: mode 6 enters the 7,716 B image at `0x800000`. LC5: 250 D-cache lines cleaned and 2 I-cache invalidates. |
| `tools/autoload_card.py self-test --payload AUTOEXEC.BIN` | **PASS 33/33 checks, 15/15 controls rejected** |
| `tools/q7_card.py self-test` / `build` + `verify` | **self-test PASS: 35 checks, 5/5 controls rejected.** The card `D:\SilverLantern_Qual_014cfbf\card\Q7b_staged_fat16.img` is outside Git and **not flashed**. `r78_q7b.bin` (`db97a35c…6f15`), `r78_q7b.elf` (`2f37d8e1…cd37`) and `ENGINE_q7b.BIN` (`336aca60…7690`) are staged beside it. The image is **67,108,864 B**, SHA-256 `3e3ba992c0dc0a6d5464cf8f8028dfc93e717c3d78a43da2da18e8383fb96fd5`, and `verify` passes **35/35**. The image built from the second independent build is byte-identical. |

### Self-review (AGENTS.md 7-item checklist, M1 for the Q7b physical diagnostic)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with labelled inferences.** Every new address is traced on the 1.0.6 ROM (§4ad.3). The Canon words the record reads are the same ones the resident already gates on (`0x8D68`, `0x8E78`, `0x5C6C`, `0x5C74`, `0x597C`, `0x27160`, `0x2CA20`, `0x286C0`, `0x286E0`, `0x1E90`, `0x5C2C`, `0x5C48`, `0x1BEC`). The hypothesis ranking is inference and is labelled as such. Develop timing on the camera is unmeasured (R-85); the record measures it. |
| 2 | Addresses traced | **Pass.** The three new clock words are fingerprinted (`0xFFB1EC24`, `0xFFB1EC38`, `0xFFB1F080`). `rom_ok()` refuses to develop or view on any mismatch (`Q7_E_ROM`). The resident's 39 words are unchanged. |
| 3 | No related-model carry-over | **Pass.** All of it comes from the 30D 1.0.6 ROM and from this body's Q7 run. |
| 4 | Performance measured or labelled | **Labelled.** Stack and arena are measured under qemu-arm. Module storage grows by 56,736 B, from 54,280 B to 111,016 B. Estimate, based on the Q6b measurement (2,160,404 B free, menu open, no module): module storage plus the worst-case job (655,192 B arena + 4,192 B bounce) leaves about 1,390,004 B free. That is about 845 KiB above the 512 KiB floor that the allocator enforces. The SYS tab shows the live value. |
| 5 | Reversibility and brick safety | **Pass.** RAM-only, with no flash, bootflag, NVRAM or MPU writes. New card writes are confined to new files in `A:/SL/`: `Snnnn_kk.THM` and `Q7DIAGkk.TXT`. Both are exclusive (never overwrite), and both are written only inside the R-29 card session after `check()`. VIEW only reads. Nothing is written under `DCIM`, and originals are read-only. Removing the card restores stock. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** The real module runs on real CR2s under qemu. The real resident and module run with Canon's GUI, CtrlSrv, heap, FIO and dirLib code under Unicorn. Every new behaviour has a control that must fail: record/why bits (`q7b_why_bits_dropped`, `q7b_diag_not_recorded`), card log (`q7b_card_log_not_saved`), and VIEW (`q7b_view_not_painted`, `q7b_view_not_dithered`, `q7b_view_takes_oldest`). The photo check adds bad-preview, no-preview and flipped-image controls. |
| 7 | Evidence tags and scope | **Pass.** Q7's first run is recorded as a **failed develop**. Q7b carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only. No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim exists for develop, VIEW or the diagnostic. Both release gates stay `WITHHELD`. |

## 2026-12-03 — Q7b hardware diagnostic (`Q7DIAG00.TXT`), `0x10000006` RTC minute-tick fix (Q7c) (`platform/q7b-develop-cancel-fix`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Base: `36aaf1655b67f28df3a8c12b085bd5b87156b080` (Q7b). Branch: `platform/q7b-develop-cancel-fix`. Analysis: `RESEARCH.md` §4ae. Risk: R-86 (cause proven; Q7c fix offline), R-85.

### Q7b hardware observations (operator-reported runs + exact `A:/SL/Q7DIAG00.TXT`; **no `[EXEC]`, `[FEAT]` or `[PHOTO]` claim for develop**)

| Item | Observation |
|---|---|
| Run 1 (operator-transcribed) | `K=00000006 V=9 Q=A N=00010000 T=00007E86 E=00007E90 P=00007D8C R=00030003 G=00010002 C=0000010E S=00000100` (cancelled at 32.39 s / row 3, pre-pass 32.14 s; `Q = V + 1`; no output). |
| Run 2 (exact card file `A:/SL/Q7DIAG00.TXT`) | `Q7D1 10010107 0000C026 00AD00AD 0000C044 00007F08 00000004 00000003 10000006 00030002 00010002 0000010C 00000100 0060CA90 0060CA90` (`HEAD=0x10010107` = `Q7_WHY_REQUEST` + `Q7D_LCD_ON` + `Q7_E_CANCEL`; cancelled at 49.19 s / row 173 `0xAD`, pre-pass 32.52 s; `Q=4, V=3, K=0x10000006`; `GUI=0x00010002`, `CAPTURE=0x10C`, `MAIN_STATE=0x100`, `HEAD_WIN == OWN_WIN == 0x0060CA90`). |
| Other logs & card state | Other three logs were `VIEW` missing-preview errors (`0x10C`); no `.JPG`, `.THM`, or partial file left in `A:/SL/`; all three original CR2s remain intact. |

### ROM-proven root cause and Q7c fix (`RESEARCH.md` §4ae, `[RE]` `[EMU]`)
- **Origin of `0x10000006`:** Canon's 1-second Menu clock timer `0xFF82EF54` (handle `[0x2190]`, armed by `StartMenuMode` `0xFF82ED64`–`0xFF82ED88`, cancelled by `StopMenuMode` `0xFF82EE18`; identical INFO timer `0xFF82E500`) polls `tm_min` via `0xFF8339C4(7, 0)` → `GetRTC 0xFFB284B4` → `LocalTime 0xFFB286A8` → `FormatDateTime 0xFF832974` case 7 (`0xFF832CBC` → `&tm_min` at `0x11424`). When the wall-clock minute changes, it calls `0xFF82AFEC` (`{5, 3, 0, 0}` to `GuiMainTask` queue `[0x2A000]`) and unconditionally re-arms `SetTimerAfter(1000 ms)` with no `CtrlSrv` handshake. `GuiMainTask` (`0xFF8246D8` case 5 → `0xFF824774` → `0xFF825C18(3, 0)` → `0xFF825C98`) calls `CMD_SEND(0x10000006, GetCurrentTime(), 0, 3)` (`0xFF90F0F4`).
- **Consumers & safety:** Only four ROM handlers handle `0x10000006` (`0xFF850C54`→`0xFF851E70`, `0xFF84EFC8`→`0xFF850700` in Menu `MnMainApp`; `0xFF8392D8`→`0xFF83931C`, `0xFF839884`→`0xFF8398C8` in InfoApp), each solely updating a dialog Date/Time text item (`0xFF82F104`/`0xFF82EFF4`) and redrawing its dialog (`0xFF912354`/`0xFF911834`/`0xFF9123B8`). `IDLEHandler` (`0xFF8249E8`) ignores it.
- **`0x00000006` excluded:** Exhaustive audit of `[0x128F4]`, `0xFF90FD54`, and all 8 callers of `0xFF90F0F4` proves `0x00000006` is never sent to `CtrlSrv` on EOS 30D 1.0.6 (Run 1's `K=00000006` was a transcription misread of `10000006` / 4-digit `K:0006`).
- **Changes:**
  - `runtime/sl_r78_30d.c`: adds `CMD_CLOCK_TICK = 0x10000006u`; `observe_body` returns `1` on exact `CMD_CLOCK_TICK` without advancing `S.ui.request` (leaving `0x10000006` flowing to Canon when closed/unlinked, and leaving every other command including `0x00000006` and `0x10000005`/`PLAY` cancelling as before).
  - `payload/q7/ui.c`: `q7_menu_cmd` returns `0` on exact `CMD_CLOCK_TICK` without dirtying the menu or advancing `u->request`, preventing Canon's covered Menu dialog from triggering background redraws mid-develop.
  - `payload/q7/main.c`: pins `0xFF825C98`, `0xFF82EF7C`, and `0xFF850C54` in `MODULE_ROM_WORDS` (now 26 words).
  - `tools/r78_check.py`: adds `clock_tick_coexistence` (executing Canon's real `0xFF82EF54`, `0xFF82AFEC`, and `0xFF825C18` in Unicorn, plus closed-panel pass-through, pending-open race, open-idle, mid-develop survival, differential `0x00000006`/`0x10000005`/`CMD_PLAY` cancel checks, and post-tick half-shutter cancel) and 3 paired mutants (`q7c_clock_tick_cancels_develop`, `q7c_clock_tick_leaks_to_canon`, `q7c_clock_tick_blanket_06`).

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7, Pillow 10.2.0, qemu-arm 8.2.2. ROM `item1_MAIN_FIRMWARE.bin` `0eb3bf7f…88e3`, bootloader `30D_F87F0000_64K.bin` `8b0ec62d…1080e`.

| Check | Result |
|---|---|
| `payload/q7/build.sh` (×2 independent out dirs `$HOME/sl-q7c1`, `$HOME/sl-q7c2`, plus ×2 inside `r78_check.py`) | Byte-identical (`AUTOEXEC.BIN`, `r78.bin`, `r78.elf`, `r78.syms`, `engine.elf`, `SL/ENGINE.BIN`, `pair.inc`). `AUTOEXEC.BIN` **7,724 B** SHA-256 `804215b53b0a752e9a34f0d89758a89a5c464d8bcd638f79aad38fd543368229`; `r78.elf` **16,084 B** `1733420b8296ea58799d121720acab798a643b10a1520ae55d6dbc15b17e2ab0`; load + BSS **8,168 B / 8,192 B** (`_bss_end` `0x17FFE8`, 24 B spare); `SL/ENGINE.BIN` **54,100 B** `82c491c4157440c7e59f43f18a42f32421ff7ef5d25ce36ed210d20b8e5a5d4e` (image 53,520 B, memory 111,040 B, storage 111,056 B, 141 relocations); `pair.inc` pins that hash. Static-frame ≤ 128 B gate and ARMv5TE ROM-boundary gate PASS. |
| `tools/r78_check.py` | **PASS 23 scenario groups, 51 controls rejected.** Adds `clock_tick_coexistence` and controls `q7c_clock_tick_cancels_develop`, `q7c_clock_tick_leaks_to_canon`, `q7c_clock_tick_blanket_06`. Dynamic peaks: `sl_task` **856 B / 4,084 B** (3,228 B headroom), `ctrl_observer` **104 B**, `gui_draw` **224 B**. Worst static frame **88 B** (`draw_panel_body`). Internal rebuild reproduces `AUTOEXEC.BIN` `804215b5…8229` and `ENGINE.BIN` `82c491c4…5d4e`. |
| `tools/q7_rom_check.py` | **PASS `recorder_gate` + 6 scenarios, 6/6 resident mutants rejected.** |
| `tools/q7_photo_check.py` (`ENGINE.BIN` `82c491c4…5d4e` under qemu-arm, two private EOS 30D CR2s) | **PASS** all 15 modes + 11 Q7 controls + 7 Q7b positives + 6 Q7b refusals; peak arena **647,008 B** (631.8 KiB), peak ARM stack **1,920 B / 4,084 B**, 16 previews within **0.80** luma (flipped ≥ **12.23**), original CR2 hashes unchanged. |
| `tools/loader_contract_check.py` (`r78.bin` `804215b5…8229` + `r78.syms`) | **PASS LC1–LC8, 17/17 controls rejected** (LC1: mode 6 enters 7,724 B image at `0x800000`; LC5: 250 D-cache lines cleaned, 2 I-cache invalidates). |
| `tools/autoload_card.py self-test --payload AUTOEXEC.BIN` | **PASS 33/33 checks, 15/15 controls rejected.** |
| `tools/q7_card.py self-test` / `build` + `verify` | **self-test PASS: 35 checks, 5/5 controls rejected.** Staged card (outside Git, **not flashed**): `D:\SilverLantern_Qual_014cfbf\card\Q7c_staged_fat16.img` (**67,108,864 B**, SHA-256 `8303e180c11093aac7ad920b1a8c8a3f6a1ad34c5327942006532bc255cc2e99`, `verify` **35/35 PASS**, byte-identical from second independent build `sl-q7c2`). Copies `r78_q7c.bin` (`804215b5…8229`), `r78_q7c.elf` (`1733420b…2ab0`), and `ENGINE_q7c.BIN` (`82c491c4…5d4e`) staged beside it. |

### Self-review (AGENTS.md 7-item checklist, M1 for Q7c physical test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** `0x10000006` was observed directly in `A:/SL/Q7DIAG00.TXT` on this body and traced end-to-end on the 1.0.6 ROM (`0xFF82EF54` → `0xFF82AFEC` → `0xFF825C98` → `0xFF850C54`/`0xFF84EFC8`). All 23 GUI `SetTimerAfter` callers and all 8 `CMD_SEND` callers were audited. Auto power off remains un-disabled (avoiding custom MPU `0x72`, R-20); long develops should set Canon's Auto power off to 4 min or Off. |
| 2 | Addresses traced | **Pass.** Every address traced in `RESEARCH.md` §4ae; 3 new words pinned in `MODULE_ROM_WORDS` (now 26 words); resident 39-word fingerprint unchanged. |
| 3 | No related-model carry-over | **Pass.** 100% EOS 30D 1.0.6 ROM and hardware evidence. |
| 4 | Performance measured or labelled | **Pass.** Q7b hardware diagnostic measured real pre-pass time (~32.1–32.5 s) and ~16.7 s for rows 0–173 (~96 ms/row estimate → full 2,336-row develop roughly 4–4.5 min, labelled estimate until a full develop completes). Stack and arena remain measured under qemu-arm/Unicorn. |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN` + `A:/SL/ENGINE.BIN`; zero flash, bootflag, NVRAM, or MPU writes; no physical card touched. All stock capture, half-shutter, shutdown, CF-protect, and non-`0x10000006` cancel guards remain intact. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Real Canon `0xFF82EF54`/`0xFF82AFEC`/`0xFF825C18`/`CtrlSrv`/`SRec_Cf`/`FIO`/`dirLib` code runs in Unicorn; real `ENGINE.BIN` runs on real CR2s under qemu-arm; 51 + 6 + 11 + 17 + 15 + 5 controls rejected, including exact-match vs blanket-`0x06` negative control. |
| 7 | Evidence tags and scope | **Pass.** Q7b runs record the hardware `Q7DIAG00.TXT` diagnostic of the failure; Q7c fix carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only (no `[EXEC]`, `[FEAT]`, or `[PHOTO]` claim for develop until verified on hardware). Both release gates stay `WITHHELD`. |

## 2026-12-03 — Q8 colour, Develop Lab and DCIM export (`platform/q8-develop-lab`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Base: `e6585f9` (Q7c, `platform/q7b-develop-cancel-fix`). Not run on a camera. Design and evidence
are in `RESEARCH.md` §4af/§4ag, `payload/q7/README.md` and R-87–R-92.

### Q7c physical develop (operator report via the lead, `[EXEC]` `[FEAT]` for develop and VIEW LAST)
- The operator developed `_MG_2758.CR2` on the EOS 30D in **4 min 34 s**.
- The output was a valid 3504×2334 JPEG, and the 288×170 `VIEW LAST` preview worked.
- All three CR2s matched their backups.
- The JPEG looked flat and muted. The preset used for that run was not confirmed.
- No `[PHOTO]` claim: image quality was judged unacceptable, which is the reason for Q8.

### Changes
- **Colour (`render.c`, `base_tone.inc`, `tools/q8_base_tone.py`).** The develop now uses the 30D camera matrix, white 3,100, a base tone fitted to Canon's in-camera rendering, and per-stock tone curves. `push_pull` now adds contrast instead of exposure. The first menu open of each boot sets neutral defaults (`Q8_OPTS_SET`).
- **Develop Lab (`lab.c`, `main.c`, `ui.c`).** A third DEV action, `DEVELOP LAB`, opens the photo playback last showed. It resolves the CR2, including RAW+JPEG pairs, and refuses JPEG-only photos. It previews every stock from the CR2's IFD2 strip through Canon's overlay palette, then develops the chosen stock and exports it into DCIM. It adds 10 words to `MODULE_ROM_WORDS` (36 in total). The resident (`runtime/sl_r78_30d.c`) is unchanged.
- **Tests.**
  - New: `tools/q8_color_check.py`, `tools/q8_lab_check.py`, and runner job `L` in `payload/q7/test_develop.c`.
  - `tools/r78_check.py` adds `lab_session` and 2 controls, plus DEV layout updates.
  - The fixture's real Canon partitions moved to `0x240000`. At 143 KB, the Q8 module stored from `0x200064` reached the fixture's fixed background window at `0x220000`.

### Feature audit (what each exposed feature does today)

| Feature | What it does | Evidence | Missing |
|---|---|---|---|
| `DEVELOP LATEST` (single frame) | Develops the newest CR2 to `A:/SL/Snnnn_kk.JPG` with a `.THM` preview | **`[EXEC]` `[FEAT]`** Q7c operator report; Q8 colour `[EMU]` `[HOST]` | A physical Q8 develop, and a `[PHOTO]` judgement |
| `VIEW LAST` | 288×170 dithered preview of the last develop | **`[EXEC]` `[FEAT]`** Q7c operator report | — |
| `STOCK` (14) | Per-stock WB, matrix, saturation, hue, tone curve, halation and bloom | `[EMU]` `[HOST]` `q8_color_check`: all byte-distinct, every colour stock ≥ 1.0 ΔE00 from STD | A physical look; PROVIA/SUPERIA/PORT160 (and PORTRA on one scene) are subtle; the 4 B&W stocks are near-duplicates with grain OFF (R-87) |
| `GRAIN` | Deterministic film grain in the film stage | `[EMU]` runs in the `q7_photo_check` film modes | No grain metric or visual check; off in the lab preview |
| `HILIGHT`, `CONTR` | Q8: the shoulder and slope of the stock tone curve | `[SRC]` `[EMU]` (defaults gated by `q8_color_check`) | No per-value gate; no physical check |
| `KEEP CR2` | Locked ON; CR2s are only opened read-only | `[EMU]` `[HOST]` hashes in every check; **`[EXEC]`** Q7c CR2s matched their backups | — |
| `HDR` 3-frame 1 EV/2 EV | Merges the 3 newest CR2s after reading their Exif shutter values to confirm a real bracket; the Q8 stock tone is applied after the tonemap | `[EMU]` `q7_photo_check` `hdr-1ev`, `hdr-2ev`, `-reverse` | A physical run on a real AEB set; the lab runs single frame only |
| `MULTI-EXP` 2X–4X + `BLEND` | Combines the 2–4 newest CR2s with ADD/AVG/LIGHTEN/DARKEN | `[EMU]` `q7_photo_check` `2x-*`, `4x-*` | A physical run; the lab runs single frame only |
| `NR` | Noise reduction in the develop | `[EMU]` `q7_photo_check` `std+nr`, `cine800t+nr` | A noise metric and a physical run |
| `DEVELOP LAB` preview | IFD2 → 288×170, every stock, 16-colour palette | `[EMU]` `[HOST]` `q8_lab_check` L1–L4, A1; `[EMU]` `r78_check` `lab_session` | A physical run: palette programming, timings (R-88) |
| Lab → DCIM export | `IMG_mmmm.JPG` below the source number, exclusive, verified copy | `[EMU]` `[HOST]` `q8_lab_check` L1, L5–L9 | Canon playback discovery, decode and next-number behaviour (R-90); a partial file on loss (R-91) |
| Entry from PLAY | Not implemented; the lab uses the photo playback last showed | `[RE]` §4ag | R-89 |

### Measured timings (qemu-arm user mode on the host; camera = ×34 estimate)
The ×34 ratio is Q7c's physical 274 s develop of `_MG_2758` divided by the qemu develop of the
same CR2 with the same build (7.8–8.3 s user, so the ratio is 33–35). It is an **estimate** until the
lab runs on a camera; the panel's `MS:` line then gives real values.

| Measure | qemu-arm (measured) | EOS 30D (estimate, ×34) |
|---|---|---|
| Lab: CR2 open → first preview (IFD2 read + render + quantise + palette) | **99 ms** (91–107 ms over 4 runs) | ≈ 3.4 s |
| Lab: stock switch, average | **34 ms** (21–35 ms) | ≈ 0.7–1.2 s |
| Lab: stock switch, maximum (halation/bloom stocks, e.g. CINE800T) | **81 ms** (22–81 ms) | ≈ 2.8 s |
| Develop of `_MG_2758` (single frame, user time) | Q8 **4.6–5.2 s** vs Q7c 7.8–8.3 s | ≈ 2.6–3.0 min (Q7c measured 4 min 34 s) |

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)
Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, qemu-arm 8.2.2, Python 3.12.3, Unicorn 2.1.4. ROM `item1_MAIN_FIRMWARE.bin` (pinned 1.0.6 hash). Private CR2s (copies only; never in Git): `IMG_8676`, `_MG_2756`, `_MG_2758`.

| Check | Result |
|---|---|
| `payload/q7/build.sh` + runner (×2 independent out dirs `~/sl-q8/final/b1`, `b2`, plus ×2 inside `r78_check.py`) | Byte-identical `AUTOEXEC.BIN`, `SL/ENGINE.BIN`, `engine.elf`, `pair.inc`, `r78.bin`, `r78.elf`, `r78.syms`. `AUTOEXEC.BIN` **7,724 B** `98901f1da55de0ef50f6cecb10b187e08c261c946a1b1f83ab67ec4ef6b6a672`. The bytes differ from Q7c's only because `pair.inc` pairs the new module; `runtime/` is unchanged and load + BSS stays **8,168 B / 8,192 B**. `r78.elf` **16,084 B** `fb11aefd1f5d40c2e7040777cddf06b4d6ce784195013f56b7cc5d9992c54473`. `SL/ENGINE.BIN` **76,460 B** `31292082ace14f4228217a8a7083d559329358c4e328cd19a9567bc7e1cc3bc6`: image 75,592 B, memory 143,264 B, storage 143,280 B, 213 relocations. |
| `tools/r78_check.py` | **PASS 24 scenario groups, 53 controls rejected.** Adds `lab_session` and the controls `q8_lab_skips_manager_check` and `q8_lab_noraw_not_reported`. `clock_tick_coexistence` and its 3 Q7c controls still pass, as do all capture, half-shutter, shutdown and CF groups. Dynamic peaks: `sl_task` **1,016 B / 4,084 B**, `ctrl_observer` 104 B, `gui_draw` 224 B. Worst static frame 88 B (`draw_panel_body`). |
| `tools/q8_color_check.py` (3 CR2s) | **PASS.**<ul><li>STD vs Canon ΔE00: 2.29 / 4.12 / 3.94.</li><li>L* spread: 28.4 vs 28.3, 16.3 vs 16.5, 21.2 vs 21.3.</li><li>Every stock ≥ 1.0 ΔE00 from STD.</li><li>SUBTLE (1.0–2.0): PROVIA 1.3/1.6, SUPERIA 1.7/1.7, PORT160 1.8/1.6, PORTRA 1.7 (`IMG_8676`). All others DISTINCT.</li><li>Q7c build `--expect-fail`: **rejected, 10 failures**.</li></ul> |
| `tools/q8_lab_check.py` (`IMG_8676` RAW+JPEG pair, `_MG_2758`) | **PASS L1–L9 + A1, 3/3 mutants rejected.**<ul><li>L1 exports `IMG_8675.JPG`, byte-identical to `S8676_00.JPG`. The folder's highest number stays 8680 → 8680. The palette is restored after 16 calls.</li><li>L2 `0x10D`; L3 `0x10E` ×2; L4 newest + MENU `0x107`; L5 skips to 8673; L6 `0x111` with no partial file; L7 `0x107` with no partial file; L8 `0x108` with 0 card calls after the loss; L9 `0x110`.</li><li>A1 blurred ΔE00: PORTRA 1.61, VELVIA 2.16, TRI-X 0.30, STD 4.55, CINE800T 4.77. Mean ΔL* ≤ 0.39.</li><li>`IGNORE_STOCK` (1 unique preview), `ABOVE_MAX` (`IMG_8681`, highest 8680 → 8681) and `NO_RESTORE` are each rejected.</li></ul> |
| `tools/q7_photo_check.py` | **PASS** all modes and controls. Peak arena **647,008 B**, peak ARM stack **2,108 B / 4,084 B**. Originals intact. 16 previews, worst luma difference 0.72 (flipped ≥ 20.99). |
| `tools/q7_rom_check.py` | **PASS** interlock scenarios, every mutant rejected. |
| `tools/loader_contract_check.py` | **PASS LC1–LC8**, every control rejected. |
| `tools/autoload_card.py self-test` | **PASS**, 15/15 controls rejected. |
| `tools/q7_card.py` self-test / `build` + `verify` | **self-test PASS: 35 checks, 5/5 controls rejected.** The staged card is outside Git and **not flashed**: `D:\SilverLantern_Qual_014cfbf\card\Q8_lab_fat16.img`, **67,108,864 B**, SHA-256 `dfd9a9987b59b4ec52c024b93bcf196fe328f24804ed85dd168d2ad54bfaa665`. `verify` gives **35/35 PASS**, and a second independent build (`b2`) is byte-identical. Staged beside it: `r78_q8.bin`, `r78_q8.elf`, `ENGINE_q8.BIN` and `Q8_lab_SHA256SUMS`. |

### Self-review (AGENTS.md 7-item checklist, M1 for the Q8 physical test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with labelled open items.** The IFD2 format and curve come from four 30D CR2s. The palette routine `0xFFA1173C` is `[EMU]`-verified (E9/E10) and was observed live in Q6b's `PAL` tab. The playback-ID path is traced on the 1.0.6 ROM. Not yet evidenced on this body: whether Canon playback discovers the export (R-90), and locking against Canon's DCF tasks (R-92). |
| 2 | Addresses traced | **Pass.** `0xFF84144C`, `0xFFAA092C`, `0xFFAA0994`, `0xFFA1173C`, `[0x4198]`, `[0xD198]` and `0x1B908` are traced in §4ag. 10 new words are pinned (36 in total). |
| 3 | No related-model carry-over | **Pass.** The matrix is dcraw's EOS 30D entry, fitted on 30D CR2s. Everything else is 30D 1.0.6 ROM or 30D CR2 data. |
| 4 | Performance measured or labelled | **Pass.** qemu times are measured; camera times are labelled ×34 estimates from the Q7c physical develop. The arena is measured (lab preview 577,232 B, under the existing 655,192 B worst case). |
| 5 | Reversibility and brick safety | **Pass.** RAM-only pair. The only new card writes are an exclusive `IMG_mmmm.JPG` in the playback folder, never above its highest number and never overwriting. CR2s and other files are untouched. No flash, bootflag, NVRAM or MPU writes. The Q7c clock-tick fix and the capture, half-shutter, shutdown and CF guards are unchanged (resident source untouched; their `r78_check` groups and controls pass). |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** The exact `ENGINE.BIN` runs on genuine 30D CR2s under qemu-arm, and the real resident with Canon's code runs in Unicorn. Controls rejected: the Q7c colour control, 3 lab mutants, 2 new r78 mutants, and every existing control. |
| 7 | Evidence tags and scope | **Pass.** Q8 carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only. The Q7c develop and VIEW LAST are `[EXEC]` `[FEAT]` from the operator report. No `[PHOTO]` claim. Both release gates stay `WITHHELD`. |

## 2026-12-04 — Q8.2 stock looks and Canon-style JPEG `[SRC]` `[RE]` `[EMU]` `[HOST]`

Base Q7c `e6585f970e7891f103a688b5a616013dbbe55ca2`, Q8 parent `7b58ad9`.
See §4ah–4ai of `RESEARCH.md` for the same-photo diagnosis and feature details.

- The Q7c field JPEG for `_MG_2759` was reproduced byte for byte with PORTRA, SOFT,
  −2. It measured 14.84 ΔE00 from the same CR2's Canon JPEG. Q8 STD was 4.23,
  with L* spread 31.3 versus 31.4. The Q8.2 full develops on four 30D scenes had a
  closest pair of 3.48 mean ΔE00 (STD and PORT160). The next closest pairs were
  TRI-X and TMAX32 (3.59), TRI-X and HP5+ (3.94), and PORTRA and PORT160 (4.15).
  Q7c failed the baseline color gate and the Q8.2 NO_LOOK control failed C6.
- The Lab uses the image Canon playback last showed. JPEG-only and missing
  files are reported, duplicate CR2 numbers within a folder are refused, and
  a repeated number across folders is resolved by folder.
  `q8_lab_check` passed L1–L11, A1, D1–D3 and E1, rejecting all seven mutants.
  Both develop routes produce Exif-first baseline 4:2:2 files with CR2 orientation.
  Failed copies preserve the A:/SL JPEG. A lost card session can leave a partial
  DCIM file, as recorded in R-91.
- qemu-arm 8.2.2 wall clock, on `IMG_8676`: first preview 88 ms, stock switch
  37 ms mean / 76 ms maximum. The 30D measurements remain pending.
- `q7_photo_check` passed film, HDR, multi-exposure, blend, NR, output and VIEW
  cases with their controls. Peak arena 685,576 B and ARM stack 2,324 B.
  ROM, loader LC1–LC8, legacy autoload, card and engine checks passed.
  `r78_check` passed 24 groups and rejected 53 controls, including clock tick,
  capture, shutter, shutdown and CF guards. Resident load + BSS was 8,168 B of
  8,192 B. Dynamic resident `sl_task` peak 1,012 B of 4,084 B.
- Two independent builds with arm-none-eabi-gcc 13.2.1 and Python 3.12.3
  produced byte-identical resident, module, ELF, symbol table and pair manifest.
  `AUTOEXEC.BIN` 7,724 B, SHA-256
  `c1bc8315984e40889919c010c5f1f93c0763e2c406e9e58ebbf349a2fe7f7e71`.
  `SL/ENGINE.BIN` 79,244 B, SHA-256
  `102bba9d27b9f7404682aa5dfe59ccb63bceadc46890fdd5f69f9df0dfa884a5`.
  Two images built byte-identically. The local `Q82_lab_fat16.img` (67,108,864 B)
  passed 35/35 readback checks, SHA-256
  `017f4faa64239cea78d7b76eee4a479ebf14e413f909f0f2cb40e78e20c3c8e9`.

Self-review. Hardware assumptions and function identities are traced in §4af–4ai.
The JPEG format was checked against 30D files. Timings above are host measurements.
The card image is a local file. The installed firmware and bootflag require no
write for this build. Regression used genuine CR2s and the ROM-backed emulator
with the listed failing controls. Q8.2 carries the offline tags above. Direct PLAY
entry, playback indexing and capture numbering on the body, live tilt, and
physical developed image quality remain open (R-87–R-93).

## 2026-12-04 — Q8.3 Develop Lab Glitch `[SRC]` `[RE]` `[EMU]` `[HOST]`

Assignment base `e6585f970e7891f103a688b5a616013dbbe55ca2` (Q7c).
Q8.2 parent `5992ab3915cf0434d2bef149f56934c1ab833d60`.
Worktree `platform/q8-develop-lab`. The Q8.3 qualification sequence is
[Q83_DEVELOP_LAB_30D.md](docs/Q83_DEVELOP_LAB_30D.md).

### What the build shows

| Feature | Evidence | Remaining qualification |
|---|---|---|
| Q7c Develop and VIEW LAST | The operator reported a 3504×2334 JPEG in 274 s, a 288×170 luma preview and identical CR2 hashes | Q8.3 performance and image quality on the body |
| Q8 stock colors and tone | Q8.3 color gate C1–C6 passes. All 56 JPEGs on four 30D RAWs match Q8.2 byte for byte with Glitch off. Closest stock pair 3.48 mean ΔE00. Q8.2 Q7c and NO_LOOK negatives fail. Canon embedded and dcraw neutral are reference renders. | Calibrated film and print comparisons, tungsten/flash/high-ISO coverage, physical LCD appearance |
| Film controls | `q7_photo_check` exercises individual stock outputs and grain. HILIGHT adjusts shoulder, CONTR changes slope, KEEP CR2 is locked. CINE800T uses a red halation stage and bloom on both render paths. | Per-value curve and grain validation, neon response on the 30D, exact film matches |
| Lab stock and Glitch preview | `q8_lab_check` L1–L11/A1 with 7 rejected mutants across the lab suite, and `q8_bend_check` with 3 rejected mutants. Cached IFD2 source, 288×170 pixels with a narrow controls strip, 16 palette entries. INFO switches fields and the rear dial changes values. | Direct entry inside PLAY, return to the same photo, physical palette and timings |
| DCIM export | L1, L5–L9, D1–D3, E1. Copies byte for byte to an unused DCF number below the source or folder high number. Baseline Exif 4:2:2 and CR2 orientation. Full-card and cancel cleanup, zero FIO after session loss. | Canon discovery, opening, zoom and index thumbnail. Next capture number on the body. A partial DCIM JPEG can remain on loss (R-91). |
| HDR | `q7_photo_check` bracket and reverse-order cases. Requires an Exif-verified shutter bracket. | Physical tripod AEB run and photo quality |
| Multi-exposure and blend | `q7_photo_check` covers 2×–4× and ADD, AVG, LIGHTEN and DARKEN. | Physical aligned exposure series and results |
| NR | `q7_photo_check` exercises standalone and multi-exposure configurations, including CINE800T. | High-ISO noise/detail measurement and physical result |

### Timing and Glitch controls

The scripted Lab uses the camera module's own INFO and dial handlers. On two
genuine EOS 30D CR2s, color-only changes at SYNC 0 measure 14.52–39.54 mean ΔE00
from the clean preview. SYNC alone preserves the clean scanline samples and
displaces selected rows. The committed CROSS + SYNC 2 JPEG was 4.67–5.52 blurred
ΔE00 from that preview and 24.60–29.92 from the clean preview. Both DCIM copies
matched their staged JPEGs and all input file hashes were preserved.
`NO_CHROMA_BEND` fails the color-only gate. `NO_SYNC_BEND` fails the sync gate.
`NO_BEND_EXPORT` fails commit
agreement. An early SET while the selection still differs from the displayed
frame is exercised by the runner.

| Measurement | qemu-arm wall clock |
|---|---|
| Glitch (two scenes) | 93–101 ms to first preview. 22–24 ms mean / 24–37 ms maximum per switch in the final run. |
| Stock sweep (concurrent suite) | 122 ms to first preview. 45 ms mean / 93 ms maximum per switch. |
| _MG_2758 complete Lab job, including DCIM copy (3 runs each) | Median 4.80 s STD and 5.45 s CROSS + SYNC 2. |
| Stock preview agreement | A1 blurred RGB before quantization 0.31–4.60 mean ΔE00, absolute mean ΔL* ≤ 0.50. |

### Rebuild and self-review

The toolchain used WSL Ubuntu 24.04, GCC arm-none-eabi 13.2.1 (20231009),
qemu-arm 8.2.2 and Python 3.12.3. Three independent builds compare byte-for-byte across
AUTOEXEC, module, both ELF files, symbol table and pairing manifest. The
module ELF reports ARMv5TE. `ENGINE.BIN` uses 147,808 B of paired module
storage. The stock photo suite peaked at 685,576 B arena and 2,332 B ARM
stack. Glitch reuses one existing row buffer at each resolution.

| Artifact | Size | SHA-256 |
|---|---:|---|
| AUTOEXEC.BIN | 7,724 B | `66be1d86f35bf21319ed77ffefc7652f916d905b3d70fa473d8b57f62545744c` |
| SL/ENGINE.BIN | 80,288 B | `45292ec6f70aceb13cdd757600d17815af3281a68813d7e610ce2f56584c5473` |
| r78.elf | 16,084 B | `20f068597f4a5ab7b98f20cc186ef3944868c8193022ddbb015f5419f0cddfd1` |
| Q83_lab_fat16.img | 67,108,864 B | `6e4d2cbc49f207f235307a243a155252ba5d096f4021991acd224a887f504480` |

The FAT16 image rebuilt byte-for-byte from the independent pair and passed
35/35 readback checks. It is staged at
`D:/SilverLantern_Qual_014cfbf/card/Q83_lab_fat16.img` beside the paired
files and `Q83_lab_SHA256SUMS`. ROM, loader LC1–LC8, legacy autoload,
Q7 card, photo, Lab, color and host engine regressions passed. The host engine
run with a 12-bit 30D RAW passed 191 engine checks, plus 715 JPEG stream,
392 spatial stream, 154 film/JPEG and 16 golden checks.
The ROM-backed `r78_check` passed all 24 scenario groups and rejected 53
controls, including the clock-refresh, capture, half-shutter, shutdown and
CF checks. It independently reproduced the paired binaries above. Resident
load plus BSS occupied **8,168 B of 8,192 B**. The resident's static worst
frame was 88 B. Observed stack peaks were 1,004 B of 4,084 B on `sl_task`,
104 B on `ctrl_observer` and 224 B on `gui_draw`.

The local film research bundle contains Gold and Superia print-model trials,
released separately at 17³, 33³ and 65³. Two independent regenerations
matched all six .cube files byte for byte. The Film Lab inspector passed
their bounds, gray axis and local slope gates. On IMG_8676 these trials are
2.41 mean ΔE00 apart. The camera presets are 11.74 apart on the same scene.
The trial sky patches are brighter and lean toward cyan relative to STD,
with minor hue shifts on near-neutral regions. No scanned film target
qualifies these trials. See §4aj and R-95.

1. The stock/preview inputs and Exif layout come from genuine 30D files.
2. No new ROM call or address is needed. Existing dependencies are traced
   in §4af–4ai. The Glitch algorithm is described in §4aj.
3. No compatibility claim comes from a related camera.
4. Above times are measured on qemu. Timing on the 30D remains open.
5. The paired build is RAM-only. Physical media and the bootflag were left
   alone by this task. It uses the existing exclusivity and cancellation checks.
6. Negative controls use the exact ARM module, copied genuine CR2s and
   the ROM-backed resident regression.
7. Evidence for this candidate stops at offline tags. R-87–R-95 track the
   physical and film-validation gaps. Both release gates remain WITHHELD.

## 2026-12-04 — Q8.3 physical white-preview root cause and Q8.3b Develop Lab recovery (`platform/q83-develop-lab-recovery`) `[SRC]` `[RE]` `[EMU]` `[HOST]`

Base commit: `9ac4ccb59ea787a263a04badb0c23aac8da5dc42` (`platform/q8-develop-lab`, exact deployed Q8.3 candidate). Branch: `platform/q83-develop-lab-recovery`. Root-cause trace: `RESEARCH.md` §4ak. Updated operator procedure: `docs/Q83_DEVELOP_LAB_30D.md`. Risks: R-88, R-91, R-94.

### Physical Q8.3 observations (deployed `9ac4ccb`, `ENGINE.BIN` `45292ec6…5473`; no `[EXEC]`/`[FEAT]`/`[PHOTO]` claim for Develop Lab)

- Flashed 64 MiB `Q83_lab_fat16.img` verified byte-for-byte on EOS 30D 1.0.6; Canon booted and menus worked.
- With three RAW+JPEG pairs (`_MG_2761`, `_MG_2762`, `_MG_2763`) and the middle shot selected in PLAY, `MENU → Trash → INFO → DEV → DEVELOP LAB → SET` turned the photo area white while Silver Lantern UI stayed visible; a second `SET` while white was accepted.
- Read-only card inspection: `A:/SL/S2762_00.JPG` = 0 B (`2026-12-04 12:04:18`), no new DCIM export, all 6 originals intact, `A:/SL/Q7DIAG00.TXT` (`2026-12-04 12:05:10`):
  `Q7D1 10010107 0000140A 00000000 0000140A 00000000 00000002 00000001 10000001 00010003 00010002 0000010C 00000100 00616630 00616630`.
- **Reproduced live in Unicorn** on exact deployed `9ac4ccb` binary + 1.0.6 ROM + copied `_MG_2762.CR2`: IFD2 load advanced `S.ui.dev_prog` to 192 (3 `DEV` repaints matching `COUNTS=00010003`), starving `lab_preview`'s repaint (`128 < 192 + 64`) so `paint_lab()` never ran while `0xFFA1173C` programmed palette index `1` (DEV background ink) to pure white `(255, 255, 255)` and unlocked `SET` without verifying VRAM was painted.

### Q8.3b changes

- `runtime/sl_r78_30d.c`: `q7_check_body` checks `u->menu_dirty` on every poll (`if (progress >= u->dev_prog + 64u) { u->dev_prog = progress; u->menu_dirty = 1; } if (u->menu_dirty) repaint_panel(req);`); removes a dead `w[0..15] = 0` pre-clear in `q7_verify_relocate` to keep `r78.bin` at 7,724 B (`_image_end = 0x17FE2C`, `_bss_end = 0x17FFE8`, 24 B spare).
- `payload/q7/q7.h`, `ui.c`, `main.c`: adds `Q8_E_DISPLAY = 0x113` (`"PREVIEW DISPLAY FAILED"`) and `render_gen`/`painted_gen` handshake (`painted_gen` updates only on `r == PANEL_ROWS - 1u` after all 170 photo rows of `render_gen` paint); `lab_preview` repaints first, verifies `painted_gen == gen` before touching Canon's palette (else fails closed with `0x113` and leaves palette untouched), and `q7_menu_cmd` blocks `SET` unless `!rendering && render_gen != 0 && painted_gen == render_gen && selection == shown`; `lab_cancelled` passes `row & 63u` (no bogus DEV repaints during IFD2 load); `lab_job` resets `dev_prog = 0`, sets `menu_dirty = 1`, and repaints `DEV` before `develop_job`; `lab_preview` guards `svc->close` with `session_alive`; `paint_lab` uses non-overlapping control-strip columns (`+4`, `+54`, `+92`, `+123`, `+137`, `+206`).
- `payload/q7/test_develop.c`, `tools/q8_lab_check.py`, `tools/r78_check.py`: emulated 4bpp panel framebuffer (`g_fb`) in `test_develop.c`, `--block-paint` + `L12`/`L13` + `ALLOW_UNPAINTED_SET` mutant in `q8_lab_check.py`, and `lab_preview_session` (25th group) + 2 controls (`q8_lab_skips_dirty_repaint`, `q8_lab_allows_unpainted_set`) in `r78_check.py`.

### Offline verification & reproducible build (`[SRC]` `[RE]` `[EMU]` `[HOST]`)

Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, `arm-linux-gnueabi-gcc`, `qemu-arm 8.2.2`, Python 3.12.3, Unicorn 2.1.4, Capstone 5.0.7. ROM `item1_MAIN_FIRMWARE.bin` (`0eb3bf7f…88e3`), bootloader `30D_F87F0000_64K.bin` (`8b0ec62d…1080e`). Private CR2 copies kept outside Git (`IMG_8676`, `IMG_9013`, `_MG_2756`, `_MG_2758`, `_MG_2759`, `_MG_2762`).

| Artifact | Size | SHA-256 |
|---|---:|---|
| `AUTOEXEC.BIN` (`r78_q83b.bin`) | 7,724 B | `be060ca362351ffb1de7a75ef813ec64f3676bc3451fc06d90adb5f7f3028e22` |
| `SL/ENGINE.BIN` (`ENGINE_q83b.BIN`) | 80,696 B | `e35a04cdcb5985b3420ebf1e2d1303ad4750d264e930a66be88c0708ee5a7a46` |
| `boot/r78.elf` (`r78_q83b.elf`) | 16,084 B | `5aa4e8a0304e28e18f2af14393f3b4b8cc1fcdb30450273c992370b775764d91` |
| `Q83b_lab_fat16.img` | 67,108,864 B | `1da0cef9eaa0ac77d6d04086dd2246943ec395b981052a868cef85db09dd6b83` |

Staged outside Git (physical CF card `E:\` untouched, not flashed): `D:/SilverLantern_Qual_014cfbf/card/Q83b_lab_fat16.img` beside `r78_q83b.bin`, `r78_q83b.elf`, `ENGINE_q83b.BIN`, and `Q83b_lab_SHA256SUMS`.

| Check | Result |
|---|---|
| `payload/q7/build.sh` (×2 independent dirs `b1`, `b2`, plus ×2 inside `r78_check.py`) | Byte-identical across `AUTOEXEC.BIN`, `SL/ENGINE.BIN`, `engine.elf`, `engine.syms`, `pair.inc`, `boot/r78.bin`, `boot/r78.elf`, `boot/r78.syms`. Resident load + BSS **8,168 B / 8,192 B** (`_start 0x17E000`, `_image_end 0x17FE2C`, `_bss_start 0x17FE40`, `_bss_end 0x17FFE8`). Module image 79,728 B, memory 148,200 B, storage 148,216 B, 238 relocations. |
| `tools/r78_check.py` | **PASS 25 scenario groups, 55 controls rejected.** Reproduces `AUTOEXEC.BIN` `be060ca3…8e22`, `r78.elf` `5aa4e8a0…4d91`, `ENGINE.BIN` `e35a04cd…7a46`. New `lab_preview_session` proves middle-shot `101-2762`, `dev_prog == 0`, `paint_lab` VRAM rows 2..171 + non-overlapping captions, `0xFFA1173C` palette, `CMD_CLOCK_TICK` (`0x10000006`) survival, immediate `CMD_INFO` repaint, `CMD_DIAL_CW` `BRIDGE` + early `SET` refusal, `CMD_MENU` clean cancel/palette restore/0 heap leak, and blocked-repaint fail-closed `0x113` (`PREVIEW DISPLAY FAILED`). New controls `q8_lab_skips_dirty_repaint` and `q8_lab_allows_unpainted_set` rejected, plus all 53 existing controls (incl. Q7c clock tick, capture, half-shutter, shutdown, CF). Static worst frame **88 B** (`draw_panel_body`); dynamic peaks `sl_task` **1,012 B / 4,084 B** (3,072 B headroom), `ctrl_observer` **104 B**, `gui_draw` **224 B**. |
| `tools/q8_lab_check.py` (`IMG_8676.CR2`, `_MG_2762.CR2`, `--cr2-portrait _MG_2762.CR2`) | **PASS L1–L13, E1 (portrait Orient 8, Exif-first 4:2:2), D1–D3, A1; 8/8 mutants rejected** (adds `L12` blocked-paint `0x113` refusal, `L13` middle of 3 RAW+JPEG pairs + 0-byte `S2762_00.JPG` orphan recovery → `S2762_01.JPG` + `IMG_2760.JPG` + STD/GOLD/SUPERIA/Glitch distinct in `g_fb`, and `ALLOW_UNPAINTED_SET` mutant). qemu-arm wall clock: first preview 91 ms, switch avg 32 ms / max 68 ms. |
| `tools/q8_bend_check.py` (`IMG_8676.CR2`, `_MG_2758.CR2`) | **PASS; 3/3 mutants rejected** (`NO_CHROMA_BEND`, `NO_SYNC_BEND`, `NO_BEND_EXPORT`). Blurred export-vs-bent ΔE00 4.67 (`IMG_8676`) / 7.14 (`_MG_2758`); `_MG_2762` scene-threshold note recorded in R-94. |
| `tools/q8_color_check.py` (4 scenes: `IMG_8676`, `_MG_2756`, `_MG_2758`, `_MG_2759`) | **PASS C1–C6**; closest stock pair `STD\|PORT160` 3.48 mean ΔE00. |
| `tools/q7_photo_check.py` (`IMG_8676.CR2`, `IMG_9013.CR2`) | **PASS** all 15 modes + 11 Q7 controls + 13 Q7b runs; peak arena **685,576 B**, peak ARM stack **2,340 B / 4,084 B**, 16 previews worst luma diff 0.81, originals intact. |
| `tools/q7_rom_check.py` | **PASS `recorder_gate` + 6 scenarios, 6/6 resident mutants rejected.** |
| `tools/loader_contract_check.py` | **PASS LC1–LC8, 17/17 controls rejected** (7,724 B image, 250 D-cache lines cleaned, 2 I-cache invalidates). |
| `tools/autoload_card.py self-test` | **PASS 33/33 checks, 15/15 controls rejected.** |
| `tools/q7_card.py self-test` + `build` ×2 + `verify` | **self-test PASS: 35 checks, 5/5 controls rejected.** Two independent images from `b1`/`b2` byte-identical (`1da0cef9…6b83`); `verify` **35/35 PASS** on staged `Q83b_lab_fat16.img`. |
| `make -C engine test` (with `IMG_8676.CR2`) | **PASS 1,468 checks** (191 + 715 + 392 + 154 + 16, 0 failed); frozen photography files untouched. |

### Self-review (AGENTS.md 7-item checklist, M1 for Q8.3b physical re-test)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with open physical items labelled.** Root cause was proven from physical `Q7DIAG00.TXT` (`COUNTS=00010003`) + 1.0.6 ROM disassembly (`0xFFA1173C` → `0x89D4`) + Unicorn reproduction on the exact deployed `9ac4ccb` binary and copied `_MG_2762.CR2`. Physical palette appearance, timings, DCIM catalog discovery, and next-capture numbering remain to be verified on the 30D (R-87–R-95). |
| 2 | Addresses traced | **Pass.** No new firmware call or RAM address added; existing 39 resident + 36 module ROM words unchanged and `0xFFA1173C` chain documented in `RESEARCH.md` §4ak. |
| 3 | No related-model carry-over | **Pass.** 100% EOS 30D 1.0.6 ROM and 30D CR2 evidence. |
| 4 | Performance measured or labelled | **Pass.** All timings (91 ms first / 32 ms avg / 68 ms max) and stack/arena numbers are measured under qemu-arm / Unicorn and labelled as offline measurements; camera timings remain pending. |
| 5 | Reversibility and brick safety | **Pass.** 100% RAM-only `AUTOEXEC.BIN` + `A:/SL/ENGINE.BIN`; zero flash, bootflag, NVRAM, or MPU writes; physical CF card `E:\` and camera state untouched. Existing Q7c clock-tick, capture, half-shutter, shutdown, CF-protect, and read-only-originals guards preserved. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Real `ENGINE.BIN` on real 30D CR2s (`_MG_2762` incl.) under qemu-arm; real resident + module + Canon 1.0.6 ROM in Unicorn; 55 + 8 + 3 + 11 + 6 + 17 + 15 + 5 controls rejected, including direct controls for dirty-repaint starvation and unpainted-`SET` refusal. |
| 7 | Evidence tags and scope | **Pass.** Q8.3b carries `[SRC]` `[RE]` `[EMU]` `[HOST]` only; Q7c develop/VIEW LAST remain `[EXEC]` `[FEAT]` from operator report; no `[EXEC]`/`[FEAT]`/`[PHOTO]` claim for Q8.3b Develop Lab until verified on the 30D. Both release gates remain `WITHHELD`. |

## 2026-12-04 — Q8.3c Develop Lab preview quality (`platform/q83b-preview-quality`) `[SRC]` `[EMU]` `[HOST]`

Base commit: `2eabfa198d2e38e376d347e1cb8702af9117aae2` (deployed Q8.3b). Branch: `platform/q83b-preview-quality`. Paths owned: `payload/q7/lab.c`, `payload/q7/lab.h`, `payload/q7/README.md`, `tools/q8_preview_quality.py`, `tools/q8_quant_bench.c`, `docs/Q83_DEVELOP_LAB_30D.md`, `PROJECT_STATE.md`, `RESEARCH.md` (§4al), `RISK_REGISTER.md` (R-88 wording, R-96), `ROADMAP.md`, `VERIFICATION.md`. Research: `RESEARCH.md` §4al. Risk: R-96.

### Physical input (no new tag)

Ari confirmed on the EOS 30D that the Q8.3b Develop Lab preview works (`ENGINE.BIN` `e35a04cd…7a46`) and that its 4×4 ordered dither pattern is visibly distracting. This is an operator report on preview appearance only; it does not change the Develop Lab's recorded tags.

### Change

`payload/q7/lab.c` `dither_rows`: serpentine Floyd–Steinberg over the 576×170 panel nibbles, carry clamped ±16 per channel, picks more than 20 codes (per channel, `dist3` 2:4:3 metric) further than the pixel's own nearest entry refused. Error rows (3,468 B) share `q8_preview.spatial` via an anonymous union (`_Static_assert`). The render, palette build, YUV programming, `render_gen`/`painted_gen` repaint and `SET` gating, Canon palette restore, export and card interlocks are untouched. Test-only mutants: `Q8_MUTANT=BAYER_DITHER` (the Q8.3b code) and `ED_UNGUARDED`.

### Preview quality and cost (`tools/q8_preview_quality.py`, 7 CR2 copies × 14 stocks, ARM module under qemu-arm)

CR2s (copies, never in Git): `IMG_8676`, `IMG_9013` (`artifacts/fixtures/canonraw`), `_MG_2756`, `_MG_2758` (`card/pre-Q7c-9221c026`), `_MG_2761`, `_MG_2762`, `_MG_2763` (`card/q83-run1-ro`). Panel model: 2.5" 4:3, 240 rows over 38.1 mm, nibble 0.444 row wide, viewed at 30 cm (R-96).

| Measure | Q8.3c | Q8.3b Bayer (control build) | Gate |
|---|---:|---:|---|
| Q1 renders identical to control | 98/98 identical; 98/98 panels differ | — | all identical |
| Q2 grid4 mean / max (L*) | **0.041 / 0.105** | 3.024 / 4.144 | ≤ 0.5 / ≤ 1.0 |
| Q3 off-colour nibbles (‰ of flat) | **2.39** (0.72×) | 3.29 | ≤ 3.0 and ≤ 0.85× control |
| Q4 panel S-CIELAB ΔE mean (p95) | **2.585** (8.51), 0.80× | 3.218 (10.00) | ≤ 2.75 and ≤ 0.85× control |
| Q5 block ΔE00 72×42; mean ΔL* | **1.699; +0.055** | 1.947; +0.231 | ≤ 1.75; abs ≤ 0.5 |
| Q6 stock distinctness kept mean / p5 | **0.991 / 0.915** | 0.983 / 0.873 | ≥ 0.95 / ≥ 0.90 |
| Q7 `q8_preview_quantize` (best of 30, qemu) | **6.70 ms** (1.48×) | 4.54 ms | ≤ 15 ms, ≤ 2× control |
| Q7 lab first preview / switch avg / switch max (qemu wall) | 95 / 36 / 93 ms | 93 / 34 / 82 ms | switch avg ≤ 80 ms |
| Q8 `Q7_MEMORY` | 149,168 B (+968 B code) | 148,200 B | growth ≤ 2,048 B |

Camera time is an **estimate** (×34, as for Q8): about +0.07 s per stock switch from the quantiser (0.23 s vs 0.15 s). Negative controls: `BAYER_DITHER` **rejected** (fails Q2–Q6; grid4 3.02), `ED_UNGUARDED` **rejected** (fails Q3–Q5; 15.56 ‰). All seven source CR2s hash-identical after the run. Host-prototype sweep of the alternatives (no dither, Bayer ±8, anisotropic blue noise, FS variants, linear-light FS, clamp and guard): `RESEARCH.md` §4al.

### Offline verification & reproducible build

Toolchain: WSL Ubuntu 24.04, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`, `arm-linux-gnueabi-gcc`, qemu-arm 8.2.2, Python 3.12.3 (NumPy 1.26.4, SciPy 1.11.4), Unicorn 2.1.4. ROM `item1_MAIN_FIRMWARE.bin` (`0eb3bf7f…88e3`), bootloader `30D_F87F0000_64K.bin` (`8b0ec62d…1080e`).

| Artifact | Size | SHA-256 |
|---|---:|---|
| `AUTOEXEC.BIN` (`r78_q83c.bin`) | 7,724 B | `ef3a6884d8ec22fb702d2201892f5656392075ddc498155f18f5edbafe2b44c8` |
| `SL/ENGINE.BIN` (`ENGINE_q83c.BIN`) | 81,660 B | `404ffe8762fe21d25a65eff071b7c62e979565dc38e878e8cb52c3f9ba434114` |
| `boot/r78.elf` (`r78_q83c.elf`) | 16,084 B | `ff418a8fb96ce6fcdc9531bd4bec4386f090d770744cfe699be4969fe88b2662` |
| `Q83c_lab_fat16.img` | 67,108,864 B | `e5c23f66bcf944d07f2c1dadc413ca7fff9b30989e1548cfd4ccb2e26525c3b8` |

Staged outside Git (physical CF card and camera firmware untouched, nothing flashed): `D:/SilverLantern_Qual_014cfbf/card/Q83c_lab_fat16.img` beside `r78_q83c.bin`, `r78_q83c.elf`, `ENGINE_q83c.BIN` and `Q83c_lab_SHA256SUMS` (`sha256sum -c` OK). A/B review images (render, Q8.3b, Q8.3c at panel aspect) and the JSON report: `D:/SilverLantern_Qual_014cfbf/Q83/previews_q83c/`.

| Check | Result |
|---|---|
| `payload/q7/build.sh` ×2 (`b1`, `b2`) | Byte-identical `AUTOEXEC.BIN`, `SL/ENGINE.BIN`, `engine.elf`, `engine.syms`, `pair.inc`, `boot/r78.bin`, `boot/r78.elf`, `boot/r78.syms`. Module image 80,696 B, memory 149,168 B, storage 149,184 B, 237 relocations. Resident source unchanged (only the paired digest): load + BSS **8,168 B / 8,192 B**. |
| `tools/q8_preview_quality.py` | **PASS Q1–Q8; 2/2 controls rejected** (table above). |
| `tools/q8_lab_check.py` (`IMG_8676.CR2`, `_MG_2762.CR2`, `--cr2-portrait _MG_2762.CR2`) | **PASS L1–L13, E1, D1–D3, A1; 8/8 mutants rejected** (incl. `ALLOW_UNPAINTED_SET`, `NO_RESTORE`). A1 panel 4×4 ΔE00 0.44–4.27 (gate 7.5). qemu: first preview 93 ms, switch avg 35 / max 72 ms. |
| `tools/q8_bend_check.py` (`IMG_8676.CR2`, `_MG_2758.CR2`) | **PASS; 3/3 mutants rejected.** Export vs bent 4.47 (`IMG_8676`) / 7.14 (`_MG_2758`). |
| `tools/r78_check.py` | **PASS 25 scenario groups, 55 controls rejected**, incl. `lab_preview_session` (paint_lab VRAM, `0xFFA1173C`, early-`SET` refusal, `MENU` palette restore, blocked paint `0x113`). Reproduces `AUTOEXEC.BIN` `ef3a6884…44c8`, `r78.elf` `ff418a8f…2662`, `ENGINE.BIN` `404ffe87…4114`. `sl_task` peak 1,012 B / 4,084 B. |
| `tools/q7_rom_check.py` | **PASS** all interlock scenarios and every mutant control. |
| `tools/loader_contract_check.py` (built `boot/r78.bin`) | **PASS LC1–LC8, 17 controls rejected** (7,724 B image, 250 D-cache lines cleaned, 2 I-cache invalidates). |
| `tools/autoload_card.py self-test` | **PASS 33 checks, 15/15 controls rejected.** |
| `tools/q7_card.py self-test` + `build` ×2 + `verify` | **self-test PASS: 35 checks, 5/5 controls rejected.** `b1`/`b2` images byte-identical (`e5c23f66…c3b8`); `verify` **35/35 PASS** on the staged image. |
| Not rerun | `q8_color_check`, `q7_photo_check`, `make -C engine test`: the develop path, engine and colour pipeline are untouched (only the lab quantiser and the `q8_preview` union changed; renders proven identical by Q1). |

### Self-review (AGENTS.md checklist, M1 for the Q8.3c physical check)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, with the panel model labelled (R-96).** Overlay geometry and palette are 30D 1.0.6 RE (§4aa, §4ab, §4ak); 230k dots is `[DOC]`; LCD response and scaler are unmeasured. A full-colour layer and a resolution change were rejected for lack of 30D evidence (§4al). |
| 2 | Addresses traced | **Pass.** No new firmware call, address or ROM word. |
| 3 | No related-model carry-over | **Pass.** Only 30D CR2s and 30D ROM facts; the 5Dc-family YUV buffer layout was explicitly not used. |
| 4 | Performance measured or labelled | **Pass.** qemu-arm measurements; camera times are labelled ×34 estimates. |
| 5 | Reversibility and brick safety | **Pass.** RAM-only pair; no flash, bootflag, NVRAM or MPU writes; card writes unchanged; physical CF card and camera untouched. |
| 6 | Real behaviour and negative controls | **Pass at `[EMU]`/`[HOST]`.** Exact ARM `ENGINE.BIN` on genuine 30D CR2s; 2 new controls rejected plus 8 + 3 + 55 existing ones. |
| 7 | Evidence tags | **Pass.** Q8.3c carries `[SRC]` `[EMU]` `[HOST]` only. Remaining camera verification: `docs/Q83_DEVELOP_LAB_30D.md` Q1–Q5 (grid, specks, stock distinctness, `MS` timings, interlocks) plus the open Q8.3b steps (R-87–R-96). Release gates remain `WITHHELD`. |
## `.SLN` lossless multi-exposure container (2026-12-02) `[SRC]` `[HOST]`

Branch `photo/sln-container-01`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/sln-container-0f3a`, base `431e33a`. The assignment
authorized **experimental host photography development only**. Nothing was compiled into the
camera runtime, flashed or deployed. The photography freeze still matches its manifest (37/37
frozen files, `tools/arm_alpha_build.py check_freeze`), and `release/host/v0.1.0-alpha` and its
manifest were not touched.

Format and tools: `engine/experimental/sln/README.md`. Implementation:
`sln_format.c`, `sha256.c`, `sln_cli.c`; suite: `tests/test_sln.c` (389 checks with the four
genuine fixtures, 321 without them).

| Claim | How verified | Artifact |
|---|---|---|
| Complete original CR2 files survive packing and extraction byte-exactly | `./sln pack` of the four genuine EOS 30D fixtures, `./sln extract` each index, `cmp` against the originals, `sha256sum` equality: `69fbd7cb…c205` (8676), `a5ff1495…c57e` (9013), `faf0a01b…9609` (9955), `9bd8da31…20f9` (9963). 9955 agrees with the previously recorded fixture hash `faf0a01b…deda9c9609` | run log below; `tests/test_sln` genuine round-trip block |
| Capture metadata is preserved without recompression or effect | Metadata block carries original name/size/mtime and the `cr2_meta` fields (model, width, height, orientation, bit depth, compression, WB, crop, RAW slices). Test asserts `model=Canon EOS 30D`, `width=1798`, `height=2360`, `parsed=1`, `original_name=…` for every fixture; the CR2 payload still carries the complete original EXIF | `sln_format.c` `build_metadata`; suite metadata block |
| Each exposure is checksummed independently (payload and metadata) | SHA-256 over both blocks in the record header, repeated in the index. Negative controls: flipped payload byte, flipped metadata byte, flipped index digest, flipped trailer magic, flipped record magic/CRC, header magic/count, appended trailing byte, empty file, text file, 32-byte header — all `invalid`, never repaired | `tests/test_sln` malformed block |
| Indexed extraction is direct and independent of other records | With exposure 0's payload corrupted, `validate` is `invalid`, `extract 0` fails, but `extract 3` succeeds and is byte-exact; a bad index digest blocks extraction instead of falling through | `tests/test_sln` indexed block |
| Incremental streaming writes, bounded RAM | After each `write_add` the header is incomplete (`flags=0`, `count=0`) and the record is already on disk at `64 + 128 + meta + data`; `finalize` writes index, trailer, then the committed header. Peak RSS 2,784 KiB while packing/extracting 32,284,838 bytes of fixtures (asserted <24 MiB); 64 synthetic exposures also pass | suite incremental + RSS blocks |
| 2–64 exposures, with output removed on rejection | 2 accepted, 64 accepted; 1 rejected at finalize and 65 rejected at add; the output file is removed in both rejection paths | suite bounds block |
| Incomplete containers are recoverable | Externally truncated to 60 % (19,370,902 / 32,284,838 B): `validate` = incomplete (exit 1), 2 records recoverable; `recover` produced a complete container whose extractions `cmp` byte-exact against 8676 and 9013. Suite also covers: tear after two records, mid-payload (1 record, recovery refused), inside the first record header (0 recoverable), one trailer byte missing (4 recoverable), and a corrupt middle record inside a torn file (skips it, renumbers the rest, second recovered file equals original exposure 2). `recover` refuses to overwrite its source | run log below; suite interrupted block |
| Malformed inputs do not masquerade as recoverable | A structurally complete container with a missing/inconsistent index, record or payload is `invalid`; only an absent tail (torn write) is `incomplete`. Trailing garbage after the trailer is invalid | suite malformed/interrupted blocks |
| Memory safety | `make sanitize` (ASan + UBSan) 321 passed, 0 failed without fixtures. `-fno-sanitize=shift` covers only the pre-existing signed shift in `engine/src/cr2_meta.c`; the container code uses unsigned shifts | Makefile `sanitize` |
| Reproducible build | Two clean `make` + `make tests/test_sln` builds produce identical `sln` `6f4317ebdf529eb8a1ebfb1460d54f30bfdc5b086c231223aacdd7495923fdc0` (53,176 B) and `tests/test_sln` `69683d71a5c326d9872149021c79babdb96efc221294e59ef59c5d85c134ddc4` (82,440 B); gcc 13.3.0, Ubuntu 24.04 under WSL | build log |

External run (host, real files):

```
pack 4 fixtures 32,284,838 B -> 4 exposures, sha256 per record match the fixtures
extract 0..3 -> cmp with originals: BYTE_EXACT_ALL_FOUR
truncate 60 % -> state: incomplete, exposures: 2, validate exit 1
recover -> state: complete, exposures: 2, extract 0/1 cmp: RECOVERED_TWO_BYTE_EXACT
```

Suite: `389 passed, 0 failed` (`SL_TEST_CR2_DIR` = the four fixtures); `321 passed, 0 failed`
without fixtures; `make sanitize` 321/321.

### Self-review: `.SLN` container (M0-adjacent, host scope)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Not applicable.** Host container only; uses genuine 30D CR2 files as data. |
| 2 | Firmware addresses / registers | **Not applicable.** No firmware or register claim. |
| 3 | Related-model assumptions | **None.** No camera compatibility claim; format is model-agnostic and tested on 30D files. |
| 4 | Performance estimates | **Measured, not estimated:** peak RSS 2,784 KiB for 32.3 MB of CR2 data; no timing claim. |
| 5 | Reversibility / flashing | **Pass.** Host-only read/write of ordinary files; no camera, card, flash or bootflag access. |
| 6 | Real behaviour, not mocks | **Pass.** Real CLI, real CR2 fixtures, real truncated files and real corrupted bytes; the interrupted-write tests operate on actual file images. Negative controls accompany every positive claim. |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` only. No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim. |

**Not claimed:** camera-side `.SLN` packing, authenticated/encrypted containers, compression,
and full EXIF extraction into the sidecar. The container detects corruption but is not a
signature; the original CR2 payload remains the record of every capture field.

## Experimental subpixel registration (2026-12-02) `[SRC]` `[HOST]`

Branch `photo/subpixel-registration-02`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/subpixel-registration-02`, from `431e33a`.
New module `engine/experimental/registration/` (`sl_register.[ch]`, `test_register.c`,
`Makefile`, `README.md`). It does not modify `engine/src/align.c`, any other engine source or
the frozen photography surface. Design and API: `docs/SUBPIXEL_REGISTRATION.md`; results:
`engine/experimental/registration/README.md`.

**Pipeline.** Bounded integer power-of-two downsample to `max_dim` (default 640), 2x2 luma
pyramid, exposure-normalised SAD, exhaustive coarse search then per-level refinement,
three-point parabolic subpixel, level-0 motion tiles with a centroid-centred robust
rotation+translation fit, per-tile post-warp residual for local motion, and confidence/frame
acceptance. No floating point, no malloc, no file or stdio dependency in the estimator.

**Commands (WSL, `engine/experimental/registration/`).**

- `make test`: **87 passed, 0 failed**; with
  `SL_TEST_CR2_PAIR=IMG_8676.CR2,IMG_9013.CR2`: **92 passed, 0 failed**.
- `make bench`: 320x240 mean 5.6-6.2 ms, 640x480 mean 15.4-16.0 ms, 3504x2336 (scale 8)
  mean 14.8-18.9 ms.
- `make cross`: armv5te soft-float compile OK; worst stack frame 944 B
  (`sl_reg_estimate`), all others <= 448 B; 1 KiB gate passes.
- Freeze check: all **37** files in `docs/PHOTOGRAPHY_FREEZE.sha256` match (SHA-256,
  newline-normalised). New paths are `engine/experimental/` and
  `docs/SUBPIXEL_REGISTRATION.md`; no frozen file changed.

| Check | Result |
|---|---|
| Known translations (6, integer + subpixel) | max error **0.188 px**; rotation stays <= 0.001° |
| Known rotations 1.0°, -1.5°, 2.0° | max rotation error **0.021°**, centre translation **0.108 px**, all accepted |
| Exposure 1.4/+18, 0.65/-10, 1.8/0 | max error **0.219 px**, all accepted; strongest case confidence 605 |
| Noise sigma 4/8/14 | max error **0.137 px**; accepted through sigma 8; confidence falls with noise |
| Small moving subject (120x90, +24/+15) | global error **0.001 px**, 2/63 tiles moving, accepted |
| Large moving subject (320x260, +30/-18) | motion **317/1000**, rejected |
| Flat / clipped / unrelated | confidence **0**, all rejected (negative controls) |
| 3504x2336, shift (40,-32) | scale 8, error **0.000 px**, arena **332,032 B** |
| Bounded `max_dim=320` on 640x480 | scale 2, error **0.001 px**, arena **204,288 B** |
| Undersized arena / NULL plane / short stride | all refused with -1 |
| Peak working memory 320x240 / 640x480 | **204,288 B** / **818,688 B** (arena only) |
| Real 30D RAW pair, `IMG_8676` / `IMG_9013` (3522x2348) | decoded through the host path; confidence 0, residual **856/1000**, motion **1000/1000**, decisively rejected |

The four available 30D fixtures are not a handheld sequence (different scenes/orientations;
`IMG_9955` is a flat white frame), so no positive real-pair alignment is claimed. The real
decode path and its rejection path were exercised with the pair above. No `[PHOTO]` or
`[EXEC]` claim is made.

### Self-review: subpixel registration (experimental, M0-adjacent)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware assumptions backed by evidence | **Pass, scoped.** No hardware assumption: the input is a caller-provided 8-bit luma plane. The camera-side acquisition is explicitly out of scope. |
| 2 | Firmware identities/addresses traced | **Pass.** None used; no Canon address, register or service. |
| 3 | Related-model carry-over labelled | **Pass.** None. |
| 4 | Performance measured or labelled | **Pass on host; deferred on target.** Host times and arena are measured. DIGIC II wall time, cache behaviour and preview integration are unmeasured (R-69). The ARM result is a compile/stack check only. |
| 5 | Reversibility/flash safety | **Pass.** Read-only, allocation-free estimator; no flash, bootflag, NVRAM or card access. |
| 6 | Tests exercise real behaviour | **Pass.** Real estimator on generated images with known ground truth, plus negative controls (flat, clipped, unrelated, large motion, short arena). The real-RAW path is skipped for lack of a fixture and is recorded as such; synthetic generation is test scaffolding, not a mock of the estimator. |
| 7 | Evidence tag scope | **Pass.** `[SRC]` `[HOST]` only. No camera or deployment claim. |

**Verdict:** experimental host milestone accepted: working code, tests and measurements.
The module remains outside the alpha; no release gate, frozen file or camera state changes.

## Experimental multi-frame super-resolution (2026-12-02) `[SRC]` `[HOST]`

Branch `photo/superresolution-04`, from `431e33a`. New
`engine/experimental/superresolution/` (`sr.[ch]`, `sr_eval.[ch]`, `sr_cli.c`, `sr_test.c`,
`sr_bench.c`, `Makefile`, `README.md`, `RESULTS.md`). It is outside the frozen photography
manifest and is not linked into the ARM alpha. Details: `docs/SUPERRESOLUTION.md`.

**Scope.** Genuine multi-frame reconstruction from caller-supplied affine transforms and
confidence masks: linear-light shift-and-add over the union of measured samples, confidence and
`1/sigma^2` noise weighting, iterative back-projection through a sensor PSF, edge-preserving
regularisation, and bounded-memory two-axis tiling with a tile callback. Native, 1.5x and 2x are
supported; 3x is desktop-only, requires `allow_3x`, and is compiled out under
`SL_ENGINE_NO_HOST_IO`. Bicubic is only the sampling operator, not a final sharpening pass.

**Build and tests.** WSL2 Ubuntu 24.04, gcc 13.3.0, `-O2 -std=c99`, AMD Ryzen 7 7700X.
`make test` -> **45 passed, 0 failed**; no compiler warnings. A separate
`-fsanitize=address,undefined` build passes the suite and `sr_bench --quick` with no ASan/UBSan
diagnostic. Reproducible: two clean builds produce identical hashes:

```
13c30a95fccfc916a2a6e6168ceeb7ddc8a69979c819e83dcc98d43b1e0123b0  sr_test
8ab8159f0c03ec388c82e8b1e4c675eec3f85a56f1e1d799b5d2665de5514021  sr_bench
84336ef5ff6124d3a43abcf836e26e1eb4f4d96a257483a17664715fd20c5fc0  sr_cli
```

**Benchmark (`sr_bench`, 480x360 known reference, simulated sensor sampling, 8 frames except
3x's 18; linear-light bicubic of frame 0; metrics exclude an 8 px border).**

| scale | bicubic PSNR | SR PSNR | bicubic detail | SR detail | bicubic SSIM | SR SSIM | SR overshoot | SR time | SR peak working |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1x | 21.75 | **26.94** | 21.26 | **26.52** | 0.899 | **0.974** | 0.00% | 7.9 s | 1,058,256 B |
| 1.5x | 17.23 | **19.92** | 16.70 | **19.23** | 0.644 | **0.851** | 0.10% | 5.5 s | 752,976 B |
| 2x | 16.44 | **17.55** | 16.11 | **16.86** | 0.522 | **0.694** | 0.41% | 3.8 s | 558,528 B |
| 3x* | 16.01 | **16.52** | 15.98 | **16.06** | 0.406 | **0.523** | 0.46% | 7.4 s | 733,288 B |

`*` desktop-only experimental mode. 2x single-frame SR is 16.57 dB / detail 16.15, so the
multi-frame gain is not back-projection alone. 2x negative controls/ablations: identity claim
with true frames 15.35 dB vs 17.60 registered; corrupt frame without mask 15.68 dB vs 17.55
masked; one noisy frame with equal weights 16.94 dB / 2.79% overshoot vs noise-weighted 17.29 dB
/ 0.23%. In `sr_test`, identity capture with no subpixel diversity (no back-projection) is
15.645 dB vs bicubic 15.647, i.e. fusion invents no detail without data.

**Bounded memory and tiling.** Fixed 64x48 tiles and three frames: a 240x180 LR input
(480x360 output) and a 120x90 input (240x180 output) both peak at 332,152 B of internal working
memory while output bytes differ 4x. A 32x24 tiled run matches a single whole-image tile to
within 1 sRGB code. The output image, when assembled by `sl_sr_reconstruct_image()`, is excluded
from the working-set figure and reported separately.

**Reuse and freeze.** Uses `engine/src/image.[ch]`, `color.[ch]` for the linear-light bridge,
`tile.[ch]` (`sl_tile_height_for_ram`), and `raw_dev.[ch]` in `sr_cli --raw`. No frozen file was
edited; `tools/arm_alpha_build.py` `check_freeze()` reports **37/37 frozen photography files
match their recorded hashes**.

**Genuine sequences.** None is present in the repository (no `.CR2` or other multi-frame capture
sequence), so the measured results use simulated sampling from a synthetic reference. `sr_cli
recon` was exercised on real PPM frames, a transform file and a PGM confidence mask; those
inputs are synthetic too. R-70 records the residual.

### Self-review: experimental multi-frame super-resolution

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Not applicable.** No chip/register/timing claim; desktop/experimental path, 3x compiled out of embedded builds. |
| 2 | Firmware identities/addresses | **Not applicable.** None used. |
| 3 | Related-model compatibility | **Not applicable.** No camera compatibility claimed. |
| 4 | Processing performance | **Pass, scoped.** Measured on the recorded host with the recorded toolchain; explicitly not extrapolated to DIGIC II. |
| 5 | Install/flash reversibility | **Not applicable.** Nothing installed, flashed or written to a camera/card. |
| 6 | Real behaviour and negative controls | **Pass, scoped.** Real binaries, real PPM/PGM code paths, real tiling and real CLI; the CR2 branch compiles against the existing RAW primitive but no CR2 fixture was available to run. Sensor input is simulated and labelled. Controls: identity capture, wrong transforms, unmasked corrupt frame, equal noise weights. ASan/UBSan clean. |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` only; no `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

**Verdict.** The experimental host super-resolution path is implemented and host-verified. It
does not advance any camera, release or photographic claim. R-70 remains open.

## Storage-backed tile cache, experimental (2026-12-02, `photo/storage-backed-tiles-05`): `[SRC]` `[HOST]`, offline

`engine/experimental/scratch/` is a host-only, portable C99 tile cache over abstract storage
callbacks, with a resumable job layer. It does not run on the camera, does not use OS swap,
does not touch camera storage or flash, and is not part of the frozen `v0.1.0-alpha` release.
Scope, invariants and sizing: `engine/experimental/scratch/README.md`. Recorded run:
`engine/experimental/scratch/RESULTS.md`.

| Claim | How verified | Artifact |
|---|---|---|
| Bounded RAM window, bounded scratch files, forward-ordered writes, dirty-tile writeback and prefetching behave as specified | `make test`: 424 checks, 0 failed, including one write per tile, full content round-trip, RAM within budget, per-file cap, prefetch hit accounting, and the controls "plain load is not a prefetch hit" and "depth 0 issues nothing" | `test_scratch.c`, `RESULTS.md` |
| A job resumes after cancellation, a torn journal write, a damaged record and a damaged output tile; the tiled output equals the whole-image reference at clipped edges | same suite; resume points 7/20, 0/20, 19/20 and 5/20 respectively; reference PPM comparison | `sl_journal.c`, `RESULTS.md` |
| Storage exhaustion stops the job with a durable prefix and the job completes after capacity returns; scratch-slot exhaustion is reported as `SL_EBUSY` and recovers after a consumed tile is dropped | same suite; `SL_ENOSPC` after a partial prefix, exact-prefix resume, output matches | `sl_scratch.c`, `sl_store_sim.c` |
| Temp cleanup is scoped to one instance and preserves unrelated files and other instances | same suite; crash simulation, cleanup, one unrelated file and one other instance kept | `sl_scratch.c` |
| Original images are never modified | source PPM CRC compared before and after every job, and at the end | `test_scratch.c` |
| The code is portable C99 and compiles for the ARM target | `make cross`: `armv5te` soft-float compile of cache + journal OK | `RESULTS.md` |
| The tests have teeth | `make controls`: 3/3 mutations rejected (wrong tile offset, dirty data dropped, output CRC not checked) | `controls.py` |
| Reproducible build | `test_scratch` sha256 `80da4880...ebf7` and `bench_scratch` sha256 `92afb6b3...799a` from two clean gcc 13.3.0 builds | `RESULTS.md` |

Benchmark: 8.19 MP, 512x512 tiles, RAM 3.5-32 MB, storage modelled at 2-7 MB/s. Counted
traffic and modelled totals are in `RESULTS.md`; the storage rate is a model and the compute
time is a host measurement, so no camera throughput claim is implied.

### Self-review: storage-backed tile cache (host milestone)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Pass, scoped.** None claimed; no camera address, peripheral or media is touched |
| 2 | Address/function provenance | **Not applicable.** No firmware symbols or addresses |
| 3 | Related-model assumptions | **Not applicable** |
| 4 | Performance | **Pass as a model.** Compute measured on the host; I/O modelled from counted bytes at 2-7 MB/s and labelled; camera CF behaviour is R-64 |
| 5 | Reversibility | **Pass.** Host files only under the caller's directory; cleanup removes only `slc<instance>_*`/`slj<instance>_*`; no flash, bootflag or persistent camera state |
| 6 | Real behaviour and negative controls | **Pass.** Real files, real RAM, real cache code; the simulated device is confined to tests; 3/3 mutations rejected. The device model is recorded as a model |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` only; no `[EMU]`/`[EXEC]`/`[FEAT]`/`[PHOTO]` claim |

Not an M0-M4 milestone: no loader, firmware, flash or hardware step. Residuals: R-64, R-65.

## Experimental 16-bit TIFF and linear DNG export (2026-12-02, `photo/hidpi-export-16bit`): `[SRC]` `[HOST]`, offline

`desktop/native/hidpi_dev.c` and `desktop/native/hidpi_writer.c` are a desktop output path, outside
the frozen photography surface. They reconstruct Q16 linear samples directly from the engine's
streaming CR2 decoder (bilinear RGGB, black/white levels, as-shot WB, identity CCM) and write either
a 16-bit sRGB TIFF with an embedded ICC profile or a 16-bit linear DNG with DNG colour, white-balance
and EXIF metadata. No `engine/src` file was edited; `check_freeze()` reports **37/37 frozen
photography files match their recorded hashes**. Design and limitations:
`docs/HIGH_PRECISION_EXPORT.md`.

| Claim | How verified | Artifact |
|---|---|---|
| Genuine 16-bit data, not an 8-bit expansion | Interior samples divisible by 257: **0.427%** (uniform 0.389%; an 8-bit expansion would be 100%); 5,640 distinct TIFF values and 2,186 distinct DNG values on the 8.49 MP fixture | `test_hidpi.py` (`test_numerical_accuracy_against_engine_8bit`) |
| The 16-bit reconstruction matches the frozen engine's developer | Single exposure, 16-bit sRGB TIFF rounded to 8 bits vs the engine's 8-bit TIFF: max **1** level, mean **0.0675**, **93.25%** exact; the residual is the engine's 12-bit sRGB table index | same |
| The linear DNG and the 16-bit TIFF carry the same data through their metadata | Apply the DNG's `AsShotNeutral` to its linear samples, then sRGB-encode: max **2.965/65535**, mean **0.407**, p99 **1.457**, 0.33% of 25,459,311 unclipped samples differ by more than 2 | `test_dng_and_tiff_agree_through_the_metadata` |
| Colour-space, white-balance and exposure metadata are present and readable | Embedded ICC parses and builds an sRGB transform (Pillow `ImageCms`); XMP `700`; DNG `ColorMatrix1`, `CalibrationIlluminant1` D65, `AsShotNeutral`, `BaselineExposure`, `WhiteLevel` 65535; EXIF `1/125`, f/8, ISO 200 and capture time in both files (exifread); dcraw 9.28 parses the DNG as Canon EOS 30D, 3596x2360, 3 colours | `test_tiff16_and_dng_structure_and_metadata`, `test_dng_is_parsed_by_dcraw` |
| Single-exposure export is bounded-memory and streaming | 0.42 s, **2,956 KiB** peak RSS (`/usr/bin/time`) for 3,596x2,360x16-bit; `linear_frame` 0; 129,456 B of row buffers | `test_memory_report_and_streaming` |
| Multi-exposure blend is bounded by one linear frame | 2 exposures: 0.85 s, **102,276 KiB** peak; `linear_frame` **101,838,720 B** = 3 x 3596 x 2360 x 4 | same |
| Outputs are deterministic and sources are read-only | Two independent exports are byte-identical for both formats; the CR2 SHA-256 is unchanged | `test_deterministic_and_source_read_only` |
| Unsafe/unsupported requests are refused | `jpeg` format, output aliasing the source, non-CR2 input and 9 CR2 exposures all raise; no output or `.part` file remains | `test_refuses_unsafe_or_unsupported_requests` |
| Host arithmetic and writer layout are correct, with negative controls | `test_hidpi`: hand-computed constant RAW value, >256 distinct levels, WB/sRGB order, TIFF/DNG header/strip layout, and the "too many rows", "short file", "zero width" and `NULL` controls | `desktop/native/test_hidpi.c` |
| Existing desktop behaviour is not regressed | Full desktop suite: **39 tests, 0 failures** (including the frozen-file hash test and the registered export paths) under WSL Ubuntu 24.04 | `desktop/tests/` |
| Reproducible build | `darkroom_bridge` SHA-256 `bcaffb0fa92392acf6a7acc3d248df07fb549037114baa2d81cad1d05cf860d7` from two clean gcc 13.3.0 builds with `SL_DARKROOM_BUILD=/tmp/slbuild`; byte-identical | build log |

### Self-review: experimental 16-bit export

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Not applicable.** No camera hardware, register or timing claim; host export only. |
| 2 | Firmware identities/addresses | **Not applicable.** None used. |
| 3 | Related-model compatibility | **Not applicable.** No camera compatibility claimed; the DNG's colour matrix is explicitly the engine's identity-CCM sRGB assumption, not a 30D calibration. |
| 4 | Processing performance | **Pass, scoped.** Host wall time and peak RSS measured on the recorded machine and toolchain; not extrapolated to DIGIC II. |
| 5 | Install/flash reversibility | **Not applicable.** Writes only the requested desktop output under `<out>.part` + rename; original CR2 files are opened read-only; no flash, bootflag or card state. |
| 6 | Real behaviour and negative controls | **Pass.** Real CR2 fixture, real 16-bit files, independent readers (`tifffile`, `exifread`, Pillow `ImageCms`, `dcraw`) and the frozen engine's own 8-bit output as a reference; negative controls include the 8-bit-expansion signature, too-many-rows, short-file and zero-width writer cases, and all unsafe-request refusals. |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` only; no `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

**Verdict.** The experimental 16-bit TIFF / linear DNG export is implemented and host-verified.
It does not advance any camera, release or photographic claim. Residuals: R-67, R-68.

## Experimental film look engine (2026-12-02, `photo/experimental-film-9d31`): `[SRC]` `[HOST]`, offline

`engine/experimental/film/` extends the frozen film pipeline through a separate module:
log-domain film curve with a C1 shoulder, exposure-dependent grain, adjustable halation,
two-scale bloom, shadow/highlight colour tints, a deterministic tile-consistent renderer, and
a host `.cube` 3D LUT importer for the existing `sl_lut3d_t` engine. `engine/src/film.c`,
`grain.c`, `profile_io.c` and all 13 profiles are unchanged. Design and reproduction:
`docs/EXPERIMENTAL_FILM.md`, `engine/experimental/film/README.md`.

| Claim | How verified | Artifact |
|---|---|---|
| Tones/colour/grain/halation/bloom are adjustable and deterministic | `make test`: 143 checks, 0 failed; same seed identical, different seed differs (control) | `test_fx.c` |
| Rendering is tile-boundary consistent | one image rendered whole and through 8 grids (incl. 1x1, 61x1, 1x47) is byte-identical; a halo test proves glow crosses a tile boundary; out-of-range rects rejected | `test_fx.c` |
| Grain is exposure-dependent | shadow/midtone/highlight residual sigma strictly ordered; intensity and shadow-boost monotonicity; coarser size raises neighbour correlation; zero intensity is a byte-identical no-op | `test_fx.c` |
| Highlight rolloff is film-like | tone LUT monotone; soft shoulder lowers display white without crushing it and compresses the top decade more than a hard shoulder; toe lifts black; contrast steepens midtones and deepens the toe; +1 stop lifts the midtone, not black | `test_fx.c` |
| Halation/bloom/veil are colour-correct and thresholded | halation red > green >= blue and crosses tiles; larger radius spreads further; bloom near-neutral across channels; veil wider than tight bloom; sub-threshold frames unchanged (control) | `test_fx.c` |
| Shadow/highlight tints act on their own ranges | tints move the expected channels, neutral tints are byte-identical, shadow tint affects shadows relatively more, highlight tint leaves deep shadows alone; `is_bw` collapses to R=G=B | `test_fx.c` |
| All 13 frozen profiles still load and render | every `.film` file maps, renders and is tile-consistent; each differs from the neutral render; freeze gate 37/37 | `test_fx.c`, `arm_alpha_build.check_freeze()` |
| `.cube` importer is compatible with the LUT engine | identity cube matches `sl_lut3d_identity` byte for byte (n=4); channel-swap cube proves red-fastest transposition; identity round-trips through `sl_lut3d_apply_image`; 12 malformed/unsupported inputs rejected; file load incl. truncated file; cross-check against the film-lab tool's 17^3/33^3 Portra 400 `.cube` gives identical SL3D headers/sizes with 1 and 8 bytes differing by 1 LSB | `test_fx.c`, `sl_cube.c` |
| Whole/tiled equality holds at production sizes | `bench_fx`: 320x240, 640x480 and 1000x1500 whole-image renders are byte-identical to 64x64 tiles | `bench_fx` |
| Reproducible build and ARM portability | two clean gcc 13.3.0 builds hash-identical (`test_fx d0b2c9de...1bf9`, `slfx 9cf7c671...017e`, `bench_fx 44bb1a1e...e847`); `make cross` compiles the core for armv5te soft-float, max stack frame 472 B; `make asan` (ASan + UBSan) clean | `Makefile`, this file |
| Comparison sheets use genuine photographs | 3 sheets x 15 panels rendered from real EOS 30D CR2 fixtures (dcraw decode, linear-light downsample); no synthetic or AI imagery | `tools/film_comparison_sheet.py`, `artifacts/validation/output/experimental_film/` (gitignored) |

Benchmark (host, x86-64 WSL, gcc 13.3.0): 320x240 35.3 ms, 640x480 98.0 ms,
1000x1500 419.9 ms whole-image; 64x64 tiled 101.8/370.2/1691.3 ms. Tiled is slower because
each tile recomputes a 36-px halo. Times vary with host load. Not a DIGIC II measurement.

**Decode finding (out of scope, frozen).** While validating the sheets, the frozen host
develop path (`engine/src/raw_dev.c` via `sl_raw_develop_file`) produced a 2x2 tiled image for
the two-component EOS 30D CR2 fixtures, while the camera preview JPEG and dcraw both show the
correct single 3596x2360 frame (dcraw active area 3522x2348). The develop sources are frozen,
so the sheets decode with dcraw; recorded as R-72.

### Self-review: experimental film look engine (host milestone)

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Not applicable.** No chip/register/timing claim; desktop-only path, ARM build is a compile/stack sanity check |
| 2 | Firmware identities/addresses | **Not applicable.** None used |
| 3 | Related-model compatibility | **Not applicable.** No camera compatibility claimed; CR2 fixtures are identified as EOS 30D by metadata |
| 4 | Processing performance | **Pass, scoped.** Measured on the recorded host and toolchain; explicitly not extrapolated to DIGIC II |
| 5 | Install/flash reversibility | **Not applicable.** Nothing installed, flashed or written to a camera or card |
| 6 | Real behaviour and negative controls | **Pass, scoped.** Real binaries, real PPM/CR2 files, the real frozen LUT engine, 13 real profiles; each positive test has a control (different seed, zero effect, neutral tint, sub-threshold frame, malformed cube, out-of-range rect). Grain statistics are measured on synthetic patches and labelled as such |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` only; no `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]` |

**Verdict.** The experimental film look engine is implemented and host-verified. It does not
advance any camera, release or photographic claim. R-72 and R-73 remain open.

## Experimental HDR reconstruction (2026-12-02, `photo/hdr-reconstruction-7c3a`): `[SRC]` `[HOST]`, offline

Isolated worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/hdr-reconstruction-7c3a`,
branch `photo/hdr-reconstruction-7c3a`, from `5c81b25`. New
`engine/experimental/hdr/` (`sl_hdr.[ch]`, `test_hdr.c`, `bench_hdr.c`, `Makefile`,
`README.md`, `RESULTS.md`). It is outside the frozen photography manifest, is not
linked into the ARM alpha, and modifies no frozen file. Design and self-review:
`docs/HDR_RECONSTRUCTION.md`.

**Scope.** Reconstruction from 2–64 bracketed 16-bit RAW exposures: black/white
normalisation, division by the frame's linear relative exposure, saturation-aware
weighting, shadow reliability, read/shot-noise inverse-variance weighting, a
single-best-exposed reference radiance with radiance-deviation deghosting, and
registration moving-tile rejection. Transforms and confidence come from
`sl_reg_result`/`sl_reg_tile_info`; the module does not re-estimate registration.
Tiling is two-axis and pointwise; high-precision double radiance and optional
adjustable-tone-mapped 16-bit display callbacks are delivered per tile. Camera policy
is 8 exposures (desktop 64), asserted against `sl_seq_policy.h`.

**Commands (WSL, `engine/experimental/hdr/`).**

- `make test`: **528 passed, 0 failed**.
- `make asan`: **528 passed, 0 failed**, no leaks.
- `make bench`: 640x480 synthetic reference, 64x32 tiles; 2/4/8/16/64-frame log2
  RMSE 1.5671/0.0088/0.0022/0.0012/0.0006, peak working set 227,744 B for every
  bracket. Deghost ablation at 8 frames: 0.00541 -> 0.00016 (32.9x). 64x32 vs
  128x64 tiles bit-identical. `RESULTS.md` is the generated report.
- Freeze check: all **37** files in `docs/PHOTOGRAPHY_FREEZE.sha256` match
  (`sha256sum -c`).

| Check | Result |
|---|---|
| Known HDR reference | Step wedge 0.002–32; every band mean within 4%; log2 RMSE < 0.05 |
| Exposure normalisation | Correct relative exposures vs all-1 control: >4x lower error |
| Saturation weighting | Zero at white and a ramp below it; disabled control restores clipped weight |
| Shadow/noise weighting | Near-black weight <0.2 of a midtone; exposure-squared noise scaling; both disabled controls |
| Subpixel alignment | Known shifts: aligned log2 error <0.5x identity control |
| Registration interface | Real `sl_reg_estimate()` recovers known shifts within 0.5 px, accepts, feeds `sl_hdr_frame_from_registration()` and improves fusion |
| Deghosting | Moving-patch MAE 0.00541 -> 0.00016 at 8 frames; rejected count non-zero |
| Registration motion tiles | Moving `sl_reg_tile_info` tiles alone cut ghost MAE >2x |
| Tiling / bands | 96x72, 13x7 and 1x1 tiles and two 36-row bands are bit-identical |
| Bounded memory | 2 and 64 frames at 32x24 tiles both peak at 85,984 B; auto plan honours 32 KiB |
| Output precision | Double radiance and 16-bit display callbacks both exceed 8-bit precision |
| Frame policy | Camera 8 accepted / 9 refused; desktop 64 accepted; 1 and 65 refused |
| Error paths | Callback abort, source I/O failure, NULL args, bad region/RAW/gamma/confidence, no usable frames |
| Camera evidence | **None.** Synthetic 12-bit RAW brackets only. |

### Self-review: experimental HDR reconstruction

| # | Check | Result |
|---|---|---|
| 1 | 30D hardware evidence | **Not applicable.** No chip, register, timing or camera-path claim; host double/libm implementation |
| 2 | Firmware identities/addresses | **Not applicable.** None used |
| 3 | Related-model compatibility | **Not applicable.** No camera compatibility claimed |
| 4 | Processing performance | **Pass, scoped.** Measured on the recorded host/toolchain; not extrapolated to DIGIC II. No fixed-point/ARM path exists |
| 5 | Install/flash reversibility | **Not applicable.** Nothing installed, flashed, written to a camera/card or deployed |
| 6 | Real behaviour and negative controls | **Pass, scoped.** Real module, real `sl_reg_estimate`, real tiling and callbacks; synthetic sensor input is labelled. Controls cover exposure, saturation, shadow/noise, alignment, deghosting, motion tiles, tiling/bands, memory, precision and errors; ASan/UBSan clean |
| 7 | Evidence scope | **Pass.** `[SRC]` `[HOST]` only; no `[EMU]`/`[EXEC]`/`[FEAT]`/`[PHOTO]` or deployment |

**Verdict.** The experimental host HDR reconstruction is implemented and host-verified.
It does not advance any camera, release or photographic claim. R-74 remains open. The
eight-exposure camera development policy and the frozen alpha are unchanged.

## Optional Vulkan SR backend (2026-12-02, `photo/sr-vulkan-5c81b25`): `[SRC]` `[HOST]`

Branch `photo/sr-vulkan-5c81b25`, from `5c81b25`, isolated worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/sr-vulkan-5c81b25`. New
`engine/experimental/superresolution/gpu/vulkan/` and a portable tile hook in
`sr.[ch]`; the Makefile keeps the CPU-only default. The backend is outside the
frozen photography surface and is not linked into the ARM alpha or any embedded
build. Measured results and host description: `gpu/vulkan/RESULTS_GPU.md`;
design/build/refusal notes: `gpu/vulkan/README.md`.

**Scope.** Optional Vulkan compute for the expensive reconstruction stages of
the experimental desktop SR engine: stage-A non-uniform splat, stage-B residual
sampling, back-projection/update and the edge-preserving regulariser. Frame
extraction, noise estimation, sRGB encoding and the streaming-reader/tile
contract remain in `sr.c`. Device-specific code (instance, buffers, descriptors,
pipelines, staging) is confined to `gpu/vulkan/`; no Vulkan type appears in the
embedded engine. CPU is the default and the portable fallback.

**Supported and refused.** Runtime capability checks require a compute queue,
`maxStorageBufferRange >= 8 MiB` and sufficient compute workgroup limits. No
loader, no ICD, no compute queue, a missing device index, a failed allocation or
a failed pipeline refuses with a reason in `sl_sr_stats.backend_reason`; the CPU
path completes the reconstruction. A failed GPU tile falls back to the CPU for
that and the remaining tiles. `VK_EXT_*` features are not required.

**Build and tests.** Linux/WSL2 Ubuntu 24.04, gcc 13.3.0; Windows tools cross-
built with `x86_64-w64-mingw32-gcc` (GCC) 13-win32, `-O2 -std=c99`; shaders
`glslangValidator` 15.1.0, `--target-env vulkan1.1`; Vulkan-Headers 1.3.275
vendored (Apache-2.0).

| Check | Result |
|---|---|
| CPU regression suite (`make test`) | **61 passed, 0 failed**, no warnings |
| Vulkan built Linux suite (`make test-vk`, no ICD) | `sr_test_vk` **61/61**; `sr_vk_test` **17/17**, refused with a reason and the CPU image was byte-identical |
| Vulkan built Linux suite, Mesa lavapipe | `sr_vk_test` **17/17**, max 1 sRGB code, 95.74 dB |
| ASan/UBSan `sr_vk_test` on lavapipe | **17/17**, no diagnostic |
| Native RTX 4060 (`sr_vk_test.exe --require-gpu --gpu 0`) | **17/17**, max 1 code, 90.96 dB; stage A max 0; masked max 1 |
| Native Radeon iGPU (`--require-gpu --gpu 1`) | **17/17**, max 1 code, 89.71 dB; stage A max 1; masked max 1 |
| Impossible device (`gpu_index = 9999`) | refused, reason recorded, CPU result byte-identical |
| Frozen photography gate | `python3 tools/arm_alpha_build.py`: **37/37 frozen files match** |
| Reproducible Linux build | two clean builds byte-identical (hashes below) |
| Reproducible Windows build | two clean builds byte-identical with `-Wl,--no-insert-timestamp` (hashes below) |

Reproducible artifacts (Linux, final source):

```
8083f1117cb8775ce787257fcd7200e1100b0505f800277493d949b718900a0f  sr_test
c1eff0875f28199b405ea3b03733908400a6a374dde9bc0a83c7877d27b1e0b6  sr_test_vk
bd225d78b779bad0b592c4559336493f32755016140e3dad120bd4d40a41aafd  sr_vk_test
28e759350dde349af5d80246524467b1fc3e2c29077c060a3df37e30c6096717  gpu/vulkan/spirv/sr_bp_accum_spv.h
f8d7304ba98a02653872b5022b72997c8ccfaf3113e0ed304ba7b359a0ad03c8  gpu/vulkan/spirv/sr_bp_residual_spv.h
60394d3b666c5ad6cf92d96f88358751be79da259a865674376a76c465f59830  gpu/vulkan/spirv/sr_regularize_spv.h
df39a26af9ff7ac54baf8372ecb053e05a727ea6568f82acc41946639b74d57c  gpu/vulkan/spirv/sr_stage_a_spv.h
```

Windows native tools (mingw 13-win32, final source):

```
1b98ed8efa12b2b35fd3df1d757164b9960de434a51a9908d9da14242a2cd5d0  sr_gpu_bench.exe
8938b983786277cfda2c60c9c410ad94306987d387f8a577d064260250c8c470  sr_vk_test.exe
d88a9a2095c2f4191dee74c1105fd0c139bb9142b4ffaa6ab0b79e3518abc6b1  sr_test_vk.exe
```

**Measured throughput.** Median of 5 complete `sl_sr_reconstruct()` calls on the
recorded Windows host, with the CPU baseline compiled by the same mingw
toolchain so CPU and GPU rows are like-for-like, same inputs and tile plan. No number is
modelled or extrapolated. 480x360 reference, 8 frames (3x uses 18), 5
iterations, engine 192x96 tile plan. Full table and VRAM/transfer/memory detail
in `gpu/vulkan/RESULTS_GPU.md`.

| scale | CPU s | RTX 4060 s | RTX speedup | Radeon iGPU s | Radeon speedup | max diff RTX/Radeon | agreement PSNR RTX/Radeon |
|---|---:|---:|---:|---:|---:|---:|---:|
| 1x | 2.617 | 0.022 | 119.55x | 0.075 | 34.75x | 1 / 1 | 83.18 / 82.70 dB |
| 1.5x | 1.477 | 0.017 | 87.87x | 0.063 | 23.59x | 2 / 2 | 83.46 / 83.32 dB |
| 2x | 1.064 | 0.011 | 100.05x | 0.039 | 27.19x | 4 / 5 | 80.67 / 81.35 dB |
| 3x* | 1.908 | 0.013 | 151.69x | 0.064 | 29.93x | 1 / 1 | 81.46 / 81.37 dB |

For 2x, peak backend Vulkan allocation was 3.4 MiB, transfer 10.6 MiB (10.3% of
wall on the RTX 4060, 3.0% on the Radeon iGPU), and both GPUs matched the CPU
quality at the reported precision (PSNR 17.55 dB, detail 16.86 dB, SSIM 0.6937).
Stage-A-only (`--iterations 0`) measured 5.26x on the RTX 4060 and 2.86x on the
Radeon iGPU; the full run is 100.05x/27.19x, so the accelerated back-projection
and regularisation, not the cheap extraction, carry the gain.

**Tile-plan correction.** `sr_choose_tiles()` had applied
`sl_tile_height_for_ram()` as a second cap although that helper already divides
by row width, producing 192x5 tiles for the 480x360 2x case. The experimental
planner now uses its own `sr_estimate_tile_bytes()`. Same CPU 2x run: 4.287 s
before, 1.064 s after. The shared engine helper and the frozen surface were not
changed.

### Self-review: optional Vulkan SR backend

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions supported by evidence | **Pass, scoped to GPUs.** The two target GPUs were enumerated and exercised natively (RTX 4060, Radeon iGPU). Capability checks and refusal are runtime facts, not family resemblance. No DIGIC II/chip claim. |
| 2 | Firmware identities/addresses traced | **Not applicable.** No firmware, register or address work. |
| 3 | Related-model compatibility labelled | **Not applicable to cameras.** GPU results are from the actual named devices; no other GPU model is assumed. The CPU path is unchanged in its numerical contract. |
| 4 | Performance backed by measurement | **Pass.** Wall times, VRAM, transfer bytes/time and agreement are measured on the recorded host and toolchains; only `[HOST]` is claimed. No camera extrapolation. |
| 5 | Install/flash reversibility | **Not applicable.** Nothing is installed on a camera or written to flash/card. The loader and ICDs are the host's existing Vulkan runtime. |
| 6 | Real behaviour and negative controls | **Pass.** Real Vulkan devices and the real loader; CPU-vs-GPU images compared on identical inputs; confidence-masked case; no-ICD and impossible-device controls both refuse with the CPU result byte-identical; ASan/UBSan clean. Not a mock. |
| 7 | Evidence tag matches evidence | **Pass.** `[SRC]` `[HOST]` only. No `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

**Verdict.** The optional Vulkan backend is implemented, host-verified on both
target GPUs, refuses unsupported configurations without breaking the CPU path,
and its measured speedups, VRAM, transfer cost and numerical agreement are
recorded. R-75 records the residual host-only/driver-scope risk. No camera,
release or deployment claim advances.

## Desktop photography integration (2026-12-02, `integration/desktop-photography-10`)

Branch `integration/desktop-photography-10` from `5c81b25`; merges `b732054`, `90898a8`,
`614cabc`, `25cfa66`, `c55732b`, `902e45f` and cherry-picks `7a5cce6` (`-x`). Tags:
`[SRC]` `[HOST]`. Host: WSL2 Ubuntu 24.04 (16 CPUs), gcc 13.3.0, dcraw 9.28, Python 3.12
venv with tifffile/numpy/exifread. Design and contract: `docs/DESKTOP_PIPELINE.md`.

### What changed

| Area | Change |
|---|---|
| CR2 reconstruction (R-72) | `desktop/native/cr2_frame.c`: slice-table placement, SensorInfo active-area crop (CFA-aligned, 3504x2334 at 84,20), optional calibration (exact black re-reference, defect repair). Used by `cache`, `preview` proxies, `develop`, `develop16` and `seq_run`. Cache names `sl-cache-v2`, journals `sl-seq-v2`. |
| Exposure policy | Desktop CR2 development 1..64 (`policy_check`, `seq_run`, `desktop_outputs()`); camera policy unchanged (`sl_seq_policy`), applied by `--camera-policy 1`. CR2 sequences may use denoise/super-resolution on the desktop. |
| LUT | `sl_cube_parse_float` (full-precision `.cube`, declared colour spaces must be sRGB), `sl_lutf` (float tetrahedral, engine tetrahedra). `--lut` in `preview`, `develop`, sequences (before film) and `develop16` TIFF16 (refused for DNG). |
| Calibration | `desktop/darkroom/calibration.py` turns a `tools/sensor_calibration` profile into `--cal-black`/`--cal-defects`; part of the cache name and journal identity. |
| UI/model | Output "Develop on the desktop (1-64)" or optional SLN export; legacy `"camera"` sidecars load as desktop development; LUT and calibration choosers. |
| Risk IDs | R-67 ×5 and R-68 ×2 renumbered to R-69–R-75 (table in `RISK_REGISTER.md`); the split register table rebuilt contiguous. |

### Results

| Suite | Result |
|---|---|
| `engine/experimental/sequence` (camera policy) | 431 passed, 0 failed |
| `engine/experimental/film` (`make test`, `make asan`) | 156 passed, 0 failed (13 new: float LUT, cube colour spaces) |
| `engine/experimental/hdr` | 528 passed, 0 failed |
| `engine/experimental/superresolution` | 61 passed, 0 failed |
| `desktop/native` (`test_sequence`, `test_hidpi`, `test_cr2_frame` with `SL_TEST_CR2_DIR`) | 20 passed; hidpi all checks passed; 68 passed, 0 failed |
| `desktop/tests` (`SL_TEST_CR2` = IMG_8676) | 57 tests OK (198.8 s), including `CalibrationTests` and the genuine-CR2 preview/final, 16-bit and sequence tests |
| `tools/sensor_calibration/tests` (`SL_CALIB_DATASET` = the four fixtures) | 22 tests OK |
| Film Lab skill tests (pytest) | 26 passed: 24 in WSL, plus the 2 tests that call WSL from Windows (C-engine cross-verification, end to end) run from Windows Python |
| Photography freeze (`sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256`) | 37/37 |

These are the counts at the desktop-photography checkpoint. The later HDR/film integration
section at the top records the current counts (785 HDR core, 489 film, 109 native bridge,
70 desktop tests).

**Reproducible build.** The bridge built twice into fresh `SL_DARKROOM_BUILD` directories gives
the same binary, SHA-256 `3c14216a65f0e732df2a8dcf39ce009df876be0f0fc286a051647a049d796fcf`
(gcc 13.3.0, Ubuntu 13.3.0-6ubuntu2~24.04.1, WSL Ubuntu 24.04, Python 3.12.3). `test_cr2_frame`
rebuilt twice: `7b0aa1e3…c2b6` both times. Film Lab `.cube` headers declare `sRGB`, which the
bridge accepts; its `Linear sRGB` space is refused by `sl_cube_parse_float`, as the contract
requires.

**CR2 reconstruction vs dcraw** (`test_cr2_frame`, full stored frame 3596x2360):

| Fixture | Loader vs `dcraw -E -4 -t 0` | Frozen raster stream vs dcraw (negative control) |
|---|---:|---:|
| IMG_8676 | 0 samples | 8,452,029 |
| IMG_9013 | 0 samples | 8,221,181 |
| IMG_9955 (97.5% clipped) | 0 samples | 301,637 |
| IMG_9963 | 0 samples | 7,957,572 |

Developed structure (bridge `develop`, log-luma correlation vs dcraw `-w -o 0 -q 0 -4 -t 0`,
8x8 means): 0.9990 / 0.9869 / 0.9995 (IMG_8676 / 9013 / 9963) against a halves-swapped
control of 0.5442 / 0.2115 / 0.1106; IMG_9955 is flat and uninformative. 8-bit vs 16-bit
developers: correlation ≥ 0.99998.

**Numerical checks.** Float LUT vs the engine's 8-bit tetrahedral apply: max 1 code over
16,384 inputs; 8-bit table equals the quantised float table exactly. 16-bit identity LUT:
within 1 code with >256 distinct levels kept; inverting LUT within 2 codes of `65535 - x`
(negative control). Nine identical exposures averaged by `develop16` reproduce the single
exposure within 2 codes. Calibrated black maps onto the engine black and white stays white;
defect repair touches only listed samples and skips neighbouring defects.

**Preview vs final** (genuine IMG_8676, `test_preview`): mean 1.355, p99 13, p99.5 17 sRGB
codes. The earlier 1.917 / p99 23 figure was measured on the tiled decode and is superseded.

**Genuine full-resolution benchmark** (3504x2334 output, wall time / peak RSS, one run each;
repeated-frame rows reuse one genuine CR2 and are labelled as throughput, not photography):

| Workflow | Wall | Peak RSS |
|---|---:|---:|
| cache proxy 1200x900 | 0.48 s | 42.0 MiB |
| develop JPEG q92, film | 0.99 s | 42.1 MiB |
| develop JPEG q92, 33³ LUT + film | 1.07 s | 42.5 MiB |
| develop16 TIFF16 | 0.47 s | 18.7 MiB |
| develop16 TIFF16 + 33³ float LUT | 0.66 s | 19.2 MiB |
| develop16 DNG | 0.38 s | 18.8 MiB |
| blend 4 distinct CR2s, JPEG + film | 2.40 s | 252.6 MiB |
| blend 4 distinct CR2s, develop16 | 1.61 s | 112.3 MiB |
| blend 9 × IMG_8676 (above the camera limit), JPEG | 5.08 s | 252.7 MiB |
| blend 9 × IMG_8676, develop16 | 3.46 s | 112.3 MiB |
| blend 16 × IMG_8676, develop16 | 6.17 s | 112.3 MiB |
| denoise 9 × IMG_8676, 512 MiB budget | 10.27 s | 245.1 MiB |
| super-resolution 2x, 4 × IMG_8676, 512 MiB budget (CPU) | 105.34 s | 118.4 MiB |
| preview blend, 4 proxies, film | 0.10 s | 38.1 MiB |
| preview registered (denoise), 4 proxies, LUT + film | 0.20 s | 18.4 MiB |

Refusals measured in the same run: `--camera-policy 1` with 9 exposures ("more than 8
exposures"), DNG with a LUT, and denoise over four different scenes (registration accepts 1
of 4). All four CR2 SHA-256 values were unchanged after every run.

### Not integrated (remaining work)

The Vulkan SR backend (R-75) remains standalone; the 2x super-resolution row above is CPU.
The frozen decoder and `runtime/sl_cr2src.c` still carry R-72. HDR, the advanced film engine
and the 16-bit film/fusion path were integrated after this earlier benchmark table; see the
"HDR + advanced film desktop integration" section at the top for their evidence. Denoise and
super-resolution remain 8-bit by design (R-68).
HDR fusion (R-74), the `sl_fx` film engine (R-73) and 16-bit film/fusion (R-68) are
tested standalone but have no bridge path; the 2x super-resolution row above is CPU.
The Vulkan SR backend is now wired into the bridge on `photo/sr-vulkan-native`; see
its section at the end of this file. No HDR or GPU desktop benchmark is claimed here.
The frozen decoder and `runtime/sl_cr2src.c` still carry R-72.

### Self-review: desktop photography integration

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions supported by evidence | **Pass, scoped.** The 30D slice layout and active area are read from the four genuine CR2 files and confirmed against dcraw; no camera execution or timing claim. |
| 2 | Firmware identities/addresses traced | **Not applicable.** No firmware, register or address work. |
| 3 | Related-model compatibility labelled | **Pass.** Only EOS 30D files are used; the identity CCM and uncalibrated film/LUT looks are labelled (R-67, R-73). |
| 4 | Performance backed by measurement | **Pass, scoped.** Wall time and peak RSS measured on the recorded host; not extrapolated to DIGIC II. |
| 5 | Install/flash reversibility | **Not applicable.** Nothing deployed; outputs are written through `<out>.part` + rename; CR2 hashes verified unchanged. |
| 6 | Real behaviour and negative controls | **Pass.** Real CR2s, real binaries, independent readers (dcraw, tifffile); controls: frozen raster stream vs dcraw, halves-swapped structure, inverting LUT, non-sRGB cube refusal, camera-policy refusal, DNG+LUT refusal. |
| 7 | Evidence tag matches evidence | **Pass.** `[SRC]` `[HOST]` only. No `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

**Verdict.** The desktop workflow develops 30D CR2 files correctly, takes 1..64 exposures,
grades with LUTs at the output's precision in one documented order, and applies sensor
calibration. It advances no camera, release or photographic claim; the camera alpha and its
release gates are unchanged.

## Vulkan SR in the desktop bridge (2026-12-02, `photo/sr-vulkan-native`): `[SRC]` `[HOST]`

Branch `photo/sr-vulkan-native`, isolated worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/sr-vulkan-native-3518`, from
`e25c033` (`docs: correct the Vulkan SR and sensor calibration commit
attributions`). The camera engine, `runtime/`, `release/` and the 37-file
photography freeze are untouched.

**Scope.** The optional Vulkan backend is now compiled into the desktop bridge
and driven by `--sr-backend auto|cpu|vulkan`, `--sr-gpu N` and
`--vram-budget-mb N`. New `desktop/native/sr_gpu.[ch]` is the bridge-side
adapter; `sequence.[ch]` carries backend/budget plumbing, report fields,
per-tile progress and cooperative cancellation; `bridge.c` adds the
`gpu-probe` command and the flags; `engine.py` contributes the sources, include
paths and `SL_SR_ENABLE_VULKAN`. Capability enumeration, the last-error reason
and the allocation budget live beside `sr_vk.c`; no Vulkan type enters
`engine/src` or any embedded build.

### Results

| Check | Command | Result |
|---|---|---|
| CPU regression | `make test` (engine SR) | **61 passed, 0 failed** |
| Vulkan suite, lavapipe | `VK_ICD_FILENAMES=.../lvp_icd.json make test-vk` | `sr_test_vk` **61/61**; `sr_vk_test` **24/24**; max 1 code, 95.74 dB |
| No ICD | `VK_ICD_FILENAMES=/nonexistent ./sr_vk_test` | **13/13**; refused with `vkCreateInstance failed (-9) (no compatible Vulkan ICD/driver is installed or discoverable)`; CPU image byte-identical |
| ASan/UBSan, lavapipe | `-fsanitize=address,undefined`, `ASAN_OPTIONS=detect_leaks=0` | **24/24**, no sanitizer diagnostic |
| Windows RTX 4060 | `sr_vk_test.exe --require-gpu --gpu 0` | **26/26**; probe 2 devices; max 1 code, 90.96 dB; stage A 0; masked 1 |
| Windows Radeon iGPU | `sr_vk_test.exe --require-gpu --gpu 1` | **26/26**; max 1 code, 89.71 dB; stage A 1; masked 1 |
| Desktop native suites | `SL_TEST_CR2=IMG_8676.CR2 make test` in `desktop/native` | `test_sequence` **36/36** (incl. genuine denoise/SR), `test_hidpi` all checks, `test_cr2_frame` **15/15** (dcraw comparison skipped without `SL_TEST_CR2_DIR`) |
| Desktop Python, Windows | `python -m unittest discover -s desktop/tests` | **61 tests, OK** (9 fixture/optional-dependency skips) |
| Desktop Python, Linux | same under WSL with lavapipe | **61 tests, OK** (9 skips) |
| Cancellation | SIGINT at `PROGRESS 0.4618 superres band 2/73` | exited with `ERR super-resolution cancelled at band 2 of 73`; no output; rerun reported `bands_resumed: 2` and completed |
| Probe, Windows | `darkroom_bridge.exe gpu-probe` | RTX 4060 (discrete) + Radeon iGPU (integrated), both supported |
| Probe, Linux | `VK_ICD_FILENAMES=/nonexistent ... gpu-probe` | `available:false` with the ICD reason; no crash |
| Impossible device | `--sr-backend vulkan --sr-gpu 9999` | `used:"cpu"`, reason `requested Vulkan device 9999 does not exist (2 found)`, TIFF byte-identical to CPU |
| Over-budget run | `sr_vk_test` with a 64 KiB cap | refused, reason names the budget, CPU image byte-identical |
| Frozen photography gate | `tools/arm_alpha_build.py check_freeze()` | **37 frozen photography files match** |

**Full-resolution agreement through the desktop bridge.** Two exposures of
genuine `IMG_8676.CR2` (active crop 3504x2334), 1.5x unless stated, CPU vs GPU,
same tile plan and journal settings:

| scale | device | max abs code | mean abs code | PSNR |
|---|---|---:|---:|---:|
| 1x | RTX 4060 | 1 | 0.000004 | 102.44 dB |
| 1.5x | RTX 4060 | 1 | 0.000025 | 94.07 dB |
| 2x | RTX 4060 | 1 | 0.000001 | 106.81 dB |
| 3x | RTX 4060 | 1 | 0.000035 | 92.68 dB |
| 1x | Radeon iGPU | 1 | 0.000004 | 102.03 dB |
| 1.5x | Radeon iGPU | 1 | 0.000119 | 87.39 dB |
| 2x | Radeon iGPU | 1 | 0.000001 | 109.18 dB |
| 3x | Radeon iGPU | 1 | 0.000040 | 92.16 dB |
| 1.5x | lavapipe (Linux) | 1 | 0.000006 | 100.54 dB |

**Full-resolution wall time through the bridge** (complete RAW develop,
registration, all bands, film, TIFF encode; 2 duplicated genuine frames):

| scale | CPU s | RTX 4060 s | Radeon iGPU s |
|---|---:|---:|---:|
| 1x | 34.99 | 2.98 | 5.51 |
| 1.5x | 50.55 | 4.54 | 5.51 |
| 2x | 57.52 | 7.02 | 8.50 |
| 3x | 100.89 | 11.50 | 11.07 |

Peak device allocation was 2.9/1.7/1.3/1.1 MiB at 1x/1.5x/2x/3x; staging
traffic was 456.7/663.4/886.7/1631.7 MiB per run. The full table and limits are
in `engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md`.

**Reproducible builds.**

```
4a8398ff8bfd0cdfd43bd34c84cf3753eef228c24a8fb2fadfbb3b383d99ba36  desktop/build/darkroom_bridge   (Linux, two clean builds)
7B62CAF8AAAB0824C736A5BC0CED3C36E0B3CE20A94145F66968FD2E4D9EC0BB  desktop/build/darkroom_bridge.exe (MSVC /Brepro, two clean builds)
6d97374992d74f3963d4573c968060fef52618a5d591b842a38dabbc1ad3df8f  sr_test
58a1875915658021ea14864638c9ce48134d39dbc080c07fc0355086d0c1f9f1  sr_bench
d3babaefdccf8195a5adc248bef381c291cc632867223867c415ee6d63c1a1b7  sr_cli
abe099d43e043879645b2f8bcbbff1461e0a0dfec14d6ce74aeb2fae503a2240  sr_vk_test
6feec6c4fbf0084aac564d322cdc5eb4101f398748409c701eb9f281d1cd9565  sr_test_vk
```

Toolchain: gcc 13.3.0 (Ubuntu 24.04/WSL2), MSVC 19.x Build Tools (/std:c11,
/O2, /Brepro), x86_64-w64-mingw32-gcc 13 for the standalone Windows tools.

### Self-review: Vulkan SR desktop integration

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions supported by evidence | **Pass, scoped to GPUs.** The actual RTX 4060 and Radeon integrated device were enumerated and exercised. No DIGIC II, camera or ARM claim. |
| 2 | Firmware identities/addresses traced | **Not applicable.** No firmware, register or address work. |
| 3 | Related-model compatibility labelled | **Not applicable to cameras.** Vulkan capability comes from the named devices/drivers; no other GPU is assumed. The CPU contract is unchanged. |
| 4 | Performance backed by measurement | **Pass, scoped.** Full-resolution wall time and RSS measured through the real bridge; no extrapolation. The GPU figure includes first-context creation. |
| 5 | Install/flash reversibility | **Not applicable.** Host-only; no camera, card or flash access. Outputs still use `<out>.part` + rename; a cancelled job keeps its journal. |
| 6 | Real behaviour, not mocks | **Pass.** Real bridge, real CR2 fixtures through `cr2_frame`, real Vulkan devices and real TIFF output. Negative controls: no ICD, impossible device, over-budget cap, ASan/UBSan. The benchmark duplicates a genuine frame because no genuine burst exists; this is labelled and not presented as a detail-gain result. |
| 7 | Evidence tag matches evidence | **Pass.** `[SRC]` `[HOST]` only. No `[EMU]`, `[EXEC]`, `[FEAT]` or `[PHOTO]`. |

**Verdict.** The optional Vulkan backend is integrated into the desktop bridge
with capability detection, automatic device selection, enforced device-memory
budgeting, automatic CPU fallback, tile-level progress, cooperative
cancellation and actionable refusal diagnostics. CPU and GPU output agree
within 1 sRGB code at every tested scale on real 30D RAW content. The camera
engine, release gates and frozen photography surface are unchanged. Residual
risk R-75 remains host-only and driver-scoped; no camera or release claim
advances.
## Independent recovery blockers B-R1–B-R6 (2026-12-01): offline

Method and evidence: `docs/RECOVERY_ARCHITECTURE.md`. Checked by `tools/recovery_check.py` on
the decrypted `30d00106.fir` (sha256 `2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f`)
and `30d00105.fir` (encrypted `69f58f4ee3924512139090a0054f8b95114a3885a900b502edf355d717087faf`,
decrypted `ac3067d3e2a98031bc9ca8c214d452c609d1b387c4f57261f5be444ef7a24c73`).

| Claim | How verified | Tag |
|---|---|---|
| 1.0.5 carries item types 8/3/4 only, and its flasher is byte-identical to 1.0.6's | R1–R8 on 1.0.5; byte compare of the flasher | `[RE]` |
| Both FIRs' header checksum (`~bytesum`, whole file without `0x20..0x23`) and data checksum hold | `integrity()`; control: one byte flipped | `[RE]` |
| The flasher checks the data checksum first; a bad file sends `{0x61,1}` and returns before any write | R12; 2 controls. Hardware: CFW error-path run 2026-11-30 | `[RE]` + earlier `[EXEC]` |
| Flash geometry is a static table at `0xF8000000`: 8 × 8 KB, 126 × 64 KB, 8 × 8 KB, built identically by the flasher and the main firmware | R9; 2 controls | `[RE]` (code model, part not read) |
| Stores: `UserSetting` `0xF8004000–0xF800FFFF`; `ProductParameter` `0xF8630000–0xF87EFFFF`; type-4 resources are written into `ProductParameter` | R10–R11; 2 controls | `[RE]` |
| The main-firmware handler ignores erase/program status and returns 0, so the marker is cleared without verification | R13; control | `[RE]` |
| The main firmware's direct flash-erase sites are bootflag on/off, board adjustment and the ROM manager only (no marker write) | R14 (direct BLs); control | `[RE]`, scoped |
| The session starts with `{0x61,1}` and an untimed wait, then the dialog and the ModelID check | R15; control | `[RE]` |
| Magic Lantern names `0xF8000000` the `MAIN_FIRMWARE` flag on DIGIC IV/V | `src/installer.c` read 2026-12-01 | sibling only, not 30D evidence |

Not proven: anything the bootloader does; the MPU's answer in a session the main firmware did
not open; the fitted flash part; per-body content of the stores. Verdict: recovery of a cleanly
written but unbootable main image is **not established**, and it cannot be established from
available artifacts (R-22, R-99). P08 stays BLOCKED.

### Self-review: recovery blockers (2026-12-01)

Lead self-review against the AGENTS.md checklist. No subagent was used. No camera was accessed,
nothing was written to a camera, card, flash, NVRAM or MPU, and no safeguard was changed.

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Geometry, stores and checks are read from the 30D flasher and main firmware. The flash part is Canon's code model, labelled as such. The `0xFFFF0000` alias and the bootloader's FIR loader are labelled inference. |
| 2 | Addresses traced | **Pass.** R9–R15 cite addresses and are re-derived by the checker. Corrections: assessment §4 region pairing, `CF_STARTUP_LOADING.md` §2.2/§2.3, R-18, `RECOVERY.md` Q1/Q8. |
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
  resolved; duplicate R-23 renumbered to R-99 for flasher-verification risk, preserving CF
  file-access R-23).

**Doc/risk reconciliation:**
- RISK_REGISTER IDs are unique R-01..R-99 with no duplicate definitions.
- R-23 refs in recovery docs updated to R-99 where they meant flasher verification.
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
## Expanded six-tile interface [SRC] [HOST]

Base `96176b6`, isolated branch `gui/r78-offline-ui-f427`. Emulsion, Fusion, Exposure, Low Light, Develop and System share the existing item catalog and art. The independent simulator exercises the portable C interface and its stock stand-in. The native panel function, startup, recovery and release gate files retain their baseline behavior. This work adds host evidence only.

| Verification | Result |
|---|---|
| Input and settings | Walked every item on all six pages in both dial directions, including wrap, scrolling, read-only help, disabled controls, tentative edits, explicit saves and revocation. |
| Stock and capture priority | Stock saw each physical input once. Playback retained JUMP. MENU, shutter, other stock controls, hold, LCD off, shutdown and revocation excluded guest draws. A stock capture completed under repeated key input in the Tk window. |
| Work and recovery | Four bounded steps applied contrast to 16 synthetic samples. Missing or malformed input reported an error, retry succeeded, and cancellation, shutter takeover and stale tickets stopped the job. |
| Rendering | 200 incremental frames matched independent full redraws. Thirteen distinct 320 × 240 screenshots matched committed RGB pixels, including help, locked, processing, completion and error. A denied row aborted drawing and preserved damage for retry. Scripted CLI output (`camera_sim.py --events ... --png`) matched `processing.png` byte-for-byte. |
| Negative controls | 9/9 new compiled mutations failed at their expected assertions. The reference C GUI rejected 16/16 mutants, and the existing normal-input suite rejected 7/7. |
| Regression | Reference C GUI/coexistence (`279` + `674` checks), `make -C gui cross` ARM build, `gui/diag_preview --check` (`16/16`), `gui/gui_screenshots` (`23` PPMs), runtime host and normal-input suites passed. The original Python simulator passed 52 tests using Windows Python. The offline core passed ASan/UBSan. |
| Reproducibility | GCC 13.3.0 produced the same host library in two output directories, SHA-256 `f365f4c98acaa2e78c396d5c7b8f4775919113ffe7ed8434325a09adbe1519e0`. Python 3.12.3, Pillow 10.2.0 and Tk 8.6.14 exercised the graphical entry point under WSLg (including focused-widget keyboard routing and capture completion under continuous dial traffic). |
| Native identity | ARM GCC 13.2.1 rebuilt R-78 BIN `e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9` and ELF `38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89`, identical to the base. |
| Integration budget | 64 B of UI state and a caller-owned 160 B scratch row. ARM object sizes at -Os were 13,008 B model/catalog and 5,201 B renderer/bitmaps, with zero static writable data. Largest individual static frame 128 B. Full-screen guest ownership, target storage, palette and hardware timing remain integration questions under R-78. |

### Self-review (expanded offline six-tile interface)

| # | AGENTS.md checklist item | Result |
|---|---|---|
| 1 | Hardware assumptions evidenced for EOS 30D | **Pass (host-bounded).** Physical controls follow the EOS 30D model (rear Quick Control Dial, SET, JUMP, MENU, Playback, Main Dial, half/full shutter; no physical UP/DOWN buttons). Logical 320 × 240 low-nibble-even 4bpp packing matches the 30D surface; full-window guest grant and stock palette mapping remain explicitly labelled host simulator inputs for later integration. |
| 2 | Firmware addresses & interfaces traced | **Pass.** Zero firmware addresses, hooks, or hardware I/O are embedded in `gui/offline/`. Existing R-78 native runtime (`runtime/sl_r78_30d.c`), minimal panel (`sl_gui_render_r78_panel_row`), and startup/recovery code are untouched and rebuild byte-identically. |
| 3 | No unlabelled related-model carry-over | **Pass.** No sibling-model assumptions carried in; sensor Live View, Fusion multi-frame merge, Canon exposure/metering, and Zebras remain explicitly capability-gated (`Unavailable`). |
| 4 | Performance & memory bounds measured or labelled | **Pass.** `Ui` = 64 B, caller-owned scratch = 160 B, ARM `-Os` objects = 13,008 B (`ui.o`) + 5,201 B (`draw.o`) with 0 B `.data`/`.bss`, max single-function static stack frame = 128 B (`ui_draw`); interactive 350 ms ticks are labelled illustrative, and 18,209 B code/catalog placement vs the 1,384 B R-78 reserve is flagged as an open integration constraint. |
| 5 | Reversibility & brick safety | **Pass (offline only).** Zero hardware execution, zero deployment, zero persistent writes; both release gates (`release/fir/v0.1.0-alpha/GATE.json` and `release/autoload/v0.1.0-alpha/GATE.json`) remain unchanged and `WITHHELD`. |
| 6 | Real behaviour and negative controls | **Pass at `[SRC]` `[HOST]`.** Real compiled C99 shared library (`libslui.so`) exercised by both C (`test_ui`, ASan/UBSan) and Python/Tk (`test_simulator.py`, including WSLg window controls), backed by 9/9 compiled mutant rejections (`controls.py`) plus 16/16 reference GUI and 7/7 normal-input controls. Simulated stock/capture devices are explicitly labelled host stand-ins. |
| 7 | Evidence tags & milestone scope | **Pass.** Strictly `[SRC]` `[HOST]`; no camera milestone (`[EXEC]`/`[FEAT]`/`[PHOTO]`/`M4`) is claimed or advanced. |

The [handoff](HANDOFF.md) records exact commands, and the [component guide](gui/offline/README.md) documents the host grant and palette assumptions. No camera milestone was advanced.
## Standalone CF policy at `96176b6` (2026-12-02)

**Evidence** [SRC] [HOST]. The [policy and physical capability gates](docs/CF_STORAGE_POLICY_30D.md)
cover an independently compiled storage component. R-29 remains withheld in
camera code. The real-file tests hold a model grant for each backend call.
They exercise path restrictions, short transfers, uncertain media, recording and
shutdown refusal, capacity limits, cancellation, retained handles, no-clobber
publication, and recovery from interrupted settings writes.

| Verification | Result |
|---|---|
| `make -C runtime storage-policy` | 1,584 assertions with a synthetic original. |
| `CF_POLICY_CR2="$fixture" SL_TEST_CR2="$fixture" make -j4 -C runtime test` | 24,088 standalone assertions with local EOS 30D fixture `IMG_9955.CR2`. All existing runtime suites passed, including 483 runtime, 502 adapter, 567 CF adapter, 1,508 integration, 84 lifecycle and 204 GUI checks, plus the input suite. The fixture hash before and after was `faf0a01ba670f7f8eb987da053d70df543ca0c7d69b9fb2474f908deda9c9609`. |
| `make -C runtime storage-policy-controls` | Six source mutations rejected covering grant enforcement, staging extension, sync, cancellation, retained closes and alternate-slot selection. |
| `make -j6 -C <WSL local export>/runtime controls` | Standard control target passed with all 105 legacy and six new mutations rejected. The Windows-mounted attempt timed out before completing. One legacy JUMP mutant terminated and the harness counted it as rejected. The four optional RAW-path mutants were skipped in this control run; they were executed in the follow-up run below. |
| `python3 -I tools/cf_readonly_check.py <local 1.0.6 firmware directory>` | Existing main firmware and updater evidence checks passed, with 6/6 negative controls rejected. |
| Strict warning, ASan and UBSan build | 24,088 assertions with the genuine fixture. The first run identified an existing negative-value left shift at `engine/src/fixed.h:19`. The passing rerun disabled UBSan shift-base checking and kept the frozen engine source intact. The retained finding and an unapplied correction proposal are recorded in [docs/proposals/fixed-shift-ub](docs/proposals/fixed-shift-ub/README.md). |
| Standalone ARM compile | ARM GCC 13.2.1, two matching objects with 5,782 B text and zero data/BSS. Largest individual static frame in the object 368 B (`recover_settings`), excluding callers and backend frames. Object SHA-256 `0556d880d0113f783a49d958e29c2e9fa3032c4e9a82b31593c24b3ca6e07bd1`. |
| R-78 comparison | `payload/r78/build.sh` built from a clean `git.exe archive 96176b6` and this tree. `cmp` matched both BIN and ELF. SHA-256 stayed `e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9` and `38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89` respectively. The symbol table contains none of the standalone policy entry points. |
| `SL_TEST_CR2="$fixture" make -j4 -C runtime controls` (follow-up) | Full standard target passed in the Windows-mounted worktree. 115/115 mutations rejected: 6 CF policy, 22 runtime (including the four previously skipped RAW-path mutants: `read_at` cap, CR2 input refill, demosaic row below, maker-note WB), 15 adapter, 34 CF adapter, 7 input, 13 integrated, 6 lifecycle and 12 GUI. No harness error, no `FAIL`, no skipped RAW message. A separate retention run showed the four RAW mutants failing on their intended checks: `test_runtime.c:1015` (`SL_ERR_UNSUPPORTED`, no output file) for the `read_at` cap, the CR2 job/step assertions at `:946`–`:1006` for the refill mutant, and the three RAW output byte comparisons at `:966`, `:983`, `:1006` for the demosaic and maker-note mutants. The fixture hash before and after remained `faf0a01ba670f7f8eb987da053d70df543ca0c7d69b9fb2474f908deda9c9609`. |
| `bash docs/proposals/fixed-shift-ub/check.sh` | Temporary-tree A/B: the unmodified header fails strict UBSan at `fixed.h:19` with `left shift of negative value -4`; the patched copy passes all 24,088 policy assertions with the genuine fixture; baseline and patched equivalence harnesses are byte-identical over 3,173,049 cases (digest `7b33129d`); the patched harness is UBSan-clean; `engine/src/fixed.h` stayed `7b32047d…e785c` and the fixture hash was unchanged. **Proposal only, not applied.** |

Host compiler was GCC 13.3.0. Exact reproduction commands are in
[HANDOFF.md](HANDOFF.md). The fixed-point UB proposal is deliberately not
applied: `engine/src/fixed.h` remains frozen, and no storage, photography or
release gate changes. The two latent 32-bit positive-shift overflow sites in
`profile_io.c` and `raw_dev.c` are documented there as separate work.

### Self-review

| Check | Result |
|---|---|
| 30D hardware assumptions | **Deferred for camera storage.** The policy requires a real grant and stable source selection. R-78's sampled capture flag cannot grant either. R-29/R-30/R-32/R-44 remain open. |
| Firmware addresses and status meanings | **Pass, scoped.** The reviewed sites are recorded in RESEARCH §4i and the R-78 capture/shutdown section. The policy supplies no ROM addresses or Canon status mapping. |
| Related models | **Pass.** No compatibility transfer. |
| Performance and resource bounds | **Pass, scoped.** Transfer/handle/workspace bounds and standalone ARM per-frame stack are recorded. Live backend latency, available memory and complete stack depth are deferred to Q5/R-24/R-28/R-35. |
| Reversibility | **Pass.** File tests use disposable host directories. No camera or card procedure was performed. |
| Real behavior and negative controls | **Pass [HOST].** Real file bytes, publication and configuration parsing with a model grant provider. Six policy mutants failed by their expected assertion; the follow-up full target also rejected the four RAW-path mutants against the genuine CR2 (115/115 overall). Actual media behavior and publication durability remain R-46/R-47 gates. |
| Evidence tags and promotion | **Pass.** Host/source evidence only. The minimal R-78 runtime, photography freeze, startup and recovery paths and release gates retain their existing qualification. |

## JUMP owns the whole screen; Develop Lab full colour and Fast commits (2026-12-08, `platform/jump-own-screen`) `[SRC]` `[HOST]` `[EMU]`

RAM-only change; nothing is flashed and the bootflag is untouched. RESEARCH §4an, RISK_REGISTER R-101.

- `runtime/sl_r78_30d.c`: the guest window is the whole 720×480 overlay; `Q7_OP_SCREEN` paints
  the margins in the panel's background ink, so Canon's Menu no longer shows around the panel.
- `payload/q7`: Develop Lab COLOR FULL/16 (INFO → COLOR, dial). FULL puts the render on Canon's
  image plane (`0xFFA12F08`/`0xFFA12BC0`) and restores Canon's plane before freeing the buffer.
  Auto develops every Lab commit at Fast (1752×1167). The Develop status line shows a percentage,
  a progress bar and `Saving to DCIM`.

| Verification | Result |
|---|---|
| `python3 tools/r78_check.py item1_MAIN_FIRMWARE.bin` (30D 1.0.6) | **PASS 26 scenario groups, 71 controls rejected** (49 min). New: `lab_full_colour` inside `lab_preview_session`, `assert_own_screen` in every panel assertion; controls `jump_leaves_canon_margin` ("Canon pixel left at row 24 byte 0"), `lab_full_opaque_overlay`, `lab_color16_keeps_plane`, `lab_plane_not_restored`, `lab_restores_over_canon_frame`. Load + BSS 8,168 B / 8,192 B; sl_task stack peak 984 B. |
| Reproducible build | Two builds byte-identical inside `r78_check.py`: AUTOEXEC.BIN 7,716 B SHA-256 `c80fd5cb3164849fb877ebf667477a526c06386e1570d906407e08f11e0eec2d`; ELF `481b7ef75af792941f925d04e81311c34756b707ca9a037a1c13213b27a48ff4`; ENGINE.BIN 111,172 B `58a15d8f880e15a17cf5aa16a96c04c5c5a5b3a211846d89107c4e1824dd2a98`. arm-none-eabi-gcc 13.2.1 20231009. |
| `python3 tools/q8_lab_check.py --cr2 IMG_8676.CR2 --cr2b IMG_9013.CR2` | **All L/E/D checks pass and 8/8 mutants rejected**, including the new `FULL_LAB` control ("Auto size develops the Lab at Fast": `(3504, 2334)`). L1 and E1 now require 1752×1167. **2 A1 fails, fixture-caused:** `_MG_2762.CR2`, used in earlier runs, is not on disk, so `IMG_9013.CR2` stood in. CINE800T blurred ΔE00 was 7.21 at Fast and 7.29 with `--full` on the same build (gate 7.0), so the size change did not cause it. |
| `python3 tools/q7_rom_check.py item1_MAIN_FIRMWARE.bin` | PASS, every mutant rejected. |
| `MODULE_ROM_WORDS` against the ROM | 45/45 words match `item1_MAIN_FIRMWARE.bin` (9 new image-plane entries). |
| qemu Lab job timing (`IMG_8676`, stock 0, SET) | Auto (Fast) 2.0–2.1 s; `--full` 3.8–4.1 s wall clock. Host-only; the camera gain is not measured. |

### Self-review (M1: payload for a physical test)

| Check | Result |
|---|---|
| 1. Hardware assumptions | **Deferred (R-101).** The image plane's YUV byte order and signed chroma follow the CHDK/ML DIGIC II convention, not a 30D measurement; plane visibility in Menu mode and 704/720 alignment are unmeasured. COLOR 16 is the in-camera fallback. |
| 2. Firmware traces | **Pass.** Every called entry and RAM word is traced in RESEARCH §4an and fingerprinted in `MODULE_ROM_WORDS`. |
| 3. Related models | **Pass, labelled.** The pixel format comes from related DIGIC II work, and is labelled as such in R-101. |
| 4. Performance | **Estimate only.** The 190 s full-size commit is a camera log; the Fast gain is a qemu measurement (≈1.9× for the whole job). |
| 5. Reversibility | **Pass.** RAM only. Canon's five plane words and layer byte are saved and restored on every exit path unless Canon latched its own frame meanwhile; a buffer Canon may still scan out (power-off, failed restore) is never freed. No flash, no bootflag. |
| 6. Real behaviour | **Pass [EMU], scoped.** Real 1.0.6 ROM under Unicorn for the panel; the three image-plane entries are stubs modelled on the ROM trace, so their on-body effect is not evidence above `[EMU]`. Real CR2s for the host develops. |
| 7. Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]` only; no `[EXEC]`/`[FEAT]` claim. |
