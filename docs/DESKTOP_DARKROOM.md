# Desktop Digital Darkroom â€” design and verification

**Status:** `[SRC]` `[HOST]` (host-side desktop application; no camera claim)
**Branch:** `integration/hdr-film-darkroom-75ac` (HDR + advanced film integration;
base `e25c033`, which carries the desktop photography integration)
**Base:** `e25c033`
**Date:** 2026-12-02

## Development paths

| Input | Workflow |
|---|---|
| Loose CR2 | Develop 1-64 selected exposures on the desktop: linear-light blend, registered denoise, registered super-resolution, exposure-normalized HDR reconstruction (2-64), or the 16-bit TIFF / linear DNG path. |
| Loose CR2 | Optionally export 2-64 selected exposures as an SLN container for archiving or later development. |
| One SLN | Verify and expose indexed CR2 entries, read embedded EXIF, then use blend, registered denoise, registered super-resolution, HDR, or the 16-bit path. |

The Film tab keeps the existing recipe sliders; the Advanced tab adds the advanced film
engine controls (toe, shoulder, pivot, hue, exposure-dependent grain, halation, two-scale
bloom, shadow/highlight tints) and the HDR controls (tone map, exposure, white point,
deghosting, optional exposure override). Values that are left untouched follow the
`.film` profile; explicit values are stored in the JSON sidecar. A linear DNG preview and
export bypass LUT and film to preserve the C1 scene-linear contract.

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

## HDR reconstruction

`desktop/native/hdr_seq.c` composes the read-only CR2 frame decoder, the EXIF
exposure parser (`cr2_exif.c`), the bounded scratch tile store, the sub-pixel
registration estimator and `engine/experimental/hdr`. Sensor-order 16-bit Bayer
rows are staged in a storage-backed tile store; exposure-normalized luma planes
drive translation + rotation registration; `sl_hdr_process` consumes the frames
band-by-band through a bilinear RGGB demosaic row source. Local-motion tiles and
reference-based deghosting reject moving content. The output contract is
explicit: 8-bit and 16-bit TIFF end in C2 sRGB (after `sl_hdr_tonemap_linear`),
while a linear DNG stores C1 scene-linear data and refuses LUT and film. The
reference exposure is selected from EXIF (or the explicit override); exposure
ratios are `t * ISO / N^2` relative to the reference.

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

In `hdr` mode the proxies are exposure-normalized with the same relative
exposures as the final (EXIF-derived, or the explicit override), registered,
then fused by `sl_preview_composite_hdr` and tone-mapped to C2 sRGB before the
LUT and film stages. The preview transform cache includes the exposure ratios,
so changing the bracket invalidates stale transforms.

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
- The HDR proxy preview matched the 8-bit HDR export to mean 1.957 sRGB codes
  (p99 17) on a full-resolution EOS 30D pair. The 16-bit HDR TIFF carries the
  advanced film engine (`sl_fx16_stream`) and the LUT at full precision; the
  linear DNG bypasses both by contract. The full-resolution HDR peak RSS is
  reported by the native test and stays under the 1.5 GiB gate.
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
