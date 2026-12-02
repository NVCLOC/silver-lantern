# Silver Lantern LUT & Recipe Formats (Independently Verified)

## 1. Adobe `.cube` Format (17³, 33³, 65³)

- **Precision:** Floating-point (`%.6f` from `float64`), never silently quantized to 8-bit.
- **Indexing:** **R varies fastest**, G middle, B slowest (`for b in 0..N-1: for g in 0..N-1: for r in 0..N-1`).
- **Headers:** `TITLE`, `LUT_3D_SIZE N`, `DOMAIN_MIN 0.000000 0.000000 0.000000`, `DOMAIN_MAX 1.000000 1.000000 1.000000`, plus explicit `# Input Color Space:` and `# Output Color Space:` comments.

## 2. Silver Lantern `.sl3d` Binary Format (`engine/src/lut3d.c` & `lut3d.h`)

Independently verified by inspecting `engine/src/lut3d.h` and `engine/src/lut3d.c`:

- **Magic:** 4 ASCII bytes `"SL3D"`.
- **Header:** 4 bytes: `uint16` little-endian `n` (`2 <= n <= 65` enforced by `sl_lut3d_new` at `lut3d.c:9`), followed by two zero bytes (`0x00, 0x00`).
- **Payload:** `n * n * n * 3` bytes of 8-bit `uint8` sRGB `[0..255]`.
- **CRITICAL VERIFIED CHANNEL ORDERING DISCREPANCY:**
  - `engine/src/lut3d.h` line 14 contains an inaccurate comment saying `/* n*n*n*3, RGB, r fastest */`.
  - **Actual runtime code in `engine/src/lut3d.c` is B-fastest, R-slowest:**
    - `sl_lut3d_identity` (`lut3d.c:30-33`): `b = tmp % n; tmp /= n; g = tmp % n; tmp /= n; r = tmp % n;`
    - `sl_lut3d_apply_image` (`lut3d.c:103`): `int i0 = (r0 * n * n + g0 * n + b0) * 3;`
  - Film Lab **explicitly transposes** `.cube` `[b, g, r, 3]` (R-fastest) to `.sl3d` `[r, g, b, 3]` (B-fastest) and cross-verifies bit-for-bit against compiled `engine/src/lut3d.c`.
- **Interpolation & Endpoints (`lut3d.c:85-160`):**
  - Integer tetrahedral interpolation with `r0 = r * (n - 1) / 255`, `r1 = min(r0 + 1, n - 1)`, remainders `dr = clamp(r*(n-1) - r0*255, 0, 255)`, weights summing to `255`, and integer truncating division `/ 255`.
  - Endpoints `0` and `255` map cleanly to `0` and `n - 1` with zero out-of-bounds reads.

### Binary Memory Footprint & Camera Compatibility Policy

| Resolution | Header | Table Payload (`N³ × 3` B) | Total File Size | Typical Lattice Quantization Mean ΔE00 |
| --- | ---: | ---: | ---: | ---: |
| `17³` (compact) | 8 B | 14,739 B (~14.4 KiB) | **14,747 B** | ~0.18–0.35 ΔE00 |
| `33³` (desktop) | 8 B | 107,811 B (~105.3 KiB) | **107,819 B** | ~0.18–0.35 ΔE00 |
| `65³` (max `lut3d.c` limit) | 8 B | 823,875 B (~804.6 KiB) | **823,883 B** | ~0.18–0.35 ΔE00 |

> **Hardware Compatibility Boundary:** Although `.sl3d` files are bit-for-bit verified against the host Silver Lantern C engine (`engine/src/lut3d.c`), **do not claim EOS 30D hardware compatibility** until the camera's RAM budget and on-device LUT rendering path have been verified on real hardware.

## 3. Silver Lantern `.film` Spatial Recipe (`engine/src/profile_io.c`)

Film Lab exports two `.film` files alongside every LUT:
- `<slug>_spatial.film`: Tone and color parameters set to identity (`wb=1.0`, identity `ccm`, `contrast=1.0`, `shadow_lift=0.0`, `highlight_soft=0.0`, `saturation=1.0`) while carrying only spatial/stochastic parameters (`grain_intensity`, `grain_size`, `halation_intensity`, `halation_radius`, `bloom`, `chroma_nr`, `luma_nr`) so pairing with a 3D LUT never double-grades color or contrast.
- `<slug>_standalone.film`: Full parametric + spatial profile for Silver Lantern pipelines running `.film` directly without a 3D LUT.
