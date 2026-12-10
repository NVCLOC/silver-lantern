# Silver Lantern Digital Darkroom (desktop)

A host-side desktop darkroom for Canon EOS 30D CR2 and Silver Lantern Negative (SLN) exposure sequences. It is an
offline companion to the portable Silver Lantern photography engine: the same
`engine/src` RAW decoder, streaming developer, linear-light exposure compositor,
film renderer and JPEG encoder produce the previews and final files.

**Status:** `[SRC]` `[HOST]` — host only. This is not a camera payload and is not
evidence of on-camera behaviour.

## What it does

- **Drag-and-drop CR2 sequences** (files or folders) onto the window, with file
  pickers as an equivalent path. The drop backend is the vendored TkDND build for
  Windows and Linux.
- **Inspect exposures**: capture time, shutter, aperture, ISO, focal length, camera
  model, RAW dimensions and developed dimensions, plus a generated thumbnail.
  **Inspect frame** renders that one proxy with the current film settings.
- **Reject / restore** individual exposures. Rejection is a sidecar flag; it never
  edits or deletes the original file. Rejected frames are excluded from sequence
  preview and development.
- **Registered recipe preview**: the preview runs on the reduced-resolution proxy
  caches and follows the selected fusion. Registered modes estimate subpixel
  translation and rotation once, cache the transforms by proxy content, and reuse
  them while film sliders change. Local-motion tiles are masked so a moving
  subject falls back to the reference instead of ghosting. `hdr` also
  exposure-normalizes the proxies (EXIF-derived ratios or an explicit override),
  fuses them and applies the selected tone map before the LUT and film stages.
- **Before / after comparison**: each preview job writes the neutral composite and
  the film-rendered result. Drag the vertical split or turn the comparison off;
  the canvas re-renders at the new size.
- **Non-destructive film settings**: choose one of the engine's existing `.film`
  profiles and adjust push/pull, grain, halation, saturation, contrast and bloom.
  The Advanced tab adds the advanced film engine controls (toe, shoulder, pivot,
  hue, exposure-dependent grain shape, halation threshold/red shift, two-scale
  bloom, shadow/highlight tints) and the HDR controls. Overrides are sent to the
  engine for each render; the CR2 is never modified.
- **Sequence development**: develop the selected exposure only, or all accepted
  exposures with the engine's existing linear-light blend modes (`average`, `add`,
  `lighten`, `darken`, `weighted`).
- **Progress and cancellation**: cache preparation, preview rendering and final
  development report stage progress. Cancelling terminates the bridge process and
  removes partial `.part` files; no half-written export is left behind.
- **Output preview and export**: full-resolution development writes JPEG (baseline
  engine encoder) or uncompressed 8-bit RGB TIFF (a new desktop output container),
  then shows a preview of the final developed pixels.
- **Experimental high-precision export**: 16-bit TIFF and 16-bit linear DNG,
  reconstructed directly from the RAW rows in Q16 linear light (never from the
  8-bit engine output), with an embedded sRGB ICC profile or DNG colour /
  white-balance metadata and EXIF exposure records. 16-bit TIFF can run the HDR
  reconstruction and the 16-bit advanced film stream; a linear DNG stays C1
  scene-linear and refuses LUT/film. See `docs/HIGH_PRECISION_EXPORT.md`.
- **SLN import, export and recovery**: keep 2-64 original CR2 payloads byte for
  byte in one checksummed container. An interrupted container with at least two
  intact entries can be recovered into a new file.
- **Registered development**: subpixel translation and rotation registration,
  robust multi-frame denoise, and SLN super-resolution at native, 1.5x, 2x or
  experimental 3x. Registration and fusion run during final export.
- **Recipe and LUT library**: engine profiles plus user recipes with portable
  JSON import/export, search, tags and read-only built-ins. `.cube` / `.sl3d`
  LUTs are validated, copied into a managed library and identified by SHA-256;
  a recipe references the LUT checksum and warns clearly when it is missing.
- **Persistent batch development**: queue whole sequences, each frame or
  groups of up to 64 exposures. Every entry keeps its own recipe, format,
  output folder, naming pattern and exact bridge command. The queue survives a
  restart, reports per-job and overall progress, cancels one job without
  disturbing the others, and retries registered fusion from its native journal.
- **Output naming and errors**: tokenised names (`{name}`, `{recipe}`,
  `{date}`, `{index}`, …) with collision-safe paths, plus plain-language error
  summaries, actionable hints and the full bridge log in the queue details.

## Run

Requirements: Python 3.10+ with Tk, and a C compiler:

- Linux: `cc`, `gcc` or `clang`
- Windows: Visual Studio Build Tools with the C++ workload, or MinGW `gcc`

From the repository root:

```bash
python -m desktop
# or: python desktop/run.py
```

The first launch builds `desktop/build/darkroom_bridge` (or `.exe`) from the
engine sources. To build it explicitly:

```bash
python desktop/build_bridge.py --force
```

