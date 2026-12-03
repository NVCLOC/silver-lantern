# HANDOFF — Silver Lantern Digital Darkroom HDR + Advanced Film Integration

Last updated: 2026-12-02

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
     `sl_hdr_tonemap_channel` and all 528 existing HDR tests 100% intact.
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
     tiles).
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
     `sl_hdr_tonemap_linear` -> C2 sRGB -> LUT -> `sl_fx`.
6. **Non-Destructive Settings & UI (`desktop/darkroom/{model,profiles,processing,engine,preview,ui}.py`):**
   - Backward-compatible `FilmSettings` fields for advanced film controls and HDR settings.
   - `fusion="hdr"` supported across CR2/SLN and 8-bit/16-bit formats; `denoise`/`superres` remain
     8-bit-only (preserving existing validation semantics).
   - 16-bit TIFF allows LUT + advanced film; Linear DNG stays C1 scene-linear (refusing LUT & film).

## 4. Latest Verification Results

- `sha256sum -c docs/PHOTOGRAPHY_FREEZE.sha256`: **37/37 OK**
- `make -C engine/experimental/hdr clean test asan`: **785 passed, 0 failed** (ASan + UBSan clean)
- `make -C engine/experimental/film clean test asan`: **489 passed, 0 failed** (ASan + UBSan clean)
  - 8-bit `sl_fx_stream` bit-identical to `sl_fx_render_image` across `band_h ∈ {1, 5, 16, 64, 128}` and tiny `H=3 < halo`.
  - 16-bit `sl_fx16_render_rect` / `sl_fx16_stream` bit-identical to `sl_fx16_render_image`, >2000 distinct 16-bit codes, >95% interior samples non-257-divisible, per-pixel agreement with 8-bit <= 1 code.
  - Stream memory footprints height-independent (< 8 MiB 8-bit, < 16 MiB 16-bit at 3504 px width).
- Toolchains available:
  - WSL Ubuntu 24.04: `gcc 13.3.0`, `python3 3.12.3`, `dcraw`
  - Windows: `Python 3.12.10` with `tkinter`

## 5. Completed Changes

- Created isolated worktree from `e25c033` on branch `integration/hdr-film-darkroom-75ac`.
- Added `sl_hdr_tonemap_linear()` to `engine/experimental/hdr/sl_hdr.{h,c}` (display-linear `[0,1]` tone-mapping helper for exact C2 sRGB encoding) + unit tests and controls in `engine/experimental/hdr/test_hdr.c`.
- Added `engine/experimental/film/sl_fx16.{h,c}` (exact 16-bit IEC 61966-2-1 sRGB LUTs, O(1) exact sliding-window box blur, native 16-bit rectangular renderer `sl_fx16_render_rect`/`sl_fx16_render_image`, bounded-memory 8-bit `sl_fx_stream_t` and 16-bit `sl_fx16_stream_t`) + updated `engine/experimental/film/Makefile` and tests in `engine/experimental/film/test_fx.c`.

## 6. Unresolved Work & Immediate Next Actions

- [x] Milestone 1: Implement `engine/experimental/film/sl_fx16.{h,c}` (16-bit + streaming `sl_fx`) and `sl_hdr_tonemap_linear` in `engine/experimental/hdr/sl_hdr.{h,c}`; expand unit tests & ASan checks; commit & push.
- [ ] Milestone 2: Implement `desktop/native/cr2_exif.{h,c}`, `desktop/native/hdr_seq.{h,c}`, update `preview_reg.{h,c}`, `sequence.{h,c}`, `bridge.c`, `desktop/native/Makefile`, and add `desktop/native/test_hdr_seq.c`; verify native tests + real CR2s; commit & push.
- [ ] Milestone 3: Update `desktop/darkroom/{exif,model,profiles,processing,engine,preview,ui}.py` and add comprehensive integration tests (`desktop/tests/test_hdr_film_integration.py`); verify on WSL & Windows; commit & push.
- [ ] Milestone 4: Run full-resolution genuine EOS 30D + synthetic HDR validation benchmarks, generate visual inspection outputs, update docs (`DESKTOP_PIPELINE.md`, `DESKTOP_DARKROOM.md`, `HDR_RECONSTRUCTION.md`, `EXPERIMENTAL_FILM.md`, `HIGH_PRECISION_EXPORT.md`, `desktop/README.md`, `RISK_REGISTER.md`, `VERIFICATION.md`, `PROJECT_STATE.md`), run self-review checklist & final freeze/scope gates, commit & push.
