# PHOTO_QUALITY_REVIEW — Silver Lantern film simulation integration

Status: independent host-side review (documentation only). No hardware deployment. No subagents.

## Scope and evidence boundary

- Reviewed workspace: `C:\Users\Ari\.t3\worktrees\silver-lantern\photography-engine-cc101d2fa3fe95b2` (branch `photography/engine`, HEAD `da3b9ba docs: audit RAW pipeline memory at 9584571`).
- Worktree had uncommitted local modifications during review (`engine/src/film.c`, `grain.c`, `jpeg.c`, `jpeg.h`, `profile_io.c`, `denoise.c`, `expo.h`, `cli.c`, `engine/tests/*`, and untracked `simulator.*`, `tile.*`, `lut3d.*`, `bench.c`, etc.). I did not modify or stage any photography-engine files.
- Generated reference JPEGs reviewed: `artifacts/reference_jpegs/*.jpg` (14 files; 13 film profiles + `none.jpg` baseline). Files are local artifacts (2026-11-30 22:22 local timestamps) and are **not** copied into Git by this review.
- Private photographic fixtures were not copied into Git. The report references generated outputs by filename and aggregate metrics only.

## Reproducibility

Commands run (PowerShell, read-only analysis):

```powershell
# inventory
Get-ChildItem "C:\Users\Ari\.t3\worktrees\silver-lantern\photography-engine-cc101d2fa3fe95b2\artifacts\reference_jpegs" | Select Name,Length
git -C "C:\Users\Ari\.t3\worktrees\silver-lantern\photography-engine-cc101d2fa3fe95b2" log --oneline -5
git -C "C:\Users\Ari\.t3\worktrees\silver-lantern\photography-engine-cc101d2fa3fe95b2" status --short

# quantitative analysis (Python 3.12.10, Pillow 13.0.0, numpy 2.5.5)
python <temp>/sl_photo_review.py  # per-file hashes, dims, channel stats, clipping, saturation, quant tables
python <temp>/sl_chk.py           # JPEG sampling/quant tables, 8/16-row boundary diff ratio
```

Independent decoders / tools used: Pillow (libjpeg) for decode/stats; ffmpeg present (`where.exe ffmpeg` resolved) but Pillow used as primary decoder. JPEG structure inspected via Pillow quantization/sampling metadata. No claim is made from a single decoder if ambiguous; where relevant I cite code evidence.

## Profile inventory (13 film profiles + baseline)

Profiles in `engine/profiles/*.film`:

| Profile | Type | Key params (from .film) |
|---|---|---|
| portra160 | color | contrast 0.92, shadow_lift 0.18, highlight_soft 0.70, sat 0.92, grain 0.10, halation 0.10 |
| portra400 | color | contrast 0.90, shadow_lift 0.22, highlight_soft 0.72, sat 0.95, grain 0.18, halation 0.14 |
| ektar100 | color | contrast 1.10, shadow_lift 0.06, highlight_soft 0.50, sat 1.22, grain 0.06, halation 0.08 |
| velvia50 | color | contrast 1.18, shadow_lift 0.04, highlight_soft 0.45, sat 1.35, grain 0.05 |
| provia100f | color | contrast 1.06, shadow_lift 0.08, highlight_soft 0.55, sat 1.12, grain 0.07 |
| superia400 | color | contrast 1.00, shadow_lift 0.14, highlight_soft 0.62, sat 1.10, hue_shift -0.01, grain 0.20, halation 0.10 |
| gold200 | color | contrast 0.98, shadow_lift 0.12, highlight_soft 0.60, sat 1.08, hue_shift 0.01, grain 0.16, halation 0.16 |
| ultramax400 | color | contrast 1.04, shadow_lift 0.10, highlight_soft 0.55, sat 1.14, grain 0.24, halation 0.18 |
| cinestill800t | color | WB bias 0.86/0.98/1.22, contrast 0.94, shadow_lift 0.20, highlight_soft 0.68, sat 1.00, grain 0.26, halation 0.42 |
| trix400 | B&W | is_bw 1, contrast 1.12, shadow_lift 0.14, highlight_soft 0.55, grain 0.30 |
| hp5plus | B&W | is_bw 1, contrast 1.04, shadow_lift 0.18, highlight_soft 0.60, grain 0.28 |
| tmax3200 | B&W | is_bw 1, contrast 1.05, shadow_lift 0.26, highlight_soft 0.62, push_pull 1.0, grain 0.48 |
| delta3200 | B&W | is_bw 1, contrast 1.02, shadow_lift 0.28, highlight_soft 0.64, push_pull 1.0, grain 0.52 |

