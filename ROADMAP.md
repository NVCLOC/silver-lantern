# Silver Lantern development roadmap

**Status snapshot: 2026-12-01 (Central time), pending-issue audit `audit/pending-issues-20261201-doc`, base `6728c57`.** This document is the milestone ledger. Statuses below were re-checked against `PROJECT_STATE.md`, `VERIFICATION.md` and the tree at the audit base; no row changed status in this audit. It is not a fresh camera validation. A completed offline milestone does not imply a working camera feature. Consolidation integrated platform research, GUI/span backend, config backend, bounded RAW/LJ92 corrections, JPEG reliability, film adapter and streaming spatial film effects; see `PROJECT_STATE.md` and `VERIFICATION.md` for evidence and tracked unresolved work.

**2026-12-01, reconciled ARM alpha executable (offline):** the portable runtime, 30D adapter,
GUI, MPU key decoder, emulated service body and simulated storage platform link and run as one
acceptance executable on host and `armv5te`/qemu (`arm_alpha/`, `tools/arm_alpha_build.py`).
The two earlier alpha builds were reconciled into this single authoritative target. Two
byte-identical builds are required; 82 checks (89 with a CR2 fixture) pass per architecture,
17/17 negative controls are rejected, the dependency surface is gated, and the size report
separates emulated platform memory from portable runtime memory. Photography is frozen, and
no camera service body exists.
This is `[SRC]` `[HOST]` `[EMU]` only: P08–P12, U04–U07, S05–S08 and F06 remain BLOCKED.
Details: `docs/ARM_ALPHA.md`, `docs/EMBEDDED_ARCHITECTURE.md`.

## Status and scoring

- **DONE:** the stated acceptance condition has been reported met.
- **OPEN:** work is underway, partially implemented, or awaiting verification.
- **BLOCKED:** a prerequisite or safety gate is unresolved.
- **PLANNED:** the stated acceptance condition has not yet been met.

Progress counts DONE milestones only. Each row has one vote; OPEN, BLOCKED and PLANNED count as zero. This measures milestone coverage, not effort, release readiness, time remaining or probability of success. Category totals do not overlap. Evidence: `[DOC]` documentation; `[RE]` firmware analysis; `[SRC]` compilation/source; `[HOST]` host test; `[EMU]` emulator; `[EXEC]` physical execution; `[FEAT]` physical feature; `[PHOTO]` photographic validation. Evidence tags describe the claimed scope, not independent verification by the author of this snapshot.

Audit items are not milestones: SL-002–SL-007 (control and documentation) and the SL-015–SL-018 residuals (R-42/R-43) are tracked in `ISSUES.md` and `RISK_REGISTER.md`. Milestone IDs are `Pnn`/`Unn`/`Snn`/`Rnn`/`Fnn`/`Enn`/`Nnn`/`Xnn`/`Lnn`; a risk ID always has a hyphen (`R-28`), a milestone never does (`R01`).

## Platform (P)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| P01 | Volatile custom code executes on the 30D | DONE | [EXEC] LED diagnostic |
| P02 | Static and runtime-generated LCD text displayed | DONE | [FEAT] verified text baseline |
| P03 | Rear Quick Control Dial and SET recognized in updater | DONE | [FEAT] `605f32a`, correction `627faba` |
| P04 | Task-context redraw demonstrated during ordinary observed input | DONE | [FEAT] one run without reported freeze; not a soak |
| P05 | Previous runtime-transition failures classified offline | DONE | [RE][EMU] `501a929` |
| P06 | Sustained input soak and valid stack watermark on hardware | OPEN | P03/P04; corrected diagnostic only offline |
| P07 | Clean updater exit through Canon's normal lifecycle demonstrated | OPEN | P05; physical exit unconfirmed |
| P08 | Independently accessible recovery after an unbootable main image established | BLOCKED | `docs/FIRMWARE_RECOVERY_ASSESSMENT.md` (2026-12-01): bootloader/MPU untouched by 1.0.6 [RE]; bootloader update-mode entry (B-R1) and MPU ack (B-R2) unevidenced; flash geometry and type-4 target closed [RE] (`docs/NORMAL_BOOT_FEASIBILITY.md`) |
| P09 | Supported normal-runtime integration architecture established | BLOCKED | No-go recorded 2026-12-01 (`docs/NORMAL_BOOT_FEASIBILITY.md`, `tools/lifecycle_check.py`): bootflag route recovers only on unverified edges; modified main image has a dead end at any evidence level; needs P08. The startup lifecycle is now `[EMU]`-validated against Canon's real 1.0.6 code (`docs/NORMAL_STARTUP_ALPHA.md`, `tools/startup_lifecycle_emu.py`), but the loader is still absent |
| P10 | Normal photography with Silver Lantern resident demonstrated | BLOCKED | P09; the startup policy is `[EMU]` only and no loader exists |
| P11 | Automatic startup and stock fallback demonstrated | BLOCKED | P08/P09; no bootflag change assumed; card-removal fallback is sibling-only and observable only after a flag write (M4). The cold-start replay is `[EMU]`-validated but nothing loads it at normal power-on |
| P12 | Camera resource and scheduling budget measured | PLANNED | P09/P10 |
| P13 | Normal-operation key map traced, classified and emulated | DONE | [RE][EMU] `docs/NORMAL_INPUT_30D.md`; MENU/INFO/PLAY/SET named from Canon's own map; other labels open (R-34) |

