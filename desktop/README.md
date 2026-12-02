# Silver Lantern Digital Darkroom (desktop)

A host-side desktop darkroom for Canon EOS 30D CR2 exposure sequences. It is an
offline companion to the portable Silver Lantern photography engine: the same
`engine/src` RAW decoder, streaming developer, linear-light exposure compositor,
film renderer and JPEG encoder produce the previews and final files.

**Status:** `[SRC]` `[HOST]` â€” host only. This is not a camera payload and is not
evidence of on-camera behaviour.

## What it does

- **Drag-and-drop CR2 sequences** (files or folders) onto the window, with file
  pickers as an equivalent path. The drop backend is the vendored TkDND build for
  Windows and Linux.
- **Inspect exposures**: capture time, shutter, aperture, ISO, focal length, camera
  model, RAW dimensions and developed dimensions, plus a generated thumbnail.
- **Reject / restore** individual exposures. Rejection is a sidecar flag; it never
  edits or deletes the original file. Rejected frames are excluded from sequence
  preview and development.
- **Non-destructive film settings**: choose one of the engine's existing `.film`
  profiles and adjust push/pull, grain, halation, saturation, contrast and bloom.
  Overrides are sent to the engine for each render; the CR2 is never modified.
- **Sequence development**: develop the selected exposure only, or all accepted
  exposures with the engine's existing linear-light blend modes (`average`, `add`,
  `lighten`, `darken`, `weighted`).
- **Progress and cancellation**: cache preparation, preview rendering and final
  development report stage progress. Cancelling terminates the bridge process and
  removes partial `.part` files; no half-written export is left behind.
- **Output preview and export**: full-resolution development writes JPEG (baseline
  engine encoder) or uncompressed 8-bit RGB TIFF (a new desktop output container),
  then shows a preview of the final developed pixels.
- **Interface stubs**, explicitly unavailable: the upcoming SLN container importer
  and the alignment, denoise and fusion processing modules. They are visible in
  the Modules tab with their reasons, but they are never applied or simulated.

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

1. Drop CR2 files or a folder, or use **Add files** / **Add folder**.
2. The app probes every exposure with the engine metadata parser and reads standard
   EXIF fields for inspection. Preview caches are prepared one at a time.
3. Select a row to inspect it. Press **Reject / restore** (or `Delete`) to exclude or
   restore a frame.
4. Choose a film profile and adjust the recipe. Choose **Selected exposure only** or
   **All accepted exposures**, and an existing blend mode for sequences.
5. **Preview** renders through the engine from the prepared caches.
6. **Develop & Exportâ€¦** picks a destination and develops the accepted frames at
   full resolution. JPEG quality is adjustable; TIFF is uncompressed RGB.
7. **Cancel job** stops the current bridge process. The export is written to a
   temporary `.part` and renamed only after a complete encode.

## Non-destructive data

- Originals are opened read-only.
- Rejections, selected frame and film settings are stored in a versioned JSON
  sidecar under the user data directory:
  - Windows: `%LOCALAPPDATA%\SilverLanternDarkroom\`
  - Linux: `$XDG_STATE_HOME/silver-lantern/darkroom/` (or
    `~/.local/state/silver-lantern/darkroom/`)
- Preview caches and the native build are also outside the repository by default.
  Override with `SL_DARKROOM_HOME` and `SL_DARKROOM_BUILD`.
- The sidecar is written with a temporary file plus `os.replace`; the original
  files are never rewritten.

## Architecture

```
desktop/
  darkroom/            Python desktop application (Tkinter)
    app.py             entry point, TkDND root
    ui.py              window, drag-drop, exposure list, settings, progress
    model.py           project sidecar, rejection, non-destructive settings
    importers.py       Importer protocol, CR2 importer, reserved SLN importer
    processing.py      reserved alignment / denoise / fusion module contracts
    engine.py          bridge build and subprocess driver
    jobs.py            single-worker job queue, progress, cancellation
    exif.py            read-only TIFF/EXIF inspection
    profiles.py        engine .film catalog
  native/
    bridge.c           CLI: probe, profile, thumb, cache, preview, develop
    tiff_writer.c/h    8-bit uncompressed RGB TIFF output
    msvc_compat.h      MSVC-only include shim for the unmodified engine
  vendor/tkinterdnd2/  TkDND runtime (TkDND permissive / wrapper MIT), win-x64/arm64 and linux-x64/arm64
  tests/               unit + real-engine integration tests
```

The bridge links the frozen engine sources; no engine file is edited or duplicated.
Preview rendering uses `sl_preview_render`; full development uses
`sl_raw_develop_stream`, `sl_expo_*`, `sl_film_render_image` and `sl_jpeg_*`.
The only new image code is the TIFF container writer, which writes bytes already
produced by the engine.

The Python side never reimplements RAW decoding, demosaicing, white balance, the
film pipeline, exposure blending or JPEG encoding.

## Explicit limitations

- The engine profiles are uncalibrated approximations; this is not a `[PHOTO]`
  claim.
- The desktop app is host-side only. It does not prove camera behaviour.
- Alignment, separate denoise and fusion are **not implemented** in this build.
  They are exposed as unavailable interfaces and are skipped, not faked.
- The SLN container is not implemented; only the importer contract exists.
- The TIFF writer emits uncompressed 8-bit RGB (no 16-bit, compression or metadata
  beyond the standard required tags).
- Multi-slice CR2 files are rejected by the engine (R-61 in the engine notes).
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

The suite covers EXIF parsing, sidecar round-trips, rejection semantics, importer
contracts, explicitly unavailable modules, job progress/cancellation, the frozen
photography hashes, and (with a fixture) the real bridge's probe/cache/preview/JPEG/
TIFF paths on Windows and Linux.

## Frozen alpha

`docs/PHOTOGRAPHY_FREEZE.sha256` is unchanged. The desktop build reads those engine
sources; it does not modify them. `desktop/tests/test_core.py` verifies all 37
frozen hashes on every test run.


