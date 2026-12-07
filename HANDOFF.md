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
