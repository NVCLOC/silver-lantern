# VERIFICATION

## 2026-12-12 · EOS 30D virtual boot, cleaning and E1 v2 [RE] [SRC] [EMU]

The [offline runner](docs/EMULATOR_30D.md) produced 24 distinct synthetic frames.
The two planes in the virtual probe record matched the LCD commits byte for byte.
This is an emulator result. E1c has no confirmed physical result. No physical card
was inspected or written, and no camera was connected or flashed for this run.

### Reproduction

Run under WSL Bash with the local pinned 1.0.6 artifacts. Tested with Python 3.12.3,
Unicorn 2.1.4, Capstone 5.0.7, NumPy 1.26.4, Pillow 13.0.0, GNU Arm Embedded GCC
13.2.1 20231009 and qemu-system-arm 8.2.2. The runner builds the paired resident
and engine and a separate diagnostic resident from source in temporary directories.

```sh
ROM=artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin
python3 tools/eos30d/run.py
python3 tools/eos30d/run.py --rom "$ROM" --out dist/virtual-30d-extracted
python3 tools/q7_rom_check.py "$ROM"
python3 tools/r78_check.py "$ROM" --only lv_probe_session --only capture --only shutdown \
    --only interactive_menu --only jump_menu_entry
for name in set_ignored without_lock display_gate not_one_shot ignores_cancel \
    stop_needs_state close_after_loss create_after_loss
do
    python3 tools/r78_check.py "$ROM" --only "lv_probe_$name"
done
SL_LV_DIAG=1 python3 tools/r78_check.py "$ROM" --only lv_probe_diag \
    --only lv_probe_diag_skips_gate --only lv_probe_session
```

- **Pass.** The FIR and extracted-image routes produced matching executable hashes,
  LCD bytes, probe bytes and replay from independent builds. Each resident boot read
  84 virtual sectors. Normal AUTOEXEC measured 7,736 B with BSS ending at `0x17FFE8`,
  24 B below the reserve limit. Diagnostic AUTOEXEC measured 7,732 B. ENGINE measured
  121,644 B. The temporary VM ELF is a separate ARM926 test harness.
- **Pass.** The guest handled property refusals, Cancel and OK and exercised 12 normal
  build scenarios plus one diagnostic run. The virtual CF GPIO produced codes 1–4
  under injected conditions. A sensor error left state `0x400` with zero frames and
  a 292 B record, compared with 518,692 B in the positive run. Half-press, MENU and
  PLAY each stopped after a single frame. A pre-existing session was left alone.
  Tk controls were driven with scripted input through Cancel, OK, pause, step and resume.
- **Controls rejected.** The captured loader rejected a one-bit package corruption
  and fell back to stock on a card with a damaged boot marker. Black input failed
  the motion check even with alternating slots. A frozen slot and invalid pointer
  both failed the two-slot check. The old sender reproduced the post/free race.
- **Pass.** The focused R-78 checks above passed, with all eight probe mutants
  and one diagnostic mutant rejected. Q7 recorder interlock scenarios passed and
  all six mutants were rejected. The full R-78 suite was outside this test run.

| Output | SHA-256 |
| --- | --- |
| `AUTOEXEC.BIN` | `a5fbcae3f6eab999ab708900360136b92c1985020d2c599eb114576c923e27e2` |
| `ENGINE.BIN` | `bce93abb7f7228b38125d12706575234595584c9d3fd600a7bdedccd65443e62` |
| `vm.elf` | `8c6cdaa17faf06f63e5a970a59486fa9f3fb3a7f634ce809ac110a5f263b5950` |
| `lcd` | `ec4ee6b4605d7133aaa876ef298760567d03003d0c5512b3f283c1507dd43260` |
| `virtual-lv.bin` | `e387ea922fc5a09d497d4075cbe6b9fde5d28815d384c7743bb268ac20e2a6e6` |
| `diagnostic.AUTOEXEC.BIN` | `da4e87bd8a29e31045b18e389e3281f01ce4d97b1ef44805438f86be856f6d64` |
| `diagnostic.vm.elf` | `06b6955f74ce5a244bd93002d964ad6a770f4a4dd3f08e93ef9ccdf37d7e7f2c` |

### Self-review for offline execution

1. **Pass for the model.** Canon 30D code supplies the lock, dispatch and LCD requests.
   Physical sensor readiness, mechanics and output remain deferred under R-101 and R-103.
