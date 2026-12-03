# Experimental film look engine

**Status: experimental, `[SRC]` `[HOST]` only.** Integrated on
`integration/hdr-film-darkroom-75ac` from `e25c033` (original branch
`photo/experimental-film-9d31`). This module is not part of the offline ARM alpha, is not
linked into any release product, and makes no camera claim. It changes no file in
`docs/PHOTOGRAPHY_FREEZE.sha256`: `tools/arm_alpha_build.py` `check_freeze()` reports
**37/37 frozen photography files match their recorded hashes** after the change.

The frozen surface (`engine/src/film.c`, `grain.c`, `profile_io.c`, all 13 `.film` profiles)
is untouched. Extension happens in `engine/experimental/film/`, following the pattern of
`engine/experimental/registration/` and `engine/experimental/superresolution/`.

## 1. What this adds

| Requirement | Delivered as |
|---|---|
| exposure-dependent grain | `grain_intensity`, `grain_size`, `grain_shadow_boost`, `grain_highlight_falloff`, amplitude derived from tone-mapped linear luma |
| highlight rolloff | `shoulder` drives a C1 exponential shoulder in log exposure, with `pivot` and `toe` shaping the rest of the curve |
| halation | threshold/radius/intensity + red-dominant glow with an explicit green leak |
| bloom | tight bloom and a wide low-threshold veil, each with radius/threshold/intensity |
| shadow colour | `shadow_tint` channel gains and `shadow_strength`, weighted by `(1-luma)^2` |
| highlight colour | `highlight_tint` channel gains and `highlight_strength`, weighted by `luma^2` |
| film-like tonal response | log-domain characteristic curve with contrast in stops and smooth toe/shoulder |
| adjustable parameters | Q16 parameter struct, text parser, range clamping, five look presets |
| deterministic, tile-consistent rendering | pure per-pixel function; `sl_fx_render_rect`; 8-grid byte-equality test and cross-tile halation test |
| host `.cube` importer | `sl_cube.c` → existing `sl_lut3d_t`, applied by `sl_lut3d_apply_image`, convertible to SL3D |
| genuine-photograph comparison sheets | `tools/film_comparison_sheet.py` over real EOS 30D CR2 fixtures |
| preserve 13 profiles + frozen hashes | profiles only read; freeze gate passes |

## 2. Pipeline

Per pixel, in linear light unless noted:

1. profile WB gains → profile CCM,
2. tone LUT (exposure gain baked in),
3. luma, monochrome collapse, saturation, hue nudge,
4. shadow tint, then highlight tint,
5. encode to 8-bit sRGB (`S`),
6. halation, bloom and veil masks from `S` (spatial),
7. additive colour glow, clamp,
8. deterministic grain from absolute coordinates.

Steps 6–7 use an immutable `S` plane, which is what makes tiling exact.

### 2.0 Desktop integration: 8-bit and 16-bit streaming

The desktop bridge exposes the advanced engine as `--film-engine advanced` (the default)
and the legacy frozen renderer as `--film-engine legacy` for 8-bit output. `--look`
selects one of the five presets; the CLI flags (`--toe`, `--shoulder`, `--pivot`,
`--hue`, `--grain-shadow-boost`, `--grain-highlight-falloff`, `--halation-threshold`,
`--halation-red-shift`, `--bloom-radius`, `--bloom-threshold`, `--bloom-veil`,
`--bloom-veil-radius`, `--bloom-veil-threshold`, `--shadow-strength`,
`--highlight-strength`, `--shadow-tint r,g,b`, `--highlight-tint r,g,b`) override the
profile non-destructively.

`sl_fx_stream` (8-bit) and `sl_fx16_stream` (16-bit) render band-by-band with a bounded
halo, so a full-resolution export never holds a full-frame float image. They are
bit-identical to `sl_fx_render_image` / `sl_fx16_render_image` across band heights and
tiny images below the halo; `test_fx` checks both, plus >2000 distinct 16-bit codes and
>95% non-257-divisible interior samples (the negative control against an 8-bit expansion).
The 16-bit path ends in C2 sRGB16 and is available only for TIFF16; a linear DNG refuses
film by contract.

### 2.1 Tone curve

With `E` the linear input, `p` the pivot (default 0.18), `c` the contrast and `g = 2^exposure`:

```
u    = c * log2(E*g / p)                       # stops relative to mid-grey
vmax = log2(1 / p)                             # display white in stops
vmin = log2((1e-5 + 0.02*toe) / p)             # film base + fog (toe = 0 -> black)
k    = 0.05 + 0.9*shoulder                     # shoulder width in stops
u    = knee + k*(1 - exp(-(u-knee)/k))         when u > knee = vmax - k
u    = vmin + 0.10*softplus((u-vmin)/0.10)     # smooth toe
y    = p * 2^u                                 # linear display value
```

