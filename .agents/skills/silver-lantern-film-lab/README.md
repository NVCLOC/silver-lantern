# Silver Lantern Film Lab (`silver-lantern-film-lab`)

A reusable T3 Code agent skill and numerical color-science toolkit for researching, generating, evaluating, iteratively refining, and exporting photographic 3D LUTs (`.cube`, Silver Lantern `.sl3d`), companion `.film` spatial recipes, metadata sidecars, and darkroom visual proofs.

## Quick Setup

Core runtime requires only Python 3.10+, `numpy`, and `Pillow`. Installing `scipy` enables constrained trust-region `soft_l1` optimization (a deterministic pure-NumPy Levenberg-Marquardt fallback is built in when `scipy` is not installed).

```bash
pip install -r requirements.txt
# or editable install:
pip install -e ".[science,dev]"
```

## CLI Quickstart

```bash
# List built-in researched film stocks
python scripts/film_lab_cli.py list-stocks

# Generate a Kodak Portra 400 LUT suite (17^3, 33^3, 65^3 .cube + .sl3d + .film + visuals)
python scripts/film_lab_cli.py stock "Portra 400" -o ./film_lab_out --photo sample.jpg

# Create a look from natural language
python scripts/film_lab_cli.py describe "Muted greens, warm highlights and soft shadows" -o ./film_lab_out --name "Summer Sage"

# Match a paired before/after grade (with clipping & spatial-edit rejection)
python scripts/film_lab_cli.py match --before orig.jpg --after graded.jpg -o ./film_lab_out --name "Editorial Grade"

# Match one or more unpaired reference photos (generalized look, no naive histogram transfer)
python scripts/film_lab_cli.py match --reference ref1.jpg --reference ref2.jpg --photo test.jpg -o ./film_lab_out

# Iteratively refine an existing look (non-destructive v1 -> v2)
python scripts/film_lab_cli.py refine ./film_lab_out/portra-400 "make the shadows cooler without affecting the highlights"

# Convert .cube to Silver Lantern .sl3d with explicit footprint & quantization report
python scripts/film_lab_cli.py convert portra-400_17.cube portra-400_17.sl3d
```

## Supported Formats

| Format | Precision | Channel Order | Purpose |
| --- | --- | --- | --- |
| `.cube` (17³, 33³, 65³) | Float64 written to 6 decimal places | R fastest, G middle, B slowest (Adobe Cube 1.0) | Desktop darkrooms, DaVinci/Lightroom/Silver Lantern Desktop |
| `.sl3d` (2³..65³, typically 17³ & 33³) | 8-bit `uint8` (explicitly reported quantization) | **B fastest, G middle, R slowest** `(r*N*N + g*N + b)*3` (verified against `engine/src/lut3d.c`) | Silver Lantern engine binary LUTs |
| `.film` (`_spatial.film` & `_standalone.film`) | Q16 fixed-point text | Key-value (`profile_io.c`) | Separate grain, halation, bloom, and NR parameters |
| `metadata.json` | JSON | Structured schema v1.0.0 | Provenance, color space contract, sources, confidence, limitations, `look_spec` |

## Testing

```bash
pytest tests/ -v
```

## Known Limitations

- Display sRGB LUTs cannot recover blown highlights that were already clipped in an 8-bit JPEG; scene-referred RAW headroom is required for full negative-film overexposure latitude.
- Spatial effects (grain, CineStill red halation, optical bloom) cannot be represented in a point-wise 3D LUT and must be rendered via the accompanying `.film` spatial recipe.
- `.sl3d` binary compatibility is verified against host `engine/src/lut3d.c`, but EOS 30D camera compatibility is **not** claimed until camera memory budgets and hardware LUT rendering paths are verified on device.
