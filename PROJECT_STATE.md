# PROJECT_STATE — Silver Lantern (Canon EOS 30D Digital Film Engine)

_Last updated for the desktop photography integration (`integration/desktop-photography-10`)._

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

## Current status (one line)

**2026-12-02, desktop photography integration `[SRC]` `[HOST]`, offline; no camera claim.**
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
- Vulkan super-resolution is wired into the desktop bridge (`--sr-backend auto|cpu|vulkan`,
  `--sr-gpu`, `--vram-budget-mb`, `gpu-probe`); the default is auto with CPU fallback and
  byte-identical refusal output. Full-resolution 1x/1.5x/2x/3x CPU/GPU agreement is at most
  1 sRGB code (R-75, `RESULTS_DESKTOP.md`).
- Not yet in the bridge: HDR fusion (R-74), the `sl_fx` film engine (R-73) and 16-bit
  film/fusion (R-68). Duplicate risk IDs reconciled (R-69-R-75; the platform keeps
  R-62/R-63).

**2026-12-02, Vulkan SR desktop integration `[SRC]` `[HOST]`, offline; no camera claim.**
- `photo/sr-vulkan-native` (isolated worktree from `e25c033`) compiles the optional
  backend into the desktop bridge instead of leaving it standalone. New
  `desktop/native/sr_gpu.[ch]` is the only bridge-side translation layer; `sequence.c`
  gained backend/budget plumbing, report fields, per-tile progress and cooperative
  cancellation; `bridge.c` gained `gpu-probe` and the three SR backend flags.
- Capability detection: `sr_vk_enumerate()` reports each physical device's type,
  API/driver, heap, compute limits, supported state and exclusion reason. `gpu-probe`
  renders it as JSON; `--sr-gpu` selects an index and auto prefers discrete then
  integrated.
- CPU fallback: `auto` (desktop default) and explicit `vulkan` requests complete on the
  CPU when the loader, ICD, device, limits, allocation or budget refuse. The reason is
  in `sr_backend.fallback_reason`; an impossible device and an over-budget run produce
  the byte-identical CPU image.
- Resource budget: `--vram-budget-mb` (default 256) is checked before every device
  allocation and against the device-local heap; a tile that does not fit is refused
  with its projected size and completed on the CPU.
- Progress/cancel: progress advances per reconstruction tile within journaled bands;
  Ctrl+C/SIGTERM stops at a band/tile boundary and keeps finished bands for resume.
- Measured full-resolution 30D content (2 duplicated genuine frames; no genuine burst is
  present), 1x/1.5x/2x/3x: CPU 34.99/50.55/57.52/100.89 s; RTX 4060
  2.98/4.54/7.02/11.50 s; Radeon iGPU 5.51/5.51/8.50/11.07 s. CPU/GPU max difference
  1 code at every scale; PSNR 102.44/94.07/106.81/92.68 dB (RTX) and
  102.03/87.39/109.18/92.16 dB (Radeon).
- Tests: engine suite 61/61; Vulkan agreement/probe/budget suite 26/26 on the RTX 4060
  and Radeon iGPU, 24/24 on lavapipe, 13/13 with no ICD; desktop bridge probe and
  full-resolution agreement/refusal tests pass on Windows and Linux. Photography freeze
  37/37; camera policy and release gates untouched. Residual R-75;
  `engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md`.

**2026-12-02, experimental HDR reconstruction `[SRC]` `[HOST]`, offline; no camera claim.**
- `photo/hdr-reconstruction-7c3a` (isolated worktree from `5c81b25`) adds
  `engine/experimental/hdr/`, a tiled linear-light reconstruction from 2–64 bracketed
  RAW exposures. It reuses `sl_reg_result`/`sl_reg_tile_info` for subpixel transforms,
  confidence and local motion, normalises every sample by its linear exposure, and
  fuses radiance with saturation, shadow, read/shot-noise and confidence weights.
  Deghosting compares each sample with a single best-exposed reference radiance and
  adds registration moving-tile rejection. Output is high-precision double radiance
  with an optional adjustable-tone-mapped 16-bit display callback.
- Host regression: **528 passed, 0 failed** (`make test`), **528 passed** under
  ASan/UBSan (`make asan`). Known step-wedge radiance 0.002–32 within 4% per band;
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
- [ ] Pin the bootloader entries, the `AUTOEXEC.BIN` load base and the `0x00810000` image on a
      read-only dump; `bl_match` in `payload/runtime/task.c` stays a labelled sibling
      comparison until then.
- [ ] Make the emulator claim reproducible: commit `tools/emu_boot.py`, automate clone-vs-ROM
      check, add image-size guard to `build.sh` (done).
- [x] Validate the normal-startup lifecycle in Canon's real 1.0.6 code (2026-12-01):
      `payload/startup/` + `tools/startup_lifecycle_emu.py`; 14 checks, 7/7 controls. The
      loader is still absent, so this is `[EMU]` only (`docs/NORMAL_STARTUP_ALPHA.md`).
- [ ] Read-only dump FIR for the bootloader, sector 0/1 and the ROM-manager stores (M1 review
      first); this is the next evidence step for route B.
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