Both pieces are monotone and C1 at their joints. A soft shoulder lands display white at
`vmax - 0.368k` instead of flat-lining every highlight at 255, which is why the comparison
sheets keep highlight separation. `test_fx.c` checks monotonicity of the whole LUT, that a
soft shoulder lowers display white without crushing it, and that it compresses the top
decade more than a hard shoulder.

### 2.2 Exposure-dependent grain

Grain weight for tone-mapped linear luma `L`:

```
w(L) = 0.5 * (1 - 0.65*L) * (1 - falloff*L^2) * (1 + 0.5*boost*(1-L)^3)
```

so grain is strongest in the shadows, reduced by `grain_highlight_falloff` as density
saturates, and raised in absolute terms by `grain_shadow_boost`. The 0.5 peak leaves headroom
so the boost does not clamp. Amplitude:

```
nz  = hash(x/grain_size, y/grain_size, seed) in [-128,127]   (absolute coordinates)
amt = intensity * 255 * w(L) * 255 * nz / 255^2
```

`test_fx` measures residual sigma on shadow/midtone/highlight patches (shadow > mid >
highlight), that lower intensity lowers grain, that the shadow boost raises shadow grain, and
that coarser grain raises neighbour correlation. Controls: zero intensity is a byte-identical
no-op; a different seed changes the output.

### 2.3 Halation, bloom, veil

A mask is built from encoded luma above the threshold (`(l - t8) * 255 / (255 - t8)`), then
blurred by three box passes of radius `r` (a Gaussian approximation). Halation adds
`I*mask` to red, `I*red_shift*mask` to green and `I*mask/16` to blue. Bloom and veil add the
same amount to all three channels, the veil using a lower threshold and a larger radius.
Radii are clamped to `SL_FX_MAX_BLUR` (12 px) so the halo is bounded at `3*12 = 36 px`.

### 2.4 Shadow and highlight colour

Channel gains are `1 + w*(tint-1)` with `w = strength*(1-L)^2` for shadows and
`w = strength*L^2` for highlights, applied after saturation. Neutral tints are exactly
identity (control test), and each control is tested to act on its own tonal range.

## 3. Parameters

All Q16.16. `sl_fx_parse` accepts one `key value...` per line (`#` comments), ignores unknown
keys, rejects malformed known keys, and clamps ranges.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `exposure` | 0 | -6..6 stops | exposure gain baked into the curve |
| `contrast` | 1.0 | 0.1..3.0 | log-log slope around the pivot |
| `pivot` | 0.18 | 0.02..0.50 | mid-grey linear exposure |
| `toe` | 0 | 0..1 | black-floor lift (film base + fog) |
| `shoulder` | 0.70 | 0..1 | highlight roll-off width |
| `saturation` | 1.0 | 0..3 | chroma scaling |
| `hue_shift` | 0 | -1..1 turn | cyclic channel nudge (same idea as `film.c`) |
| `shadow_tint` | 1 1 1 | 0.5..1.5 each | shadow channel gains |
| `shadow_strength` | 0 | 0..1 | shadow tint weight |
| `highlight_tint` | 1 1 1 | 0.5..1.5 each | highlight channel gains |
| `highlight_strength` | 0 | 0..1 | highlight tint weight |
| `wb` | 1 1 1 | 0.25..4 each | profile white balance |
| `ccm` | identity | 9 values | profile colour matrix |
| `is_bw` | 0 | 0/1 | monochrome stock |
| `halation_intensity` | 0 | 0..1 | glow strength |
| `halation_radius` | 3 | 0..12 px | glow radius |
| `halation_threshold` | 0.80 | 0..0.999 | encoded-luma threshold |
| `halation_red_shift` | 0.25 | 0..1 | green share of the red glow |
| `bloom_intensity` | 0 | 0..1 | tight bloom strength |
| `bloom_radius` | 4 | 0..12 px | tight bloom radius |
| `bloom_threshold` | 0.65 | 0..0.999 | tight bloom threshold |
| `bloom_veil` | 0 | 0..1 | wide veil strength |
| `bloom_veil_radius` | 12 | 0..12 px | veil radius |
| `bloom_veil_threshold` | 0.55 | 0..0.999 | veil threshold |
| `grain_intensity` | 0 | 0..1 | grain amplitude |
| `grain_size` | 1.0 | 1..8 px | grain cell size |
| `grain_shadow_boost` | 0 | 0..1 | extra shadow grain |
| `grain_highlight_falloff` | 0 | 0..1 | highlight grain clean-up |