## Interface (U)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| U01 | Portable text menu and logical input state machine tested | DONE | [HOST] existing three-entry prototype |
| U02 | Original six-tile design and navigation requirements recorded | DONE | [DOC] design concept in README; not implemented |
| U03 | Six-tile graphical simulator implemented and tested | PLANNED | U01/U02 |
| U04 | Camera graphics backend and palette/format validated | PLANNED | P09/P12 |
| U05 | Reopenable menu coexists with shooting and playback | BLOCKED | P10/U04; host-only display/input arbitration emulated (`docs/GUI_COEXISTENCE.md`); startup policy `[EMU]` only; no camera claim |
| U06 | Functional settings editor and capability-gated controls | PLANNED | U03; storage S03 for persistence |
| U07 | Physical shortcut mapping and ergonomic validation | PLANNED | U05; page/arrow button identity unverified |

## Storage and reliability (S)

| ID | Milestone / acceptance condition | Status | Evidence / dependency |
|---|---|---|---|
| S01 | Historical FIR inventory and release assets hash-verified | DONE | Reported 12/12 on `dev-prerelease` |
| S02 | Updater vs normal storage evidence and limitations documented | DONE | [DOC][RE] `593c2ce` |
| S03 | Portable versioned settings and interrupted-save recovery tested | DONE (host) | Dual-slot CRC/sequence checks in `test_runtime`, and through the CF adapter in `test_cf`; camera write not exercised |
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
| R07 | Entire pipeline memory accounting and strict bounded input/output | OPEN | Memory audit `da3b9ba`; eliminate full compressed segment and duplicated buffers. 2026-12-01: planar 4:2:0 JPEG band (`27*mcu_w`) and 1 KB encoder output replace the `48*width` RGB band; 30D job 224 KB -> 137 KB, output byte-identical. 64 KB needs a changed JPEG stream or a storage-backed band. |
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
| Engineering preview (current) | Historical artifacts, source, evidence and offline tests archived; not a consumer installation release. One integrated offline alpha executable of the embedded application with gates A0–A7 (`docs/EMBEDDED_ARCHITECTURE.md`, `docs/ARM_ALPHA.md`: PASS, host + qemu-arm, 82 checks, 17/17 controls, no camera claim). |
| FIR alpha v0.1.0-alpha (current) | Offline pipeline verifies the stock container, compatibility, artifact integrity and reproducibility; publication requires a `DEPLOYABLE` verdict, i.e. an evidenced normal-operation loading route and the alpha payload in a loader form. **Withheld** (`release/fir/v0.1.0-alpha/GATE.json`, R-40) |
| Desktop photographic alpha | R07-R09, F03-F04 complete; reproducible genuine 30D RAW output, measured memory and reference comparisons |
| Camera alpha | P08-P12 (or verified alternative), U04-U07, S05-S08, R10, F06 complete; normal capture and reopenable menu; original images preserved |
| Camera beta | Stable settings, repeatable normal shooting/playback, tested low-light and multiple exposure workflows, documented resource limits and rollback |
| Stable | Independently reviewed recovery, sustained physical reliability and photographic validation; unsupported features explicitly disabled |

Fusion 24 MP and Live View are experimental goals, not mandatory prerequisites to a useful film-development release. No release gate authorizes deployment of an unverified firmware candidate.

## Immediate work queue

1. Integrate verified worker branches into `master` (SL-001), starting with
   `fix/runtime-lifetime-sl015-018-4b97` (SL-017/SL-018). Keep each branch's tests and do not
   merge unverified work or discard uncommitted work.
2. Review recovery evidence and independent recovery limitations. If unavailable, record a no-go for persistent integration rather than promising safety.
3. Finish CF storage assessment from existing evidence; do not assume normal-firmware file APIs are available in the updater.
4. Complete film integration and end-to-end RAW/JPEG memory accounting. Fix actual full-input allocation and duplicate buffers before claiming strict bounded memory.
5. Implement the original six-tile portable interface independently of camera integration.
6. Reconcile API aliases, test counts and progress on every documentation refresh.
7. Keep photography frozen for the embedded alpha; do not expand the frozen module/profile set
   without an explicit re-freeze and a recorded rationale (`docs/EMBEDDED_ARCHITECTURE.md` §3).
8. Replace the emulated 30D service body only when a loader/RAM/stack context exists; the
   alpha target is not a firmware installer.