All profiles self-describe as "inspired approximation (uncalibrated)". This review does **not** claim accurate reproduction of real film stocks.

## Quantitative image summary

| File | Dim | Bytes | Lum mean | Lum std | Sat mean | Clip any-low px | Clip any-high px | R/G/B clip255 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| none.jpg | 3596x2360 | 1190080 | 6.14 | 14.71 | 0.626 | 2476110 | 8476 | 5121/782/4918 |
| portra160.jpg | 3596x2360 | 2576683 | 16.47 | 21.59 | 0.657 | 2001348 | 1598 | 1353/0/327 |
| portra400.jpg | 3596x2360 | 2785913 | 17.93 | 22.43 | 0.668 | 2032462 | 1382 | 1211/0/202 |
| ektar100.jpg | 3596x2360 | 1695155 | 8.78 | 16.59 | 0.732 | 2467715 | 15468 | 10886/2113/8154 |
| velvia50.jpg | 3596x2360 | 1467546 | 6.90 | 15.14 | 0.757 | 2745037 | 18226 | 12563/2213/9840 |
| provia100f.jpg | 3596x2360 | 1866793 | 10.20 | 17.64 | 0.710 | 2336801 | 13498 | 9136/1947/7626 |
| superia400.jpg | 3596x2360 | 2309184 | 13.24 | 19.48 | 0.703 | 2245633 | 11209 | 5933/1729/5790 |
| gold200.jpg | 3596x2360 | 2218273 | 13.18 | 19.48 | 0.692 | 2209992 | 6597 | 5369/94/1742 |
| ultramax400.jpg | 3596x2360 | 2007308 | 11.38 | 18.30 | 0.710 | 2237859 | 13310 | 9661/1876/7012 |
| cinestill800t.jpg | 3596x2360 | 2630288 | 16.04 | 21.21 | 0.695 | 2091046 | 2047 | 979/1/1139 |
| trix400.jpg | 3596x2360 | 1757645 | 13.06 | 20.32 | 0.000 | 865508 | 3585 | 3585/3585/3585 |
| hp5plus.jpg | 3596x2360 | 1990849 | 15.88 | 21.68 | 0.000 | 745692 | 3155 | 3155/3155/3155 |
| tmax3200.jpg | 3596x2360 | 2748827 | 27.81 | 28.55 | 0.000 | 561957 | 8254 | 8254/8254/8254 |
| delta3200.jpg | 3596x2360 | 2829817 | 29.30 | 29.17 | 0.000 | 562941 | 7727 | 7727/7727/7727 |

Observations:
- All outputs are 3596x2360, 3-channel JPEG, Pillow quant tables present (2 tables). B&W outputs have sat mean 0.000 and identical R/G/B stats, confirming B&W desaturation path.
- CineStill 800T shows expected blue-channel bias in means (B mean 24.8 vs R 19.7/G 14.1), consistent with WB/CCM/tone params but **not** calibration evidence.
- Push/pull profiles (TMax3200, Delta3200, push_pull 1.0) have highest luminance means, consistent with +1 stop gain before tone curve.
- Clip counts are reported as pixel counts (any channel at 0/255). High clip-any-low counts reflect dark source content; they are not by themselves a film-sim defect.

## Findings (severity-ranked)

### F1 — High: Streaming RAW->JPEG film path omits spatial grain/halation/bloom

