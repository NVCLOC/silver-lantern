# Photography State — Silver Lantern (Thread B)

## Current photography snapshot (2026-12-03)

- [Q6b hardware evidence](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md) establishes native interactive UI and a 2.06 MiB free-heap observation, not photographic processing.
- [Corrected portable 30D decoder](https://github.com/NVCLOC/silver-lantern/blob/3f7c210/docs/CR2_30D_PORTABLE_PROPOSAL.md): two bounded entropy cursors, 25,800 B ARM workspace, four genuine fixtures match dcraw/LibRaw. The [functional-alpha branch](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md) records the three-file re-freeze; the old master and hardware baseline are not updated by this document.
- [Functional-alpha](https://github.com/NVCLOC/silver-lantern/commit/a57eda5) connects the offline GUI to real host develop jobs. Reconcile with the hardware-tested Q6b, not its older R-78 variant.
- [CF bridge](https://github.com/NVCLOC/silver-lantern/blob/d9c735d/docs/ALPHA_INTEGRATION_30D.md) and [storage policy](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md) are host evidence; the physical backend remains the Q7 dependency.
- [Digital Darkroom consolidated pipeline](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/DESKTOP_PIPELINE.md) includes HDR, advanced 8/16-bit film, Vulkan SR, recipes and batch workflow. Denoise/SR remain 8-bit; DNG is scene-linear and ungraded. Genuine matched captures remain outstanding.
- Q7 acceptance requires actual camera CR2 development with independent verification of output and untouched original; no [PHOTO] promotion yet.

Historical pre-freeze results below remain for provenance. See [feature specification](../FEATURES.md) for current product scope.


---


> **FEATURE FREEZE (2026-12-01).** Photography is frozen for the offline ARM alpha build. No
> new photography feature, profile, calibration or rendering path is part of this alpha. The
> frozen surface is recorded in `docs/PHOTOGRAPHY_FREEZE.sha256` (37 files) and enforced by the
> photography-freeze gate in `tools/arm_alpha_build.py`; it covers the film/color/grain/
> profile/RAW/JPEG/image/CR2 sources, their headers, `runtime/sl_cr2src.[ch]` and all 13
> `.film` profiles. A photography change must be an explicit re-freeze with a recorded
> rationale (see `docs/EMBEDDED_ARCHITECTURE.md` §3). The alpha does not exercise photography:
> with no storage capability, develop jobs are refused. Existing host results below remain
> the evidence baseline; they are not advanced by the alpha build.

> **Re-freeze 2026-12-01 (R-41).** `integration/product-dep-closure-6728` adds
> `#if !defined(SL_ENGINE_NO_HOST_IO)` guards around the JPEG encoder's FILE and heap-buffer
> output branches (`engine/src/jpeg.c`) and the LJ92 file-bitstream refill
> (`engine/src/lj92.c`), so a product build needs no host stdio or allocator. No arithmetic,
> table, band layout or emitted byte changed: the desktop engine compiles the unguarded code,
> and the alpha's `ALPHA_CHART.JPG` is byte-identical. The manifest is
> `docs/PHOTOGRAPHY_FREEZE.sha256` (37 files); the rationale is in `VERIFICATION.md` and
> `docs/EMBEDDED_ARCHITECTURE.md` §7.

## Status (2026-11-30, photography/integration eb3c5c8 + config backend)
- Portable film engine: 13 profiles, host regression suite **112 passed, 0 failed** (`[HOST]`).
- JPEG streaming encoder tests: **587 passed, 0 failed** (`[HOST]`).
- Config/recipe backend: versioned serialize/parse, validation, defaults, custom recipe selection (reuses `sl_profile_t`), host persistence with dual-slot sequence recovery (no FAT-atomicity assumption) plus legacy backup/primary migration. Independently runnable config tests **110 passed, 0 failed** (`[HOST]`). See `docs/CONFIG_BACKEND.md`.
- ARM cross-compile: OK for engine, JPEG, and config backend sources (`[HOST]` cross-sanity only).
- No camera-side integration. Preview renderer and host simulator exist as host-side code; camera-side integration remains unverified.

## Active tasks

**Frozen — no active photography feature work for the embedded alpha.** The items below are
retained as the pre-freeze backlog and must not start until the freeze is explicitly lifted.

> **Outside the freeze, `[HOST]` only (2026-12-02).**
> `engine/experimental/superresolution/` is an experimental desktop multi-frame
> super-resolution path. It is not linked into the alpha, is not part of these 37 frozen
> files, and makes no camera claim. See `docs/SUPERRESOLUTION.md` and R-70.

1. Establish host-side simulator (320x240 preview, film selection, ME overlay).
2. Strengthen film profiles (tone curves, grain, halation) using EOS 30D RAWs where available.
3. Multiple-exposure compositor validation (add/avg/lighten/darken/weighted).
4. Low-light: sensor noise characterization from real RAWs.
5. Preview-to-final consistency tests.
6. Memory-efficient tiled processing benchmarks.

## Dependencies on platform thread
- Platform contract v0.2 (`runtime/sl_contract.h`, normative; rationale
  `docs/handover/PLATFORM_CONTRACT_V2.md`).
- Frame acquisition unavailable until the platform proves it; use simulated (labelled) frames.
- A measured RAM budget is needed for memory work; the runtime reads it from the platform's
  capability set (`ram_budget_bytes`) and refuses to start at zero.

## Test results
- Host regression suite (`make test`): 112 passed, 0 failed (`[HOST]`).
- JPEG streaming encoder tests (`make test`): 587 passed, 0 failed (`[HOST]`).
- Config backend standalone (`make config-test`): 110 passed, 0 failed (`[HOST]`).
- ARM cross-compile (`make cross`): OK, including `src/config.c` and `src/config_apply.c` (`[HOST]` cross-sanity only; not camera evidence).

## Remaining uncertainties
- Whether 30D RAWs are available for calibration.
- Performance budgets on DIGIC II (unbenchmarked).

## Experimental, outside the freeze (2026-12-02)
Branch `photo/subpixel-registration-02` adds a separate experimental registration module
`engine/experimental/registration/` (coarse-to-fine subpixel translation + rotation,
confidence, local-motion tiles, frame rejection). It is not part of the alpha, is not linked
into any build product, and does not change any file in `docs/PHOTOGRAPHY_FREEZE.sha256`
(all 37 hashes still match). Host tests are 87/87 `[HOST]`; no camera evidence. Design and
measured results: `docs/SUBPIXEL_REGISTRATION.md`; residuals: R-69. The pre-freeze backlog
above remains frozen.

## Experimental, outside the freeze (2026-12-02, `photo/experimental-film-9d31`)

Branch `photo/experimental-film-9d31` (from `5c81b25`) adds a separate experimental film look
module `engine/experimental/film/`: log-domain tone curve with a soft shoulder, exposure-
dependent grain, adjustable halation and two-scale bloom, shadow/highlight colour tints, a
deterministic tile-consistent renderer, and a host `.cube` 3D LUT importer for the existing
`sl_lut3d_t` engine. The 13 profiles are only read (mapped through `sl_fx_from_profile`); no
frozen file changed and the photography freeze gate still reports 37/37 matches. Host tests
are 489/489 `[HOST]` (including the 16-bit streaming engine); comparison sheets use genuine
EOS 30D CR2 fixtures. Design, parameter table and measured results:
`docs/EXPERIMENTAL_FILM.md`; residuals: R-72, R-73.

Branch `photo/hdr-reconstruction-7c3a` adds a separate experimental HDR reconstruction
module `engine/experimental/hdr/` (2–64 bracketed RAW exposures, linear-light
exposure-normalised fusion, saturation/shadow/noise weighting, reference-based deghosting
plus registration moving tiles, bounded two-axis tiling, double radiance and 16-bit display
callbacks). It reuses `sl_reg_result`/`sl_reg_tile_info` and preserves the eight-exposure
camera development policy in its API. It is not part of the alpha, is not linked into any
build product, and does not change any file in `docs/PHOTOGRAPHY_FREEZE.sha256` (all 37
hashes still match). Host tests are 785/785 `[HOST]`, ASan/UBSan clean; no camera evidence.
Design and measured results: `docs/HDR_RECONSTRUCTION.md`; residual R-74. The pre-freeze
backlog above remains frozen.

## Desktop integration (2026-12-02, `integration/desktop-photography-10`)

The experimental branches above are consolidated into one desktop workflow
(`docs/DESKTOP_PIPELINE.md`). For the photography owner:

- **Action required on the frozen surface (R-72).** `engine/src/cr2_decode.c` emits a sliced
  CR2's lossless-JPEG stream in stream order. A 30D file (`cr2_slice = [1, 1798, 1798]`) is
  therefore developed as a 2x2 tiling by `engine/src/raw_dev.c`, and `runtime/sl_cr2src.c`
  accepts the same layout (it refuses only `slices[0] > 1`). The desktop fix
  (`desktop/native/cr2_frame.c`, outside the freeze) maps each stream sample to its sensor
  position and matches `dcraw -E -4 -t 0` exactly on all four fixtures. The same reassembly
  must be made in the frozen decoder and the runtime source, with a re-freeze rationale,
  before a camera `[PHOTO]` claim that develops a 30D CR2. This branch does not edit them; the
  freeze gate still reports 37/37.
- The camera's eight-exposure development policy is unchanged; only the desktop takes 1..64.
- LUTs and the film recipe apply in one order everywhere (LUT on display sRGB, then film).

## HDR + advanced film desktop integration (2026-12-02, `integration/hdr-film-darkroom-75ac`)

`desktop/native/hdr_seq.c` now connects the experimental HDR module to genuine read-only
CR2/SLN sources: EXIF exposure ratios (`cr2_exif.c`), exposure-normalized registration,
local-motion rejection, reference-based deghosting and adjustable tone mapping ending in
explicit C2 sRGB (8-bit or 16-bit) or C1 scene-linear DNG. The advanced film engine is
available for 8-bit preview/export (`sl_fx_stream`) and 16-bit TIFF (`sl_fx16_stream`),
with a non-destructive Advanced tab in the desktop UI. Preview and final share the same
LUT-then-film order; the HDR proxy preview matched the final export to mean 1.957 sRGB
codes (p99 17) on the full-resolution EOS 30D pair. Native bridge tests are 109/109 and
the desktop suite passes with the real fixture; the 37-file photography freeze remains
37/37. No genuine same-scene bracket exists, so the full-resolution HDR result is a
duplicated-capture pipeline/numerical test, not a genuine handheld HDR claim. Design:
`docs/HDR_RECONSTRUCTION.md`, `docs/EXPERIMENTAL_FILM.md`, `docs/HIGH_PRECISION_EXPORT.md`;
residual R-74.
