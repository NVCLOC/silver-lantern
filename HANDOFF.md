# HANDOFF — Vulkan SR in the native desktop architecture

Status: **complete and pushed** (read this file before resuming; it is the
authoritative record for this assignment). Branch `photo/sr-vulkan-native`,
implementation commit `6f4a49f` (pushed and verified with `git ls-remote`); the
HANDOFF/RESULTS reproduction notes are a following docs checkpoint.

## Milestone log

- **2026-12-02, milestone 2 — verified and pushed.** Full matrix passed; one
  commit `6f4a49f` pushed to `origin/photo/sr-vulkan-native` and verified with
  `git ls-remote`. Camera engine, release gates and the 37-file photography
  freeze unchanged.

- **2026-12-02, milestone 1 — backend integration implemented.** Capability
  enumeration, VRAM budgeting, last-error diagnostics, desktop adapter,
  bridge flags/JSON, per-tile progress and cooperative cancellation, Python
  build/arg/probe plumbing, tests and a full-resolution benchmark tool are in
  the worktree. Baseline and post-change test results are recorded below.
- Benchmark (Windows, RTX 4060 + Radeon iGPU, 2 duplicated genuine 30D frames,
  3504x2334 active crop, scales 1x/1.5x/2x/3x): CPU wall 34.99/50.55/57.52/
  100.89 s; RTX 2.98/4.54/7.02/11.50 s; Radeon iGPU 5.51/5.51/8.50/11.07 s.
  CPU/GPU max difference 1 sRGB code at every scale; PSNR 102.44/94.07/106.81/
  92.68 dB (RTX) and 102.03/87.39/109.18/92.16 dB (Radeon). Full table:
  `engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md`.
  **No genuine 30D burst exists in the repository**, so the frame was
  duplicated; the report says so and does not claim detail gain.
- Full-resolution desktop agreement on real 30D RAW content (2 frames, 1.5x):
  CPU vs RTX max 1 code / 94.07 dB; CPU vs Radeon iGPU max 1 / 87.39 dB; CPU
  vs Linux lavapipe max 1 / 100.54 dB. Impossible device fallback is
  byte-identical to CPU on Windows.

## Original objective

Integrate the existing experimental Vulkan super-resolution backend into Silver
Lantern Digital Darkroom's native development architecture. Deliver GPU
capability detection, device selection, automatic CPU fallback, resource
budgeting, progress reporting, cancellation and actionable failure diagnostics.
Preserve CPU/GPU numerical consistency. Benchmark genuine full-resolution EOS 30D
sequences at native, 1.5x, 2x and experimental 3x where supported. Test Windows
and Linux, RTX 4060, Radeon integrated graphics and unsupported-device fallback.
Keep backend-specific changes modular and minimise changes to shared desktop
bridge code. Do not modify the camera engine or release gates. Follow AGENTS.md;
verify, commit and push.

## Base and workspace

- Base commit: `e25c03334b7675a3d51b0b8172c136fa48e4eba1`
  (`docs: correct the Vulkan SR and sensor calibration commit attributions`).
- Branch: `photo/sr-vulkan-native` (created from the detached worktree HEAD).
- Worktree: `C:/Users/Ari/.t3/worktrees/silver-lantern/sr-vulkan-native-3518`.
- Main checkout `master` is **not** touched.
- Assignment start: 2026-12-02.

## Existing architecture (as found at the base commit)

- `engine/experimental/superresolution/` — portable CPU reference (`sr.c`/`sr.h`),
  optional Vulkan compute backend in `gpu/vulkan/` (`sr_vk.c`, `vk_loader.c`,
  committed SPIR-V, vendored Khronos headers, tests and benchmark).
- `desktop/native/sequence.c` — desktop sequence adapter: develop → register →
  fuse (denoise or super-resolution) → film → encode, with journaled bands.
  It already selects `sf_scale` and calls `sl_sr_reconstruct`, but always with
  the CPU backend defaults.
- `desktop/native/bridge.c` — CLI bridge (`develop`, `preview`, …). It parses
  `--fusion` and `--sr-scale`; no SR backend/device/memory flags and no GPU
  diagnostics in its JSON.
- `desktop/darkroom/engine.py` — the one place the bridge build is described.
  It did not compile `sr_vk.c`/`vk_loader.c` or define `SL_SR_ENABLE_VULKAN`.
- `desktop/darkroom/ui.py` — Tk UI; fusion/scale selection exists.
- `desktop/darkroom/jobs.py` — cancels a running job by terminating the bridge
  process; outputs are written to `.part`.
- Frozen surface: `docs/PHOTOGRAPHY_FREEZE.sha256` (37 files). Not touched.
- Camera policy/release gates: not touched.

## Design decisions (recorded before implementation)

1. **Keep the backend contract in the experimental module.** Capability
   enumeration and device budgeting live beside `sr_vk.c` in
   `engine/experimental/superresolution/gpu/vulkan/`; no Vulkan type enters
   `engine/src` or the embedded engine. `sr_vk.h` stays Vulkan-type-free.
2. **A thin desktop adapter owns bridge-specific mapping.**
   `desktop/native/sr_gpu.c/.h` parses `auto|cpu|vulkan`, maps device selection
   and renders the `gpu-probe` JSON. `bridge.c` gains only flag parsing and one
   command branch; `sequence.c` gains only the option plumbing, report fields
   and per-tile progress/cancel hook.