**Evidence.** `engine/src/jpeg.c:474-495` applies film in the rawjpeg streaming callback via `jpeg_dev_apply_film`, which calls only `sl_film_pixel()` per pixel. It does not call `sl_grain_halation()` or `sl_grain_apply()`. `engine/src/film.c:114-129` shows the full image path: `sl_film_render_image()` applies per-pixel `sl_film_pixel()`, converts to sRGB8, then runs `sl_grain_halation(img, f->p)` and `sl_grain_apply(img, f->p, seed)`. `engine/src/film.h:9-10` documents grain/halation/bloom as a separate spatial pass.

**Impact.** The `sl rawjpeg <profile> <in.cr2> <out.jpg>` path (used by `cli.c:92-107`, via `sl_raw_develop_to_jpeg*`) silently drops grain, halation, and bloom for all profiles that configure them. 10/13 profiles configure nonzero grain; several configure halation/bloom. Generated reference JPEGs from this path do not represent the full profile intent.

**Repro.** Code inspection: `jpeg.c:488-494`, `film.c:126-128`. Compare profile params (`grain_intensity`, `halation_intensity`) against rawjpeg output behavior.

**Recommendation.** Either (a) implement a bounded-memory spatial pass compatible with streaming (row buffer with halo radius), or (b) explicitly document that rawjpeg streaming omits spatial effects and provide a non-streaming/full-image path for final renders; add a test asserting spatial effects are present when configured.

### F2 — High: Demosaic tile-boundary discontinuity in streaming RAW development

**Evidence.** `engine/src/raw_dev.c:221-243` flushes a tile buffer and demosaics each row with `demosaic_row(st->tile_buf, st->width, st->tile_rows, t, row, ...)`. `demosaic_row` clamps above/below neighbors to the tile buffer (`above_idx = row_in_tile>0 ? row_in_tile-1 : 0`, `below_idx = row_in_tile < tile_h-1 ? row_in_tile+1 : tile_h-1`, lines 48-49). For interior tile boundaries, this omits the true adjacent row from the previous/next tile, producing incorrect demosaic interpolation at tile edges. Default tile height is 8 (`sl_raw_dev_defaults` sets `tile_h=8`, line 198; develop_impl uses it).

Quantitative boundary signal on `none.jpg` (luma, mean abs row diff):

| Boundary | Mean abs row diff | Non-boundary mean | Ratio |
|---|---:|---:|---:|
| every 8 rows | 2.719 | 1.561 | 1.742 |
| every 16 rows | 2.684 | 1.640 | 1.636 |

**Impact.** Numerical correctness issue in RAW development; can create subtle horizontal seams at tile boundaries, especially visible in smooth gradients/sky. Severity is High for correctness, but visual severity depends on content.

**Repro.** Run the boundary-diff snippet in Reproducibility; inspect `raw_dev.c:48-49,221-243`; construct a synthetic gradient RAW and compare tile_h=8 vs full-frame demosaic.

**Recommendation.** Keep a 1-row apron above/below each tile (or retain previous/next row) when demosaicing interior boundaries. Add a regression test that compares tiled demosaic to full-buffer demosaic on a synthetic Bayer pattern and asserts max abs diff == 0 (or documents expected tolerance).

### F3 — Medium: RAW metadata WB and profile WB are applied in separate stages with an sRGB round-trip

**Evidence.** RAW development (`raw_dev.c:188-197, 230-232`) applies metadata-derived WB and an identity CCM during demosaic and emits sRGB8. The film stage (`film.c:88-112`) converts sRGB8 to linear, subtracts black level, applies profile WB, applies profile CCM, push/pull, tone, saturation/hue. This means camera metadata WB and profile WB both affect the image, and there is an sRGB8 encode/decode between demosaic and film.

**Impact.** Not necessarily a defect - profile WB is described as bias (`film.h:27-28`) - but the ordering means profile "WB bias" operates after camera WB and after an 8-bit sRGB quantization. It also means the film stage sees camera-WB'd sRGB, not scene-linear RAW. Color transformation ordering should be documented explicitly for calibration work.

