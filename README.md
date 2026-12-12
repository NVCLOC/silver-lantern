<div align="center">

# SILVER LANTERN

**A computational photography extension for the Canon EOS 30D.**

`DIGIC II` · `VxWorks` · `Hardware-tested engineering alpha` · `GPL-2.0 (see LICENSE)`

[Features](FEATURES.md) · [Current project state](PROJECT_STATE.md) · [Roadmap](ROADMAP.md) · [Verification](VERIFICATION.md) · [Risks](RISK_REGISTER.md)

</div>

## Current status: December 7, 2026

**Silver Lantern now runs alongside Canon's normal firmware on a physical EOS 30D (firmware 1.0.6).** The bootflag was enabled successfully on the development body. Native CompactFlash startup, stock photography, a JUMP-opened status panel and an interactive four-tab menu have been demonstrated. A live heap readout reported 2,160,404 bytes (2.06 MiB) free.

Q7c developed a CR2 into a separate JPEG on the development body. Q8.3b
displayed the Lab preview. Q8.4 brings the charcoal-and-amber settings, color
viewer, full 3D LUT interpolation, and fast RAW develop to the staged native
menu. Its results are from host and emulator tests. [Develop Lab guide](docs/Q84_DEVELOP_LAB_30D.md).

> Engineering alpha, not an installation release. Both formal release gates remain WITHHELD. A successful configuration write on one body does not prove interrupted-write recovery or compatibility with other bodies. The historical [FIR manifest](FIR_MANIFEST.md) is not a current installer inventory.

### Virtual EOS 30D

Run `python3 tools/eos30d/run.py --interactive` in WSL with the local 1.0.6 package
and captured bootloader. The [offline emulator](docs/EMULATOR_30D.md) boots a virtual
CF card, runs Canon's cleaning and display handlers, and shows synthetic sensor frames.
Omit `--interactive` for the automated checks and a self-contained replay. Physical
Live View remains unverified.

### Development branches

The staged camera line and the independently developed desktop branches have separate evidence.

