# HANDOFF — Desktop darkroom library, batch queue and workflow completeness

Resume point for another model. This file is the authoritative progress record for this
worktree; conversation history is not.

## Objective

Improve Silver Lantern Digital Darkroom's desktop usability and workflow completeness:

- organized recipe and LUT library, with recipe import/export
- batch development with per-job settings
- persistent job queue with progress, cancellation and resumable jobs
- deterministic output naming and clear, actionable error reporting
- coherent digital-darkroom visual identity, no unnecessary third-party dependencies and
  no AI-generated artwork
- originals (CR2) read-only; existing SLN interoperability preserved
- desktop stays at its own 64-exposure limit (the camera's 8-exposure policy is unrelated)
- modular additions; the native photography bridge and frozen engine are not rewritten

## Location and provenance

- Worktree: `C:/Users/Ari/.t3/worktrees/silver-lantern/desktop-library-batch-3388`
- Branch: `photo/desktop-library-batch`
- Base commit: `e25c033` (`docs: correct the Vulkan SR and sensor calibration commit attributions`)
- Created with `git worktree add -b photo/desktop-library-batch <path> e25c033`.
- Main repository is untouched; this worktree has no other worker's uncommitted files.

## Constraints in force

- Follow `AGENTS.md`: WSL Bash for POSIX/Linux commands; native Windows `git.exe` for remote
  operations if WSL auth is unavailable; never force-push; stage only owned paths.
- No changes to `engine/` (frozen alpha), `desktop/native/` (native bridge), `.sln` format,
  release artifacts, firmware, or other workers' files.
- No third-party Python dependencies. Tkinter + stdlib only. Vendored TkDND untouched.
- No AI-generated artwork. The UI uses Tk widgets and the existing Silver Lantern icon.
  Screenshots use a programmatically generated test chart, not a user photograph.
- Do not claim `[PHOTO]`; this is `[SRC]` `[HOST]` desktop work.

## Implementation decisions

1. **Library data model** (`library.py`)
   - Recipe JSON schema `silver-lantern/recipe` v1, versioned and portable.
   - Built-ins are generated from `engine/profiles/*.film`; user recipes are individual
     atomic JSON files under `paths.recipes_dir()`.
   - Recipes store a LUT descriptor (name/filename/SHA-256/size), not a machine path.
     Calibration is session input, not part of the look, so applying a recipe preserves it.
   - LUTs are validated before copying: `.cube` needs `LUT_3D_SIZE` 2..65 with enough data
     lines; `.sl3d` needs magic, 2..65 and exact `8+n³×3` length. Managed copies are
     de-duplicated by SHA-256; removing one never touches the source.
2. **Naming** (`naming.py`)
   - Stem-only patterns, escaped braces, explicit token table, illegal character and
     Windows reserved-name handling, format extension exactly once, and collision-safe
     `-2/-3` names. Overwrite is explicit.
   - Batch planning also receives outputs already taken by queued jobs, so two separate
     queue actions cannot target the same path.
3. **Shared planner** (`develop.py`)
   - One validation/argument path used by batch and tests. Keeps the bridge untouched and
     encodes the desktop 1..64 limit, high-precision restrictions, source aliasing refusal,
     LUT presence, and DNG/LUT refusal.
4. **Persistent queue** (`batch.py`)
   - One atomic `batch/queue.json`; each job stores its complete settings snapshot, source
     descriptors, output path, work root, exact arguments and cleanup paths.
   - On load, `running` becomes `interrupted`; queued/interrupted jobs are only submitted by
     an explicit Resume. A corrupt queue is quarantined, not overwritten.
   - Cancel terminates the process and removes `.part`; the work root remains for the native
     journal. Retry reuses identical arguments and work root, so registered denoise/SR
     resumes. Retrying a done job creates a new queue entry with a fresh output name.
   - Closing the app marks running jobs interrupted unless their output was already committed.
5. **Job manager fix** (`jobs.py`)
   - Cancellation can race `Popen` startup (the UI can press Cancel while the process object
     is still absent). The worker now checks `cancelled` immediately after starting the
     process and terminates it before reading stdout. A bounded bridge log and
     `error_hint` are retained.
6. **Error reporting** (`errors.py`)
   - Raw `ERR` text is retained; stable phrases map to a short summary and an actionable
     hint. Queue Details shows snapshot, output, error, hint, log tail and result.
7. **UI** (`theme.py`, `ui_library.py`, `ui_batch.py`, `ui.py`)
   - Programmatic charcoal/amber identity; aperture mark on a Canvas; existing project icon.
   - Library is a dedicated window (owned by the main window) with recipe search and LUT
     management, because the right sidebar is too short once the queue dock is visible.
   - The queue is a bottom dock with per-job rows, overall progress, resume/cancel/retry/
     remove/details/clear, and a compact add-job strip. Minimize collapses the table and add
     strip. The desktop limit and read-only originals are stated in the dock.
   - Applying a recipe updates the Film controls; the Library action remains available while
     other jobs run.

## Completed changes

- [x] Worktree/branch from `e25c033`; baseline understood (57 tests, one intermittent cancel
      failure reproduced).
- [x] `paths.py`: library, LUT, batch and exports locations.
- [x] `naming.py`, `develop.py`, `errors.py`, `library.py`, `batch.py`.
- [x] `jobs.py` cancellation-race fix, bridge log tail, error hints.
- [x] `theme.py` and the darkroom palette; existing icon.
- [x] `ui_library.py` Library window, recipe apply/save/import/export/delete, LUT
      import/use/remove/clear.
- [x] `ui_batch.py` persistent queue dock, per-job settings snapshots, batch planning,
      progress, cancellation/retry/remove/details, output naming and overwrite control.
- [x] `ui.py` integration, Library button, queue dock, recipe actions, close/interruption
      handling, tracked Tk `after` cleanup.
- [x] Tests: naming, library/LUT, develop validation, queue persistence/interruption/resume,
      startup cancellation race, real CR2/SLN batch and real journal resume, UI workflow.
- [x] Real fixture verification and synthetic screenshots.
- [x] Docs: `desktop/README.md`, `docs/DESKTOP_LIBRARY_BATCH.md`, `VERIFICATION.md`,
      `PROJECT_STATE.md`.
- [x] Final full suite with real fixtures: 103 tests, 9 skipped, 75.030 s, OK; no-fixture
      suite: 103 tests, 21 skipped, 22.237 s, OK.
- [x] Primary implementation commit `7fe3c32` (`desktop: add recipe/LUT library and persistent
      batch queue`) and the follow-up queue-start semantics commit, pushed to
      `origin/photo/desktop-library-batch`. Use `git log e25c033..HEAD` for the exact tip.
- [ ] Optional follow-up: record the final docs commit SHA (the implementation commit is
      already recorded in `VERIFICATION.md`).

## Verification commands and latest results

From the worktree root in PowerShell:

```powershell
$env:SL_DARKROOM_HOME="$env:TEMP\sl-full-home"
$env:SL_DARKROOM_BUILD="$env:TEMP\sl-darkroom-build"
$env:SL_TEST_CR2="C:\Users\Ari\.t3\projects\silver-lantern\artifacts\fixtures\canonraw\IMG_8676.CR2"
$env:SL_TEST_CR2_2="C:\Users\Ari\.t3\projects\silver-lantern\artifacts\fixtures\canonraw\IMG_9013.CR2"
python -m unittest discover -s desktop/tests -v
```

Latest result: **104 tests, 9 skipped, 72.093 s, OK** (Windows, Python 3.12.10, MSVC bridge).
Without `SL_TEST_CR2`, the same suite runs 104 tests with 21 skipped in 20.000 s, OK.
The 37 frozen photography hashes pass. The initial Tk `after`-script noise from destroyed
test roots was fixed by tracking/cancelling callbacks and a `_closing` guard.

Targeted real tests:

```powershell
python -m unittest desktop.tests.test_batch_real -v
```

Latest result: 3 tests OK. Real evidence:

- two genuine CR2 inputs → 3504x2334 JPEG, 482,323 bytes, original SHA-256 unchanged;
- two-entry SLN → developed entries, container SHA-256 unchanged;
- denoise cancelled at progress 0.5546 (`denoise band 9/37`), no output/`.part`, retry
  completed with `bands_resumed: 9`, `bands_rendered: 28`, output 24,535,148 bytes,
  original SHA-256 unchanged.

Screenshots (synthetic demo workspace):

- `docs/screenshots/desktop-library-batch/01-library.png`
- `docs/screenshots/desktop-library-batch/02-queue-running.png`
- `docs/screenshots/desktop-library-batch/03-queue-complete.png`

No user photograph is in the screenshots. They were captured with a PrintWindow-based
script so only the Silver Lantern windows were read; no desktop pixels were captured.

## Known limitations / unresolved work

- Recipe export does not bundle the LUT binary; importing a recipe without the LUT warns
  and applies the look without that LUT. This is deliberate and documented.
- Batch development writes images only; SLN export stays a single-session action.
- A cancelled unregistered blend restarts on retry; only registered fusion resumes bands.
- Queue JSON is version 1; a future schema must add a migration rather than overwrite.
- `git push` is complete. `origin/photo/desktop-library-batch` contains the implementation
  commit `7fe3c32` and the subsequent verification/handoff documentation commits. Verify the
  tip with `git ls-remote origin refs/heads/photo/desktop-library-batch`.
- Optional extra confidence: run the same suite under WSL if WSL tooling is available; the
  Windows/MSVC bridge and real-fixture results above are the recorded evidence.
- The screenshot capture script and demo script live only under `%TEMP%` (not repository
  files); the committed screenshots are the deliverable.

## Immediate next actions

1. The assignment is complete on `photo/desktop-library-batch`; the implementation commit is
   `7fe3c32`, followed by documentation commits on the same branch.
2. If a reviewer requests another frontend/host pass, use the commands above; do not rewrite
   the native bridge or engine to satisfy a UI request.
3. Do not merge or force-push; hand the branch to the integrator.
# HANDOFF — Silver Lantern Digital Darkroom HDR + Advanced Film Integration

Last updated: 2026-12-02 (integration complete; pushed)

## 1. Objective & Scope Restrictions

Complete integration of the existing experimental HDR reconstruction (`engine/experimental/hdr`)
and advanced film look (`engine/experimental/film`) modules into Silver Lantern Digital Darkroom:

1. Connect exposure-normalized HDR reconstruction to genuine CR2 sequences (and SLN containers),
   subpixel registration (translation + rotation), local-motion rejection & deghosting, EXIF
   exposure metadata, and adjustable tone mapping ending in explicit C2 sRGB (and headroom-scaled
   16-bit linear DNG).
2. Integrate advanced film tonal response (log-domain curve, toe, shoulder, pivot, hue),
   exposure-dependent grain (shadow boost, highlight falloff, size), halation (radius, threshold,
   red shift), two-scale bloom (tight bloom + wide veil), shadow/highlight colour tints, and look
   presets across preview, 8-bit standard export, and high-precision 16-bit TIFF export without
   unnecessary 8-bit quantization.
3. Maintain explicit color-space contracts (`C0 sensor -> C1 linear / C1_HDR -> [WB+CCM+tonemap] ->
   C2 sRGB -> LUT (C2->C2) -> Film (C2->C2) -> encode`; DNG strictly C1 scene-linear refusing LUT
   and film), consistent LUT-then-film ordering, non-destructive settings sidecar, and
   preview-to-final consistency.
4. Validate genuine full-resolution EOS 30D photography (`3504x2334`), numerical accuracy, memory
   consumption, and visual results. Clearly distinguish synthetic HDR benchmarks and
   CR2-derived simulations from genuine multi-shot bracketed captures (no genuine same-scene
   bracketed capture exists in repository fixtures).
5. **Hard scope gates (DO NOT VIOLATE):**
   - Preserve the 37-file camera photography freeze (`docs/PHOTOGRAPHY_FREEZE.sha256`).
   - Do NOT modify native camera startup, recovery, `arm_alpha/`, `firmware/`, `payload/`,
     `runtime/`, `host_alpha/`, or Vulkan super-resolution (`engine/experimental/superresolution/gpu/vulkan/`).
   - Follow `AGENTS.md`: no subagents, run Linux builds/tests via WSL Bash, preserve others' work,
     automated regression tests + negative controls + reproducible builds, commit and push verified
     checkpoints to the assigned remote branch.

## 2. Worktree & Git Identity

- **Base commit:** `e25c03334b7675a3d51b0b8172c136fa48e4eba1` (`docs: correct the Vulkan SR and sensor calibration commit attributions`)
- **Branch:** `integration/hdr-film-darkroom-75ac`
- **Final integration commit:** `a6c5085fd1cddeac47c28985b94bf238ec1fcabb`
- **Remote:** `origin/integration/hdr-film-darkroom-75ac` (verified at the same SHA)
- **Isolated worktree:** `C:\Users\Ari\.t3\worktrees\silver-lantern\integration-hdr-film-da-42a54c8c740c2b44`
- **WSL path:** `/mnt/c/Users/Ari/.t3/worktrees/silver-lantern/integration-hdr-film-da-42a54c8c740c2b44`
- **Real EOS 30D CR2 fixtures (private, read-only, never committed):**
  `C:\Users\Ari\.t3\projects\silver-lantern\artifacts\fixtures\canonraw\`
  - `IMG_8676.CR2`: 2025:07:04 16:43:45, `1/640s`, `f/5.6`, ISO 100 (daylight scene)
  - `IMG_9013.CR2`: 2025:07:04 21:34:36, `5.0s`, `f/5.6`, ISO 100 (night scene)
  - `IMG_9955.CR2`: 2026:03:21 15:12:13, `1.0s`, `f/5.6`, ISO 640 (97.5% clipped frame)
  - `IMG_9963.CR2`: 2026:03:21 15:28:02, `1/4000s`, `f/5.6`, ISO 1600 (daylight scene)
  - **Important:** These are 4 separate captures from different times/scenes, NOT a genuine
    bracketed HDR capture of one scene.

## 3. Architecture & Implementation Decisions

1. **16-bit & Bounded-Memory Streaming Advanced Film (`engine/experimental/film/sl_fx16.{h,c}`):**
   - Keep `sl_fx.c` untouched for ARM cross-compile / tiny stack compatibility (`make cross`).
   - Add `sl_fx16.{h,c}` sharing `sl_fx_params_t`, `sl_fx_t`, `sl_fx_compile`, `sl_fx_pixel`, and
     `sl_fx_grain_weight`:
     - `sl_fx_stream_t`: bounded-memory band-streaming 8-bit renderer (`O(W * (band_h + 2*halo))`),
       bit-identical to `sl_fx_render_image` using exact O(1) sliding-window 3-pass box blur.
     - `sl_fx16_render_rect` / `sl_fx16_render_image`: native 16-bit C2 sRGB -> Q16 linear ->
       `sl_fx_pixel` -> 16-bit C2 sRGB -> 16-bit halation/bloom/veil -> 16-bit exposure-dependent
       grain (zero 8-bit quantization).
     - `sl_fx16_stream_t`: bounded-memory band-streaming 16-bit renderer, bit-identical to
       `sl_fx16_render_image`.
2. **HDR Tone-Mapping Linear Output (`engine/experimental/hdr/sl_hdr.{h,c}`):**
   - Add `sl_hdr_tonemap_linear(cfg, radiance)` returning display-linear `[0, 1]` before gamma so
     the Darkroom encodes exact IEC 61966-2-1 sRGB C2 (8-bit or 16-bit) while keeping
     `sl_hdr_tonemap_channel` and all 785 existing HDR tests 100% intact.
3. **CR2 EXIF Exposure Extraction (`desktop/native/cr2_exif.{h,c}` & `desktop/darkroom/exif.py`):**
   - Read `ExposureTime` (33434), `FNumber` (33437), `ISOSpeedRatings` (34855), with APEX fallback
     (37377/37378), directly from read-only CR2 files (and SLN-extracted temp CR2s).
   - Compute relative linear exposure `E_i = (t_i * ISO_i / N_i^2) / E_ref` (`exposure[ref] = 1.0`).
   - Support explicit `--exposures` override; refuse explicitly if required exposure metadata is
     absent and no override is supplied.
4. **HDR Sequence Pipeline (`desktop/native/hdr_seq.{h,c}`):**
   - Stage decoded sensor-order 16-bit Bayer CFA rows (`cr2_frame.c`) into bounded storage-backed
     `sl_scratch` (`channels = 2`, 3x smaller than RGB16).
   - Build exposure-normalized downsampled luma planes from the Bayer store and run
     `sl_reg_estimate` against `reference` (subpixel translation, rotation, confidence, motion
     tiles). Small planes shrink the registration tile so the estimator still has enough
     textured tiles. A frame with a supported geometric fit (`textured >= 8`, `inliers >= 8`)
     is accepted even when moving content/clipping depresses the whole-plane confidence; the
     bridge keeps a 0.5 weight floor so the bright frame still supplies shadow detail, and
     `sl_hdr` deghosts its moving tiles.
   - Feed `sl_hdr_process` band-by-band (`y_begin..y_end`) through a bilinear RGGB demosaic row
     source that handles rotation when `seq_rotation_extent > SEQ_ROT_EPS_PX` (single interpolation
     in linear camera DN).
   - Route `rad_cam[3]` by output contract:
     - `dng`: scale by `dng_scale = max(1.0, 1.0 / min_used_exposure)` into 16-bit `LinearRaw`, set
       `BaselineExposure = log2(dng_scale) + push_ev`, publish `AsShotNeutral = 1/wb`, refuse LUT &
       film.
     - `tiff16`: ref WB + CCM -> `sl_hdr_tonemap_linear` -> 16-bit sRGB (C2) -> `sl_lutf_apply_u16`
       -> `sl_fx16_stream` -> `sl_hidpi_row` + optional output preview.
     - `jpeg` / `tiff`: ref WB + CCM -> `sl_hdr_tonemap_linear` -> 8-bit sRGB (C2) -> journaled
       bands -> `sl_lutf_apply_u8` -> `sl_fx_stream` -> JPEG/TIFF + optional output preview.
5. **Preview-to-Final Consistency (`desktop/native/preview_reg.{h,c}`, `bridge.c`):**
   - Preview uses `sl_fx` (matching `develop` and `develop16`), LUT-before-film ordering, and for
     `fusion == "hdr"` runs exposure-normalized proxy registration + `sl_hdr_process` +
     `sl_hdr_tonemap_linear` -> C2 sRGB -> LUT -> `sl_fx`. The preview bridge receives PPM
     proxies, so the desktop computes the same `t * ISO / N^2` ratios from the session EXIF
     (or the explicit override) and passes them as `--exposures`; the transform cache includes
     the ratios (cache version 2).
6. **Non-Destructive Settings & UI (`desktop/darkroom/{model,profiles,processing,engine,preview,ui}.py`):**
   - Backward-compatible `FilmSettings` fields for advanced film controls and HDR settings.
   - `fusion="hdr"` supported across CR2/SLN and 8-bit/16-bit formats; `denoise`/`superres` remain
     8-bit-only (preserving existing validation semantics).
   - 16-bit TIFF allows LUT + advanced film; Linear DNG stays C1 scene-linear (refusing LUT & film).

## 4. Latest Verification Results

- `sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256`: **37/37 OK**
- `make -C engine/experimental/hdr clean test asan`: **785 passed, 0 failed** (ASan + UBSan clean)
- `make -C engine/experimental/film clean test asan`: **489 passed, 0 failed** (ASan + UBSan clean)
- `make -C engine/experimental/registration clean test`: **103 passed, 0 failed**
- `make -C desktop/native test`: **87 synthetic HDR checks, 0 failed**; with genuine fixtures:
  `SL_TEST_CR2=IMG_8676.CR2 SL_TEST_CR2_DIR=<dir> ./test_hdr_seq`: **109 passed, 0 failed**
  - Full-resolution EOS 30D 3504x2334 TIFF16 and DNG both > 40 MB; peak RSS < 1.5 GiB gate.
  - The two CR2 inputs are the same capture duplicated: a pipeline/numerical test, **not** a
    genuine same-scene bracketed capture.
  - Synthetic bracket: -2/0/+2 EV, known subpixel shift + rotation, moving object; highlight
    radiance 3.0 recovered, shadow 0.035, deghost on/off control, wrong-exposure control,
    DNG/TIFF16 agreement < 0.002 MAE, DNG refuses LUT/film, TIFF16 refuses legacy film.
- `python -m unittest discover -s desktop/tests`: **70 tests OK, 9 skipped** (skips need
  `tifffile`, not a fixture). Includes 16-bit HDR TIFF + LUT + advanced film (>1000 distinct
  16-bit codes), linear DNG contract, argument ordering, sidecar roundtrip and Advanced-tab
  persistence.
- Real HDR preview vs 8-bit HDR export: **mean 1.957 sRGB codes, p99 17**.
- `git diff --check`: clean. Toolchains: WSL Ubuntu 24.04 gcc 13.3.0 / Python 3.12.3;
  Windows Python 3.12.10 with tkinter.

## 5. Completed Changes

- Created isolated worktree from `e25c033` on branch `integration/hdr-film-darkroom-75ac`.
- Added `sl_hdr_tonemap_linear()` to `engine/experimental/hdr/sl_hdr.{h,c}` (display-linear
  `[0,1]` tone-mapping helper for exact C2 sRGB encoding) + unit tests and controls.
- Added `engine/experimental/film/sl_fx16.{h,c}` (exact 16-bit sRGB LUTs, exact O(1)
  sliding-window box blur, native 16-bit renderer, bounded-memory 8-bit `sl_fx_stream_t` and
  16-bit `sl_fx16_stream_t`) + Makefile and tests.
- Added `desktop/native/cr2_exif.{h,c}` (read-only EXIF exposure parser + relative exposure
  computation with APEX fallbacks and refusal controls).
- Added `desktop/native/hdr_seq.{h,c}` (bounded Bayer staging, exposure-normalized
  registration, rotation-aware bilinear RGGB row source, `sl_hdr_process` band fusion,
  tone mapping to C2 sRGB8/16 or C1 DNG, memory accounting, optional output preview).
- Updated `desktop/native/{preview_reg,sequence,bridge}.{c,h}` and the Makefile: HDR preview
  with exposure-normalized proxies and cache version 2, advanced/legacy film selection,
  `--fusion hdr`, `--hdr-*`, `--film-engine`, `--look`, advanced overrides, SLN 16-bit/HDR
  support and output preview.
- Updated `desktop/darkroom/{model,profiles,processing,engine,ui}.py`: HDR/advanced-film
  settings with sidecar persistence, Advanced tab, HDR controls, fusion validation, bridge
  arguments and DNG look/LUT bypass.
- Added `desktop/tests/test_hdr_film_integration.py` and HDR UI/preview tests; updated the
  processing module count test.
- Updated `docs/{DESKTOP_PIPELINE,DESKTOP_DARKROOM,HDR_RECONSTRUCTION,EXPERIMENTAL_FILM,HIGH_PRECISION_EXPORT,PHOTOGRAPHY_STATE}.md`, `desktop/README.md`, `RISK_REGISTER.md`,
  `VERIFICATION.md`, `PROJECT_STATE.md`, `ROADMAP.md` and this handoff.

## 6. Unresolved Work & Risks

- [x] Milestone 1: 16-bit/streaming advanced film and display-linear HDR tone mapping.
- [x] Milestone 2: native CR2 EXIF, HDR sequence bridge, registered HDR preview, native tests.
- [x] Milestone 3: desktop model/UI/engine integration and tests.
- [x] Milestone 4: full-resolution genuine-CR2 (duplicated pair) + synthetic validation,
  docs, freeze/scope gates.
- [ ] **Genuine same-scene bracketed EOS 30D capture**: none exists in the repository. The
  full-resolution HDR result is a duplicated-capture pipeline/numerical test. Capture a real
  handheld bracket (with EXIF shutter/ISO) before any photographic HDR claim (R-74).
- [ ] **Camera-side HDR/film**: the bridge and desktop are host-only; no camera runtime, ARM,
  DIGIC II timing or memory claim. The 37-file photography freeze is unchanged.
- [ ] **Denoise/SR at 16 bits**: still 8-bit by design (R-68). The 16-bit path supports blend,
  HDR, LUT and the advanced film stream.
- [ ] **Sensor noise calibration** for HDR read/shot weights and a measured 30D colour matrix
  remain open (R-67, R-74).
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
# Expanded offline EOS 30D interface

## Assignment and checkout

Build a separately testable offline Silver Lantern camera interface from the existing six-tile GUI and R-78 architecture. Cover all six pages, physical dial navigation, setting edits, contextual help, capability gates, processing and failure states, a simulator, screenshots and automated navigation/rendering tests. Preserve Canon command handling, display ownership, capture priority and the minimal R-78 panel. Native startup, recovery, deployment and release gates are outside this assignment.

- Base `96176b6aba12b7e2494b84a06c4ded45b96a3e89`
- Branch `gui/r78-offline-ui-f427`
- Worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/r78-offline-ui-f427`
- Scope includes this handoff, a standalone component and its host simulator/tests, shared immutable GUI content and host verification evidence. The main checkout has pre-existing changes.

## Checkpoint 1 — baseline

Verified with native Windows Git in the main checkout and again in the new worktree:

```powershell
git branch --show-current
git worktree list
git status --short --branch
git rev-parse --verify '96176b6^{commit}'
```

Result: the isolated branch starts clean at the requested SHA. No deployment or hardware operations. Existing GUI model has all six setting catalogs and help. Its renderer targets 320 × 240. R-78 uses a much smaller guest window, forwards all commands and dismisses on loss of eligibility. The full-screen grant here is a simulator input for later integration. Use the Quick Control Dial and SET for navigation, an on-screen Back entry, and JUMP for open/close. MENU, shutter and other stock commands retain their stock behavior.

Next: implement the compact model, host ownership boundary and bounded renderer. Then exercise stock/capture interruption, every page, processing/error recovery and rendering. Record commands, evidence and remaining limitations here after each milestone.


## Checkpoint 2 — shared catalog and artwork

Moved the immutable definitions out of the reference GUI translation units into private shared headers. The reference GUI still compiles with the same data and panel routine. Independent host regression and native image identity passed using WSL Bash:

```sh
make -C gui test controls
OUT=/tmp/f427-r78 bash payload/r78/build.sh
sha256sum /tmp/f427-r78/r78.{bin,elf}
```

All reference GUI and coexistence tests passed, including 16/16 rejected regression mutants. With arm-none-eabi-gcc 13.2.1 the R-78 BIN and ELF match the published baseline SHA-256 values exactly, e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9 and 38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89. Next: consume those same assets in the offline model and renderer.

## Checkpoint 3 — interactive component and host boundary

The new C component uses 64 bytes for navigation, tentative and committed recipe values, work status, and the completed test strip. The renderer emits packed 4bpp rows and tracks vertical damage. The host adapter alone owns the simulated stock state, the display grant, the framebuffer, and the monotonic window ticket. Capture or window loss drops a draft and pending work. Recipe values survive reopening. Develop can apply the chosen contrast to a 16-step synthetic reference in four bounded increments. A missing reference enters a recoverable error state.

WSL commands just run:

```sh
make -BC gui/offline all build/test_ui
gui/offline/build/test_ui
python3 gui/offline/camera_sim.py --events jump --png /tmp/f427-home.png
python3 -c 'import tkinter as t; from PIL import ImageTk; w=t.Tk(); w.withdraw(); print(w.tk.call("info","patchlevel")); w.destroy()'
```

Result: 200 incremental displays match fresh full renders, including all settings, draft/save, scrolling, denied draws and stale tickets. Ui = 64 bytes, packed row = 160 bytes. The headless simulator emitted Home and counted the JUMP once; Tk 8.6.14 can open on WSLg. The shared-assets checkpoint 4972039 is confirmed on origin. Next: add independent host routing and screenshot oracles, exercised negative controls, and test the normal interactive entry point. Finish documentation, verify and push.

## Checkpoint 4 — end-to-end simulator and evidence

Completed the six pages, host stock/guest adapter, interactive Tk simulator and headless command path. The test oracle includes 13 native-size LCD PNGs under docs/evidence/r78_offline_ui/. Tests open every page, edit or inspect every setting, and compare incremental output against a fresh render after each event. Stock/capture tests exercise MENU, playback JUMP, both dials, half/full shutter, LCD, hold, shutdown, window revocation and interrupted processing. Mutation builds must first compile, then fail at the expected assertion.

```sh
make -BC gui/offline screenshots test
make -BC gui/offline test controls
make -BC gui/offline BUILD=/tmp/f427-second all
cmp /tmp/f427-second/libslui.so gui/offline/build/libslui.so
python3 gui/offline/test_simulator.py --library /tmp/f427-second/libslui.so --window
(cd gui/offline && cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer ui.c draw.c test_ui.c -o /tmp/f427-abi/checked && /tmp/f427-abi/checked)
```

Results: 200 incremental/full comparisons, 13 exact pixel baselines, 9/9 mutants rejected, Tk keyboard/capture timer test passed on WSLg, ASan/UBSan passed. Host GCC 13.3.0 produced identical libraries in two output directories, SHA-256 a93d056bc21954e19bfedcca2741a64d825599d2f755754e41ff9c127dcfda0e. ARM object sizing flagged a 312-byte static draw frame including the borrowed packed row. Next: finish the rendering resource review, document the integration budget and run final regressions. The original R-78 native qualification and physical release decisions still govern the camera.

## Final checkpoint — verified for offline use

The simulator and 13 screenshot baselines are in checkpoint `91bb01f`, confirmed on origin. Final review moved the 160-byte work row to caller-owned scratch, cached each setting across its scanlines, removed postponement of stock capture ticks during repeated dial events, and prioritized physical keyboard shortcuts over focused Tk widget bindings so pressing Space while SET is focused starts capture with exactly one added stock command (`ac6de7f`). The ARM compiler reports a 128-byte largest static frame, down from 312 bytes. The simulator entry point is now `gui/offline/camera_sim.py` to coexist with the original Python simulator package. The [component guide](gui/offline/README.md) gives operator instructions and the API contract.

### Final verification commands

Run in WSL Bash from the isolated worktree root unless marked Windows.

```sh
make -BC gui/offline all test controls
make -BC gui/offline BUILD=/tmp/f427-final all
cmp /tmp/f427-final/libslui.so gui/offline/build/libslui.so
sha256sum /tmp/f427-final/libslui.so
python3 gui/offline/test_simulator.py --library /tmp/f427-final/libslui.so --window
python3 gui/offline/camera_sim.py --events jump cw cw cw cw set cw cw cw cw set tick --png /tmp/f427-strip.png
cmp /tmp/f427-strip.png docs/evidence/r78_offline_ui/processing.png
make -BC gui test controls cross
make -C gui diag_preview gui_screenshots
(cd gui && ./diag_preview --check && ./gui_screenshots /tmp/f427-gui-shots)
rm -f gui/diag_preview
make -BC runtime -j4 test
make -C runtime normal-input normal-input-controls
OUT=/tmp/f427-final-r78 bash payload/r78/build.sh
sha256sum /tmp/f427-final-r78/r78.{bin,elf}
cd gui/offline
mkdir -p /tmp/f427-abi
cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer ui.c draw.c test_ui.c -o /tmp/f427-abi/checked
/tmp/f427-abi/checked
for source in ui draw; do
    arm-none-eabi-gcc -Os -std=c99 -march=armv5te -marm -mfloat-abi=soft -ffreestanding -fstack-usage -Wall -Wextra -Werror -c "$source.c" -o "/tmp/f427-abi/$source.o"
done
arm-none-eabi-size /tmp/f427-abi/{ui,draw}.o
cat /tmp/f427-abi/{ui,draw}.su
```

Windows PowerShell from the worktree root:

```powershell
python -m pytest -q simulator/tests gui/offline/test_simulator.py
git diff --check 96176b6
git status --short --branch
git rev-parse HEAD
git ls-remote --heads origin gui/r78-offline-ui-f427
```

### Independent verification & self-review (resumed handoff)

Independently re-verified the entire implementation state, all 13 screenshots, paragraph wrap bounds across all 28 catalog items (0 overflows), release gate files (both `WITHHELD` and unchanged), and every verification command above:

- Offline UI (`gui/offline`): `200` incremental/full frame comparisons passed (`Ui` 64 B, scratch row 160 B); `13` distinct `320 × 240` screenshots pixel-matched; `9/9` compiled mutants rejected; scripted CLI `--events ... --png` matched `docs/evidence/r78_offline_ui/processing.png` byte-for-byte; WSLg Tk window check passed (including focused-SET-button Space shortcut routing and capture completion under continuous dial traffic).
- Duplicate host builds (`GCC 13.3.0`): byte-identical `libslui.so` SHA-256 `f365f4c98acaa2e78c396d5c7b8f4775919113ffe7ed8434325a09adbe1519e0`.
- Memory & ARM sizing (`arm-none-eabi-gcc 13.2.1 -Os`): `ui.o` 13,008 B + `draw.o` 5,201 B (0 B `.data`/`.bss`); largest static frame 128 B (`ui_draw`); ASan/UBSan clean.
- Regressions & native identity: reference `gui` (`279` + `674` tests, `16/16` mutants, `make -C gui cross`, `diag_preview --check` `16/16`, `gui_screenshots` `23` PPMs), `runtime` host tests, `normal-input` + `7/7` controls, and `52` Windows pytest tests all passed. `payload/r78/build.sh` rebuilt R-78 BIN `e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9` and ELF `38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89` identically to base `96176b6`.
- Documentation cleanup: repaired UTF-8 em-dash/multiplication characters in `HANDOFF.md` and `VERIFICATION.md`, and recorded the full 7-item `AGENTS.md` self-review table in [VERIFICATION.md](VERIFICATION.md#expanded-six-tile-interface-src-host).

### Ownership and next actions

Owned paths: `gui/offline/`, `gui/sl_gui_catalog.h`, `gui/sl_gui_bitmaps.h`, `gui/sl_gui_model.c`, `gui/sl_gui_render.c`, `gui/Makefile`, `docs/evidence/r78_offline_ui/`, `PROJECT_STATE.md`, `VERIFICATION.md`, and `HANDOFF.md`. To resume or review, compare local `HEAD` and `origin/gui/r78-offline-ui-f427`, run `make -C gui/offline test controls`, or launch interactively with `make -C gui/offline simulator` (press `J` / JUMP to open).

The assigned offline work is complete (`[SRC] [HOST]`). Unresolved work for later on-camera integration (explicitly outside this offline assignment): code/catalog placement (`18,209 B` unlinked ARM objects vs `1,384 B` spare reserve in the 8 KiB native R-78 image), proven full-window guest geometry, stock palette mapping, stock input coexistence alongside navigation, and hardware callback timing. All stock devices, capture phases, and full-window grant are simulated here. Native startup, recovery, photography, and both `WITHHELD` release gates remain untouched. No deployment or physical operation was performed.
# Silver Lantern storage handoff

## Assignment

Resolve offline-verifiable camera CF storage and resource arbitration at
`96176b6aba12b7e2494b84a06c4ded45b96a3e89`. Provide independent components for
original CR2 reads, separate developed outputs, recoverable settings and
interrupted work. Keep the minimal R-78 runtime disconnected and preserve the
photography freeze, startup architecture, recovery implementations and release
gates. Camera work is out of scope.

- Branch `platform/cf-storage-offline-0bb2`
- Worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/cf-storage-offline-0bb2`
- Owned paths `runtime/sl_cf_policy.c`, `runtime/sl_cf_policy.h`,
  `runtime/test_cf_policy.c`, `runtime/controls_cf_policy.sh`, `runtime/Makefile`,
  `docs/CF_STORAGE_POLICY_30D.md`, `docs/proposals/fixed-shift-ub/`,
  `PROJECT_STATE.md`, `RESEARCH.md`, `RISK_REGISTER.md`, `ROADMAP.md`,
  `VERIFICATION.md`, `HANDOFF.md`.

## Findings and implementation

- `RESEARCH.md` §4b′/§4i, `docs/PLATFORM_ADAPTER_CF.md` and
  `docs/R78_COEXISTENCE_30D.md` identify the Canon FIO wrappers, `SRec_Cf`
  priority 25 and the R-78 capture flag sample. No stock card lock, sync or
  atomic publication primitive is established. Sampling capture idle cannot
  show CF recording complete or prevent another recording during a call.
- The new policy reuses the CF adapter bounds, existing status and operation
  types, and the current settings codec and A/B filenames. It treats the old
  guest-side queue as a separate implementation.
- Every backend operation needs a fresh proof of a usable mount generation
  and stock recording/shutdown exclusion. The caller owns a dedicated
  workspace with bounded I/O and at most one original and an output handle
  or one settings handle. There is no deferred data queue.
- An original is opened read-only through a constrained DCF path. Development
  uses an exclusive, private stage and publishes after encoder completion,
  sync and close through a no-replace operation. RAM-only cancel and stop
  leave interrupted stages quarantined for explicitly requested removal.
  Uncertain close and publication outcomes are surfaced to the caller.
- Settings scan both slots, write the alternate slot and recover the last
  valid sequence after torn saves. Ambiguous records and I/O errors stop
  selection and replacement.
- Host harness and six source mutation controls are available standalone and
  through the existing runtime Makefile test targets. The policy and ledgers
  record host evidence and retain all physical capability gates. The four
  pre-existing RAW-path runtime controls, which `runtime/controls.sh` gates on
  `SL_TEST_CR2`, were executed with the genuine fixture in the follow-up below.
- A separate, unapplied correction proposal for the frozen
  `engine/src/fixed.h` negative signed shift lives in
  `docs/proposals/fixed-shift-ub/`. It has its own A/B check, changes no build
  target and leaves the photography baseline byte-identical.

## Exact verification

Initial PowerShell inspection:

```powershell
git branch --show-current
git worktree list --porcelain
git status --short --branch
git rev-parse HEAD
git diff --check
git diff --quiet 96176b6 -- engine gui payload release runtime/sl_r78_30d.c runtime/sl_coexist.c runtime/sl_30d.c runtime/sl_store.c runtime/sl_fio.c
git ls-remote --heads origin refs/heads/platform/cf-storage-offline-0bb2
```

WSL from the worktree root:

```sh
fixture=/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/fixtures/canonraw/IMG_9955.CR2
sha256sum "$fixture"
CF_POLICY_CR2="$fixture" SL_TEST_CR2="$fixture" timeout 180 make -j4 -C runtime test
sha256sum "$fixture"
timeout 120 make -C runtime storage-policy-controls
timeout 180 make -C runtime controls
SL_TEST_CR2="$fixture" CF_POLICY_CR2="$fixture" timeout 2400 make -j4 -C runtime controls
CF_POLICY_CR2="$fixture" timeout 600 bash docs/proposals/fixed-shift-ub/check.sh
timeout 90 python3 -I tools/cf_readonly_check.py \
  /mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106

# Re-run the full mutation suite on WSL's local filesystem.
control_tree=$(mktemp -d)
trap 'rm -rf -- "$control_tree"' EXIT
git.exe archive 96176b6 | tar -xf - -C "$control_tree"
cp runtime/Makefile runtime/sl_cf_policy.c runtime/sl_cf_policy.h runtime/test_cf_policy.c \
   runtime/controls_cf_policy.sh "$control_tree/runtime/"
timeout 360 make -j6 -C "$control_tree/runtime" controls
rm -rf -- "$control_tree"
trap - EXIT

CF_POLICY_CR2="$fixture" ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  timeout 90 make -C runtime HOST=build/cf-strict \
  CFLAGS="-O1 -g -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize=shift-base -fno-omit-frame-pointer -no-pie" storage-policy

arm-none-eabi-gcc -O2 -march=armv5te -mfloat-abi=soft -ffreestanding \
  -std=c99 -Wall -Wextra -Werror -fstack-usage -Iengine/src -c runtime/sl_cf_policy.c \
  -o runtime/build/sl_cf_policy.arm.o
arm-none-eabi-gcc -O2 -march=armv5te -mfloat-abi=soft -ffreestanding \
  -std=c99 -Wall -Wextra -Werror -fstack-usage -Iengine/src -c runtime/sl_cf_policy.c \
  -o runtime/build/sl_cf_policy.repro.o
cmp runtime/build/sl_cf_policy.arm.o runtime/build/sl_cf_policy.repro.o
arm-none-eabi-size runtime/build/sl_cf_policy.arm.o
sort -k2,2nr runtime/build/sl_cf_policy.arm.su | head -8
sha256sum runtime/build/sl_cf_policy.arm.o

check=$(mktemp -d)
trap 'rm -rf -- "$check"' EXIT
mkdir "$check/base"
git.exe archive 96176b6 | tar -xf - -C "$check/base"
OUT="$check/base-image" bash "$check/base/payload/r78/build.sh"
OUT="$check/work-image" bash payload/r78/build.sh
cmp "$check/base-image/r78.bin" "$check/work-image/r78.bin"
cmp "$check/base-image/r78.elf" "$check/work-image/r78.elf"
! grep -Eq 'sl_cf_policy|sl_cf_develop|sl_cf_original|sl_cf_settings' "$check/work-image/r78.syms"
sha256sum "$check/work-image/r78.bin" "$check/work-image/r78.elf"
```

## Latest results

- Initial worktree and branch matched the requested base. Protected paths
  matched the base and the diff passed whitespace checks.
- Full host runtime regression passed with the genuine local 30D CR2.
  Standalone policy passed 24,088 assertions with that fixture. Its SHA-256
  before and after matched `faf0a01ba670f7f8eb987da053d70df543ca0c7d69b9fb2474f908deda9c9609`.
  The synthetic run passed 1,584 assertions. All six new mutation controls
  were rejected. The full standard control target passed from a WSL local
  export with the five current runtime files overlaid. It rejected all 105
  legacy mutants and six new ones. One deliberately broken JUMP mutant
  terminated and was counted as rejected by the existing harness. The four
  optional RAW-path mutants were skipped in that control run; the genuine RAW
  fixture ran in the positive runtime regression.
- Follow-up control run: the same target in the Windows-mounted worktree with
  `SL_TEST_CR2` set completed. It rejected 115/115 mutants: 6 CF policy, 22
  runtime (the four RAW-path controls now included: `read_at` cap, CR2 input
  refill, demosaic row below and maker-note WB), 15 adapter, 34 CF adapter,
  7 input, 13 integrated, 6 lifecycle and 12 GUI. There was no `FAIL` or
  harness error and no `skip RAW-path controls` line. A retention rerun of
  only the four RAW mutants showed them failing on the intended checks:
  `test_runtime.c:1015` (no read capability, no output file), the CR2
  job/step checks at `:946`–`:1006`, and the three RAW output byte
  comparisons at `:966`, `:983`, `:1006`. The fixture SHA-256 stayed
  `faf0a01ba670f7f8eb987da053d70df543ca0c7d69b9fb2474f908deda9c9609`.
- Fixed-point UB: the unmodified strict UBSan build stops at
  `engine/src/fixed.h:19:59` (`left shift of negative value -4`) from
  `validate_recipe()` at `engine/src/config.c:108`, reached by
  `sl_cf_settings_save()`. `docs/proposals/fixed-shift-ub/check.sh` proves the
  finding on the frozen header, applies the patch only to a temporary copy,
  passes all 24,088 policy assertions there, and gets byte-identical
  equivalence output from both headers over 3,173,049 cases (digest
  `7b33129d`). The baseline and fixture hashes are unchanged. The proposal is
  not applied.
- The existing CF/ROM checker passed against the local 1.0.6 main firmware
  and updater, with 6/6 negative controls rejected.
- Host GCC 13.3.0 passed strict warnings and ASan/UBSan with shift-base turned
  off. The unrestricted UBSan run flagged the existing frozen
  `engine/src/fixed.h:19` negative signed shift; that finding now has a
  separately reviewable, unapplied proposal with A/B evidence.
- ARM GCC 13.2.1 compiled the isolated policy twice to identical objects.
  Text was 5,782 B with no static data/BSS. Largest isolated static frame was
  368 B. No camera stack or throughput claim is made. R-78 BIN and ELF were
  byte-identical to the clean base builds, with no storage policy symbols.

## Checkpoint and next actions

The implementation checkpoint `f174c14958290364246e75a9917301b09af5121e`
was committed and verified on the assigned remote branch. The follow-up
checkpoint `3e3ebafc3fa145138b9eed00d4fd09f57f9517e0` records the completed
RAW-path control run, the reconciled verification entries and the unapplied
fixed-shift proposal. It is the parent of this handoff record. Resolve the
current head with `git rev-parse HEAD` and compare it with the remote refs
above.

The four previously skipped RAW-path controls are complete; no further
raw-control action remains on this branch. The fixed-point correction is a
proposal only. A reviewer must decide whether to take it as an explicit
photography re-freeze; it must not be applied to the qualification image, and
the two latent 32-bit positive-shift sites in `profile_io.c` and `raw_dev.c`
remain separate work.

The physical R-29 and Q5 gates still require interlock and shutdown evidence,
stable original selection, mount and fd identity, Canon status mapping,
private namespace and publication primitives, and real memory and timing
measurements. If the current mount disappears permanently, no safe close is
established for the old handles. They remain quarantined in the policy.
S05–S08, Q1–Q5, B-R2, the photography freeze and both release gates remain
in force. The policy has no camera backend or startup connection.
The branch is ready for coordinator review as a standalone offline component.
