# ROADMAP — Silver Lantern

Tags per `PROJECT_STATE.md`. Status values: `Done`, `Active`, `Pending`, `Blocked`, `Failed`.
`[RE]`/`[DOC]`/`[SRC]`/`[HOST]`/`[EMU]`/`[EXEC]`/`[FEAT]`/`[PHOTO]` are evidence tags.

## 1. Milestone legend

- `Done` — completed with the stated evidence tag.
- `Active` — in progress, partially implemented.
- `Pending` — defined, not started.
- `Blocked` — cannot proceed without an external gate (hardware authorization, unproven address, missing firmware).
- `Failed` — attempted and did not meet acceptance; retained as evidence.

## 2. Milestone inventory

Columns: **ID**, **Milestone**, **Area tags**, **Status**, **Evidence**.

| ID | Milestone | Areas | Status | Evidence |
|---|---|---|---|---|
| P0.1 | Identify SoC, OS, ROM base, ModelID and FIR format | Platform | Done | `[RE]`/`[DOC]` |
| P0.2 | Obtain, decrypt and dissect EOS 30D 1.0.6 firmware | Platform | Done | `[RE]` |
| P0.3 | Map 206-entry event-procedure table | Platform | Done | `[RE]` |
| P0.4 | Identify loader to adapt (40D cache_hack / ML 5Dc) | Platform | Done | `[RE]` |
| P0.5 | Volatile diagnostic payload executes on a real 30D | Platform, Reliability | Done | `[EXEC]` |
| P0.6 | Pin flasher load base at `0x00800000` | Platform | Done | `[RE]`/`[HOST]` |
| P0.7 | Pin 30D cache-patch site (`create_task_cmd_shell`) | Platform | Pending | `[RE]` |
| P0.8 | Resident runtime warm restart reaches normal shooting | Platform, Reliability | Failed | `[EXEC]` (failed) |
| P2a.1 | Cache-hook design (hook at `0xFF811328`) | Platform, Reliability | Done | `[SRC]`/`[RE]` |
| P2a.2 | Implement resident payload and I-cache hook | Platform | Pending | — |
| P2a.3 | Skeptic review of cache-hook design | Platform | Pending | — |
| P2a.4 | Bootflag integration (M4 authorization gate) | Platform, Reliability | Blocked | `[RE]` |
| P1.1 | Document 20Da FC1/FC2 Live View modes | LiveView | Done | `[DOC]` |
| P1.2 | Prove LV engine exists in 30D ROM | LiveView | Done | `[RE]` |
| P1.3 | Drive LV start on hardware; capture a frame to RAM | LiveView | Pending | — |
| P1.4 | Measure readout window, fps and thermal/time limit | LiveView | Pending | — |
| P1.5 | Decide whether full-field composition preview is possible | LiveView | Pending | — |
| P2.1 | Extension init, diagnostics, input, LCD draw, CF I/O, config, shutdown | Platform | Active | `[SRC]` |
| P2.2 | Warm restart ends with the camera shooting normally | Platform, Reliability | Blocked | `[EXEC]` (failed) |
| P2.3 | Preserve normal camera operation when inactive | Platform | Pending | — |
| P7.1 | Menu model, LCD layout and overlay specification | UI | Done | `[SRC]` |
| P7.2 | CFW display proof of concept on the 30D LCD | UI | Done | `[FEAT]` |
| P7.3 | Silver Lantern run-time text on the 30D LCD | UI | Done | `[EXEC]`/`[FEAT]` |
| P7.4 | Quick Control Dial and SET input on the 30D | UI | Done | `[EXEC]`/`[FEAT]` |
| P7.5 | SL menu runs on the 30D using real input | UI | Pending | — |
| P7.6 | Full graphical interface rendered on the 30D | UI | Pending | — |
| R.1 | Reversible, LED-only validation procedure | Reliability | Done | `[HOST]`/`[RE]` |
| R.2 | Power-loss-safe route A (FIR launch, no persistent writes) | Reliability | Done | `[EXEC]` |
| R.3 | Recovery and fallback documentation | Reliability | Done | `[DOC]`/`[RE]` |
| R.4 | Warm-restart recovery after failure | Reliability | Blocked | `[EXEC]` (failed) |
| R.5 | Bootflag recovery path verified on 30D | Reliability | Blocked | `[RE]` |
| R.6 | Cache-hook recovery path verified | Reliability | Pending | — |
| F.1 | Linear-light film pipeline (WB, CCM, tone, grain, halation) | RawPipeline, Film | Done | `[SRC]`/`[HOST]` |
| F.2 | 13 film-inspired profiles | Film | Done | `[SRC]`/`[HOST]` |
| F.3 | CF-loadable `.film` profiles | RawPipeline, Film | Done | `[SRC]`/`[HOST]` |
| F.4 | Investigate Canon Picture Style / `FlavorLutParam` hardware | Film | Pending | `[RE]` |
| F.5 | In-camera render at full resolution | Film, RawPipeline | Pending | — |
| F.6 | Photographic quality validation | Film | Pending | `[PHOTO]` |
| P4.1 | Fixed-point / LUT real-time preview path | RawPipeline | Done | `[SRC]`/`[HOST]` |
| P4.2 | Per-stage benchmark on DIGIC II hardware | RawPipeline | Pending | — |
| E5.1 | Linear-light multiple-exposure compositor | MultipleExposure | Done | `[SRC]`/`[HOST]` |
| E5.2 | 2–9 exposures with tiled/streamed full-res path | MultipleExposure | Done | `[SRC]`/`[HOST]` |
| E5.3 | Live composite preview over sensor frames | MultipleExposure, LiveView | Pending | — |
| E5.4 | Preserve original CR2 files | MultipleExposure, Reliability | Pending | — |
| L6.1 | Denoise suite (chroma/luma, FPN, banding, hot-pixel, edge-preserving) | LowLight | Done | `[SRC]`/`[HOST]` |
| L6.2 | Multi-frame merge (2/4/8/16, stationary and aligned) | LowLight | Done | `[SRC]`/`[HOST]` |
| L6.3 | Sensor characterization from real 30D RAWs | LowLight, RawPipeline | Pending | `[PHOTO]` |
| L6.4 | Confirm any extra analog AFE gain step | LowLight | Pending | `[FEAT]` |
| O8.1 | Host JPEG/TIFF/PPM writers and EXIF/metadata model | RawPipeline | Done | `[SRC]`/`[HOST]` |
| O8.2 | In-camera encode via native path | RawPipeline | Pending | — |
| O8.3 | Optional on-camera DNG/TIFF | RawPipeline | Pending | — |
| U.1 | Fusion 12/24 MP plan and feasibility | Fusion | Pending | — |
| U.2 | Multi-frame alignment for fusion | Fusion, LowLight | Pending | — |
| U.3 | Super-resolution validation against reference | Fusion | Pending | `[PHOTO]` |
| I.1 | Platform contract v0.1 | Integration | Done | `[SRC]` |
| I.2 | Frame acquisition on the 30D | Integration, LiveView | Pending | — |
| I.3 | In-camera render at full resolution | Integration, RawPipeline | Pending | — |
| I.4 | CR2 preservation in the output path | Integration, MultipleExposure, Reliability | Pending | — |
| I.5 | Coexistence with normal photography | Integration, Platform | Pending | — |

