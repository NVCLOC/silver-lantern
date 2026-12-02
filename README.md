<div align="center">

# SILVER LANTERN

**A computational photography extension for the Canon EOS 30D.**

`DIGIC II` · `VxWorks` · `Engineering preview` · `GPL-2.0 (see LICENSE)`

[Development roadmap](ROADMAP.md) · [Verification ledger](VERIFICATION.md) · [FIR inventory](FIR_MANIFEST.md) · [Risk register](RISK_REGISTER.md)

</div>

Silver Lantern aims to make the EOS 30D a distinctive digital photography system with film-inspired rendering, custom recipes, multiple exposure, low-light processing, multi-frame Fusion and, if the hardware supports it, genuine Live View. It combines a camera-specific platform with a portable C photography engine. It is not a full Magic Lantern port or a replacement for Canon's photographic algorithms in its current form.

> **Engineering status:** Custom text and input have been demonstrated on the physical 30D inside Canon's updater. The RAW development and JPEG pipeline works offline. Normal shooting with Silver Lantern resident, automatic startup and independent recovery are not established. This project is not ready for routine firmware installation. The development prerelease archives experiments, including failed candidates; an archived FIR is not an endorsement for deployment. An offline normal-boot artifact (route B: `AUTOEXEC.BIN` plus a bootable card) now exists and is checked at six load bases, but no 30D loader has been evidenced and the gate withholds it (`docs/AUTOLOAD_PATH.md`).

## Development dashboard

Progress is calculated from the non-overlapping acceptance milestones in [ROADMAP.md](ROADMAP.md). Only DONE milestones count. A completed design or offline implementation is counted only for its stated scope. Percentages do not represent release readiness, time remaining or engineering effort.

| Area | Progress | Completed |
|---|---|---:|
| Overall milestone coverage | `███████░░░░░░░░░░░░░` 37% | 23/62 |
| Camera platform | `████████░░░░░░░░░░░░` 42% | 5/12 |
| Graphical interface | `██████░░░░░░░░░░░░░░` 29% | 2/7 |
| Storage and reliability | `████████░░░░░░░░░░░░` 38% | 3/8 |
| RAW development | `████████████░░░░░░░░` 60% | 6/10 |
| Film and recipes | `███████░░░░░░░░░░░░░` 33% | 2/6 |
| Multiple exposure | `██████████░░░░░░░░░░` 50% | 2/4 |
| Low light | `██████████░░░░░░░░░░` 50% | 2/4 |
| Fusion | `░░░░░░░░░░░░░░░░░░░░` 0% | 0/6 |
| Live View | `████░░░░░░░░░░░░░░░░` 20% | 1/5 |

## What works today

| Component | Current evidence |
|---|---|
| Volatile custom execution | Physical LED diagnostic demonstrated `[EXEC]` |
| LCD rendering | Static and runtime-generated text displayed `[FEAT]` |
| Physical input | Rear Quick Control Dial and SET work in updater `[FEAT]`; normal-operation map names MENU `0xA0`, INFO `0xA1`, PLAY `0xA4`, SET `0xA6`, dials `0xA9`/`0xAA` `[RE]`; top Main Dial identity inferred; no normal-operation hardware key log |
| Task-context redraw | One reported clean hardware run; sustained stability and stack headroom remain open |
| CR2 decoding | Genuine 12-bit EOS 30D and 14-bit EOS M fixtures; reference pixel comparison reported `[HOST]` |
| RAW development | Black-level correction, bilinear Bayer demosaicing, white balance and color correction `[HOST][SRC]` |
| JPEG encoder | Baseline 4:2:0, adjustable quality, incremental RGB input, independently decoded output `[HOST][SRC]` |
| Film profiles | 13 original, uncalibrated film-inspired profiles and portable transformations `[HOST]` |
| Multiple exposure and low light | Portable compositor, denoise and multi-frame merge foundations `[HOST]` |
| Desktop darkroom | Host-side `desktop/` app: CR2 sequence import, inspection/rejection, film previews, JPEG/TIFF export `[HOST]`; alignment/denoise/fusion interfaces only |
| Fusion and Live View | Planned or research only; not working camera features |

## Hardware target

| Property | EOS 30D |
|---|---|
| Processor | Canon DIGIC II, ARM946E-S target |
| Operating system | VxWorks family |
| Firmware baseline | Canon 1.0.6 |
| Sensor | 8.2 MP APS-C CMOS, 3504 × 2336 nominal image output |
| RAW data | 12-bit; stored sensor geometry can include margins and differ from output dimensions |
| Display | 2.5-inch rear LCD, approximately 230,000 dots |
| Storage | CompactFlash |
| Native Live View | Not offered in the stock EOS 30D feature set |

Derived hardware facts and limitations are tracked in [HARDWARE_MAP.md](HARDWARE_MAP.md). References to sibling DIGIC II cameras are architectural research, not proof of compatibility.

## Architecture

