# Color Science Reference

## Color Space & Transfer Contract

- **Default working contract:** Display-referred **sRGB** (`ITU-R BT.709` primaries, `IEC 61966-2-1` transfer curve, `D65` white point, numeric domain `[0.0, 1.0]`).
- **Linear internal processing:** Exposure, white balance gains, 3x3 cross-channel spectral/dye matrices, and H&D characteristic curves operate in **linear sRGB** decoded via the exact IEC 61966-2-1 piecewise EOTF (`0.04045` threshold, `12.92` linear slope, `2.4` gamma).
- **Perceptual editing space:** Selective hue rotation, hue-dependent saturation, luminance-dependent saturation, and 3-way shadow/midtone/highlight split-toning operate in **OKLab / OKLCh** (Björn Ottosson, 2020). OKLab avoids the notorious blue-to-purple hue distortion of CIELAB and HSV when compressing or shifting chroma.
- **Perceptual evaluation metric:** Paired colorimetric accuracy is measured using **CIEDE2000 (ΔE00)** (Sharma, Wu, Dalal 2005) on D65 CIELAB coordinates, alongside luminance RMSE and windowed luminance SSIM.
- **Cinema log safety guard:** `validate_color_space_compatibility()` explicitly refuses to apply log-encoded LUTs (LogC, S-Log3, C-Log, V-Log, F-Log, ACEScct, Cineon, DaVinci Intermediate) directly to sRGB photographs (or sRGB LUTs to log footage) without an explicit Color Space Transform.

## Continuous Pipeline Stages

Every exported resolution (`17³`, `33³`, `65³`) evaluates the same continuous operator sequence:

1. **sRGB → Linear sRGB** decoding.
2. **Linear White Balance** gains `(wb_r, wb_g, wb_b)`.
3. **3×3 Cross-Channel Matrix** modeling spectral sensitivity overlap and dye-coupler crosstalk.
4. **1D Filmic H&D Characteristic Curve** (exposure EV, per-channel gain, soft shadow toe, contrast around `0.18` linear pivot with per-channel gamma, rational Reinhard-like highlight shoulder roll-off, per-channel toe lift, matte black floor & paper white ceiling).
5. **Perceptual OKLab / OKLCh Color Shaping:**
   - Selective hue rotation, hue saturation, and hue lightness across 7 wrapped-Gaussian perceptual hue lobes (`red`, `orange`, `yellow`, `green`, `cyan`, `blue`, `magenta`) with a smooth chroma gate so neutrals stay clean.
   - Global saturation + low-chroma vibrance.
   - Smooth 3-zone luminance-dependent saturation (separate shadow, midtone, and highlight chroma control).
   - Smooth 3-zone exposure-dependent split toning (`shadow_ab`, `midtone_ab`, `highlight_ab`) tapering gently at exact black/white endpoints.
   - Optional panchromatic monochrome channel mixer + darkroom paper split-toning.
6. **Smooth Perceptual Gamut Mapping:** Luminance-preserving, hue-preserving C1 hyperbolic chroma roll-off near the sRGB cube boundary—preventing hard clipping kinks and banding on saturated hues.
7. **Linear sRGB → Display sRGB** encoding + optional Fritsch-Carlson monotonic cubic 1D sRGB shaper.

## Tetrahedral Interpolation

3D LUT application uses exact 6-simplex tetrahedral interpolation over each unit cube cell `(r0..r1, g0..g1, b0..b1)` ordered by `(dr, dg, db)`. Compared to trilinear interpolation, tetrahedral interpolation preserves the neutral diagonal cleanly and reduces hue distortion on diagonal chroma gradients—especially important at compact `17³` lattices.