`sl_fx_from_profile` fills WB, CCM, exposure, contrast, toe, shoulder, saturation, hue,
grain, halation, bloom and `is_bw` from an existing `.film` file and enables a mild
`grain_shadow_boost = 0.60` / `grain_highlight_falloff = 0.70`. Look presets
(`--look neutral|warm|tungsten|slide|mono`) layer tint, shoulder, bloom/halation and grain
style on top; they are uncalibrated approximations.

## 4. Determinism and tile-boundary consistency

Guarantee: `sl_fx_render_rect(f, src, dst, seed, x, y, w, h)` writes only that rectangle, and
the written bytes depend only on `src`, `f`, `seed` and the absolute pixel coordinates.
Therefore any partition of the image into disjoint rectangles produces the same bytes as one
whole-image call.

Why it holds:

- the per-pixel stage is pure (LUT + integer arithmetic, no state),
- spatial masks are built from a tone-mapped source plane for the rectangle expanded by
  `halo = 3*max_radius`, with all taps clamped to the *image* bounds, not the tile bounds,
- grain hashes `(x/grain_size, y/grain_size, seed)` on absolute coordinates,
- the whole-image path and the tile path execute the same function with the same radius and
  threshold parameters (the halo is the only difference, and it is never visible).

Evidence (`make test`, 143 checks, 0 failed):

- one 61x47 image rendered whole and through 8 grids (`16x16`, `7x5`, `1x1`, `61x1`, `1x47`,
  `32x32`, `10x3`, `128x128`) compares byte-identical,
- with effects off, a 5x3 grid is also byte-identical,
- a halo test proves glow crosses a 16x16 tile boundary (the neighbouring tile changes) and
  that the tiled result still equals the whole image,
- negative controls: a different seed changes output; out-of-range rectangles are rejected;
  an empty rectangle is a no-op.

`bench_fx` re-checks whole vs 64x64 tiled equality at 320x240, 640x480 and 1000x1500.

## 5. `.cube` LUT importer

`sl_cube_load_file` / `sl_cube_parse` produce the engine's existing `sl_lut3d_t`
(`engine/src/lut3d.h`), so an imported LUT goes through the same portable tetrahedral
interpolator as SL3D files and can be stored as SL3D by `slfx cube`.

Supported: `TITLE`, `LUT_3D_SIZE 2..65`, `DOMAIN_MIN 0 0 0`, `DOMAIN_MAX 1 1 1`, exactly
`n^3` data lines with red changing fastest, comments, blank lines and CRLF. The engine indexes
blue fastest, so the importer transposes the file order correctly.

Deliberately rejected (no silent misapplication): `LUT_1D_SIZE`, any other domain, unknown
directives, wrong entry counts, out-of-range values, a missing or duplicate size, malformed
numbers, embedded NUL bytes and oversized files.

Tests: a generated identity `.cube` (n=4) matches `sl_lut3d_identity` byte for byte; a
channel-swap `.cube` proves the red-fastest transposition; an identity LUT applied through
`sl_lut3d_apply_image` round-trips; twelve negative controls; and file I/O including a
truncated file.

Compatibility rollup: **yes, compatible** — the importer writes the existing 8-bit, `n<=65`
LUT type, which is exactly what the frozen engine already loads and applies. The 8-bit
quantisation and the normalised `[0,1]` domain are inherited limits of that engine, not new
ones.

Cross-check against the separate Silver Lantern film-lab tool (2026-12-02): converting its
17^3 and 33^3 Portra 400 `.cube` exports with `slfx cube` produced SL3D files with identical
headers and sizes; 1 of 14,739 data bytes (17^3) and 8 of 107,811 (33^3) differ by 1 LSB,
which is the 6-decimal text quantisation, not a layout or ordering error. The lab tool does
not emit a 65^3 `.sl3d`; our importer loads the 65^3 `.cube` and writes an 823,883-byte SL3D
(8-byte header + 65^3*3).

## 6. Comparison sheets

`tools/film_comparison_sheet.py` builds 15-panel sheets from **genuine Canon EOS 30D CR2
photographs** in `artifacts/fixtures/canonraw/` (private, gitignored; never committed). No
synthetic or AI-generated imagery is used. Panels: developed frame, frozen engine for Portra
400 / CineStill 800T / Velvia 50, the experimental engine, each new control, two look presets,
and an imported `.cube` grade.

```
python3 tools/film_comparison_sheet.py \
    --cr2 artifacts/fixtures/canonraw/IMG_8676.CR2 \
          artifacts/fixtures/canonraw/IMG_9013.CR2 \
          artifacts/fixtures/canonraw/IMG_9963.CR2
```

