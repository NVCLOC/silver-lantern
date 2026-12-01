# RAW Validation - Genuine EOS 30D Fixtures (2026-12-01)

## Scope

Host-side `[HOST]` validation on current `master` using genuine Canon EOS 30D
CR2 fixtures retrieved from `ari@darmok:/DATA/CannonRAW/` via native Windows
`scp.exe`. The private CR2 files and derived rendered outputs are kept outside
Git under `artifacts/` (gitignored).

Validated:

- All 13 film profiles in `engine/profiles/*.film`
- Spatial film effects (grain, halation, bloom) via `sl_film_stream`
- JPEG output, both per-pixel film path and spatial+JPEG streaming path
- Existing engine regression suites

## Fixtures

| File | Model | CR2 meta | LJ92 | Comps | Bits |
|---|---|---:|---:|---:|---:|
| `IMG_9955.CR2` | Canon EOS 30D | 1798x2360 | 1798x2360 | 2 | 12 |
| `IMG_9013.CR2` | Canon EOS 30D | 1798x2360 | 1798x2360 | 2 | 12 |
| `IMG_8676.CR2` | Canon EOS 30D | 1798x2360 | 1798x2360 | 2 | 12 |
| `IMG_9963.CR2` | Canon EOS 30D | 1798x2360 | 1798x2360 | 2 | 12 |

Model verified by reading TIFF/EXIF Model tag (`Canon EOS 30D`) before
validation. Files are stored locally at `artifacts/fixtures/canonraw/` and are
not committed.

## Baseline Test Suite

Run in WSL on `master` after rebuilding engine tests:

| Suite | Result |
|---|---:|
| `engine/tests/run` | 157 passed, 0 failed |
| `engine/tests/test_jpeg_stream` | 654 passed, 0 failed |
| `engine/tests/test_film_stream` | 317 passed, 0 failed |
| `engine/tests/test_film_jpeg` | 154 passed, 0 failed |
| **Total** | **1282 passed, 0 failed** |

With `SL_TEST_CR2=../artifacts/fixtures/canonraw/IMG_9955.CR2`, `tests/run`
reported **190 passed, 0 failed** (CR2/LJ92/raw-dev/bounded-input fixture checks
enabled).

## Genuine RAW Validation

Harness: `engine/tests/validate_raw.c` (compiled with engine host objects).
For each RAW and each of the 13 profiles it produced:

1. **Pixel path**: `sl_raw_develop_film_to_jpeg(..., film)` - per-pixel film,
   no spatial effects, canonical JPEG encoder.
2. **Spatial path**: `sl_raw_develop_stream` -> `sl_film_stream` (grain,
   halation, bloom, deterministic seed `0x5177A1`) -> `sl_jpeg_encoder`.
   Reported `sl_film_stream_peak_memory`.

A no-film baseline JPEG was also produced per RAW.

### Aggregate Results

| RAW | mode | n | rc_ok | time_ms min | time_ms mean | time_ms max | peak_rss_kb max | size min | size max |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| IMG_9955.CR2 | pixel | 13 | 13 | 488.6 | 540.1 | 639.6 | 2828 | 205604 | 242436 |
| IMG_9955.CR2 | spatial | 13 | 13 | 521.2 | 716.7 | 1074.9 | 2828 | 209347 | 558021 |
| IMG_9955.CR2 | spatial_peak_bytes | 13 | - | 11292 | 58317 | 209072 | - | - | - |
| IMG_9013.CR2 | pixel | 13 | 13 | 716.8 | 784.0 | 883.4 | 2888 | 1421906 | 1866052 |
| IMG_9013.CR2 | spatial | 13 | 13 | 798.1 | 1067.7 | 1540.9 | 2888 | 1670090 | 4629917 |
| IMG_9013.CR2 | spatial_peak_bytes | 13 | - | 11292 | 58317 | 209072 | - | - | - |
| IMG_8676.CR2 | pixel | 13 | 13 | 745.8 | 805.3 | 966.4 | 2888 | 1623974 | 2327962 |
| IMG_8676.CR2 | spatial | 13 | 13 | 875.9 | 1163.8 | 1605.7 | 2888 | 2356440 | 4571560 |
| IMG_8676.CR2 | spatial_peak_bytes | 13 | - | 11292 | 58317 | 209072 | - | - | - |
| IMG_9963.CR2 | pixel | 13 | 13 | 871.0 | 1009.4 | 1192.8 | 2888 | 2075643 | 3770916 |
| IMG_9963.CR2 | spatial | 13 | 13 | 1046.2 | 1257.9 | 1916.1 | 2888 | 3143927 | 3861678 |
| IMG_9963.CR2 | spatial_peak_bytes | 13 | - | 11292 | 58317 | 209072 | - | - | - |

