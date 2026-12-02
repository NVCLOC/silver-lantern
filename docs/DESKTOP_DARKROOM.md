# Desktop Digital Darkroom â€” design and verification

**Status:** `[SRC]` `[HOST]` (host-side desktop application; no camera claim)
**Branch:** `photo/registered-preview-09` (registered preview; base `5c81b25`,
which carries `integration/photo-darkroom-07`)
**Base:** `5c81b25`
**Date:** 2026-12-02

## Development paths

| Input | Workflow |
|---|---|
| Loose CR2 | Develop 1-64 selected exposures on the desktop: linear-light blend, registered denoise or registered super-resolution (2-64 for registration), or the 16-bit TIFF / linear DNG path. |
| Loose CR2 | Optionally export 2-64 selected exposures as an SLN container for archiving or later development. |
| One SLN | Verify and expose indexed CR2 entries, read embedded EXIF, then use blend, registered denoise, or registered super-resolution. |

The desktop is not bound by the camera's eight-exposure policy: ordinary desktop development
takes up to 64 exposures, the module limit of registration, multi-frame fusion,
super-resolution and SLN. The camera policy (`engine/experimental/sequence`, at most 8, SLN
export mandatory above 8) is unchanged and still enforced for camera development; the bridge
applies it when a job passes `--camera-policy 1`. The model and UI apply the desktop limits;
the bridge enforces them again. See `docs/DESKTOP_PIPELINE.md` for the end-to-end workflow,
colour-space contract and look order.

`sln-info` verifies records before import. `sln-export` stages and revalidates
the archive before publishing it. `sln-recover` writes intact entries to a
separate destination. Individual entries are extracted temporarily and
verified for development.

## Registered export

`desktop/native/sequence.c` streams the RAW developer into layered tile storage.
Registration uses half-resolution luma by default. Its displacements are scaled
to input pixels and mapped into either the denoise sampler or the inverse
affine transform SR expects. SR uses boundary coordinates with centres at
`i + 0.5`. Frames below the confidence or motion criteria are excluded.
The selected exposure is the reference when it is part of the export.

Fusion commits checksummed output bands to a journal keyed by source contents,
fusion settings and tile geometry. A retry verifies the saved bands and renders
the remainder. The final pass streams the film render into JPEG or RGB TIFF
and publishes the image from a sibling `.part` file. A registered worker
holds the work directory lock for the lifetime of the job.

## Registered preview

The recipe preview runs on the same reduced-resolution proxies used for the
contact list. In `denoise` and `superres` modes `desktop/native/preview_reg.c`
registers each proxy against the selected reference with the experimental
subpixel estimator, caches translation/rotation and local-motion tiles by proxy
content, reference and working bound, and composites the proxies in linear
light. Moving tiles are excluded per frame, so a moving subject falls back to
the reference rather than ghosting. Film overrides are applied after the
composite and never enter the transform cache: changing a slider reuses the
cached registration and rewrites only the preview pixels.

Each preview job writes the neutral composite (`BEFORE`) and the film-rendered
result (`AFTER`). The canvas shows a draggable split, and a resize re-renders at
the new output size without invalidating the proxy transforms. A newer preview
request cancels only the superseded preview job. `Inspect frame` renders the
selected proxy alone. `superres` previews the registered source at proxy
resolution; the reconstruction itself runs on export.

## Host limits

- The post-export preview comes from the final rendered pixels. On a real 30D
  CR2 the proxy recipe preview matched the final preview to mean 1.355 sRGB codes
  (p99 13, p99.5 17), measured on the slice-correct decode (2026-12-02); the
  earlier 1.9-code figure was measured on the tiled decode of R-72. Proxy
  averaging before the nonlinear film curve accounts for the isolated edge tail.
- CR2 frames are reconstructed by `desktop/native/cr2_frame.c` (slice table,
  SensorInfo active area 3504x2334 at (84,20)); the frozen decoder's raster
  order produced a 2x2 tiling (R-72). Custom LUTs and a sensor calibration
  profile are chosen in the Film tab.
- The RAM planner applies to registered export and reports its plan and process
  peak RSS. Scratch storage grows with developed input and output size.
- TIFF output is uncompressed 8-bit RGB. TkDND depends on the local display
  server, with file pickers available as a fallback.
- Matched handheld bursts, camera resource use, and high-resolution quality on a
  measured optical reference remain open. See R-69, R-70, R-65 and R-66.

See `desktop/README.md` for the workflow and `VERIFICATION.md` for measured
results and reproduction commands.
