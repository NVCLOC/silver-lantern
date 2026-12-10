# Silver Lantern engine (host + camera shared C)

Portable C image engine shared between the EOS 30D runtime and offline development. Same
sources compile for the host (tested here) and for ARM/DIGIC II (armv5te soft-float). Per-
pixel work is integer/Q16-fixed-point + LUTs; floating point is confined to one-time profile
setup. This is the finished, host-verifiable core — it is **not** evidence of camera
behaviour (see `../VERIFICATION.md`).

## Layout
- `src/fixed.h` — Q16.16 fixed point + LUT lookup.
- `src/color.[ch]` — sRGB↔linear LUTs, the linear-light gate, WB, CCM, luma.
- `src/film.[ch]` — profile model + shared tone/color pipeline; bounded streaming renderer
  (per-pixel -> halation -> bloom -> grain) for the runtime and RAW path (Phase 3/4).
- `src/grain.[ch]` — grain, halation, bloom (spatial pass).
- `src/expo.[ch]` — multiple-exposure compositor + multi-frame merge (Phase 5/6), linear light.
- `src/denoise.[ch]` — hot-pixel, chroma/luma NR, edge-preserving (Phase 6).
- `src/profile_io.[ch]` — CF-loadable `.film` text profiles (no runtime FPU needed).
- `src/image.[ch]` — host PPM I/O (camera replaces with Canon FIO_*/YUV buffers).
- `src/preview.[ch]`, `src/simulator.[ch]`, `src/lv_film.[ch]` — preview/LiveView paths.
- `src/tile.[ch]`, `src/align.[ch]`, `src/calib.[ch]`, `src/lut3d.[ch]` — tiling, frame
  alignment, calibration, 3D LUTs.
- `src/cr2_meta.[ch]`, `src/lj92.[ch]`, `src/cr2_decode.[ch]`, `src/raw_dev.[ch]` — CR2 metadata,
  lossless-JPEG decode, RAW develop (`cr2_decode`/`raw_dev` are host-only).
- `src/jpeg.[ch]`, `src/film_jpeg.[ch]` — bounded streaming JPEG encoder + film adapter.
- `src/config*.[ch]`, `src/platform*.[ch]` — settings model/persistence and platform shims.
- `experimental/sln/` — experimental host `.SLN` lossless multi-exposure container
  (complete CR2 bytes + capture metadata, per-exposure checksums, indexed extraction,
  incomplete-container recovery). Not part of the camera runtime.
- `profiles/*.film` — 13 film-inspired profiles (uncalibrated approximations).
- `cli.c` — host driver (`sl film|expo|merge`); `sim_cli.c` — `slsim`; `bench.c` — `bench`.
- `tests/*.c` — assert-based test suites run by `make test` (counts are printed per run).

## Build / test
```
make test     # build + run the suite (needs cc + libm)
make          # build the `sl` CLI, the test runner and `slsim`
make bench    # build the host benchmark
make cross    # compile every engine source for ARM (armv5te soft-float)
```

## Experimental
`experimental/scratch/` is a host-only storage-backed tile cache with resumable jobs for
working sets larger than RAM. It is not part of the alpha and not built by the targets
above; see its `README.md`. `make -C experimental/scratch test`.

## CLI
```
sl film  profiles/velvia50.film in.ppm out.ppm [--denoise]
sl expo  add|avg|lighten|darken|weighted  out.ppm  a.ppm b.ppm [...up to 9]
sl merge out.ppm frame1.ppm frame2.ppm [...up to 16]   # multi-frame noise reduction
```

## The one invariant that matters
Exposure stacking, multi-frame averaging, and resampling happen in **linear light**, never on
gamma-encoded 8-bit values. `sl expo add` of two mid-grey frames yields ~1 stop up, not a
clipped 255; `sl merge` of 16 noisy frames cuts noise variance ~16× (both asserted in the
test suite). This is the difference between physically meaningful compositing and the naive
"add JPEG values" the mission explicitly forbids.

## Sample outputs
`../docs/samples/contact_sheet.png` — one synthetic scene through several profiles and the
three multiple-exposure modes. Regenerate with `tests/gen_samples.sh`. See
`../docs/FILM_ENGINE.md`.

## Profiles are approximations
The 13 stocks are **independently developed, uncalibrated** looks. No claim of exact film
reproduction is made; calibration against real film scans + 30D RAW is future `[PHOTO]` work.
