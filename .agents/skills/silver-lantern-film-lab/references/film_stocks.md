# Film Stock Research Methodology & Emulsion Catalog

## Separating Film Traits from Capture & Scanning Artifacts

When researching a named film stock, always separate:

1. **True emulsion & chemical process traits:**
   - Process family: **C-41** (color negative with orange mask and wide overexposure highlight shoulder), **E-6** (color reversal slide with steep contrast, high Dmax, narrow latitude), **ECN-2** (low-contrast cinema negative designed for print stock or DI grading), **K-14** (discontinued subtractive dye-coupler reversal), or **B&W silver-halide** (panchromatic vs orthochromatic spectral sensitivity).
   - Characteristic H&D curve shape (toe length, midtone gamma, shoulder softness, inter-channel curve crossover).
   - Dye spectral absorption & inter-image coupler effects (e.g., Fujifilm's 4th cyan-sensitive layer in Pro 400H; Ektar's sharp red/cyan separation; Kodachrome's deep ochre-red and muted olive greens).
   - Anti-halation / remjet presence (spatial property: intact carbon remjet on Vision3 500T vs removed remjet on CineStill 800T).
2. **Non-emulsion artifacts that should NOT be baked in as universal stock traits:**
   - **Scanner profiles:** Fuji Frontier SP-3000 (cooler mint-cyan shadows, punchier midtones) vs Noritsu HS-1800 (warmer, flatter shadows) vs camera-scan inversion curves. Disclose which scanning aesthetic an approximation targets.
   - **Lenses & lighting:** Vintage lens flare/veiling glare, golden-hour sun vs fluorescent indoor light, flash falloff.
   - **Post-grading:** Heavy split-toning added in Lightroom/DaVinci on top of film scans.

## Built-in Researched Catalog

| Slug | Stock | Process | ISO | Signature Character | Spatial Focus |
| --- | --- | --- | --- | --- | --- |
| `portra-400` | Kodak Portra 400 (2010+) | C-41 Negative | 400 | Soft open shadows, creamy highlight roll-off, luminous skin, gentle sage greens | Fine T-Grain (`0.16`), subtle halation (`0.08`) |
| `ektar-100` | Kodak Ektar 100 | C-41 Negative | 100 | High-chroma scarlet reds & cobalt skies, crisp contrast, cool-cyan shadows | Ultra-fine grain (`0.08`) |
| `gold-200` | Kodak Gold 200 | C-41 Negative | 200 | Warm sunlit golden-amber bias, honeyed highlights, earthy greens | Organic consumer grain (`0.20`) |
| `vision3-500t` | Kodak Vision3 500T (5219) | ECN-2 Cinema (sRGB print-adapted) | 500T | Tungsten 3200K balance, cyan-teal shadows, restrained cinema highlight shoulder | Fine cinema T-Grain (`0.22`), restrained halation (`0.12`, remjet intact) |
| `pro-400h` | Fujifilm Pro 400H *(discontinued)* | C-41 Negative (4th layer) | 400 | Airy pastel palette, mint-cyan foliage & shadows, porcelain skin | Fine airy grain (`0.17`) |
| `velvia-50` | Fujifilm Velvia 50 (RVP50) | E-6 Reversal Slide | 50 | Steep slide contrast, deep blacks, jewel emerald greens & twilight magentas | Ultra-fine slide grain (`0.07`) |
| `cinestill-800t` | CineStill 800T | C-41 (remjet-removed 500T) | 800T | Punchier C-41 tungsten night contrast, neon cyan shadows, warm amber highlights | Prominent red halation (`0.45`, `5.2 px`), bloom (`0.12`), 800-speed grain (`0.26`) |
| `trix-400` | Kodak Tri-X 400 (400TX) | B&W Negative (D-76 1:1) | 400 | Punchy street-photo midtones, deep blacks, subtle panchromatic sky drama | Expressive cubic grain (`0.30`, size `1.28`) |
| `kodachrome-64` | Kodachrome 64 *(discontinued)* | K-14 Reversal Slide | 64 | Archival editorial crimson/ochre richness, subdued olive greens, slate shadows | Very fine dye-cloud grain (`0.10`) |

## Researching Additional Stocks

When a user requests a stock not in the built-in catalog (e.g., Ilford HP5 Plus, Fujifilm Natura 1600, Kodak Portra 800, Lomochrome Purple, Agfa Vista 400):
1. Look up the manufacturer technical datasheet (H&D curves, spectral sensitivity, RMS granularity, process, daylight vs tungsten balance).
2. Compare multiple independent neutral scan reviews to isolate consistent emulsion behavior.
3. Build a custom `LookSpec` (or start from the closest process family and customize parameters), run `iterative_evaluate_and_refine`, export all deliverables, and record exact sources and honest approximation confidence in `metadata.json`.
