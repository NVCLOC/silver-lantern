# EOS 30D sensor calibration tools

Host-side `[HOST]` characterization of genuine Canon EOS 30D CR2 frames. The
tools read CR2 files, reconstruct the sensor mosaic, measure what the supplied
frames can support, and write machine-readable calibration profiles plus a
reproducible comparison report. They never modify a source file and never embed
image data in an output.

This is deliberately separate from the frozen photography engine. It does not
change `engine/`, `desktop/`, `runtime/` or the alpha release.

## What it measures

| Property | How | Evidence |
|---|---|---|
| Black level | masked border rows, per CFA channel | measured when a masked run is present |
| Read noise | within-column/row-parity sigma in masked rows, corrected for small-sample bias | measured, single frame per group |
| White level | per-frame hard top-code plateau; bit-depth full scale | per-frame clip codes measured; sensor white level estimated |
| CFA pattern/phase | model convention plus 2x2 block means and green-branch imbalance | phase is an estimate until a neutral/colour target is captured |
| Active-area crop | Canon `SensorInfo` tag (maker note `0x00e0`) plus detected masked borders | metadata + measured borders |
| Fixed-pattern noise | column FPN from masked rows; scene-profile screen | column FPN measured; row/scene profiles provisional |
| Banding | FFT periodicity of high-passed row/column profiles | provisional screen only |
| Defective pixels | hot/dead outliers on both horizontal and vertical same-colour neighbours, intersected across frames | provisional candidates |

The profile marks each result `measured`, `estimated`, `provisional` or
`unavailable`, and lists the calibration captures still required.

## Requirements

- Linux or WSL with Python 3.10+ and NumPy.
- A C compiler for the preferred decoder backend (`cc`), **or** `dcraw` on
  `PATH` as a fallback.

The preferred backend is the repository's portable CR2/LJ92 decoder compiled
into a small shared library:

```sh
sh tools/sensor_calibration/build_native.sh
# writes tools/sensor_calibration/build/libslcr2.so (gitignored)
```

The tool auto-builds it on first use when `cc` is available. Set `SL_CR2_LIB`
to use a prebuilt library, or `SL_DCRAW` to point at a specific `dcraw`.

## Run

Always pass explicit, authorized dataset roots. The scanner never guesses a
filesystem location, and it does not follow symlinks.

```sh
# From the repository root, in WSL.
python3 -m tools.sensor_calibration calibrate \
  --dataset-root artifacts/fixtures/canonraw \
  --output artifacts/sensor_calibration/run-2026-12-02

# Force a backend / skip auto-build.
python3 -m tools.sensor_calibration calibrate \
  --dataset-root /path/to/authorized/cr2 \
  --output artifacts/sensor_calibration/run \
  --prefer dcraw --no-build
```

The scanner accepts only CR2 files whose `Model` contains `Canon EOS 30D` by
default (`--camera` overrides this). It de-duplicates identical files by
SHA-256 and records every skipped file with a reason.

Other options: `--max-files N` stops after the first N CR2 files found (sorted
by path); `--strict` exits non-zero when any candidate file was skipped or
failed; `--quiet` suppresses the stdout summary (the output files are still
written).

### Outputs

| File | Contents |
|---|---|
| `profile.json` | machine-readable calibration profile: constants, per-ISO noise, CFA, active area, FPN, defect candidates, required captures, provenance |
| `comparison.json` | per-frame comparison rows and the same aggregate sections |
| `per_frame.json` | full per-frame measurement records, including candidate point lists |
| `report.md` | human-readable comparison report |
| `defects.csv` | confirmed-by-intersection candidate coordinates |

All output is deterministic for the same inputs, tool version and arguments.
Input SHA-256 values and the native library SHA-256 are recorded so another
person can reproduce the run.

## Decoder correctness

`dcraw -E` and the repository decoder initially disagreed on 30D files. The
cause was slice layout: a 30D CR2 has `cr2_slice = [1, 1798, 1798]`, and the
lossless-JPEG stream is slice-major. `native.reconstruct_slices` rebuilds the
3596 x 2360 sensor frame; after that the engine decoder and `dcraw -E` agree
byte-for-byte on all four fixtures. This check is an integration test.

## Tests

```sh
# Unit tests only (synthetic mosaics, no private frames).
python3 -m unittest discover -s tools/sensor_calibration/tests -t . -v

# Also run genuine-frame integration tests.
SL_CALIB_DATASET=artifacts/fixtures/canonraw \
  python3 -m unittest discover -s tools/sensor_calibration/tests -t . -v
```

The integration test skips when no dataset is supplied. When it runs it checks
metadata, native decode shape, native/dcraw equality, deterministic outputs,
required-capture coverage, and that the source CR2 hashes are unchanged.

## Privacy and provenance

- Input frames stay outside Git under `artifacts/` (already gitignored).
- Outputs contain aggregate measurements, hashes, file names and defect
  coordinates, never pixel payloads.
- All claims are `[HOST]`. They are not `[EXEC]`, `[FEAT]` or `[PHOTO]`
  evidence for camera behaviour.
- A calibration profile is body/unit specific. Do not reuse one body's
  defect map or noise profile for another body.
