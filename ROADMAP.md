# Silver Lantern development roadmap

## Active roadmap (2026-12-03)

The old scored milestone inventory below remains a historical snapshot; its percentages are not a current progress estimate. This table tracks the current hardware and integration milestones without double-counting offline implementations.

| Milestone | State | Evidence / acceptance still required |
| --- | --- | --- |
| Q1-Q2 CF boot configuration | DONE on development body | [Physical record](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md); interrupted-write recovery unverified |
| Q3-Q4 normal startup and residency | DONE on development body | Stock shooting, playback, shutdown and card-less startup observed |
| Q5c status panel | DONE on development body | Native IDLE wake/JUMP |
| Q6b interactive menu | DONE on development body | Four tabs; dial/SET in Canon MENU context; IDLE editing restricted |
| Q7 engine loading and actual CR2 development | OPEN | Preserve Q6b, correct RAW geometry, qualify runtime memory and stock-safe CF access, verify JPEG with preserved source |
| Q7 support: portable RAW | DONE offline on orchestrator | [Three-file re-freeze](https://github.com/NVCLOC/silver-lantern/blob/a57eda5/docs/PHOTOGRAPHY_STATE.md); hardware integration not established |
| Q7 support: offline GUI and CF policy | DONE scoped host | [Orchestrator](https://github.com/NVCLOC/silver-lantern/commit/a57eda5), [CF policy](https://github.com/NVCLOC/silver-lantern/blob/846b1ba/HANDOFF.md); target backend unavailable |
| Camera settings and film recipes | OPEN | Connect UI values to real engine and safe settings/profile services |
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
| P08 | Independently accessible recovery after an unbootable main image established | BLOCKED | The fact probe confirmed ROM readability and found the three autoload strings [EXEC]. Bootloader update-mode entry (B-R1), MPU acknowledgement (B-R2) and per-camera backup (B-R3) remain open. See `VERIFICATION.md`. |
| P09 | Supported normal-runtime integration architecture established | BLOCKED | No-go recorded 2026-12-01 (`docs/NORMAL_BOOT_FEASIBILITY.md`, `tools/lifecycle_check.py`): bootflag route recovers only on unverified edges; modified main image has a dead end at any evidence level; needs P08 |
| P10 | Normal photography with Silver Lantern resident demonstrated | BLOCKED | P09 |
| P11 | Automatic startup and stock fallback demonstrated | BLOCKED | P08/P09; no bootflag change assumed; card-removal fallback is sibling-only and observable only after a flag write (M4) |
| P12 | Camera resource and scheduling budget measured | PLANNED | P09/P10 |

## Interface (U)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| U01 | Portable text menu and logical input state machine tested | DONE | [HOST] existing three-entry prototype |
| U02 | Original six-tile design and navigation requirements recorded | DONE | [DOC] design concept in README; not implemented |
| U03 | Six-tile graphical simulator implemented and tested | PLANNED | U01/U02 |
| U04 | Camera graphics backend and palette/format validated | PLANNED | P09/P12 |
| U05 | Reopenable menu coexists with shooting and playback | BLOCKED | P10/U04; host-only display/input arbitration emulated (`docs/GUI_COEXISTENCE.md`), no camera claim |
| U06 | Functional settings editor and capability-gated controls | PLANNED | U03; storage S03 for persistence |
| U07 | Physical shortcut mapping and ergonomic validation | PLANNED | U05; page/arrow button identity unverified |

## Storage and reliability (S)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| S01 | Historical FIR inventory and release assets hash-verified | DONE | Reported 12/12 on `dev-prerelease` |
| S02 | Updater vs normal storage evidence and limitations documented | DONE | [DOC][RE] `593c2ce` |
| S03 | Portable versioned settings and interrupted-save recovery tested | PLANNED | Host fault-injection only initially |
| S04 | Recovery requirements and failure scenarios documented | DONE | [DOC] `74e0b46`; conclusions require review |
| S05 | Supported read-only photograph access on camera demonstrated | BLOCKED | S02/P09; updater filesystem not established |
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
| R07 | Entire pipeline memory accounting and strict bounded input/output | OPEN | Memory audit `da3b9ba`; eliminate full compressed segment and duplicated buffers |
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
| N02 | Portable multi-frame merge foundations | DONE | [HOST] existing stationary/aligned modes; quality not established |
| N03 | Real 30D sensor/noise characterization and quality benchmarks | PLANNED | R09 |
| N04 | On-camera low-light output and performance validated | BLOCKED | N03/R10/S06/P10 |

## Fusion (X)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| X01 | Subpixel alignment and motion-aware rejection benchmarked | PLANNED | R09/N03 |
| X02 | Native-resolution multi-frame noise reduction validated | PLANNED | X01 |
| X03 | 12 MP reconstruction with measured detail and artifact tests | PLANNED | X01/X02 |
| X04 | Experimental 24 MP reconstruction evaluated against reference | PLANNED | X03 |
| X05 | On-camera acquisition and resource budget validated | BLOCKED | P10/P12/R10; stock burst first |
| X06 | On-camera Fusion workflow and output validated | BLOCKED | X03/X05/S06 |

## Live View (L)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| L01 | Existing evidence of Live View-related ROM routines documented | DONE | [RE] reported research; not an operational feed |
| L02 | Feasibility, hardware limits and manufacturer-supported operating conditions reviewed | OPEN | L01/P09 |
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
| Engineering preview (current) | Historical artifacts, source, evidence and offline tests archived; not a consumer installation release |
| Desktop photographic alpha | R07-R09, F03-F04 complete; reproducible genuine 30D RAW output, measured memory and reference comparisons |
| Camera alpha | P08-P12 (or verified alternative), U04-U07, S05-S08, R10, F06 complete; normal capture and reopenable menu; original images preserved |
| Camera beta | Stable settings, repeatable normal shooting/playback, tested low-light and multiple exposure workflows, documented resource limits and rollback |
| Stable | Independently reviewed recovery, sustained physical reliability and photographic validation; unsupported features explicitly disabled |

Fusion 24 MP and Live View are experimental goals, not mandatory prerequisites to a useful film-development release. No release gate authorizes deployment of an unverified firmware candidate.

## Immediate work queue

R-78 is the sole architectural priority. The target is the smallest
normal-operation alpha with a JUMP status menu and stock photography.

1. Use the task-level CtrlSrv observer and the Canon window manager proven
   offline in `docs/R78_COEXISTENCE_30D.md`. Keep capture and shutdown under
   Canon's ownership and leave CF work outside this panel.
2. Keep R-78 open for allocator failure, display readiness and callback
   lifetime, scheduler timing, and stock shoot/save and power-off evidence.
   A camera run still requires the applicable loader and milestone gates.
