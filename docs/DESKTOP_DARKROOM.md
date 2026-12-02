# Desktop Digital Darkroom â€” design and verification

**Status:** `[SRC]` `[HOST]` (host-side desktop application; no camera claim)
**Branch:** `integration/photo-darkroom-07`
**Base:** `431e33a`
**Date:** 2026-12-02

## Development paths

| Input | Workflow |
|---|---|
| Loose CR2 | Develop 1-8 selected exposures using the Camera development policy. Choose linear-light blend or registered denoise. |
| Loose CR2 | Export 2-64 selected exposures as an SLN. This is the required route for 9-64 exposures. |
| One SLN | Verify and expose indexed CR2 entries, read embedded EXIF, then use blend, registered denoise, or registered super-resolution. |

The model and UI apply the same count limits as `engine/experimental/sequence`.
The bridge enforces the selected operation again. The action labelled Camera
development runs on the host and follows the camera frame-count policy.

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

## Host limits

- The recipe preview uses the unaligned blend. The post-export preview comes
  from the final rendered pixels.
- The RAM planner applies to registered export and reports its plan and process
  peak RSS. Scratch storage grows with developed input and output size.
- TIFF output is uncompressed 8-bit RGB. TkDND depends on the local display
  server, with file pickers available as a fallback.
- Matched handheld bursts, camera resource use, and high-resolution quality on a
  measured optical reference remain open. See R-62, R-63, R-65 and R-66.

See `desktop/README.md` for the workflow and `VERIFICATION.md` for measured
results and reproduction commands.