```mermaid
flowchart LR
    A[Canon camera platform] --> B[Platform contract]
    B --> C[Silver Lantern UI]
    B --> D[Storage and resource services]
    D --> E[Portable photography engine]
    C --> E
    E --> F[CR2 decode]
    F --> G[RAW development]
    G --> H[Film / exposure / Fusion]
    H --> I[JPEG output]
```

The diagram shows the target integration, not current on-camera functionality. The platform contract is documented in [docs/PLATFORM_CONTRACT.md](docs/PLATFORM_CONTRACT.md). The photography engine is developed separately on `photography/engine`; do not assume the copy of `engine/` on `master` includes the latest work.

### Camera platform and recovery

Current physically demonstrated builds run as guests of Canon's updater. Previous attempts to return directly to the normal camera runtime failed. Research at `501a929` identified an MPU-supervised update session, incorrect resident-runtime assumptions and additional defects in earlier candidates. See [docs/VOLATILE_COEXISTENCE.md](docs/VOLATILE_COEXISTENCE.md).

Automatic CF loading without internal changes has no established route. The bootloader and MPU behavior have not been fully verified. Current updater storage access is also unresolved; the normal firmware's filesystem APIs must not be assumed to exist in the updater.

The project's revised policy permits **considering** modifications to the main firmware only after independent recovery is established. The official updater, bootloader, MPU firmware, NVRAM, calibration and battery protections remain protected. No persistent installation is authorized by this README. A hybrid architecture with minimal installed integration and CF-hosted application components is a design option, not an implemented or proven-safe route.

Loss of power during ordinary RAM execution is different from loss of power during flash programming. Recovery from earlier volatile experiments does not establish recovery from corrupted internal firmware. Retain the known-good official firmware and do not assume that it can restore boot configuration or repair an unbootable body. See [RISK_REGISTER.md](RISK_REGISTER.md) and the recovery handover.

### Portable photography engine

The intended image-development path is:

```text
CR2 source → lossless RAW decode → black level → demosaic → white balance
           → color conversion → film / exposure processing → JPEG output
```

The latest reported development commits are:

| Commit | Milestone |
|---|---|
| `a9de167` | Canon RAW reconstruction |
| `4d16ec8` | Streaming decoder, genuine 30D reference validation |
| `9584571` | RAW development pipeline |
| `c9d35b2` | Streaming JPEG encoder and RAW integration |
| `da3b9ba` | Memory audit of `9584571` |

Film rendering still needs end-to-end integration and photographic quality validation. Existing compositing and multi-frame foundations do not establish genuine camera Fusion. Original CR2 files must remain intact; developed files should be separate outputs.

### Memory and performance

| Reported result | Scope |
|---|---|
| Decoder: 74 MB → 8.3 MB peak RSS | Host comparison, not target RAM |
| RAW development: approximately 33 MB host RSS | Reported full development test; tracked peak approximately 25.6 MB |
| JPEG encoder: one 16-row planar YCbCr 4:2:0 band, `27*mcu_w` bytes (Y `16*mcu_w` u8, Cb/Cr `8*mcu_w/2` u8 with +127 bias, even-row RGB scratch `3*mcu_w`; 1 KB output) | `sl_jpeg_footprint()`: 183,184 B → 100,624 B at 3596 wide (−45.1%), bit-exact output |
| 104/104 tests at streaming decoder milestone | With 12-bit and 14-bit fixtures |
| 109/109 tests at RAW development milestone | With genuine 30D fixture |
| 108/108 tests at JPEG milestone | Different count; reconcile fixture coverage and test inventory |

The memory audit (`da3b9ba`) found that streaming output still retains the compressed RAW segment, duplicates tile buffers and may repeatedly allocate per-row scratch space. Some reported allocation counters exclude upstream memory. Strict end-to-end bounded memory, complete accounting and camera performance are **open**, not achieved by ARM compilation alone.

## Original interface direction

The design is a high-contrast charcoal, silver and warm amber six-tile interface, intended for the 30D's LCD and physical controls. M-Film is a technical reference only; Silver Lantern uses its own layout, artwork, navigation and identity.

```text
┌──────────────────────────────────────┐
│ ◈ SILVER LANTERN               30D   │
├──────────────────┬───────────────────┤
│ EMULSION         │ FUSION            │
│ Film / recipe    │ Off               │
├──────────────────┼───────────────────┤
│ EXPOSURE         │ LOW LIGHT         │
│ Single frame     │ Standard          │
├──────────────────┼───────────────────┤
│ DEVELOP          │ SYSTEM            │
│ Review / export  │ Configuration     │
├──────────────────┴───────────────────┤
│ DIAL Navigate  SET Open  MENU Exit   │
│ PAGE: LV Unavailable                 │
└──────────────────────────────────────┘
```