**Repro.** Trace `develop_impl`/`demosaic_row` in `raw_dev.c` and `sl_film_pixel` in `film.c`.

**Recommendation.** Document the intended contract: is profile WB a bias over camera WB, or a replacement? If bias, keep but document the sRGB round-trip. If replacement, consider applying profile WB in linear RAW before sRGB encode, or pass WB through the pipeline.

### F4 — Medium: JPEG encoder is fixed 4:2:0 baseline with no metadata; quantization is quality-scaled

**Evidence.** `jpeg.c:306-328` writes SOF0 with Y 0x22 (H2V2) and Cb/Cr 0x11, baseline DCT. Quality scaling: `scale = quality < 50 ? 5000/quality : 200 - quality*2` (line 271). For q=90, scale=20, so luma quant[0]=16*20/100=3, matching observed table. `sl_jpeg_meta_t` is accepted but unused (`jpeg_begin_common` does `(void)meta;`, line 257/332).

**Impact.** 4:2:0 subsampling can introduce chroma edge artifacts/blocking, especially on saturated fine detail. Unused metadata means generated JPEGs lack capture/profile provenance in-file. Not incorrect, but limits quality and traceability.

**Repro.** Inspect `jpeg.c:271-328`; read quant tables from output (`q0[0]=3, q1[0]=3` for q=90).

**Recommendation.** Consider 4:4:4 option for high-quality archival/export; wire metadata into JFIF/Exif/COM marker; add encode/decode round-trip tests at multiple qualities.

### F5 — Medium: `sl_raw_demosaic` full-image API has suspicious tile/row indexing

**Evidence.** `raw_dev.c:122-129` loops `y += tile_h`, then `t` over tile rows, calling `demosaic_row(raw + (size_t)(y+t)*w, w, th, t, y+t, w, h, ..., img->data + (size_t)(y+t)*w*3)`. `demosaic_row` computes `row_curr = tile + (size_t)row_in_tile * width`, so passing tile base as `raw + (y+t)*w` with row_in_tile=`t` yields `raw + (y+2*t)*w`. This appears inconsistent with the contiguous-tile-buffer contract used by the streaming path.

**Impact.** If used, this API may read wrong rows / produce incorrect demosaic. I did not execute it; this is a code-reading finding. The rawjpeg path uses `sl_raw_develop_stream`, not `sl_raw_demosaic`.

**Repro.** Code inspection of `raw_dev.c:122-129` and `demosaic_row:48-55`. Add a unit test comparing `sl_raw_demosaic` output to expected Bayer demosaic.

**Recommendation.** Add unit test; fix tile base to `raw + y*w` with row_in_tile `t`, or remove/rename misleading tile args.

### F6 — Low: `jpeg_dev_row_cb` casts away const and mutates callback buffer

**Evidence.** `jpeg.c:488-495`: callback receives `const unsigned char *rgb_in`, casts to `unsigned char *`, applies film in place. Safe in current usage because `flush_tile` passes a malloc'd buffer, but violates the callback type contract.

**Recommendation.** Either change callback signature to allow mutation or copy before modifying.

### F7 — Low: Regression coverage gaps for film integration

**Evidence.** `engine/tests/RESULTS.md` reports "== 86 passed, 0 failed (91 with SL_TEST_CR2) ==" covering fixed-point, sRGB/linear round-trip, compositing invariants, tone curve monotonicity, profile parsing, hot-pixel, PPM round-trip. No visible golden/reference tests for the 13 film profiles, no rawjpeg integration test, no tile-boundary demosaic equality test, no grain/halation presence test in streaming path, no JPEG artifact/quality test.

**Recommendation.** Add golden-image/hash tests for each profile on a fixed synthetic/fixture input (fixture kept outside Git or generated deterministically). Add demosaic tile-boundary regression. Add test that grain/halation profiles produce expected spatial delta when spatial pass is enabled.

## Evaluation by requested area