| Development line | Pinned evidence | Status |
| --- | --- | --- |
| Physical camera platform | [1758512](https://github.com/NVCLOC/silver-lantern/commit/17585124cd2e1e87412bc8ca71c4da56772208c3) | Q1-Q6b physical observations |
| Staged camera Develop Lab | [Q8.4 guide](docs/Q84_DEVELOP_LAB_30D.md) | Q7c physical develop, Q8.3b physical preview, Q8.4 offline preview and export |
| Functional alpha integration | [a57eda5](https://github.com/NVCLOC/silver-lantern/commit/a57eda551f5aad4a153a699a7522d68be6631613) | Host GUI connected to real development jobs; desktop consolidation and decoder re-freeze; independent R-78 variant |
| Photographic architecture | [d9c735d](https://github.com/NVCLOC/silver-lantern/commit/d9c735d) | CF policy bridge, resource requirements and RAW re-freeze recommendation |
| Portable 30D RAW correction | [3f7c210](https://github.com/NVCLOC/silver-lantern/commit/3f7c210) | Host/ARM-emulator verified proposal |
| Expanded six-tile interface | [4fcb0f9](https://github.com/NVCLOC/silver-lantern/commit/4fcb0f9) | Host simulator, not Q6b firmware; merged in `master` |
| CF storage policy | [846b1ba](https://github.com/NVCLOC/silver-lantern/commit/846b1ba) | Host verification, physical interlocks open; merged in `master` |
| Digital Darkroom baseline | [e25c033](https://github.com/NVCLOC/silver-lantern/commit/e25c033) | Correct RAW geometry, registered fusion and high-precision export; merged in `master` |
| HDR and advanced film | [31145c2](https://github.com/NVCLOC/silver-lantern/commit/31145c2) | Desktop bridge and UI integration; merged in `master` |
| Vulkan super-resolution | [81a0d17](https://github.com/NVCLOC/silver-lantern/commit/81a0d17) | Desktop GPU backend and full-resolution benchmarks; merged in `master` |
| Recipe/LUT library and batch | [8da2207](https://github.com/NVCLOC/silver-lantern/commit/8da2207) | Desktop library, queue and resume workflows; merged in `master` |
| Film Lab | [7a5cce6](https://github.com/NVCLOC/silver-lantern/tree/7a5cce6/.agents/skills/silver-lantern-film-lab) | Agent-assisted LUT and recipe toolkit; merged in `master` |

The functional-alpha branch is not a substitute for the hardware-tested Q6b baseline. At this snapshot it diverges by 13 commits ahead / 10 behind the hardware branch, with merge base `87a235c`. The orchestrator contains the consolidated HDR/film, Vulkan and library/batch source and records a three-file RAW re-freeze. Retain the observed Q6b camera behavior when reconciling; no combined hardware/desktop release is asserted. The cross-feature desktop regression results are not established by the latest commit alone.

## Camera: what actually works

| Milestone | Result |
| --- | --- |
| S0 / Q1 | Single-card backup and diagnostic completed; initial stock response |
| Q2 | CF bootflag enabled; independent post-write diagnostic confirmed the card path |
| Q3 | Native AUTOEXEC passthrough; menus, shooting, playback, shutdown and stock fallback |
| Q4 | Resident SilverLantern task; six full-resolution stock JPEGs directly readable on Windows |
| Q5c | JUMP wakes the LCD and opens a native status panel |
| Q6 / Q6b | Interactive FILM, EXP, SYS and PAL tabs; native menu navigation and live heap readout |
| Q7c | Operator reported completed development and VIEW LAST. A separate 3504 × 2334 JPEG decoded independently and CR2 hashes matched |
| Q8.3b | Operator confirmed that the Lab photo preview displayed |
| Q8.4 | Offline settings, painted previews, color viewer, cube loading and native JPEG export |

Q6b provides interactive dial/SET controls when entered through Canon's MENU context (MENU then DELETE); JUMP from idle opens the panel but dial/SET editing remains unavailable there. INFO switches tabs. The tested interface has neutral charcoal/white colors. The FILM and EXP settings are UI values, not proof that those photographic algorithms run on the camera. The four-tab native menu is distinct from the six-tile simulator.

Hardware results and limitations: [Q1-Q6b verification ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md). Photos, videos and full card backups are retained locally, not in Git.

### Hardware and resource target

| Property | EOS 30D |
| --- | --- |
| Processor | DIGIC II, ARM946E-S target |
| OS / firmware | VxWorks family, Canon 1.0.6 |
| Sensor | 8.2 MP APS-C CMOS; nominal 3504 x 2336 |
| RAW | 12-bit CR2; stored geometry includes masked samples |
| Display / storage | Rear LCD / CompactFlash |
| Live View | Not provided by stock firmware; research only |
| Live free application heap | 2,160,404 B, one Q6b observation |
| Q6b startup image | 7,732 B; load + BSS 8,136 / 8,192 B |

Free heap is a snapshot, not a guaranteed contiguous allocation or a measurement during capture. The startup reserve is nearly full (56 B remaining); the photographic engine needs a separately qualified placement and lifetime. Canon continues to own shooting, recording and power management.

## Photography and Digital Darkroom

The portable C engine supports streaming RAW development, white balance, demosaicing,
color processing, JPEG encoding, film recipes and computational imaging. The
corrected desktop path reconstructs the EOS 30D's two vertical CR2 slices.
Four genuine fixtures match independent decoding exactly. The staged camera
module builds against the pinned two-cursor decoder. The separate functional-alpha
branch records its own three-file re-freeze.

The Windows/Linux Digital Darkroom supports read-only CR2 and SLN inputs, registered previews, multiple-exposure blends, denoising, super-resolution, custom LUTs, film recipes, JPEG/TIFF exports and experimental linear DNG. Separate branches added registered HDR, genuine 16-bit advanced-film processing, Vulkan acceleration and persistent recipe/batch workflows; the functional-alpha branch consolidates these sources. See [FEATURES.md](FEATURES.md) for the capability matrix and exact limits.

### Reported full-resolution GPU benchmark

Complete desktop export using two copies of a genuine 3504 x 2334 CR2 (actual sensor crop; 3504 x 2336 is nominal), including decoding, registration, reconstruction and TIFF encoding:

| Scale | CPU | RTX 4060 | Radeon iGPU |
| --- | ---: | ---: | ---: |
| 1x | 34.99 s | 2.98 s | 5.51 s |
| 1.5x | 50.55 s | 4.54 s | 5.51 s |
| 2x | 57.52 s | 7.02 s | 8.50 s |
| 3x | 100.89 s | 11.50 s | 11.07 s |

The duplicated input establishes throughput and numerical agreement, not recovered photographic detail. [Benchmark record](https://github.com/NVCLOC/silver-lantern/blob/81a0d17/engine/experimental/superresolution/gpu/vulkan/RESULTS_DESKTOP.md).

## Product architecture

```mermaid
flowchart LR
    A[Canon normal startup] --> B[CF-resident Silver Lantern]
    B --> C[Native menu and capability gates]
    C --> D[Portable development engine]
    D --> E[Separate developed output]
    F[Preserved CR2 and SLN] --> G[Digital Darkroom]
    H[Film Lab recipes and LUTs] --> G
    H --> D
```

Camera startup, native menus, Q7c output and the Q8.3b preview have separate hardware records.
Q8.4 has host and emulator coverage. The desktop is an independent workflow.

## Next milestones

1. Confirm the Q8.4 settings and viewer on the EOS 30D LCD, including palette restoration when the menu closes.
2. Measure full-cube develop times, heap use and Canon playback at both JPEG sizes on the camera.
3. Qualify capture and shutdown under load and test full-size CF startup and recovery.
4. Connect film recipes, settings, sequence operations and progressively qualified computational features.
5. Verify the already consolidated desktop HDR/film, Vulkan and library/batch changes together on Windows/Linux, including cross-feature interactions. Genuine matched bursts and bracketed captures remain needed.
6. Research Live View only as a separate evidence-gated feature.

## Development and evidence

Read [AGENTS.md](AGENTS.md) and use the assigned branch/worktree. Preserve proprietary inputs, private photos, uncommitted worker changes and original CR2 files. Linux build scripts are run through WSL Bash on Windows. Use the branch-specific build/test instructions; a successful host build does not authorize firmware deployment.

- [FEATURES.md](FEATURES.md): current feature catalog and limits.
- [PROJECT_STATE.md](PROJECT_STATE.md): current development branch status.
- [ROADMAP.md](ROADMAP.md): current priorities and historical milestone inventory.
- [VERIFICATION.md](VERIFICATION.md): pinned evidence index and earlier ledger.
- [RISK_REGISTER.md](RISK_REGISTER.md): active integration/recovery risks.
- [HARDWARE_MAP.md](HARDWARE_MAP.md), [RESEARCH.md](RESEARCH.md): derived hardware facts and historical research.
- [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md): dependencies and redistribution constraints.

Evidence vocabulary: [SRC] implementation/build, [HOST] PC tests, [EMU] emulation, [EXEC] physical execution, [FEAT] physical feature, [PHOTO] validated photographic result, [RE] firmware analysis, [DOC] documentation. Do not promote one scope into another.

The persistent change on the development body was the CF boot configuration. Silver Lantern executes from removable media in RAM; replacing the main firmware, bootloader, MPU firmware or calibration data is not part of the intended installation. Physical recovery from torn flash remains unverified.
