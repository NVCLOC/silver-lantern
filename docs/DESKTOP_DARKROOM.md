# Desktop Digital Darkroom â€” design and verification

**Status:** `[SRC]` `[HOST]` (host-side desktop application; no camera claim)  
**Branch:** `photo/desktop-darkroom-06`  
**Base:** `431e33a`  
**Date:** 2026-12-02

## Purpose

The desktop darkroom gives the offline photography engine a user-facing workflow:
import a CR2 exposure sequence, inspect and reject frames, choose non-destructive
film settings, preview the result, and develop JPEG/TIFF outputs. It is also the
first concrete consumer of the SLN importer contract and the reserved alignment,
denoise and fusion processing contracts.

It is deliberately a host application. It does not install anything, does not
write to a camera or card, and makes no `[EXEC]`, `[FEAT]` or `[PHOTO]` claim.

## Pipeline

```
CR2 files
  -> engine CR2 metadata / EXIF inspection
  -> engine streaming RAW development (cache, reduced size)
  -> engine linear-light exposure blend (only for sequence modes)
  -> engine film render + grain / halation / bloom
  -> JPEG (engine encoder) or TIFF (desktop container writer)
```

The Python layer is orchestration only. It never decodes RAW, demosaics, applies a
film curve or encodes JPEG. The only new image-writing code is
`desktop/native/tiff_writer.c`, which writes the RGB bytes the engine produced.

## Native bridge

`desktop/native/bridge.c` exposes:

| Command | Engine path | Purpose |
|---|---|---|
| `probe` | `sl_cr2_parse_metadata` | validate a CR2 and report dimensions/precision |
| `profile` | `sl_profile_load_file` | report the engine's effective profile values to the UI |
| `thumb` | `sl_preview_downscale_area` | produce a small PPM for the exposure list |
| `cache` | `sl_cr2_parse_metadata`, `sl_raw_develop_stream`, `sl_preview_downscale_area` | bounded preview source with row progress |
| `preview` | `sl_preview_render`, `sl_film_compile`, `sl_film_render_image` | composed, film-rendered preview |
| `develop` | `sl_raw_develop_stream`, `sl_expo_*`, `sl_film_render_image`, `sl_jpeg_*`, `sl_tiff_*` | full-resolution export plus output preview |

`sl_raw_develop_stream` rows are copied into an image; the cache then downsizes with
the engine's area downscaler. Development reads one CR2 at a time. For more than one
exposure it folds each developed image into `sl_expo_t` in linear light, finalizes,
then applies the film pipeline at full resolution. This reuses the engine's
documented linear-light invariant rather than blending encoded values.

Progress is emitted as `PROGRESS <fraction> <stage>`; success is `OK <json>`, failure
`ERR <message>`. Outputs are written as `<destination>.part` and renamed after a
complete encode. Cancellation terminates the process; the host removes `.part`
files.

## Importer contract

`desktop/darkroom/importers.py` defines `Importer`:

- `id`, `label`, `extensions`, `availability`
- `probe(path) -> ImportedExposure`

`Cr2Importer` is implemented with the engine's metadata probe plus a read-only EXIF
parser. `SlnImporter` is registered as **unavailable**: it has the extension `.sln`
and a reason, and `probe()` raises `UnavailableError`. A future SLN implementation
must supply random-access embedded exposures without rewriting the container.

## Processing-module contract

`desktop/darkroom/processing.py` defines `ProcessingRequest`, `ProcessingPlan`,
`PlanStep` and `ProcessingModule`. The three upcoming stages are registered as
unavailable:

| Module | Stage | State |
|---|---|---|
| `align.translation` | align | unavailable |
| `denoise.stage` | denoise | unavailable |
| `fusion.sequence` | fuse | unavailable |

A module must be deterministic for its seed, must not mutate originals or cache
inputs, must report progress and honour cancellation, and must raise
`UnavailableError` rather than return an identity result. The UI shows each module
with its reason; the development path records that nothing was applied. The engine's
existing linear-light blend modes remain available and are labelled as the existing
compositor, not as fusion.

## Non-destructive state

`desktop/darkroom/model.py` stores:

- exposure paths and fingerprints,
- rejected flags,
- selected frame,
- film settings.

in `sessions/session.json` under the user data directory. Writes are atomic
(temp file + `os.replace`). Cache paths are keyed by absolute source path and
invalidated by source mtime. No original file is opened for writing.

## Platform support

| Platform | Build | Drag-and-drop |
|---|---|---|
| Windows x64/arm64 | MSVC Build Tools (`vcvars64.bat`) or MinGW gcc | vendored TkDND `win-x64`/`win-arm64` (OLE2) |
| Linux x64/arm64 | `cc` / `gcc` / `clang` | vendored TkDND `linux-x64`/`linux-arm64` (XDND); XWayland normally provides it |

The engine sources compile unmodified on both. On MSVC, `msvc_compat.h` expands
GCC's `__attribute__((weak))` to nothing; no engine file is edited. `desktop/build`
and all caches are outside version control.

## Verification evidence (`[HOST]`)

Executed 2026-12-02 in the worktree:

- Windows Python 3.12.10 + MSVC 14.44 Build Tools:
  - `python desktop/build_bridge.py --force` â†’ bridge built.
  - `python -m unittest discover -s desktop/tests -v` â†’ **18 passed, 0 failed**
    with `SL_TEST_CR2` and `SL_TEST_CR2_2` set; **15 passed, 3 skipped** without
    fixtures.
- WSL Ubuntu Python 3.12.3 + gcc 13.3:
  - `python3 desktop/build_bridge.py --force` â†’ bridge built.
  - `python3 -m unittest discover -s desktop/tests -v` â†’ **15 passed, 3 skipped**
    without fixtures; bridge integration tests **3 passed** with fixtures.
- End-to-end UI flow with two genuine 30D fixtures: both caches ready, second frame
  rejected, preview rendered, JPEG exported at 3596Ã—2360.
- `python -m unittest` includes `test_frozen_surface_hashes`, which verifies all 37
  files in `docs/PHOTOGRAPHY_FREEZE.sha256` are byte-identical. The frozen alpha is
  preserved.
- `python3 tools/arm_alpha_build.py --no-release-copy` (WSL, arm-none-eabi-gcc +
  qemu-arm) passes all 83 alpha checks, the reproducible two-build hash, and the
  37-file photography freeze check.

The CR2 fixtures are private/gitignored; tests skip cleanly when they are absent.

## Risks and limitations

- The desktop is host-only; it does not demonstrate camera-side behaviour.
- Film profiles remain uncalibrated approximations; no `[PHOTO]` claim is made.
- TIFF output is uncompressed 8-bit RGB; no 16-bit or metadata beyond required
  tags.
- Native-Wayland Tk may not expose XDND; the file pickers remain functional and the
  UI says drag-and-drop is unavailable.
- A C compiler is required on first run. The app reports the build error and does
  not pretend the engine is available.
- Alignment, separate denoise and fusion are unavailable by design; the interface
  exists so the upcoming modules can land without changing the UI contract.
- The engine's multi-slice CR2 limitation and profile calibration limitations carry
  over unchanged.

Tracked as R-62 in `RISK_REGISTER.md`.


