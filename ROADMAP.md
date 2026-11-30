# ROADMAP

Tags per `PROJECT_STATE.md`. `[ ]` = todo, `[~]` = in progress, `[x]` = done at the stated tag.

## Phase 0 — Platform feasibility & loader
- [x] Identify SoC/OS/ROM/ModelID/FIR format `[RE]`
- [x] Obtain + decrypt + dissect 30D 1.0.6 FIR `[RE]`
- [x] Map event-procedure table (206 procs) `[RE]`
- [x] Identify loader to adapt (40D cache_hack / ML 5Dc template) `[RE]`
- [x] Diagnostic payload (volatile FIR, LED + RAM probe, no persistent writes) `[EXEC]` (2026-11-30, scoped to diagnostic only)
- [x] Flasher load base pinned: `0x00800000` `[RE]`/`[HOST]`
- [ ] Pin 30D cache-patch site (`create_task_cmd_shell`) `[RE]`/`[EXEC]`
- [~] Resident runtime warm restart: executed twice, did not complete startup `[EXEC]` (failed; see VERIFICATION M2)

## Phase 1 — Live View feasibility
- [x] 20Da manual: FC1/FC2 5×/10× crop, 30 s, MF-only `[DOC]`
- [x] 20D≡20Da firmware byte-identical; LV engine present in 30D ROM `[RE]`
- [ ] Drive `SetLvFrameRateTime`/LV start on hardware; capture a frame to RAM `[EXEC]`
- [ ] Measure readout window (full-field vs crop), fps, thermal/time limit `[FEAT]`
- [ ] Decide: full-field composition preview possible? If not, document the exact limit.

## Phase 2 — Minimal extension runtime
- [~] Extension init, version check, diagnostics, input, LCD draw, CF I/O, config, shutdown `[SRC]`
- [ ] **Warm restart must end with the camera shooting normally** (acceptance gate; currently fails)
- [ ] Preserve normal camera operation when inactive `[FEAT]`

## Phase 3 — Film simulation engine (host-first, shared pipeline)
- [x] Pipeline: black level → WB → CCM → tone curve → sat/hue → grain → halation/bloom → push/pull `[SRC]`/`[HOST]`
- [x] 13 initial film-inspired profiles + CF-loadable custom profiles `[SRC]`
- [ ] Investigate riding Canon Picture Style / `FlavorLutParam` hardware `[RE]`
- [ ] In-camera render at full res `[FEAT]`; quality validation `[PHOTO]`

## Phase 4 — Real-time preview engine
- [x] Fixed-point + LUT path, shared color behaviour with full-res `[SRC]`/`[HOST]`
- [ ] Per-stage benchmark on hardware (fps, latency, dropped frames, memory) `[FEAT]`

## Phase 5 — Double / multiple exposure
- [x] Linear-light compositor: add / average / lighten / darken / weighted `[SRC]`/`[HOST]`
- [x] 2–9 exposures; tiled/streamed full-res path `[SRC]`
- [ ] Live composite preview over sensor frames `[FEAT]`; preserve CR2 `[FEAT]`

## Phase 6 — Low-light / extended ISO
- [x] Denoise: chroma/luma, FPN, banding, hot-pixel, edge-preserving, noise-as-grain `[SRC]`/`[HOST]`
- [x] Multi-frame merge (2/4/8/16), stationary + aligned modes `[SRC]`/`[HOST]`
- [ ] Sensor characterization from real 30D RAWs (read noise, FPN, banding, DR) `[PHOTO]`
- [ ] Confirm any extra analog AFE gain step `[FEAT]`

## Phase 7 — UI
- [x] Menu model + LCD layout + overlay spec (optical-era styling) `[SRC]`
- [ ] Render on the 30D LCD `[FEAT]`

## Phase 8 — Output
- [x] Host JPEG/TIFF/PPM writers; EXIF/metadata model (profile, effective ISO, ME) `[SRC]`/`[HOST]`
- [ ] In-camera encode via native path; CR2 preservation `[FEAT]`
- [ ] Optional DNG/TIFF on-camera (only if practical) `[FEAT]`

## Completion gate
Project is complete only when a real 30D demonstrates the §16 criteria — not when the host
modules compile. Live View is required *only if the verified hardware supports it*; otherwise
an independently reviewed limitation note stands in its place and all other objectives ship.