3. **Default `auto` for super-resolution.** The desktop path asks for Vulkan
   when the build supports it and the machine provides a usable device, and
   completes on the CPU with a reason otherwise. `--sr-backend cpu` remains the
   explicit reproducible reference; `--sr-backend vulkan` requests the GPU but
   still completes on the CPU (with the reason) rather than failing the export.
4. **Budget is enforced before allocation.** `--vram-budget-mb` caps backend
   device allocations (default 256 MiB). The backend refuses a tile that would
   exceed the cap or the device-local heap, reports the numbers, and the caller
   finishes that tile and the run on the CPU.
5. **Progress and cancellation go through the existing tile callback.** The
   sequence adapter reports per-tile progress inside a band and returns a
   cancellation result at a tile boundary; finished bands stay journaled.
6. **CPU/GPU agreement is a test gate, not an assumption.** A desktop-level
   test compares CPU and Vulkan output on the same sequence and requires
   byte-identical fallback on refusal. Existing `sr_vk_test` agreement checks
   remain.
7. **No genuine 30D multi-frame sequence exists in the repository.** The five
   available fixtures are single, unrelated captures (verified EXIF). The
   benchmark harness accepts a real sequence/SLN when supplied; the recorded
   run states exactly what input was used and does not label synthetic sampling
   as a genuine sequence. R-70 remains open.

## Implementation checklist

- [x] `sr_vk.h/.c`: device enumeration/capability struct, per-context VRAM
      budget, last-error reason, device budget in counters.
- [x] `sr.h/.c`: `vram_budget` opt, budget/device fields in stats, use the
      backend last-error as the fallback reason.
- [x] `desktop/native/sr_gpu.c/.h`: backend parsing, probe JSON, probe command.
- [x] `desktop/native/sequence.c/.h`: backend/device/budget plumbing, report
      fields, per-tile progress and cancellation.
- [x] `desktop/native/bridge.c`: `gpu-probe`, `--sr-backend`, `--sr-gpu`,
      `--vram-budget-mb`, backend diagnostics in `OK` JSON.
- [x] `desktop/darkroom/engine.py`: compile the optional backend, expose probe
      and the new develop flags; MSVC `/Brepro`.
- [x] Desktop tests: CPU/GPU agreement, refusal fallback, probe JSON, budget
      refusal (`sr_vk_test`).
- [x] Build/test matrix: WSL/Linux lavapipe + Windows RTX 4060 + Radeon iGPU +
      unsupported-device fallback.
- [x] Full-resolution benchmark at 1x/1.5x/2x/3x, results recorded honestly.
- [x] Docs (`docs/DESKTOP_PIPELINE.md`, SR docs, VERIFICATION/RISK), commit, push.
      (Push pending at the time this line was written.)
- [x] `test_sequence.c` genuine fusion reference now develops through
      `cr2_frame` (matching `seq_run` geometry); the previous path used the
      frozen raster decoder and could not feed the frame store.

## Verification commands and latest results

Baseline (before edits): engine CPU 61/61; engine Vulkan 61/61 + 16/16
(lavapipe); desktop native 20/20 synthetic (genuine fusion skipped without
`SL_TEST_CR2`); desktop core 23/23.

Post-change:
- Engine CPU: `make test` → **61/61**.
- Engine Vulkan: `VK_ICD_FILENAMES=.../lvp_icd.json make test-vk` → **61/61**
  and **24/24** (probe, budget, agreement, mask); ASan/UBSan **24/24**.
- No ICD: `VK_ICD_FILENAMES=/nonexistent ./sr_vk_test` → **13/13**, actionable
  ICD reason, byte-identical CPU image.
- Windows GPUs: `sr_vk_test.exe --require-gpu --gpu 0` → **26/26** (RTX 4060);
  `--gpu 1` → **26/26** (Radeon iGPU); max 1 code, 90.96/89.71 dB.
- Desktop native with `SL_TEST_CR2=IMG_8676.CR2`: `test_sequence` **36/36**,
  `test_hidpi` pass, `test_cr2_frame` **15/15** (dcraw comparison skipped).
- Desktop Python: Windows **61 tests OK** (9 skips); WSL **61 tests OK**
  (9 skips), with lavapipe.
- Cancellation: SIGINT at `superres band 2/73` → `ERR ... cancelled ...`, no
  output; resume reported `bands_resumed: 2` and completed.
- Full-resolution agreement: max 1 sRGB code at 1x/1.5x/2x/3x on RTX and Radeon,
  1.5x on lavapipe; PSNR 87.39-109.18 dB.
- Frozen gate: **37/37**.
- Reproducible builds: Linux bridge
  `2fc1cbd47ad1d5b824fad13eea9f6fb1b60260cae98f3cfa38c3f1c4c5f6fc41`
  twice; Windows `/Brepro` bridge
  `B9C5DB020EAE4C1CFE1A82296342F50DD4BDE4171379317606CACA04186E60AA`
  twice.
- Exact per-check table and self-review: `VERIFICATION.md`, section
  "Vulkan SR in the desktop bridge (2026-12-02...)".

## Immediate next action

Re-read `git status`, review the full diff, commit the verified change set and
push `photo/sr-vulkan-native`. If resuming after a commit, check `git log -1`
and `HANDOFF.md` for anything still unverified; no camera or release work is
part of this assignment.
