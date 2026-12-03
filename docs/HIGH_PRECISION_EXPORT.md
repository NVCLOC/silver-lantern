# Experimental 16-bit TIFF and linear DNG export

Integrated on `integration/hdr-film-darkroom-75ac` from `e25c033` (original branch
`photo/hidpi-export-16bit`). Status: `[SRC]` `[HOST]` — desktop export only. It is
not a camera payload, does not touch flash or the bootflag, and does not advance any
`[EXEC]`, `[FEAT]` or `[PHOTO]` claim.

## Why a separate path

The frozen engine developer (`engine/src/raw_dev.c`) ends every reconstructed
row with `sl_linear_to_srgb8()`. Saving that result as 16-bit TIFF would expand
an 8-bit image and add no information. This export is therefore a new desktop
path under `desktop/native/`, outside the frozen photography surface, that
keeps Q16 linear samples from the RAW reconstruction to the file:

```
CR2 rows (12-bit sensor samples)
  -> engine CR2 decoder + sensor-order placement   cr2_frame.c (R-72)
  -> active-area crop, optional calibration        cr2_frame.c
  -> black/white levels            sl_raw_levels
  -> bilinear RGGB reconstruction  hidpi_dev.c (same maths as raw_dev.c)
  -> Q16 linear scene RGB          no 8-bit intermediate
  -> Q16 linear blend (1-64 CR2)   engine expo.c, one stage per row
     or exposure-normalized HDR      desktop/native/hdr_seq.c
  -> 16-bit sRGB TIFF [-> float LUT -> sl_fx16_stream]
     or 16-bit linear DNG (C1, LUT and film refused)
```

Nothing in `engine/src` is edited; the path only calls exported engine
primitives (`sl_cr2_*`, `sl_raw_levels`, `sl_raw_dev_defaults`, `sl_lin16_to_fx`,
`sl_wb_apply`, `sl_ccm_apply`, `sl_expo_*`). `desktop/tests/test_core.py`
continues to verify all 37 frozen hashes.

## Formats

| Option | File | Samples | Encoding | Colour metadata |
|---|---|---|---|---|
| `--format tiff16` | uncompressed TIFF | 16-bit RGB, 3 samples | IEC 61966-2-1 sRGB | embedded sRGB ICC profile (`34675`), XMP (`700`), EXIF IFD |
| `--format dng` | uncompressed DNG 1.4 | 16-bit, 3 samples, `LinearRaw` (`34892`) | linear camera RGB, as-shot WB **not** applied | `DNGVersion`, `UniqueCameraModel`, `ColorMatrix1` + `CalibrationIlluminant1` (D65), `AsShotNeutral`, `BaselineExposure`, `BlackLevel`/`WhiteLevel`, `AnalogBalance` not used, XMP, EXIF IFD |

Both writers are row-streaming: IFD0, the EXIF IFD, ICC/XMP/colour arrays and
the pixel offset are written before the first pixel row, so no seek and no
full-frame output buffer are needed. Samples are little-endian.

### White balance

* **TIFF16** applies the first/only exposure's as-shot gains in Q16 linear
  light (`sl_raw_dev_defaults`), then the identity engine CCM, then the 16-bit
  sRGB transfer. The gains are written to the XMP (`sl:WhiteBalanceRed/Green/Blue`,
  `sl:WhiteBalanceApplied="true"`), to `ImageDescription`, and are self-describing
  through the sRGB ICC profile.
* **DNG** stores the un-white-balanced linear reconstruction. The same gains are
  published as `AsShotNeutral = (1/gR, 1/gG, 1/gB)`, so a DNG reader applies the
  camera white balance itself. This is what makes the DNG a genuine linear DNG
  rather than a rendered RGB image with a DNG extension.

### Exposure and capture metadata

The bridge takes `--exposure-time`, `--fnumber`, `--iso`, `--captured-at`,
`--source-name` and `--push` (EV). They populate the standard EXIF tags
(`33434`, `33437`, `34855`, `36867`, `37380`) and XMP. `BaselineExposure`
carries the desktop push/pull. The UI passes the selected reference exposure's
EXIF values from `desktop/darkroom/exif.py`.

## Command line

```bash
darkroom_bridge develop16 --out out.tif --format tiff16 \
  --blend average --weight 1.0 --push 0.0 \
  --exposure-time 0.008 --fnumber 8 --iso 200 \
  --captured-at "2026:11:30 12:00:00" --source-name IMG_8676.CR2 \
  -- /path/IMG_8676.CR2

darkroom_bridge develop16 --out out.dng --format dng ... -- /path/IMG_8676.CR2

darkroom_bridge develop16 --out hdr.tif --format tiff16 --fusion hdr \
  --profile engine/profiles/portra400.film --film-engine advanced --look warm \
  --hdr-tonemap reinhard --hdr-white 4.0 --hdr-deghost 1 \
  --work-root /tmp/hdr-work --ram-budget-mb 512 \
  -- /path/a.CR2 /path/b.CR2
```