2. **Pass.** [RESEARCH](RESEARCH.md) traces loader, message lifetime, lamp and display
   addresses to the local 1.0.6 inputs. The host checks hashes before execution.
3. **Pass.** No 20Da hardware behavior is claimed for the 30D.
4. **Pass.** Guest delays, simulated events and replay speed support no performance claim.
5. **Pass for offline use.** The updater never runs. The virtual CF, RAM and GPIO model
   do not touch hardware. Physical deployment review remains open (R-103).
6. **Pass for `[EMU]`.** Real ARM binaries execute. Host-generated scene data and modeled
   services are labeled in the [guide](docs/EMULATOR_30D.md).
7. **Pass.** No new `[EXEC]`, `[FEAT]` or `[PHOTO]` claim or release approval.

## E1c: CF-lamp gate diagnostic for the probe during cleaning (2026-12-08, `platform/live-view-film`) [EXEC] [RE] [SRC] [EMU]

**Live View is still not working on the 30D.** The owner ran E1b (card from the E1b flash,
`77cc472`). Observed (`[EXEC]`, observations only): `ARMED`, mirror up, LCD off, CF lamp never
lit, no `LVPRB` file; the card's FAT and `SL/` differ from the flashed image only in access
dates (raw read `card\e1b-run1-ro\after-64mib.img`, sha256 `0324ae76...28b7`). The module still
never loaded.

The E1 cause was mis-traced (`[RE]`, RESEARCH Â§4an): `0xFF81CD00` runs from MainCtrl act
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
   `0xFF81C2F4`, `0xFF823364` are from the pinned 1.0.6 image (Â§4an).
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

Cause (`[RE]`, RESEARCH Â§4an): `[0x1CA4]`'s reader `0xFF81CD00` calls `0xFF8496F4`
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
   from the pinned 1.0.6 image (Â§4an). No new RAM address.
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
traced (RESEARCH Â§4an, `docs/LIVE_VIEW_PLAN_30D.md`). Its OK is the only request for GUI mode
`0x13`, which sets MainCtrl's lock flag `[0x1CA4]`. The Live View page has a new **Live View
test** row that arms the probe. With no panel open and the lock set, the resident runs the
module once. The module posts Canon's own Live View start through `IFControl` (act `0x83`,
`{1, 0, 0x60, 0}`), records MainCtrl's state and 1 MiB of the readout buffer to
`A:/SL/LVPRBnn.BIN`, then posts Canon's stop (act `0x84`). This is ready for one owner-present
camera run. Nothing about the sensor, the readout or MainCtrl's answer during cleaning is known
until then (R-103).

