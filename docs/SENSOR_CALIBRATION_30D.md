# EOS 30D sensor characterization — host tooling and dataset results

Status: `[HOST]` implementation and partial characterization. This does not
claim `[EXEC]`, `[FEAT]` or `[PHOTO]` evidence for camera behaviour.

## Scope

This work adds an independent host-side calibration tool:

- `tools/sensor_calibration/` — metadata reader, decoder adapter, metrics,
  profile/report writer, tests.
- Inputs are genuine Canon EOS 30D CR2 files from the authorized dataset
  location `artifacts/fixtures/canonraw/` (kept outside Git).
- Outputs are written under `artifacts/sensor_calibration/` (gitignored) and
  contain aggregate measurements, hashes and defect coordinates, never pixel
  data.
- No file under `engine/`, `desktop/`, `runtime/` or `release/host/v0.1.0-alpha/`
  was changed.

## Dataset used

| File | ISO | Exposure (s) | Orientation | SHA-256 |
|---|---:|---:|---:|---|
| `IMG_8676.CR2` | 100 | 1/640 | 1 | `69fbd7cb…d5c205` |
| `IMG_9013.CR2` | 100 | 5 | 1 | `a5ff1495…1bc57e` |
| `IMG_9955.CR2` | 640 | 1 | 8 | `faf0a01b…da9c9609` |
| `IMG_9963.CR2` | 1600 | 1/4000 | 8 | `9bd8da31…bebec61c20f9` |

All four are 3596 x 2360 stored sensor frames, 12-bit, RGGB model convention,
with `cr2_slice = [1, 1798, 1798]` and `SensorInfo` active crop
`(left=84, top=19, 3504 x 2336)`.

The set covers ISO 100, 640 and 1600 only. It contains no repeated dark frames,
no flat fields and no dedicated saturation frames, so several quantities remain
estimates or provisional candidates.

## Decoder correctness finding

The repository decoder exposed the lossless-JPEG stream in slice-major order.
On 30D files this is not the sensor frame: `cr2_slice` says one 1798-pixel
full-height slice followed by a second 1798-pixel slice. The calibration tool
reconstructs the frame before measurement (`native.reconstruct_slices`).

After reconstruction, the engine decoder and `dcraw -E -4 -t 0` agree
byte-for-byte on all four fixtures. The integration test enforces this equality,
so the measurement path is not relying on one decoder's interpretation.

## Results from the supplied frames

| File | ISO | Black median (DN) | Read noise (DN) | Masked column FPN (DN) | Observed clip (DN) | Clipped fraction |
|---|---:|---:|---:|---:|---:|---:|
| `IMG_8676.CR2` | 100 | 128 | 1.88 | 0.74 | — | 0 |
| `IMG_9013.CR2` | 100 | 128 | 1.85 | 0.74 | 3398 | 0.00072 |
| `IMG_9955.CR2` | 640 | 128 | 2.21 | 0.89 | 3168 | 0.975 |
| `IMG_9963.CR2` | 1600 | 129 | 4.01 | 1.48 | 4071 | 0.227 |

### Measured

- **Black level:** 128 DN at ISO 100/640, 129 DN at ISO 1600, from the masked
  top rows. The detected masked run is 10–12 rows depending on frame; dcraw's
  cropped document mode starts at raw row 12, consistent with the measurement.
- **Read noise:** 1.85–1.88 DN at ISO 100, 2.21 DN at ISO 640, 4.01 DN at
  ISO 1600, from within-column/row-parity sigma in the masked rows. These are
  single-frame estimates per ISO group (two frames at ISO 100).
- **Masked column FPN:** 0.74 DN at ISO 100, 0.89 DN at ISO 640, 1.48 DN at
  ISO 1600, from the column means of the masked rows.
- **Per-frame clip codes:** 3398 DN (ISO 100), 3168 DN (ISO 640), 4071 DN
  (ISO 1600). These are observed plateaus, not a sensor white level.
- **Active-area metadata:** the four frames agree on
  `left=84, top=19, 3504 x 2336`.
