# Silver Lantern development roadmap

## Active roadmap (2026-12-07)

The old scored milestone inventory below remains a historical snapshot; its percentages are not a current progress estimate. This table tracks the current hardware and integration milestones without double-counting offline implementations.

| Milestone | State | Evidence / acceptance still required |
| --- | --- | --- |
| Q1-Q2 CF boot configuration | DONE on development body | [Physical record](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md); interrupted-write recovery unverified |
| Q3-Q4 normal startup and residency | DONE on development body | Stock shooting, playback, shutdown and card-less startup observed |
| Q5c status panel | DONE on development body | Native IDLE wake/JUMP |
| Q6b interactive menu | DONE on development body | Four tabs; dial/SET in Canon MENU context; IDLE editing restricted on that build. JUMP full control through Canon's Menu is `[EMU]` (2026-12-07, R-100) |
| Q7c staged CR2 development | DONE on development body | The operator completed a full JPEG and VIEW LAST. Broader capture/card qualification remains open |
| Q8.4 Develop Lab and settings | DONE offline | Native indexed color, 65³ cube, and fast/full JPEG exports. Physical timing, LCD, and playback tests remain open |
| Q7 support: portable RAW | DONE offline on orchestrator | [Three-file re-freeze](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md); hardware integration not established |
| Q7 support: offline GUI and CF policy | DONE scoped host | [Orchestrator](https://github.com/NVCLOC/silver-lantern/commit/a57eda5), [CF policy](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md); target backend unavailable |
| Camera settings and film recipes | OPEN | Q8.4 settings drive the staged developer. Recoverable settings persistence and on-camera validation remain open |
| Camera multi-exposure, SLN, low light, HDR and Fusion | OPEN | Measured per-mode resource and photographic acceptance; 8-exposure develop cap and SLN export above 8 remain target policy |
| Desktop consolidated source | DONE scoped source | [Pipeline](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/DESKTOP_PIPELINE.md); verify combined HDR, Vulkan, library/batch, cancellation and high-precision paths |
| Desktop real burst / bracket validation | OPEN | Matched captures, detail gain, motion and calibration evidence |
| Live View | RESEARCH ONLY | Genuine sensor feed and verified operating conditions |
| Formal FIR/autoload release | WITHHELD | Review of all release criteria; no routine deployment claim |

Current evidence is indexed in [VERIFICATION.md](VERIFICATION.md) and described in [FEATURES.md](FEATURES.md).


---


**Status snapshot: 2026-12-01 (Central time), master consolidation integration.** This document is based on reported commits and host test results on `integration/master-consolidation`, not a fresh camera validation. Reconcile with current branches before publishing. A completed offline milestone does not imply a working camera feature. Consolidation integrated platform research, GUI/span backend, config backend, bounded RAW/LJ92 corrections, JPEG reliability, film adapter and streaming spatial film effects; see `PROJECT_STATE.md` and `VERIFICATION.md` for evidence and tracked unresolved work.

## Status and scoring

- **DONE:** the stated acceptance condition has been reported met.
- **OPEN:** work is underway, partially implemented, or awaiting verification.
- **BLOCKED:** a prerequisite or safety gate is unresolved.
- **PLANNED:** the stated acceptance condition has not yet been met.

**2026-12-04, Q8.2 / Q8.3 Develop Lab:** the last-played photo resolves to
a single 30D CR2 for stock and Glitch previews. Both develop routes write an
Exif 4:2:2 file in DCIM under a free number below the source or folder high
number. Physical playback discovery, return to the selected photo, and capture
numbering are open, as are direct entry inside PLAY and live-tilt playback.
See the [30D qualification sequence](docs/Q83_DEVELOP_LAB_30D.md).
Q8.3c (offline) replaced the preview's 4×4 ordered dither with error diffusion
(`013af76`); on 2026-12-07 (`platform/camera-six-tile`, `[SRC]` `[EMU]`) the
camera module moved to the six-tile Home screen from `docs/GUI_DESIGN_SPEC.md`
and removed all preview dithering by the owner's choice (R-96; physical check open).

Progress counts DONE milestones only. Each row has one vote; OPEN, BLOCKED and PLANNED count as zero. This measures milestone coverage, not effort, release readiness, time remaining or probability of success. Category totals do not overlap. Evidence: `[DOC]` documentation; `[RE]` firmware analysis; `[SRC]` compilation/source; `[HOST]` host test; `[EMU]` emulator; `[EXEC]` physical execution; `[FEAT]` physical feature; `[PHOTO]` photographic validation. Evidence tags describe the claimed scope, not independent verification by the author of this snapshot.

## Platform (P)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| P01 | Volatile custom code executes on the 30D | DONE | [EXEC] LED diagnostic |
| P02 | Static and runtime-generated LCD text displayed | DONE | [FEAT] verified text baseline |
| P03 | Rear Quick Control Dial and SET recognized in updater | DONE | [FEAT] `605f32a`, correction `627faba` |
| P04 | Task-context redraw demonstrated during ordinary observed input | DONE | [FEAT] one run without reported freeze; not a soak |
| P05 | Previous runtime-transition failures classified offline | DONE | [RE][EMU] `501a929` |
| P06 | Sustained input soak and valid stack watermark on hardware | OPEN | P03/P04; corrected diagnostic only offline |
| P07 | Clean updater exit through Canon's normal lifecycle demonstrated | OPEN | The bootloader fact probe shut down with the normal power switch and stock 1.0.6 saved a photo [EXEC]. The full updater shutdown lifecycle remains untraced. |
| P08 | Independently accessible recovery after an unbootable main image established | BLOCKED | The fact probe confirmed ROM readability and found the three autoload strings [EXEC]. Bootloader update-mode entry (B-R1), MPU acknowledgement (B-R2) and per-camera backup (B-R3) remain open. See `VERIFICATION.md`. *2026-12-02:* B-R1 closed `[RE]` `[EMU]` from the 30D's own bootloader (`docs/BOOTLOADER_ASSESSMENT_30D.md`): an armed marker enters update mode, which loads the highest-named valid FIR. An image that installs but does not boot has no trigger back (B-R5). Still open: B-R2, B-R3 (sector 0 via D-FLAGS; sector 1 and the stores). *2026-12-02 review:* a power loss inside the launch's sector-0 erase can reach a RAM-exec state that bypasses update mode and has no Canon recovery (R-62, raised to 🟥). |
| P09 | Supported normal-runtime integration architecture established | BLOCKED | No-go recorded 2026-12-01 (`docs/NORMAL_BOOT_FEASIBILITY.md`, `tools/lifecycle_check.py`): bootflag route recovers only on unverified edges; modified main image has a dead end at any evidence level; needs P08. The startup lifecycle is `[EMU]`-validated against Canon's real 1.0.6 code (`docs/NORMAL_STARTUP_ALPHA.md`, `tools/startup_lifecycle_emu.py`), and the route-B artifact now exists offline (`payload/autoload/`, `tools/autoload_card.py`: 6 load bases, card 32 checks, 14/14 mutations, gate 7/7), but the 30D loader is still absent and the gate is `deployable: false` (`docs/AUTOLOAD_PATH.md`) *2026-12-02:* route B's loader is now the 30D's own code `[RE]` `[EMU]`: markers, load base, entry, flag polarity, handoff state, no MPU session (`docs/BOOTLOADER_ASSESSMENT_30D.md` §7). Still not supported: no `[EXEC]` card path, which needs the M4 flag write unless D-FLAGS finds the flag set. *2026-12-02 review (`docs/DFLAGS_REVIEW_30D.md`):* the zero-write D-FLAGS-0 decides the flag first. The runtime's entry state diverges from Canon's cold path (R-63: no PU, cache or TCM for Canon's session) and must be decided before the first card-path `[EXEC]`. *2026-12-02 reassessment (`docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md`):* the bootflag enable is acceptable in principle as the sole persistent change. R-63 is reconciled offline (`ce81516a…`). R-62 is confined to enabling. The order is M1, D-FLAGS-0, repair image, then the enabler only with explicit authorization, then a passthrough `[EXEC]`. Still BLOCKED until route-B `[EXEC]`. *2026-12-02 (`docs/Q1_DFLAGS0_READINESS_30D.md`):* the zero-write D-FLAGS-0 diagnostic (Q1) has its M1 review: GO, run by the user from the operator sheet (residual R-79). Its result decides whether Q2 (M4) is needed. *2026-12-02 (`docs/Q2_BOOTFLAG_ENABLER_30D.md`, `docs/QUALIFICATION_PACKAGE_30D.md`):* the Q2 enabler FIR is built and verified offline (EN1–EN8, 17/17 controls; every tear class has a run exit except R-62's own), with the new erase-free `disarm_marker` recovery image (RP6). Q2 is GO, conditional on Q1 showing a stock boot. Q3 and Q4 have M1 reviews and pinned cards (GO in sequence). Still BLOCKED until route-B `[EXEC]`. |
| P10 | Normal photography with Silver Lantern resident demonstrated | BLOCKED | P09; the startup and autoload policies are `[EMU]` only and no loader exists |
| P11 | Automatic startup and stock fallback demonstrated | BLOCKED | P08/P09; no bootflag change assumed; card-removal fallback is sibling-only and observable only after a flag write (M4). The cold-start replay is `[EMU]`-validated at six load bases but nothing loads it at normal power-on (`docs/AUTOLOAD_PATH.md`) *2026-12-02:* the card-removal fallback is now Canon's bootloader code `[EMU]` (BL3), no longer sibling-only. It is still observable only after a flag write (M4). |
| P12 | Camera resource and scheduling budget measured | PLANNED | P09/P10 |
| P13 | Normal-operation key map traced, classified and emulated | DONE | [RE][EMU] `docs/NORMAL_INPUT_30D.md`; MENU/INFO/PLAY/SET named from Canon's own map; other labels open (R-34) |

## Interface (U)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| U01 | Portable text menu and logical input state machine tested | DONE | [HOST] existing three-entry prototype |
| U02 | Original six-tile design and navigation requirements recorded | DONE | [DOC] design concept in README; not implemented |
| U03 | Six-tile graphical simulator implemented and tested | PLANNED | U01/U02 |
| U04 | Camera graphics backend and palette/format validated | PARTIAL (offline) | `[SRC]`/`[HOST]` callback-side display adapter maps the canonical GUI through the live palette and window, with per-row ownership and capture gates (`docs/GUI_DISPLAY_30D.md`); the real palette values, callback installation and blit cost are unmeasured (R-26/R-27) |
| U05 | Reopenable menu coexists with shooting and playback | BLOCKED | P10/U04; host-only display/input arbitration emulated (`docs/GUI_COEXISTENCE.md`); startup policy `[EMU]` only; no camera claim |
| U06 | Functional settings editor and capability-gated controls | PLANNED | U03; storage S03 for persistence |
| U07 | Physical shortcut mapping and ergonomic validation | PLANNED | U05; page/arrow button identity unverified |

## Storage and reliability (S)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| S01 | Historical FIR inventory and release assets hash-verified | DONE | Reported 12/12 on `dev-prerelease` |
| S02 | Updater vs normal storage evidence and limitations documented | DONE | [DOC][RE] `593c2ce` |
| S03 | Portable versioned settings and interrupted-save recovery tested | DONE (host) | Dual-slot CRC/sequence checks in `test_runtime` and `test_cf`, plus real-file interruption and grant refusal tests in the [standalone CF policy](docs/CF_STORAGE_POLICY_30D.md). Camera storage stays withheld. |
| S04 | Recovery requirements and failure scenarios documented | DONE | [DOC] `74e0b46`; conclusions require review |
| S05 | Supported read-only photograph access on camera demonstrated | BLOCKED | S02/P09; updater filesystem not established. Offline normal-operation file adapter and capture arbiter exist (`docs/PLATFORM_ADAPTER_CF.md`, `[HOST]`), but no SL context runs beside the main firmware (R-23, R-29, R-30) |
| S06 | Safe separate output file creation and original preservation demonstrated | BLOCKED | S05 |
| S07 | Routine CF application update and invalid-file fallback demonstrated | BLOCKED | P11/S03 |
| S08 | Recovery and power-loss behavior independently validated within approved scope | BLOCKED | P08; no destructive hardware tests implied |

## RAW development (R)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| R01 | CR2 metadata parsing and lossless JPEG decoding | DONE | [HOST][SRC] |
| R02 | RAW reconstruction and Canon slice handling implemented | DONE | [HOST][SRC] `a9de167` |
| R03 | Genuine 12-bit EOS 30D fixture validated against reference decoder | DONE | [HOST] `4d16ec8`, reported exact match |
| R04 | Row/tile output without full decoded RAW array | DONE | [HOST][SRC] `4d16ec8`; compressed input still buffered |
| R05 | Black-level, demosaic, WB and CCM development pipeline | DONE | [HOST][SRC] `9584571`; smoke tests, not color calibration |
| R06 | Streaming baseline JPEG encoder and independent decode validation | DONE | [HOST][SRC] `c9d35b2` |
| R07 | Entire pipeline memory accounting and strict bounded input/output | OPEN | Memory audit `da3b9ba`; eliminate full compressed segment and duplicated buffers. 2026-12-01: planar 4:2:0 JPEG band (`27*mcu_w`) and 1 KB encoder output replace the `48*width` RGB band, output byte-identical. Consolidated measurement at `6728c57` (`9fed738` + streaming NR): a 3596-wide 30D CR2 job needs 305,496 B of arenas on host and 303,416 B under qemu-arm (9,664 B session + job), so the 147,584 B NR workspace now dominates and the 64 KB arena target cannot hold a full-width job. Bounded accounting remains OPEN. |
| R08 | Reference RAW-to-JPEG end-to-end integration, regression reconciliation | OPEN | R05/R06; reported test counts 109 vs 108 |
| R09 | Sensor crop, CFA phase, white level, color and tile-boundary accuracy | PLANNED | R03/R05/R08 |
| R10 | DIGIC II memory and throughput acceptance | BLOCKED | R07/R09/P12 |

## Film and recipes (F)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| F01 | 13 original film-inspired profiles and portable transformations | DONE | [HOST] existing engine |
| F02 | Profile parser and portable preview processing | DONE | [HOST] existing engine |
| F03 | All 13 profiles integrated into streaming RAW-to-JPEG | OPEN | R08; next implementation assignment |
| F04 | Same-source comparison sheet and color-quality review | PLANNED | F03/R09 |
| F05 | Recipe editing and expanded, license-reviewed library | PLANNED | F03/U06 |
| F06 | On-camera film development and photographic acceptance | BLOCKED | F04/R10/S06/P10 |

## Multiple exposure (E)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| E01 | Portable linear-light multi-exposure compositing | DONE | [HOST] reported existing modes |
| E02 | Tiled/streamed compositing foundations | DONE | [HOST] reported implementation |
| E03 | Genuine RAW sequence integration and motion/edge validation | PLANNED | R07/R09 |
| E04 | On-camera multi-exposure selection and output | BLOCKED | E03/S06/P10 |

## Low light (N)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| N01 | Portable denoise, banding and hot-pixel correction foundations | DONE | [HOST] reported existing engine |
| N01a | Streaming NR (luma, chroma, hot pixel) in the unified runtime, driven by the Low Light settings | DONE | [HOST]/[EMU]; `VERIFICATION.md` "Streaming NR and hot-pixel" |
| N02 | Portable multi-frame merge foundations | DONE | [HOST] existing stationary/aligned modes; quality not established |
| N03 | Real 30D sensor/noise characterization and quality benchmarks | PLANNED | R09 |
| N04 | On-camera low-light output and performance validated | BLOCKED | N03/R10/S06/P10 |

## Fusion (X)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| X01 | Subpixel alignment and motion-aware rejection benchmarked | PARTIAL (offline) | `[HOST]` known transforms on two developed 30D fixtures and controlled motion tests. Matched burst and camera measurements remain open. |
| X02 | Native-resolution multi-frame noise reduction validated | PARTIAL (offline) | `[HOST]` registered denoise gained 5.72 and 4.34 dB on genuine CR2 content with controlled warps and noise. |
| X03 | 12 MP reconstruction with measured detail and artifact tests | PARTIAL (offline) | `[HOST]` 5394x3540 output from repeated genuine CR2 entries at 1.5x. Known-reference detail tests use simulated sampling. |
| X04 | Experimental 24 MP reconstruction evaluated against reference | PARTIAL (offline) | `[HOST]` desktop-only 3x precursor on a 480x360 reference (+0.52 dB, sampling-limited); not 24 MP |
| X05 | On-camera acquisition and resource budget validated | BLOCKED | P10/P12/R10; stock burst first |
| X06 | On-camera Fusion workflow and output validated | BLOCKED | X03/X05/S06 |

## Live View (L)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| L01 | Existing evidence of Live View-related ROM routines documented | DONE | [RE] reported research; not an operational feed |
| L02 | Feasibility, hardware limits and manufacturer-supported operating conditions reviewed | OPEN | L01/P09. [Virtual 30D](docs/EMULATOR_30D.md) covers cleaning and synthetic readout [EMU]. Physical sensor power, timing and exit remain open. |
| L03 | Real sensor preview demonstrated within validated operating constraints | BLOCKED | L02/P10 |
| L04 | Preview controls and capability-gated shortcut integrated | BLOCKED | L03/U05/U07 |
| L05 | Stable photographic preview and exit verified | BLOCKED | L03/L04 |

## Dependency tree

```mermaid
flowchart TD
  P[Platform evidence P01-P05] --> D[Stack and lifecycle P06-P07]
  P --> G[Recovery gate P08]
  G --> I[Normal runtime P09-P12]
  D --> I
  U[Portable UI U01-U03] --> C[Camera UI U04-U07]
  I --> C
  S[Storage evidence S01-S04] --> T[Camera storage S05-S08]
  I --> T
  R[RAW and JPEG R01-R06] --> B[Bounded pipeline R07-R10]
  R --> F[Film profiles F01-F05]
  B --> A[Usable photographic alpha]
  C --> A
  T --> A
  F --> A
  A --> E[Multiple exposure and low light]
  E --> X[Fusion 12 MP and experimental 24 MP]
  I --> L[Live View feasibility and validation]
```

Recovery-gated normal integration is one path, not a claim that modified firmware is feasible. The independent desktop engine can advance regardless of the camera platform outcome.

## Release gates

| Release | Acceptance |
|---|---|
| Engineering preview (current) | Historical artifacts, source, evidence and offline tests archived; not a consumer installation release. One integrated offline alpha executable of the embedded application with gates A0–A7 (`docs/EMBEDDED_ARCHITECTURE.md`, `docs/ARM_ALPHA.md`: PASS, host + qemu-arm, 82 checks, 19/19 controls, no camera claim). |
| FIR alpha v0.1.0-alpha (current) | Offline pipeline verifies the stock container, compatibility, artifact integrity and reproducibility; publication requires a `DEPLOYABLE` verdict, i.e. an evidenced normal-operation loading route and the alpha payload in a loader form. **Withheld** (`release/fir/v0.1.0-alpha/GATE.json`, R-40) |
| Desktop photographic alpha | R07-R09, F03-F04 complete; reproducible genuine 30D RAW output, measured memory and reference comparisons. HDR reconstruction + advanced film integrated on `integration/hdr-film-darkroom-75ac` (785 HDR core, 489 film, 109 native bridge, 70 desktop tests; 3504x2334 HDR TIFF/DNG; HDR preview/final mean 1.957 codes); the full-resolution HDR pair is a duplicated capture, not a genuine bracket (R-74). |
| Camera alpha | P08-P12 (or verified alternative), U04-U07, S05-S08, R10, F06 complete; normal capture and reopenable menu; original images preserved |
| Camera beta | Stable settings, repeatable normal shooting/playback, tested low-light and multiple exposure workflows, documented resource limits and rollback |
| Stable | Independently reviewed recovery, sustained physical reliability and photographic validation; unsupported features explicitly disabled |

Fusion 24 MP and Live View are experimental goals, not mandatory prerequisites to a useful film-development release. No release gate authorizes deployment of an unverified firmware candidate.

## Immediate work queue

R-78 is the sole architectural priority. The target is the smallest
normal-operation alpha with a JUMP status menu and stock photography.

1. Use the unified native startup image (`payload/r78/build.sh`), task-level
   CtrlSrv observer, non-fatal native window allocation (`0xFFB17F1C`/`0xFFB17F38`),
   and sampled capture/shutdown policy verified offline in `docs/R78_COEXISTENCE_30D.md`.
   Keep capture and shutdown under Canon's ownership and leave CF work outside this panel.
2. Keep R-78 open for physical display readiness, live LCD geometry/palette,
   heap occupancy, scheduler/redraw timing, and stock shoot/save and power-off evidence.
   A camera run still requires the applicable loader and milestone gates.
