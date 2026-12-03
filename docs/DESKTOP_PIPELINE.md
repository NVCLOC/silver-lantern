# Desktop photography pipeline (experimental, host-only)

Status: `[SRC]` `[HOST]`. Integrated on `integration/desktop-photography-10` from `5c81b25`,
consolidating `b732054` (16-bit export), `90898a8` (registered preview), `614cabc` (film
engine), `25cfa66` (HDR), `c55732b` (Vulkan SR), `902e45f` (sensor calibration) and `7a5cce6`
(Film Lab). `photo/sr-vulkan-native` (from `e25c033`) wires the optional Vulkan SR backend
into the bridge; see "Super-resolution backend" below. Nothing here is camera evidence; the
frozen camera alpha (`docs/PHOTOGRAPHY_FREEZE.sha256`, 37 files) is unchanged.

## End-to-end workflow

```
CR2 (read-only)
  └─ cr2_frame: decode (frozen LJ92 decoder) → place each sample at its sensor
     position (slice table) → SensorInfo active-area crop, CFA-aligned
     → optional calibration: defect repair, measured black re-referenced
        │
        ├─ cache ── 8-bit develop → 1200x900 proxy (preview, registration)
        │             └─ preview: [registration] → composite → LUT → film → display
        │
        ├─ develop (8-bit JPEG/TIFF)
        │     blend: 1..64 exposures, sRGB8 → Q16 linear → composite → sRGB8
        │     denoise / superres: 2..64 exposures, registration + fusion bands
        │     → LUT → film → encode            (+ output preview, same order)
        │
        └─ develop16 (16-bit TIFF / linear DNG)
              RAW rows → Q16 linear demosaic → 1..64-exposure Q16 blend
              TIFF16: WB + CCM + sRGB OETF → float LUT → 16-bit sRGB + ICC
              DNG:    scene-linear camera data (no look, LUT refused)
```

## Colour-space contract

| Stage | Space | Range | Where |
|---|---|---|---|
| C0 sensor | black-subtracted camera RAW, RGGB, sensor order | 12-bit DN | `cr2_frame.c` |
| C1 scene-linear | demosaiced, as-shot WB, engine identity CCM | Q16 `[0,1]` (8-bit path), Q16 per row (16-bit path) | `raw_dev.c` row demosaic, `hidpi_dev.c` |
| C2 display | IEC 61966-2-1 sRGB | 8-bit or 16-bit codes | `sl_linear_to_srgb8`, `sl_hidpi_fx_to_srgb16` |

- A custom LUT (`.cube` or `.sl3d`) maps **C2 → C2**. A `.cube` that declares
  `# Input Color Space:` or `# Output Color Space:` must name sRGB or it is refused (an
  undeclared cube is taken as sRGB). Film Lab writes both declarations as sRGB.
- The `.film` stage reads C2, works in its own linear light and writes C2.
- A DNG stores C1 data with DNG colour metadata; looks do not apply to it.

## Look order (LUT, then film)

Every output applies the same order: **develop/fusion → LUT → film → encode**, and the preview
applies it to the proxy composite (the BEFORE image is taken before the LUT). This is the order
Film Lab's exports assume: its `<slug>_spatial.film` carries identity tone/colour and only
spatial effects (grain, halation, bloom), so the LUT grades and the film recipe adds texture
without grading twice. A `<slug>_standalone.film` is meant to be used without a LUT.

One LUT representation serves both bit depths: `engine/experimental/film/sl_lutf.c` keeps the
`.cube` at float precision (`sl_cube_parse_float`) and interpolates with the engine's six
tetrahedra in floating point. On 8-bit inputs it agrees with the engine's integer
`sl_lut3d_apply_image` within 1 code (`test_fx`); on 16-bit outputs an identity LUT keeps codes
within 1 and more than 256 distinct levels (`test_hidpi`).

## Exposure policy

| Context | Exposures | Enforced by |
|---|---|---|
| Desktop CR2 development (blend, denoise, super-resolution, 16-bit) | 1..64 (2..64 for registered fusion) | `policy_check` in `bridge.c`, `seq_run`, `desktop_outputs()` |
| SLN export (optional on the desktop) | 2..64 | `sl_seq_check(SL_SEQ_OUT_SLN_EXPORT)` |
| Camera policy | 1..8, SLN export mandatory above 8 | `sl_seq_policy` (unchanged, 431 tests); bridge `--camera-policy 1`, `seq_job_t.camera` |

64 is the module limit of SLN, multi-frame fusion and super-resolution
(`SL_SEQ_SLN_MAX_EXPOSURES`, asserted against the module constants at compile time).

## CR2 reconstruction (R-72)