| Area | Assessment | Severity | Notes |
|---|---|---|---|
| Color transformation ordering | **Needs documentation / minor risk** | Medium | RAW dev: metadata WB + identity CCM -> sRGB8. Film: sRGB8->linear -> black level -> profile WB -> profile CCM -> push/pull -> tone LUT -> sat/hue. Two WB/CCM stages separated by sRGB round-trip (F3). |
| White balance behavior | **Functionally present, ordering caveat** | Medium | Profile WB is applied as bias in film_pixel; metadata WB applied in demosaic. CineStill 800T shows strong blue bias as configured. No calibration evidence. |
| Highlight and shadow clipping | **Measured, content-dependent** | Low | Clip-any-high/low counts reported; B&W push profiles have higher highlight clip255 counts. Tone curve has soft shoulder controlled by highlight_soft and shadow_lift. No catastrophic clipping bug observed. |
| Tone curves and saturation | **Plausible / uncalibrated** | Low | Tone LUT is monotonic by construction (contrast/pivot/shoulder), per-channel in linear domain. B&W profiles correctly zero saturation. Color sat means vary by profile as expected. Not calibrated to film stocks. |
| Grain and halation behavior | **Missing in rawjpeg streaming path** | High | Grain/halation/bloom implemented in `sl_grain_*` and `sl_film_render_image`, but rawjpeg integration skips them (F1). |
| JPEG encoding artifacts | **Expected baseline 4:2:0** | Medium | 4:2:0 baseline JPEG, q=90 IJG-like quant tables, 16-row MCU banding. No abnormal encoder corruption observed. Chroma subsampling is an expected artifact source. |
| Tile-boundary discontinuities | **Demosaic seam signal detected** | High | 8-row boundary diff ratio 1.74x in none.jpg; code evidence in raw_dev tile flush/demosaic clamping (F2). JPEG 16-row banding is normal encoder structure. |
| Deterministic output where expected | **Likely deterministic in rawjpeg path** | Info | No RNG in rawjpeg/film_pixel/JPEG path; grain hash is deterministic but not used by rawjpeg. Same inputs/code should produce same bytes; not re-run here because CR2 fixture is not in-repo. |
| Memory consumption and regression coverage | **Partial evidence** | Medium | Streaming design is bounded (16-row JPEG band, tile_h raw buffer). `sl_raw_peak_memory`/`sl_jpeg_peak_memory` exist but not captured in this run. 86 host tests pass per RESULTS.md; film-integration coverage gaps remain (F7). |

## Prioritized improvements

1. **[P0/High] Fix or explicitly gate spatial effects in rawjpeg path.** Add grain/halation/bloom support to streaming develop or make omission explicit and tested. This is the biggest functional gap between profile definition and rawjpeg output.
2. **[P0/High] Fix demosaic tile-boundary neighbor handling.** Add row apron / cross-tile neighbor access in `raw_dev.c`; add tile-vs-full demosaic equality regression.
3. **[P1/Medium] Document and test color pipeline contract.** Specify metadata WB vs profile WB semantics, sRGB round-trip, and stage ordering. Add tests for expected ordering.
4. **[P1/Medium] Add film-integration golden/regression tests.** Deterministic fixtures, per-profile hashes/SSIM tolerances, grain/halation presence checks, JPEG round-trip checks.
5. **[P1/Medium] Add optional 4:4:4 / metadata-aware JPEG output.** Keep 4:2:0 for bounded/fast path; provide higher-quality export option.
6. **[P2/Low] Fix `sl_raw_demosaic` tile indexing or cover with tests.** Prevent future misuse.
7. **[P2/Low] Resolve const-correctness in JPEG film callback.** Minor API hygiene.

## Limitations

- No real EOS 30D hardware execution; all findings are [HOST]/code-reading/quantitative image analysis.
- No private CR2 fixture was copied into Git. Determinism was not re-verified by regenerating outputs in this report run.
- Profile quality assessment is numerical/structural, not subjective photographic calibration. "Inspired approximation (uncalibrated)" remains the correct label.
- I did not build/run the photography-engine tests in this review; RESULTS.md is cited as existing evidence.