| Check | Result |
| --- | --- |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | **PASS 27 scenario groups, 74 controls rejected** (full run). It reproduces the BIN, ELF and ENGINE.BIN. Static stack worst frame 88 B (`draw_panel_body`), `sl_task` 984 / 4,084 B: both unchanged, so the probe's waits and card writes fit the existing `sl_task` stack. New `lv_probe_session` runs the real resident, module and `IFControl` on Canon's ROM against a **modelled** MainCtrl: a FIFO of acts, where `0x83` gives state `0x400` and a buffer at `[0xFFA4]`, and `0x84` gives state 2. Every mode checks the following. The lock alone does nothing. The Live View page's third row shows `LV TEST` `OFF`, and SET shows `ARMED` with the resident byte at 1. Armed without the lock, three ticks touch no card and post nothing. In GUI mode `0x13` the card lock is refused, so the probe stays armed with no card call. Back in mode 0, one tick runs it and disarms it. Later ticks with the lock still held do nothing. The heap returns to baseline. Seven modes: **live** posts exactly `0x83 {1,0,0x60,0}` then `0x84 {0}` and writes `LVPRB00.BIN` = header + the buffer's exact 1 MiB + final header (state 2 after the stop). **cancelled** drops the lock during the 1.5 s settle: no act, `NOT_CLEANING`. **delayed** has MainCtrl handle the start only when the stop arrives: `NO_START`, the stop is still posted, and Live View ends stopped. **refused** (state 8): no stop. **lost**, **stat_lost** and **write_lost** have Canon take the card at the create, during the free-name stat, or with a failed write. Each gives `0x108`, makes no card call after the loss (no create, no close) and still posts the stop. Controls rejected: `lv_probe_set_ignored` ("SET left Live View test showing 'OFF  '"), `lv_probe_without_lock` ("the armed probe ran without Canon's sensor-cleaning lock"), `lv_probe_not_one_shot` ("the probe stayed armed"), `lv_probe_ignores_cancel` ("cancelled cleaning still posted â€¦"), `lv_probe_stop_needs_state` ("delayed: MainCtrl acts [(131, â€¦)]": no stop), `lv_probe_close_after_loss` ("card call close after the session was lost") and `lv_probe_create_after_loss` ("card call creat after the session was lost"). |
| `engine` `make test` | All suites pass: 200/0, 715/0, 392/0, 16/0, lv_film 77/0. |
| Host gates | `q7_rom_check`: PASS, every mutant rejected. `q7_photo_check` (IMG_8676, IMG_9013): PASS, peak arena 685,584 B, ARM stack 2,348 / 4,084 B (unchanged). `lv_film_check` (IMG_8676, IMG_9955, IMG_9963, IMG_9013): PASS (VELVIA vs TRI-X control 9.60 vs own 1.49). A build-only sweep of every r78 control mutant: all 69 behavioural mutants build, and both build-gate controls are rejected. |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,732 B `1eef4670e030082b600792394157a0e0234279420ef5f18ae2b4273013c6d843`; `SL/ENGINE.BIN` 119,268 B `19080880f6bf7960c5c968d7f9be861563acfaec46d4c955a1ba79902d4787b7`. Resident .text 6,964 B (`_image_end` `0x17FE34`, 12 B under the `0x17FE40` limit; the resident embeds the paired ENGINE.BIN's fingerprint, so its hash follows the module), load + BSS 8,168 / 8,192 B. The probe trigger costs 16 B; the resident stops storing three `q7_ctx` fields the module never reads before writing (`reserved[3]`, and `output`/`high_water`, which `q7_main` zeroes first), so every control mutant fits again. arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2), WSL Ubuntu 24.04. |

Self-review (M1: the E1 payload before it goes to the owner for a physical test):

1. Hardware assumptions. **Pass, with the unknowns logged.** The only mechanical claim is
   Canon's own: its cleaning mode moves the mirror and shutter. Whether the sensor and readout
   run in that mode, and whether the buffer is below 32 MiB, are unknowns. The probe is built to
   measure them (R-103), not assume them.
2. Addresses traced. **Pass.** Every address is from the pinned 1.0.6 ROM (Â§4an). The probe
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
the 1.0.6 ROM (RESEARCH Â§4an, `docs/LIVE_VIEW_PLAN_30D.md` S4). It finds that the main CPU never
drives the mirror or shutter, and that the 30D's Live View key route ends in an empty stub
(`0xFFA06404`). It plans the M1-gated experiment E1 (R-101). It also adds a **Film preview**
option, Off by default, to the Live View page. With the option on, `Q8_OP_LV_FILM` filters a YUV
4:2:2 live frame with the Develop menu's stock (R-102). No code posts Live View messages to
Canon, and nothing calls the new op on the camera yet.

| Check | Result |
| --- | --- |
| `engine/tests/test_lv_film` (new, in `make test`) | **77 passed, 0 failed.** Reference: the real `sl_film_pixel` render of 13 `.film` profiles over 40,000 random 4:2:2 pairs. Fitted mean 0.62â€“2.41 codes, p99 3â€“19. Identity table exact (max change â‰¤ 2). Video range identity â‰¤ 3. UYVY unaligned path = aligned YUYV. Controls rejected: wrong layout (> 4Ã— error), cross-stock table (Velvia's table on Tri-X 78.30 vs 0.82), NULL arguments refused. Host 0.39 ms per 720Ã—240 frame. |
| `tools/lv_film_check.py` (new; exact ENGINE.BIN under qemu-arm, 4 genuine 30D CR2s: IMG_8676, IMG_9955, IMG_9963, IMG_9013) | **PASS.** The module's output vs. its own Develop Lab render, per stock, in 4:2:2: STD 0.00â€“0.81 mean (identity), other stocks 0.00â€“3.24 mean, p99 â‰¤ 23. CINE800T is reported, not gated: its Lab render carries spatial halation (up to 9.00 mean, p99 43). The ratio test (â‰¥ 2.5Ã— closer than the unfiltered frame) applies where a stock moves the photo by â‰¥ 5 codes. Controls: option off leaves the frame byte-identical; a cached second call returns 1 with identical output; a misaligned work buffer returns `0x10B`; VELVIA's output misses the TRI-X render by â‰¥ 3Ã— (40.23 vs 0.68 on IMG_8676). Fit about 90 ms per stock change, 288Ã—170 frame 0.3 ms (qemu wall clock, not a camera timing). |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | **PASS 26 scenario groups, 66 controls rejected** (full run), and it reproduces the BIN, ELF and ENGINE.BIN hashes below. `interactive_menu` now also checks the Live View page's second row: Film preview is focused by the dial, shows OFF, the resident byte `S_DIAG + 0x52` is 0 at first open, SET shows ON with the byte at 1, and SET again shows OFF with the byte at 0. New control `lv_film_set_ignored` is rejected (`--only` run) with `SET left Film preview showing 'OFF'`. Static stack worst frame 88 B (`draw_panel_body`), `sl_task` 984 / 4,084 B: both unchanged. |
| Host gates | `q7_rom_check`: PASS, every mutant rejected. `q7_photo_check` (IMG_8676, IMG_9013): PASS, peak arena 685,584 B, ARM stack 2,348 / 4,084 B (unchanged). `q8_lab_check` (IMG_8676, IMG_9013): the same 2 A1 CINE800T failures as recorded for clean `master` (IMG_9013 stands in for the private `_MG_2758`), every other check and control PASS. |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,728 B `6a5bfe93c1f3e4bb2f8806812b2d8d5bec5838194ece93908d04e77141b05600`; `SL/ENGINE.BIN` 117,240 B `3c46fbc013b73749bc3b667688d3169f6816647379051ef21867d1d003a807dc`. Resident load + BSS 8,168 / 8,192 B (unchanged). arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2), WSL Ubuntu 24.04. |
| Cost estimate | The aligned YUYV loop of `sl_lvf_apply` compiles to 84 ARM instructions per pixel pair (objdump of `engine.elf`): about 7â€“11 M cycles per 720Ã—240 frame before cache misses. **Estimate, not measured on the camera.** |

Self-review (M0-level; nothing goes to the camera):

1. Hardware assumptions. **Pass.** No hardware behaviour is claimed. The live-frame layout, range and pitch are unknown, and the op takes both layouts and both ranges (R-102).
2. Addresses traced. **Pass.** Every Live View address in Â§4an comes from disassembling the pinned 1.0.6 ROM. The empty stub was re-read for this record.
3. Related-model claims. **Pass.** The 20Da's MPU-driven mechanics are labelled as 20Da behaviour. The sensor-cleaning route is labelled a hypothesis.
4. Performance. **Pass.** Every timing is labelled qemu or host wall clock. The per-frame cost is labelled an estimate.
5. Reversibility. **Pass.** Nothing touches flash, the bootflag or the MPU. E1 is a plan that needs its own M1 review (R-101).
6. Real behaviour. **Pass.** The tests run the real ENGINE.BIN on genuine CR2s, against the real film renderer. Each check has a failing control.
7. Tags. **Pass.** Live View: `[RE]`, not working. Film preview: `[SRC]` `[HOST]` `[EMU]`.

## Six-tile Home on the camera, and no dithering (2026-12-07, `platform/camera-six-tile`) [SRC] [HOST] [EMU]

The camera module now opens on the Home screen from `docs/GUI_DESIGN_SPEC.md`: six tiles
(Emulsion, Fusion, Exposure, Low Light, Develop, System) in a 2Ã—3 grid with their icons, plus
a Live View entry in the footer. The Quick Control Dial moves between tiles, SET opens one, and
INFO on a page returns to the tiles. Every JUMP opens on Home; the focused tile and all settings
stay in resident memory. The pages carry the camera's real controls: Emulsion has stock, grain,
highlights, contrast, KEEP CR2 and OUTPUT SIZE. Fusion has HDR, multi-exposure and blend. Low
Light has chroma NR. Develop keeps its three actions and status. System keeps its diagnostics.
Exposure and Live View only list their controls as unavailable, with the reason. Text uses the
shared 5Ã—7 alphabet (`gui/sl_gui_bitmaps.h`), so labels are mixed case, as in the spec, and
themed page rows include a 1 px charcoal separator between cards.

By the owner's choice, nothing is dithered any more. The Develop Lab maps each preview pixel to
its nearest palette colour (Q8.3c error diffusion removed). VIEW maps each pixel to the nearest
live neutral ink (ordered dither removed). Smooth gradients can now band (R-96).

| Check | Result |
| --- | --- |
| `tools/r78_check.py` (1.0.6 ROM, Unicorn) | PASS 26 scenario groups, 66 controls rejected. Covers Home six-tile navigation, mixed-case spec rendering + 24Ã—24 icons, INFO back to tiles, unavailable Exposure/Live View pages, and undithered VIEW and Develop Lab previews. New controls rejected with exact messages: `six_tile_home_skipped`, `info_does_not_return_home`, `q7b_view_dithered`, `q8_lab_preview_dithered`. |
| Build | Two clean builds byte-identical. `AUTOEXEC.BIN` 7,724 B `89139f6e8d26666b41a89e4f9586a260c9b571a431b5ba9bcf3f36c496acb4f1`; `SL/ENGINE.BIN` 109,524 B `02fb12e297e6c3c13450f975aa9346fd4bd3117006a88cd31b5bbce6e3564845`. Resident load + BSS 8,168 / 8,192 B. arm-none-eabi-gcc 13.2.1 20231009 (15:13.2.rel1-2). |
| Stack | Static worst frame 88 B (`draw_panel_body`); dynamic `sl_task` 984 / 4,084 B (3,100 B headroom), `ctrl_observer` 104 B, `gui_draw` 224 B. |
| Host gates | `q7_rom_check`, `loader_contract_check` (1.0.6 bootloader), `autoload_card self-test` (33 checks, 15/15 controls), `q7_card self-test` (35 checks, 5/5 controls), `q7_photo_check` (IMG_8676, IMG_9013; peak arena 685,584 B, stack 2,348 B): rc 0. `q84_cube_check` (IMG_8676): rc 0 (`cube-17-auto` 1.76 s, `cube-33-auto` 1.74 s, `cube-65-auto` 2.02 s, `cube-65-full` 2.45 s, `standard-fast` 1.78 s, `standard-full` 3.42 s ARM926 qemu wall). `q8_lab_check`: all L1â€“L13, E1, D1â€“D3 and mutant controls PASS; `IMG_8676` A1 panel Î”E00 without dithering PASS (PORTRA 2.90, VELVIA 4.62, TRI-X 0.78); `IMG_9013` stand-in STD panel Î”E00 5.78 (vs 5.37 dithered), CINE800T 7.29 blurred / 8.84 panel (vs 7.29 / 8.36 dithered, R-96). |
| Screens & candidate card | `camera_home.png` and `camera_emulsion.png` rendered from Unicorn frames and visually inspected; 64 MiB candidate FAT16 image `sl10_six_tile_fat16.img` verified 35/35 by `tools/q7_card.py` (staged locally under `artifacts/candidates/sl10-six-tile/`, not flashed and not committed). |

Self-review (M1 for the UI and preview-mapping change):

1. No new hardware assumption. The UI draws into the same 4-bit overlay and the same
   16-entry palette as before.
2. No new firmware address.
3. Nothing is carried over from another model.
4. Timing: 65Â³ cube development remains 2.02 s auto / 2.45 s full in QEMU ARM926 (within the
   50â€“80 s 30D estimate, under 1â€“2 min); the Lab nearest-colour map is simpler than error diffusion.
5. Nothing is flashed and no bootflag is written. The card files replace old ones like any update.
6. The r78 scenarios drive the real resident and module on Canon's ROM code. Every new behaviour
   has a demonstrated failing control (`six_tile_home_skipped`, `info_does_not_return_home`,
   `q7b_view_dithered`, `q8_lab_preview_dithered`).
7. Highest tag is `[EMU]`. Physical LCD appearance and undithered preview banding remain pending (R-96, R-100).

## JUMP opens full control through Canon's Menu request (2026-12-07, `platform/jump-full-control`) [SRC] [HOST] [EMU] [RE]

JUMP pressed in shooting IDLE now asks Canon for its own Menu GUI mode with the
same call Canon's MENU key makes (`0xFF825930(2, 0)`, RESEARCH Â§4am). The panel
opens inside that mode, so the Quick Control Dial and SET reach Silver Lantern
without the earlier "MENU, then DELETE" step. Closing with JUMP, MENU or DELETE
asks Canon for mode 0 and returns to shooting. Half-shutter, PLAY and capture
keep Canon's own handling. The resident's private LCD wake code is gone; Canon's
mode change turns the LCD on and off. The theme palette is now exactly the
GUI_DESIGN_SPEC Â§3 colours (AMBER was one step off), and OUTPUT SIZE reads FULL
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
| Host gates | `q7_rom_check`, `loader_contract_check` (1.0.6 bootloader), `autoload_card self-test`, `q7_card self-test`, `q7_photo_check` (IMG_8676, IMG_9013): rc 0. `q84_cube_check` (IMG_8676): rc 0. `q8_lab_check`: 2 failures, A1 CINE800T 7.29 / 8.36 Î”E00 on `IMG_9013`, which stands in for the private `_MG_2758` the Q8.4 evidence used; a clean `master` build (`afb93b74â€¦`, the recorded Q8.4 engine) fails the same two checks with identical numbers. `q8_color_check` (`IMG_8676`, `IMG_9013`, `IMG_9955`, `IMG_9963`): 8 failures (scenes 3â€“4 and 4-scene mean), identical to the clean `master` build (`afb93b74â€¦`) on the same four fixtures. |
| Merged branches | `make -C gui/offline test`: 207 incremental frames match full redraws, 14 simulator frames pixel-matched; `controls`: 12/12 mutants rejected. `pytest simulator/tests`: 63 passed. Desktop: 134 tests, 9 skipped, 1 failure (`test_frozen_surface_hashes`): this Windows checkout of `engine/src/cr2_decode.c` has CRLF endings; the index copy is LF and has no content diff, so the committed frozen file is intact. |

Self-review (M1, before the camera test):

1. The JUMP path uses Canon's own MENU-key request, traced in the 1.0.6 ROM
   (`0xFF825930` â†’ MainCtrl event 6 â†’ `0xFF81BE7C` â†’ SetGUIMode `0xFF825978`).
   Whether dial and SET reach the panel on the camera is not shown yet: R-100.
2. Every address is in RESEARCH Â§4am with its trace.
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
| Camera pair | Rebuilt after the last merge that could affect it: `AUTOEXEC.BIN` `c1df0871â€¦fd22`, `SL/ENGINE.BIN` `afb93b74â€¦4285`, identical to Q8.4. `payload/`, `runtime/sl_r78_30d.c`, `engine/src` and the freeze manifest are unchanged; freeze 37/37 OK. |
| Q8.4 ARM cube check | 16 checks pass. The Bayer control (`Q8_MUTANT=SWAP_BAYER`) is rejected on two genuine RAWs. |
| Engine | `make test`: 200 + 715 + 392 + 16 passed, including the new LJ92 restart/FF00 boundary groups (ported to `uint16_t` samples). |
| Experimental engine | film 489, hdr 785, multiframe 85, registration 103, scratch 427, sequence 431, sln 389, superresolution 61; 0 failures. |
| Desktop | 123 tests, 9 skipped, OK with two genuine 30D CR2s. |
| Desktop fixes | Queue persistence race: 0/40 failures (8/20 against the previous `jobs.py`). The orphaned settings timer test fails against the old `ui.py`. |
| Recovery facts | `tools/recovery_check.py` on 1.0.6: PASS, 23/23 mutants rejected (master R1â€“R11 plus branch checks as R12â€“R15). Lifecycle model OK. |
| GUI | 279 + 674 passed, 16/16 controls; offline GUI 13 frames pixel-matched, 9/9 mutants. |
| CF policy | 30,856 assertions with a genuine fixture, 6 mutation controls rejected; runtime suite green; fixed-shift proposal OK with its control failing. |

Self-review: items 1â€“3 are not affected, because no hardware or firmware claim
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
  17Â³, 33Â³ and 65Â³ grids, decoded both JPEG sizes, matched the DCIM and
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
| Q8.4 65Â³ cube, Fast JPEG | 1.63 s |
| Q8.4 65Â³ cube, Full JPEG | 2.22 s |
| Prepared 65Â³ Gold creative LUT, Fast JPEG | 1.52 s |

The historical Q7c JPEG took 274 s on the camera. Its byte-identical
rebuild on the same RAW used 8.29 s of ARM926 emulator CPU time. That
ratio gives a rough estimate of about 50â€“75 s for the two measured 65Â³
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


---

> **Older pre-Q7 verification entries (2026-11-30 to 2026-12-03)** have been archived to [docs/archive/VERIFICATION_pre_q7.md](docs/archive/VERIFICATION_pre_q7.md).
