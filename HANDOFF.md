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