## 3. Dependencies

- `P0.5` and `P0.6` precede all hardware claims.
- `P0.7` and `P2a.*` precede `P2.2` and any resident-runtime claim.
- `P2a.4` (bootflag) is blocked by `R.5` and requires M4 authorization.
- `P1.3`–`P1.5` depend on `P0.5` and a reproducible hardware frame capture.
- `P7.5` and `P7.6` depend on `P7.4` and `P2.1`.
- `F.5`, `I.3` and `O8.2` depend on `P2.1` and `I.2`.
- `E5.3` depends on `P1.3` and `P4.1`.
- `E5.4` and `I.4` depend on `O8.2` and `R.2`.
- `L6.3` and `L6.4` depend on `I.2`.
- `U.2` and `U.3` depend on `L6.2` and `I.2`.
- `I.5` depends on `P2.3`, `P2a.4` and `R.6`.

## 4. Separate development paths

### 4.1 Platform path
`P0.1` → `P0.2` → `P0.3` → `P0.4` → `P0.5` → `P0.6` → (`P0.7` ∥ `P2a.1`) → `P2a.2` → `P2a.3` → `P2a.4` → `P2.2` → `P2.3` → `I.5`.  
Live View branch: `P1.1` → `P1.2` → `P1.3` → `P1.4` → `P1.5`.  
UI branch: `P7.1` → `P7.2` → `P7.3` → `P7.4` → `P7.5` → `P7.6`.

### 4.2 Photography engine path
`F.1` → `F.2`/`F.3` → `F.4` → `F.5` → `F.6`;  
`E5.1` → `E5.2` → `E5.3` → `E5.4`;  
`L6.1` → `L6.2` → `L6.3` → `L6.4`;  
`P4.1` → `P4.2`; `O8.1` → `O8.2` → `O8.3`;  
`U.1` → `U.2` → `U.3`.

## 5. Completed, active, pending and blocked objectives

- **Completed (Done):** P0.1–P0.6, P2a.1, P1.1, P1.2, P7.1–P7.4, R.1–R.3, F.1–F.3, P4.1, E5.1, E5.2, L6.1, L6.2, O8.1, I.1.
- **Active:** P2.1.
- **Pending:** P0.7, P2a.2, P2a.3, P1.3–P1.5, P2.3, P7.5, P7.6, R.6, F.4–F.6, P4.2, E5.3, E5.4, L6.3, L6.4, O8.2, O8.3, U.1–U.3, I.2–I.4.
- **Blocked/Failed:** P0.8 (Failed), P2a.4 (Blocked), P2.2 (Blocked), R.4 (Blocked), R.5 (Blocked), I.5 (Pending, depends on blocked work).

## 6. Release requirements

### First usable alpha
- A real 30D boots and shoots normally after Silver Lantern code runs (`P2.2`).
- At least one on-camera feature works: run-time UI text/input (`P7.3`, `P7.4`) or film preview (`F.5`).
- Reversible operation and clean recovery documented (`R.2`, `R.3`).
- No bootflag/NVRAM write unless explicitly authorized.

### Beta
- Stable coexistence with normal photography (`I.5`).
- On-camera film simulation or multiple exposure at full resolution (`F.5`, `E5.2`).
- Live View status resolved (`P1.5`).
- Sensor characterization for low-light (`L6.3`).
- Passing Skeptic review for the runtime path.

### Stable
- Bootflag-based autoload or an explicitly accepted launch method.
- Photographic quality validation (`F.6`, `L6.3`).
- Recovery from every failure mode tested.
- Reproducible builds with recorded hashes and toolchain versions.