- **Green branch imbalance:** measured per frame from the 2x2 block means; it is
  scene-dependent, ranging 0.0–0.53 across these frames. The clipped ISO 640
  frame is uninformative for this check.

### Estimated or provisional

- **Sensor white level: 4095 DN** is the 12-bit theoretical full scale, not a
  measurement. The three observed clip codes disagree, so no clip code is
  promoted to a sensor constant.
- **CFA phase: RGGB** is the 30D model convention. The spatial sampling
  geometry is identical for every Bayer phase; the R/B diagonal assignment
  cannot be recovered from an unknown scene. A neutral grey card or colour
  target is required to call it measured.
- **Banding and scene FPN profiles** are provisional screens. The FFT periods
  are dominated by CFA and scene structure; the report labels them as scene
  profiles, not calibrated banding.
- **Defective pixels:** 5 candidates survived intersection across at least 3 of
  4 frames (4 hot, 1 dead; coordinates in `defects.csv`). Ordinary photographs
  cannot confirm a defect map.

## Calibration captures still required

1. **Dark frames** — at least 16 lens-capped frames per ISO (100, 200, 400, 800,
   1600), at 1/4000 s and 1 s, same temperature. Separates temporal read noise,
   DSNU, dark current and row banding.
2. **Flat fields** — at least 8 uniform diffuser frames per ISO and aperture at
   40–60% histogram. Measures gain (DN/e−), PRNU, vignetting and shot noise.
3. **Saturation frames** — bracketed overexposed uniform target per ISO until
   the top code plateaus. Measures the true white level and highlight headroom.
4. **Neutral CFA target** — grey card or colour target under daylight, one frame
   per ISO. Resolves the R/B diagonal assignment and checks channel gains.
5. **Defect-map captures** — repeated dark frames at base ISO plus long-exposure
   dark frames at high ISO, with matching flat fields. Confirms hot/stuck/dead
   pixels.
6. **ISO coverage** — add 200, 400 and 800; the current set covers only 100,
   640 and 1600.
7. **Temperature and repeatability logs** — record ambient/sensor temperature
   and warm-up time, and repeat on a second body. The CR2 does not carry a
   usable sensor temperature.

## Reproduction

From the repository root in WSL:

```sh
sh tools/sensor_calibration/build_native.sh

python3 -m tools.sensor_calibration calibrate \
  --dataset-root artifacts/fixtures/canonraw \
  --output artifacts/sensor_calibration/2026-12-02

cat artifacts/sensor_calibration/2026-12-02/report.md
```

The run writes `profile.json`, `comparison.json`, `per_frame.json`, `report.md`
and `defects.csv`. Input SHA-256 values and the native library SHA-256 are
recorded, and the output is deterministic for the same inputs and arguments.

## Verification

- Unit tests: 19 synthetic tests covering metadata parsing, slice
  reconstruction, masked-border detection, black/read-noise measurement, CFA
  reporting, clipping, FPN, defect detection, profile aggregation, required
  captures, deterministic output and negative controls.
- Genuine-frame integration tests: 3 tests, run with
  `SL_CALIB_DATASET=artifacts/fixtures/canonraw`. They assert 30D metadata,
  3596 x 2360 decode, engine/dcraw byte equality, deterministic CLI output, and
  unchanged source hashes.
- Full command:
  `SL_CALIB_DATASET=artifacts/fixtures/canonraw python3 -m unittest discover -s tools/sensor_calibration/tests -t . -v`
- Result: 22 passed, 0 failed at the time of this record.

## Residual risks

- The dataset is four ordinary photographs from one body. ISO groups 640 and
  1600 have one frame each.
- Read noise from masked rows is a spatial estimate, not repeated-frame temporal
  noise; it includes fixed-pattern contributions not removed by the
  within-column calculation.
- Observed clip codes are scene-dependent and disagree; the white level is not
  calibrated.
- Defect candidates are consistency-filtered, not confirmed.
- The calibration profile is body-specific and must not be transferred to
  another 30D.