No third-party Python packages are required. TkDND is vendored under
`desktop/vendor/tkinterdnd2` (TkDND permissive license; see `THIRD_PARTY_LICENSES.md`), so drag-and-drop
does not require `pip install`. If TkDND cannot load on a particular Linux display
server, the app still runs and says drag-and-drop is unavailable; use **Add files**
or **Add folder**. Native Wayland-only Tk may not expose XDND; XWayland normally
does.

## Workflow

1. Add CR2 files or open one SLN container. Inspect their EXIF and reject any
   exposures you want to exclude.
2. Choose a film recipe and select either one exposure or all accepted
   exposures. A CR2 job chooses one output: desktop development (1-64
   exposures) or SLN export (2-64, optional). The camera's eight-exposure
   policy does not apply on the desktop. Split larger sequences at 64.
   Optionally choose a custom LUT (`.cube` / `.sl3d`, graded on display sRGB
   before the film recipe) and a sensor calibration profile (`profile.json`
   from `tools/sensor_calibration`) in the Film tab.
3. Choose **blend** for the linear-light compositor, **denoise** for registered
   noise reduction, **superres** for registered reconstruction, or **hdr** for
   exposure-normalized fusion (2-64 exposures). HDR reads the CR2 EXIF shutter,
   aperture and ISO, or the explicit exposure override in the Advanced tab. The
   recipe preview follows that choice on the proxy caches; the final preview
   shows the developed output pixels. A new preview request cancels a
   superseded preview job, so dragging a slider does not build a backlog.
   Super-resolution preview shows the registered source at proxy resolution;
   the reconstruction itself runs on export.
4. Export JPEG, 8-bit TIFF, 16-bit TIFF or linear DNG, or save the selected CR2
   sequence as an SLN. 16-bit TIFF supports the blend and HDR fusions, the LUT
   and the advanced film engine; a linear DNG is C1 scene-linear and refuses
   LUT/film. Denoise and super-resolution remain 8-bit. When registered export
   is interrupted, retry with the same inputs, reference and fusion settings to
   reuse verified output bands.
5. Open **Library…** to browse engine and user recipes, save the current look,
   import/export a recipe JSON, and manage LUT copies. Use the development
   queue at the bottom to plan the current sequence, each frame or groups of up
   to 64 exposures. Choose the recipe, format, output folder and naming pattern
   per batch; the queue keeps each snapshot independently. **Resume queue**
   continues jobs after a restart, **Details** shows the recipe snapshot,
   output path, error hint and bridge log, and **Retry** resumes registered
   development from its saved bands.

## Non-destructive data

- Originals are opened read-only.
- Rejections, selected frame and film settings are stored in a versioned JSON
  sidecar under the user data directory:
  - Windows: `%LOCALAPPDATA%\SilverLanternDarkroom\`
  - Linux: `$XDG_STATE_HOME/silver-lantern/darkroom/` (or
    `~/.local/state/silver-lantern/darkroom/`)
- Preview caches and resumable jobs live in the user data directory. The native
  build defaults to the ignored `desktop/build` directory. Override with `SL_DARKROOM_HOME`,
  `SL_DARKROOM_BUILD`, or `SL_DARKROOM_BRIDGE` (path to a prebuilt bridge executable).
- Recipes, managed LUT copies and the persistent batch queue also live under
  `library/` and `batch/` in the user data directory. Batch output defaults to
  `exports/`; originals are never written beside automatically.
- The sidecar is written with a temporary file plus `os.replace`; the original
  files are never rewritten. The batch queue uses the same atomic pattern and
  preserves a corrupt queue as `queue.corrupt-<timestamp>.json`.

## Architecture

```
desktop/
  darkroom/            Python desktop application (Tkinter)
    app.py             entry point, TkDND root
    ui.py              window, drag-drop, exposure list, settings, progress
    ui_panels.py       film / sequence / advanced panel builders
    ui_preview.py      preview scheduling and before/after canvas
    ui_export.py       export actions and background job events
    ui_library.py      recipe / LUT library window
    ui_batch.py        persistent development-queue dock and details
    library.py         recipe schema/store, managed LUT library
    naming.py          output-name tokens and collision handling
    develop.py         shared development validation and bridge arguments
    batch.py           persistent queue, interruption recovery, runner
    errors.py          bridge error summaries and actionable hints
    theme.py           programmatic palette, styles and aperture mark
    model.py           project sidecar, rejection, non-destructive settings
    importers.py       CR2 and SLN importers with entry metadata
    processing.py      registration and fusion availability and plan validation
    preview.py         proxy identity, cached-transform keys and preview names
    engine.py          bridge build and subprocess driver
    jobs.py            single-worker job queue, progress, per-job cancellation
    exif.py            read-only TIFF/EXIF inspection
    profiles.py        engine .film catalog
    calibration.py     sensor calibration profile -> bridge arguments
    capabilities.py    availability records shared by importers and processing
    paths.py           data, cache, build and bridge locations (env overrides)
  native/
    bridge.c           CLI entry and dispatch: import, recovery, cache, SLN export
    bridge_common.c    shared option parsing, film/calibration/LUT state, source checks
    bridge_develop.c   8-bit and 16-bit RAW development commands
    bridge_preview.c   preview, multi-frame sequence and HDR commands
    bridge_util.c/h    .part output staging and atomic commit helpers
    bridge_internal.h  declarations shared by the bridge_*.c files
    cr2_frame.c/h      slice-correct CR2 sensor frame
    seq_common.c/h     helpers shared by the sequence and HDR adapters
    sr_gpu.c/h         optional Vulkan super-resolution backend adapter
    preview_reg.c/h    registered proxy preview, cached transforms, motion masks, HDR
    sequence.c/h       registration, storage-backed fusion and resumable export
    hdr_seq.c/h        exposure-normalized HDR reconstruction for CR2/SLN
    cr2_exif.c/h       read-only CR2 EXIF exposure parser
    tiff_writer.c/h    8-bit uncompressed RGB TIFF output
    hidpi_dev.c/h      16-bit Q16 linear RAW reconstruction (experimental)
    hidpi_writer.c/h   16-bit sRGB TIFF / linear DNG writer (experimental)
    test_hidpi.c       host tests for the 16-bit path
    test_sequence.c    host tests for the sequence adapters
    test_cr2_frame.c   host tests for slice-correct CR2 frames
    test_hdr_seq.c     host tests for EXIF, HDR sequence and HDR preview
    msvc_compat.h      MSVC-only include shim for the unmodified engine
  vendor/tkinterdnd2/  TkDND runtime (TkDND permissive / wrapper MIT), win-x64/arm64 and linux-x64/arm64
  tests/               unit + real-engine integration tests