Limits: 1-64 CR2 exposures or SLN entries (the desktop policy; `--camera-policy 1`
applies the camera's 8), identical dimensions, outputs written to `<out>.part` and
renamed only after a complete encode. An output that aliases a source is refused.
`--lut <file.cube|file.sl3d>` grades the 16-bit sRGB TIFF in floating point
(`engine/experimental/film/sl_lutf.c`) and is refused for DNG, which stores
scene-linear camera data. `--fusion hdr` runs the exposure-normalized reconstruction
(2-64 exposures) with `--hdr-tonemap`, `--hdr-exposure`, `--hdr-white`,
`--hdr-deghost` and an optional `--exposures` override; it needs `--work-root`.
`--profile` + `--film-engine advanced` apply the 16-bit streaming advanced film
engine to TIFF16; the legacy 8-bit film engine is refused for 16-bit output. DNG
refuses both LUT and film. Denoise and super-resolution remain 8-bit paths (R-68).

## Desktop UI

The sequence tab's **Output format** list now offers `TIFF (16-bit,
experimental)` and `Linear DNG (16-bit, experimental)` next to JPEG and 8-bit
TIFF. Selecting either:

* keeps the JPEG quality control disabled and limits fusion to `blend` or `hdr`
  (denoise/super-resolution remain 8-bit);
* passes the reference exposure's shutter, aperture, ISO and capture time, or the
  explicit `--exposures` override;
* for TIFF16, passes the `.film` profile, the advanced film engine, the look
  preset, the LUT and the advanced overrides; for DNG it passes no profile, LUT
  or look, because the DNG is C1 scene-linear;
* requests a preview PPM for TIFF16 (not for DNG) and reports the encoding, HDR
  tone map, baseline exposure and peak RSS in the status line;
* keeps the source CR2/SLN read-only.

## Measurements

Host: WSL2 Ubuntu 24.04, gcc 13.3.0, bridge SHA-256
`bcaffb0fa92392acf6a7acc3d248df07fb549037114baa2d81cad1d05cf860d7`
(reproducible: two clean builds were byte-identical).
Fixture: Canon EOS 30D `IMG_8676.CR2`, 3596x2360 output.

| Run | Wall | Peak RSS (`/usr/bin/time`) | Reported `peak_rss` | Output |
|---|---:|---:|---:|---:|
| single exposure, TIFF16 | 0.42 s | 2,956 KiB | 2,945,024 B | 50,927,620 B |
| single exposure, DNG | 0.36 s | 2,684 KiB | 2,748,416 B | 50,921,368 B |
| two exposures, TIFF16 blend | 0.85 s | 102,276 KiB | 104,841,216 B | 50,927,620 B |

Single-exposure export streams: `linear_frame` is 0 and only the 3-row RAW
window, one Q16 render row and one 16-bit output row are live (129,456 B of
row buffers). The two-exposure blend holds one full-frame Q16 accumulator,
`3 x 3596 x 2360 x 4 = 101,838,720 B`, plus the same row window. The peak RSS
figure comes from `/proc/self/status` `VmHWM`, because `getrusage`'s
`ru_maxrss` is inherited from the launching process on this host; the external
`/usr/bin/time` figures agree.

## Numerical accuracy and independent validation

Readers used, with no shared code with the writer:

| Reader | Version | What it checked |
|---|---|---|
| tifffile / numpy | 2026.11.26 / 2.5.5 | 16-bit pixels, TIFF/DNG tags, shapes, determinism |
| exifread | 3.5.1 | EXIF IFD values in both files |
| Pillow `ImageCms` | 10.2.0 | embedded ICC parses and builds an sRGB transform |
| dcraw | 9.28 | independent DNG parse: camera, DNG version, 3596x2360, 3 colours, camera multipliers |

Results on the fixture:

| Check | Result |
|---|---|
| 16-bit sRGB TIFF -> 8 bits vs the engine's 8-bit TIFF | max difference **1** level, mean **0.0675**, **93.25%** exact |
| DNG x `AsShotNeutral` -> sRGB vs TIFF16 (unclipped 25,459,311 samples) | max **2.965/65535**, mean **0.407**, p99 **1.457**, **0.33%** of samples differ by more than 2 |
| Interior 16-bit samples divisible by 257 (the signature of an 8-bit expansion) | **0.427%**, close to the uniform **0.389%**, not 100% |
| Distinct sample values | TIFF16 **5,640**; DNG **2,186** |
| Repeat export | byte-identical for both formats |
| Source CR2 | SHA-256 unchanged |

The first row is the strongest correctness check: the new 16-bit path
reproduces the engine's established bilinear reconstruction, and the remaining
one-level difference is the engine's 12-bit sRGB lookup index. The second row
validates the DNG `AsShotNeutral` metadata by using it to reconcile the two
files. The third row is the negative control against a fake 16-bit export.

Host test `desktop/native/test_hidpi.c` (no third-party readers needed) checks
the RAW-to-linear arithmetic against a hand-computed value, more than 256
distinct linear levels from a gradient, WB/sRGB ordering, TIFF/DNG header and
strip layout, and the negative controls "too many rows", "short file",
"zero width" and `NULL` path.

## Reproduce

```bash
# build and host test (WSL Bash)
make -C desktop/native test

# independent-reader integration tests
pip install --user tifffile          # numpy is required by tifffile
SL_TEST_CR2=/path/IMG_8676.CR2 python -m unittest desktop.tests.test_hidpi -v
```

## Limitations and risks

* Experimental host feature; no camera or release claim.
* No film render, grain, halation, denoise or super-resolution. Those engine
  stages are 8-bit output stages; forcing them into this path would defeat the
  purpose. The UI states this when a high-precision format is chosen.
* The engine's default CCM is the identity, so the DNG declares sRGB primaries
  (`ColorMatrix1`, D65) rather than a measured EOS 30D camera matrix. It is a
  colour-managed linear container, not a camera-calibrated DNG. Recorded as a
  risk.
* For a multi-exposure blend the first exposure's white balance is the one
  published in `AsShotNeutral`; per-frame WB is not represented. Single-frame
  exports are exact.
* The ICC profile is self-authored from the IEC 61966-2-1 matrices and a
  sampled 1024-point tone curve; it is not a copied vendor profile.
* No compression: each 16-bit RGB file is ~50.9 MB at 8.5 MP.
* Windows reports the process peak working set; Linux/WSL reports `VmHWM`.