This is a design concept, not a screenshot or working firmware. Rear wheel and SET are already demonstrated in the updater. The normal-operation map names MENU as `0xA0` `[RE]`, but the physical MENU exit and the page/arrow-button shortcut still need hardware validation. Live View must display unavailable until a real sensor feed is established. A normal shooting session should allow the menu to open, close and reopen without requiring a power cycle, once integration is proven.

## Planned photographic features

- **Emulsion:** original film-inspired profiles, editable recipes and consistent RAW development. Profiles are approximations, not calibrated physical-film emulation.
- **Exposure:** additive, average, lighten, darken and weighted multiple-exposure modes with preserved originals.
- **Low Light:** noise reduction, hot-pixel and banding correction, multi-frame development, and measured photographic quality improvements.
- **Fusion:** registered multi-frame RAW merging with motion rejection, native-resolution noise reduction, a 12 MP reconstruction target and experimental 24 MP output. Output dimensions do not guarantee resolved sensor detail. No physical pixel shift is assumed.
- **Develop:** browse and develop captures, preview results and export separate images, subject to validated storage and resource services.
- **Live View:** genuine sensor feed research. No fake live preview; availability, sensor operating conditions and exit behavior require validation.

## Building and testing

Use the correct branch and worktree. Read [AGENTS.md](AGENTS.md), then inspect the branch-specific Makefile and test instructions. On Windows use WSL Bash for Linux build commands, and native Windows Git/SSH where authentication is already configured. Keep proprietary firmware and private image fixtures out of the repository.

Typical portable-engine workflow in the photography worktree:

```bash
cd engine
make
make test
make cross
```

For fixture-based verification, use the repository's documented `SL_TEST_CR2` test configuration with a genuine EOS 30D file. Verify the independent reference decoder, dimensions, output and memory scope. Build success is not a deployment procedure. Firmware experiments and their evidence are documented separately; consult the actual manifest and risk register before treating any artifact as usable.

The portable runtime is checked with `cd runtime && make test controls arm coexist`. The normal-startup lifecycle is checked by executing Canon's real 1.0.6 startup code: `ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/startup/check.sh`. That is `[EMU]` only and needs the git-ignored firmware item; the loader is still absent, so it is not a camera result.

## Repository layout

```text
engine/                Portable photography code, profiles and tests
payload/               Camera-side experimental components
firmware/              Derived maps and stubs
assets/                Project assets
tools/                Offline analysis and verification utilities
release/fir/          Versioned FIR release records (gate verdict, manifests)
docs/                 Architecture, validation and research
docs/handover/        Bounded research and integration reviews
README.md             Project overview
ROADMAP.md            Scored milestone inventory and dependencies
FIR_MANIFEST.md       Canonical release artifact inventory
VERIFICATION.md       Evidence ledger
RISK_REGISTER.md      Open risks and safety gates
PROJECT_STATE.md      Authoritative current engineering state
```

Local artifacts and build outputs are intentionally not treated as tracked source. See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for dependencies and redistribution constraints.

## Engineering prerelease

[dev-prerelease](https://github.com/NVCLOC/silver-lantern/releases/tag/dev-prerelease) is a private engineering archive. The repository worker reported it targets `2eaca21` and contains 12 FIR assets whose downloaded SHA-256 set matches [FIR_MANIFEST.md](FIR_MANIFEST.md). The release is a historical snapshot, not the current development head. The later corrected stack diagnostic was built offline and is not assumed to be part of those assets.

Use the manifest for exact filenames, hashes and historical classifications. Failed, superseded and experimental candidates are preserved as evidence, not recommended downloads. The reported remote master synchronization does not independently confirm the latest photography branch has been pushed.

### Offline FIR release: v0.1.0-alpha is withheld

`tools/fir_release.py` builds and verifies a FIR release without a camera: stock 1.0.6 container
round-trip, compatibility (load base, identity fingerprint, version gate), container integrity,
the integrated ARM executable, and reproducibility. Publication is gated on an evidenced
normal-operation loading architecture and on the container carrying the alpha payload.
**Neither is true, so no deployable alpha exists**: the verdict and per-route missing evidence
are in [release/fir/v0.1.0-alpha/GATE.json](release/fir/v0.1.0-alpha/GATE.json), method in
[docs/FIR_RELEASE.md](docs/FIR_RELEASE.md). A FIR launched from Canon's update menu is not
normal operation and is not offered as the alpha.

## Verification and next steps

Every important claim should have an evidence scope: `[DOC]` documentation, `[RE]` reverse engineering, `[SRC]` source/build, `[HOST]` host testing, `[EMU]` emulator, `[EXEC]` camera execution, `[FEAT]` physical feature, `[PHOTO]` photographic validation. A host test never becomes a camera claim by implication.

Immediate priorities are the corrected stack-diagnostic handover, independent recovery assessment, storage feasibility, strict bounded-memory development, film integration and an original portable graphical menu. See [ROADMAP.md](ROADMAP.md) for the complete acceptance tree.

Silver Lantern is a research project. Preserve original photographs, preserve recovery options, record failures and never claim more than the evidence demonstrates.