All 104 profile renders (4 RAWs x 13 profiles x 2 modes) returned `rc=0`.
No-film baselines also returned `rc=0`.

### Memory Notes

- `peak_rss_kb` is process max RSS from `getrusage(RUSAGE_SELF)` (Linux/WSL),
  so it is a process peak, not a per-render allocation delta.
- `spatial_peak_bytes` is `sl_film_stream_peak_memory()` for the streaming
  spatial film stage. Observed values ranged 11,292-209,072 bytes depending on
  profile spatial radii; no full-frame RGB buffer was allocated by the film
  stream.
- JPEG output used canonical `sl_jpeg_encoder`/`sl_jpeg_begin` path.

## Comparative Images

Comparative contact sheets were generated for every RAW in both modes:

- `artifacts/validation/output/comparisons/IMG_9955_pixel_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_9955_spatial_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_9013_pixel_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_9013_spatial_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_8676_pixel_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_8676_spatial_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_9963_pixel_contact.jpg`
- `artifacts/validation/output/comparisons/IMG_9963_spatial_contact.jpg`

Per-profile/per-mode JPEGs are in `artifacts/validation/output/<RAW_STEM>/`.
All comparative images and derived JPEGs are gitignored artifacts because they
are derived from private photographs.

## Reproduction

From WSL, on `master`:

```bash
# 1) Retrieve fixtures (native Windows SCP, outside Git)
mkdir -p artifacts/fixtures/canonraw
scp.exe ari@darmok:/DATA/CannonRAW/IMG_9955.CR2 artifacts/fixtures/canonraw/
scp.exe ari@darmok:/DATA/CannonRAW/IMG_9013.CR2 artifacts/fixtures/canonraw/
scp.exe ari@darmok:/DATA/CannonRAW/IMG_8676.CR2 artifacts/fixtures/canonraw/
scp.exe ari@darmok:/DATA/CannonRAW/IMG_9963.CR2 artifacts/fixtures/canonraw/

# 2) Build engine tests
cd engine
make clean && make -j4 test

# 3) Build and run RAW validation harness
cc -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter -o tests/validate_raw \
  tests/validate_raw.c src/color.o src/image.o src/film.o src/grain.o \
  src/expo.o src/denoise.o src/profile_io.o src/preview.o src/simulator.o \
  src/tile.o src/calib.o src/lut3d.o src/align.o src/cr2_meta.o src/lj92.o \
  src/jpeg.o src/config.o src/config_apply.o src/platform_host.o \
  src/cr2_decode.o src/raw_dev.o src/film_jpeg.o src/config_file.o -lm
./tests/validate_raw ../artifacts/validation/output profiles \
  ../artifacts/fixtures/canonraw/IMG_9955.CR2 \
  ../artifacts/fixtures/canonraw/IMG_9013.CR2 \
  ../artifacts/fixtures/canonraw/IMG_8676.CR2 \
  ../artifacts/fixtures/canonraw/IMG_9963.CR2
```

## Evidence Limits

- This is `[HOST]` validation only. It is not `[EXEC]`, `[FEAT]`, or `[PHOTO]`
  evidence for camera behavior.
- The fixtures are genuine EOS 30D CR2 files, but the set is small (4 files)
  selected for practical validation; it is not exhaustive coverage of all EOS
  30D shooting modes/settings.
- Per-pixel film JPEG path does not apply spatial grain/halation/bloom (by
  design of `film_jpeg`); spatial effects were validated through
  `sl_film_stream` + JPEG.
- Comparative outputs are derived from private photographs and intentionally not
  tracked in Git.