A 30D CR2 declares `cr2_slice = [1, 1798, 1798]` and a two-component 1798-sample JPEG frame.
The stream holds the left 1798 columns for every row, then the right 1798. The frozen decoder
delivers that stream as raster rows, which made every frozen develop path produce a 2x2 tiling.
`desktop/native/cr2_frame.c` maps stream index `k` to its sensor position
(`sl_cr2f_stream_pos`) and validates the slice table against the frame width. Evidence
(`desktop/native/test_cr2_frame`, `SL_TEST_CR2_DIR` set):

| Fixture | Samples differing from `dcraw -E -4 -t 0` | Frozen raster stream vs dcraw (negative control) |
|---|---:|---:|
| IMG_8676 | 0 | 8,452,029 |
| IMG_9013 | 0 | 8,221,181 |
| IMG_9955 (97.5% clipped) | 0 | 301,637 |
| IMG_9963 | 0 | 7,957,572 |

Developed-image structure against dcraw (`-w -o 0 -q 0 -4 -t 0`, log-luma correlation of 8x8
block means, best even offset): IMG_8676 0.9990, IMG_9013 0.9869, IMG_9963 0.9995; the same
images with halves swapped (the defect's layout) score 0.5442, 0.2115, 0.1106. IMG_9955 is a
flat clipped frame and carries no structure. The 8-bit and 16-bit developers agree at
correlation ≥ 0.99998 on the same frames.

The developed frame is the SensorInfo active area (`left=84, top=19, 3504x2336`) aligned to the
CFA: origin rounded up and end rounded down to even, giving 3504x2334 at (84,20). `--full-frame 1`
keeps the masked border (used by the dcraw comparison). Preview caches (`sl-cache-v2`) and
sequence journals (`sl-seq-v2`) are versioned so nothing decoded with the defect is reused.

The frozen `engine/src/cr2_decode.c`, `raw_dev.c` and the camera alpha's `runtime/sl_cr2src.c`
are unchanged and still affected; see R-72.

## Sensor calibration

A `tools/sensor_calibration` profile (`profile.json`) can be selected in the Film tab. The
desktop passes `--cal-black` (the measured median for the sources' ISO, only when all sources
share one ISO with a measurement) and `--cal-defects` (the profile's provisional candidates).
The black level is applied by an exact linear re-reference of `[cal, white]` onto the engine's
`[black, white]`, so every consumer keeps the engine levels; defects are replaced by the mean
of their same-colour neighbours, skipping neighbours that are defects too. Calibration is part
of the proxy-cache name and the sequence-journal identity. The profile's limits
(`docs/SENSOR_CALIBRATION_30D.md`) apply: ISO 100/640/1600 only, provisional defect map, no
measured white level or colour matrix.

## Super-resolution backend (desktop, optional)

The desktop bridge can run the expensive super-resolution stages (stage-A splat,
back-projection and regularisation) on an optional Vulkan compute device. Frame
development, registration, noise estimation, sRGB encoding, the journal and the film
renderer stay where they were; no Vulkan type is linked into the embedded engine or the
frozen surface.

- `--sr-backend auto|cpu|vulkan` (default `auto`): `auto` asks for a device and falls
  back to the CPU with a reason; `cpu` is the reproducible reference; `vulkan` requests
  the GPU but still completes on the CPU if it is refused.
- `--sr-gpu N` (default `-1`): automatic choice prefers a discrete GPU, then an
  integrated one.
- `--vram-budget-mb N` (default 256): cap checked before every device allocation. An
  over-budget tile is refused with the projected and allowed sizes, and the run completes
  on the CPU.
- `gpu-probe` loads the runtime without creating a device and reports every physical
  device, its type, API/driver version, compute limits, device-local heap, supported
  state and the reason an unsupported device was excluded.

The `develop` JSON carries `sr_backend` with the requested and used backend, device
name/type, peak device allocation, heap, budget, staging traffic and any fallback
reason. A GPU tile failure records the backend's last error and finishes that run on the
CPU; the CPU image is byte-identical to a forced CPU run. Sequence journals do not carry
the backend in their identity, so an interrupted job can be resumed on either path.

Progress is reported per reconstruction tile inside each output band; Ctrl+C/SIGTERM
stops at a band or tile boundary and leaves finished bands journaled. Measured
full-resolution results (2 duplicated genuine 30D frames; no genuine burst exists in the
repository) are in
`engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md`. Residual host-only
risk: R-75.

## Not yet integrated

- **HDR fusion** (`engine/experimental/hdr`) is tested standalone (528 tests) but has no bridge
  path: it needs per-frame exposure ratios from EXIF, a registered random-access row source
  over the C0 frames and a tone-mapping stage ending in C2 sRGB (its own display curve is a
  2.2 gamma, not sRGB). Recorded under R-74.
- **Advanced film engine** (`engine/experimental/film/sl_fx`) renders 8-bit images and has no
  streaming form for the sequence path; the bridge keeps the engine film renderer. R-73.
- **16-bit film and fusion**: the 16-bit path has the LUT but no film or registered fusion. R-68.