```

The bridge links the frozen `engine/src` pipeline and the host modules under
`engine/experimental`. Registered export develops one CR2 at a time into
storage-backed tiles. Fusion streams its output into a band journal and the
encoder reads completed bands through the film renderer. Python handles the
session, EXIF display and subprocesses.

## Explicit limitations

- The engine profiles are uncalibrated approximations; this is not a `[PHOTO]`
  claim.
- The desktop app is host-side only. It does not prove camera behaviour.
- Super-resolution quality depends on subpixel diversity, scene motion and the
  assumed blur model. Genuine handheld burst quality remains unverified.
- The configured RAM budget applies to registered development. The ordinary
  blend follows the existing full-frame compositor.
- Preview pixels come from the reduced-resolution proxies. On a real 30D CR2 the
  recipe preview matched the final rendered preview to a mean of 1.355 sRGB
  codes (99th percentile 13) on the slice-correct decode; isolated high-contrast
  edges differ more because the proxy is averaged before the nonlinear film curve.
- The ordinary TIFF writer emits uncompressed 8-bit RGB. The experimental
  16-bit TIFF path supports blend/HDR and the advanced film stream; the linear
  DNG path is C1 scene-linear, uses the engine's identity CCM (so the DNG
  declares sRGB primaries rather than a measured camera matrix), refuses LUT
  and film, and does not compress. Details and measurements:
  `docs/HIGH_PRECISION_EXPORT.md`.
- A recipe export carries a LUT checksum, not the LUT binary. Import the LUT
  into the library on the target machine; the recipe reports it as missing
  until then. Batch development writes images; SLN export remains a
  single-session action. A cancelled unregistered blend restarts on retry,
  while registered denoise/super-resolution resumes from its native journal.
- CR2 files are reconstructed in sensor order from their slice table by
  `desktop/native/cr2_frame.c`; on the four 30D fixtures this equals
  `dcraw -E -4 -t 0` sample for sample. The frozen engine decoder is unchanged
  and still emits stream order (R-72). See `docs/DESKTOP_PIPELINE.md`.
- No AI-generated graphical assets are used. The UI is programmatic widgets; all
  photographic pixels are the user's own files processed by the engine.

## Tests

```bash
python -m unittest discover -s desktop/tests -v
```

With a CR2 fixture:

```bash
SL_TEST_CR2=/path/to/IMG_0001.CR2 python -m unittest discover -s desktop/tests -v
```

The desktop suite covers the output policy, genuine SLN and CR2 flows,
registered export and retry, the persistent queue's interruption/resume path,
recipe/LUT round-trips, output naming, and the frozen-file hashes. The high-precision
tests additionally use `tifffile`/`numpy`, `exifread`, Pillow `ImageCms` and
`dcraw` as independent readers and skip each check when its reader is absent.
For the WSL numerical suite, run
`SL_TEST_CR2=/path/to/IMG_0001.CR2 make -C desktop/native test`.

`desktop/tests/test_batch_real.py` is gated by `SL_TEST_CR2`: it develops a
genuine CR2 sequence, writes and develops an SLN container, and cancels a
registered denoise job after band 9/37 to prove that retry resumes its journal
and leaves the originals byte-identical.

Screenshots and the library/queue design are documented in
`docs/DESKTOP_LIBRARY_BATCH.md`.

## Frozen alpha

`docs/PHOTOGRAPHY_FREEZE.sha256` is unchanged. The desktop build reads those engine
sources; it does not modify them. `desktop/tests/test_core.py` verifies all 37
frozen hashes on every test run.