Output: `artifacts/validation/output/experimental_film/<stem>_sheet.png` plus `summary.txt`
(per-panel mean RGB, detail sigma, clipping). Samples from the recorded run (IMG_8676, 704 px
wide): developed `134.8 153.4 176.9`, frozen Portra 400 `171.5 179.9 193.6`, experimental
Portra 400 `134.1 147.9 167.7`; grain shadow boost raises detail sigma from `5.28` to `8.32`;
strong halation moves the mean to `128.7 151.9 184.0` with red bias and a red glow around the
bright sky; the imported cube grade moves it to `137.3 149.5 166.7`.

**Decode finding.** The frozen host develop path (`engine/src/raw_dev.c`, via
`sl_raw_develop_file`) reconstructs these two-component 30D CR2 fixtures as a 2x2 tiled image
(four copies of the scene, two colour variants), while the camera's embedded preview and
dcraw both show the correct single 3596x2360 frame. dcraw reports 3522x2348 active pixels,
consistent with one sensor frame. The develop sources are frozen, so this is out of scope
here and recorded as R-72 for the photography owner. The sheets therefore decode with dcraw
(`-c -w -o 1`) and then downsample in linear light; `--decoder repo` reproduces the defect.
*Root cause (2026-12-02):* the files are sliced (`cr2_slice = [1, 1798, 1798]`) and the
frozen decoder emits the slice-major stream as raster rows. The desktop now reconstructs them
with `desktop/native/cr2_frame.c` (exact against `dcraw -E -4 -t 0`); the frozen path is
unchanged. See `docs/DESKTOP_PIPELINE.md`.

`IMG_9955.CR2` is a nearly flat white frame (mean `249.5 222.1 249.6`) and is not used for
visual sheets; the three used frames are genuine scenes.

## 7. Measured results

WSL Ubuntu 24.04, gcc 13.3.0, `-O2`, x86-64; `[HOST]` only. `make test`: **143 passed,
0 failed**. `make bench` (halation r=4, bloom r=5, veil r=9, grain, tone/colour):

| Size | Whole | 64x64 tiles | MP/s | Identical |
|---|---|---|---|---|
| 320x240 | 35.3 ms | 101.8 ms | 2.17 | yes |
| 640x480 | 98.0 ms | 370.2 ms | 3.13 | yes |
| 1000x1500 | 419.9 ms | 1691.3 ms | 3.57 | yes |

Tiled rendering is slower because each tile recomputes its 36-px halo. Times vary with host
load (repeated runs spanned 2.0-3.6 MP/s). Reproducible build: two clean builds produced
identical hashes (`test_fx d0b2c9de...1bf9`, `slfx 9cf7c671...017e`,
`bench_fx 44bb1a1e...e847`). `make cross` compiles the core for `armv5te` soft-float; the
largest `-fstack-usage` frame is `sl_fx_parse` at 472 B. `make asan` (ASan + UBSan) is clean.
That is a compile/stack/UB check, **not** a DIGIC II timing measurement.

## 8. Reproduction (WSL Bash)

```sh
cd engine/experimental/film
make clean && make all bench_fx
./test_fx            # 143 passed, 0 failed
./bench_fx
make cross           # requires arm-none-eabi-gcc

cd ../../..
python3 tools/film_comparison_sheet.py --cr2 artifacts/fixtures/canonraw/IMG_8676.CR2 ...
python3 tools/arm_alpha_build.py --gate-only   # photography freeze gate
```

## 9. Honest limits

- Host-only. No camera-side integration, no loader, no flash, no `[EXEC]`/`[FEAT]`/`[PHOTO]`
  claim; the ARM build is a compile/stack sanity check.
- Looks, tints and the grain response are **uncalibrated approximations**, not colour-matched
  to real film and not fitted to scanned grain.
- Halation/bloom are masks over encoded luma with box-blur approximations, not a physical
  light-transport model; thresholds are perceptual, not densitometric.
- Grain is deterministic synthetic noise shaped like silver-halide response, not a scanned
  grain plate; its statistics are measured on synthetic patches.
- Whole-image rendering allocates the tone-mapped plane plus up to four mask planes
  (O(image)); tiled rendering bounds memory but recomputes halos and is slower.
- Single-threaded; no SIMD.
- The `.cube` importer only supports `[0,1]` 3D LUTs up to 65^3 and quantises to 8 bits,
  inherited from the existing LUT engine.
- Comparison sheets depend on dcraw because of the frozen develop-path defect (R-72); the
  source photographs are private and are not redistributed.
