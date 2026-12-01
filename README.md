<img src="assets/icon.svg" width="64" height="64" alt="Silver Lantern">

# Silver Lantern

Silver Lantern is a focused DIGIC II / VxWorks firmware extension and host-side
computational-photography engine for the **Canon EOS 30D**. Its goal is to turn the 30D into a
dedicated digital-film camera: in-camera film simulations, full-resolution multiple exposure,
extended-ISO low-light development, and—where the hardware allows—genuine sensor Live View with
real-time film and multiple-exposure previews.

It is **not** a full Magic Lantern port. It adapts the existing DIGIC II/VxWorks runtime work
(ML 5Dc port, 40D `cache_hack` boot, 400plus, 350D boot tooling) and adds a focused
computational-photography layer on top. License: GPLv2. See `THIRD_PARTY_LICENSES.md`.

## Original visual identity

Silver Lantern's interface language is deliberately "optical era": a small, high-contrast,
monochrome-friendly LCD layout with film-stock names, simple bracketed menus, and no
desktop-style chrome. The verified display path reuses Canon's own flasher dialog box and
replaces only its callback and strings, so the visual result is Canon's box, fonts and
primitives with Silver Lantern text and menu state drawn at run time. The intended look is
compact, instrument-like, and readable on the 30D's 2.5" 230k-dot rear LCD.

## Canon EOS 30D hardware and firmware

| Property | Value |
|---|---|
| SoC | Canon DIGIC II |
| CPU | ARM (ARMv5TE; builds target `arm946e-s`) |
| OS | VxWorks 5.5.1 |
| ROM base | `0xFF810000` |
| Firmware versions | 1.0.4, 1.0.5, 1.0.6 (last) |
| ModelID | `0x80000234` |
| Sensor | 8.2 MP APS-C CMOS, native 3504×2336 |
| Rear LCD | 2.5", 230k dots; same panel family as the 5D Classic |
| Storage | CF Type I/II, FAT16/FAT32 |
| FIR container | fw2 family; 12-item directory; flasher load base `0x00800000` |

Firmware facts are reverse-engineering results (`[RE]`) and must be reproduced from the user's
own firmware image; no Canon firmware bytes are committed.

## Current implemented features

- **Portable film engine:** 13 film-inspired profiles, linear-light pipeline, tone curves,
  grain, halation/bloom, push/pull, saturation and hue control. Host-tested.
- **Multiple exposure:** linear-light compositor (add, average, lighten, darken, weighted),
  2–9 exposures, tiled/streamed full-resolution path.
- **Low-light processing:** chroma/luma noise reduction, FPN, banding, hot-pixel removal,
  edge-preserving denoise, multi-frame merge (2/4/8/16, stationary and aligned).
- **Real-time preview path:** fixed-point/Q16 and LUT implementation shared with the
  full-resolution pipeline.
- **Host I/O:** PPM plus JPEG/TIFF writer model and EXIF/metadata model.
- **CF-loadable profiles:** `.film` text profile parser with no runtime FPU requirement.
- **Camera-side display/input (flasher context):**
  - CFW display proof of concept (static text in Canon's dialog).
  - Silver Lantern run-time text on the 30D LCD (`sl_text` interface).
  - Quick Control Dial and SET input in the flasher dialog.
  - Freeze fix by moving SL input into Canon's message task.
  - Portable three-entry menu with simulated buttons (`sl_menu`).
- **Diagnostics:** volatile, LED-only diagnostic FIR; no persistent writes.

## Verification status: physical hardware vs. offline

Silver Lantern uses strict evidence tags. Host or emulator success is **never** treated as proof
of camera behaviour.

| Tag | Meaning |
|---|---|
| `[RE]` | Derived from firmware |
| `[DOC]` | Vendor documentation |
| `[SRC]` | Source compiles |
| `[HOST]` | Host test passed |
| `[EMU]` | Emulator run |
| `[EXEC]` | Code executed on a physical 30D |
| `[FEAT]` | Feature works on a physical 30D |
| `[PHOTO]` | Photographic quality validated |

**Physical-hardware results to date**

- `[EXEC]`/`[FEAT]`: volatile diagnostic payload on a 30D (2026-11-30).
- `[FEAT]`: "CFW" displayed on the 30D LCD.
- `[EXEC]`/`[FEAT]`: Silver Lantern run-time text on the 30D LCD.
- `[EXEC]`/`[FEAT]`: Quick Control Dial and SET input in the flasher dialog.
- `[EXEC]`/`[FEAT]`: freeze-fixed message-task input path; no freeze reported in one run.

**Not physically verified**

- No resident runtime has completed normal camera startup.
- No film simulation, multiple exposure, low-light, fusion or Live View feature has run on
  the camera.
- No `[PHOTO]` claim exists.
- Live View is only proven to exist as ROM code, not as a working preview.

**Offline verification**

- Engine: 38/38 host tests passed; ARM cross-compile passed.
- FIR packer: byte-exact round trip of Canon's FIR.
- Emulator: runtime boot reaches Canon `usrInit`; CP15 is not modelled.
- Negative controls accompany the SL text and SL input verifiers.

## Progress dashboard

Progress is calculated from the milestone statuses in `ROADMAP.md`: completed milestones count
as 1, active milestones as 0.5, blocked/failed/pending as 0. Thematic bars may share
milestones where a milestone legitimately belongs to more than one area.

| Area | Progress |
|---|---|
| Overall development | `█████████░░░░░░░░░░░` 45% (26.5 / 59) |
| Camera platform | `█████████░░░░░░░░░░░` 47% (7.5 / 16) |
| Normal photography integration | `████░░░░░░░░░░░░░░░░` 20% (1 / 5) |
| Graphical interface | `█████████████░░░░░░░` 67% (4 / 6) |
| RAW development pipeline | `████████░░░░░░░░░░░░` 40% (4 / 10) |
| Film simulations | `██████████░░░░░░░░░░` 50% (3 / 6) |
| Multiple exposure | `████████░░░░░░░░░░░░` 40% (2 / 5) |
| Low-light processing | `████████░░░░░░░░░░░░` 40% (2 / 5) |
| Fusion (12/24 MP) | `░░░░░░░░░░░░░░░░░░░░` 0% (0 / 3) |
| Live View | `█████░░░░░░░░░░░░░░░` 29% (2 / 7) |
| Reliability and recovery | `███████░░░░░░░░░░░░░` 38% (5 / 13) |

Offline implementation is ahead of physical camera verification: no `[FEAT]` or `[PHOTO]` claim
exists for film, multiple exposure, low-light, fusion, Live View, or normal photography.

## Architecture

### Platform

- **Runtime model:** volatile FIR launch through Canon's Firmware-update menu; no bootflag,
  NVRAM or flash write in the current route.
- **Loader:** Canon flasher loads at `0x00800000`; custom code runs at `0x00800030` in the
  flasher context.
- **Resident plan:** standard ML cache-hack approach, hooking `CreateTask("Startup")` at
  `0xFF811328`; not yet implemented or tested.
- **RAM budget:** extension image must fit in the 8 KB reserve at `0x0017E000`; VxWorks pool
  is about 1.39 MB.
- **Safety:** identity fingerprinting instead of ModelID strings; no cross-flashing; no
  persistent state without M4 authorization.

### Photography engine

- Portable C, shared between host and camera.
- Integer/Q16 fixed-point and LUTs for per-pixel work; floating point only in profile setup.
- Linear-light discipline for all compositing and multi-frame work.
- Host PPM I/O; camera replaces I/O with Canon FIO and YUV buffers.
- Platform contract (`docs/PLATFORM_CONTRACT.md`) separates camera-specific code from the
  portable engine.

## Original graphical interface design

The interface is designed around Canon's flasher dialog as a safe, write-free display surface:

- A 560×200 dialog box rendered by Canon's own GUI primitives.
- Up to three 23-character text lines, 22 px cells, 20 px height.
- Run-time text composition with counters and measured rectangles.
- Dial rotation mapped to up/down, SET to select, MENU to back.
- Menu entries: `FILM SIMULATION`, `MULTI EXPOSURE`, `ABOUT`.
- Cursor and selection markers on each line.

See `docs/SL_TEXT.md`, `docs/SL_INPUT.md` and `payload/text/`.

## Film simulations

Thirteen uncalibrated, film-inspired profiles are implemented in `engine/profiles/`. The
pipeline includes black level, white balance, colour correction matrix, tone curve, saturation
and hue, grain, halation/bloom, and push/pull. Profiles are CF-loadable text files.

Film simulation is `[SRC]`/`[HOST]` only. It has not run on the camera and has no `[PHOTO]`
validation.

## Multiple exposure

Linear-light compositing supports add, average, lighten, darken and weighted modes for 2–9
exposures. A tiled/streamed full-resolution path exists for limited RAM. CR2 preservation is
required in the output path but is not yet implemented on camera.

## Low-light processing

The denoise suite includes chroma and luma noise reduction, fixed-pattern noise, banding,
hot-pixel removal, edge-preserving filtering, and noise-as-grain. Multi-frame merge supports
2/4/8/16 frames in stationary and aligned modes. Sensor characterization from real 30D RAWs
and confirmation of any analog AFE gain step remain open.

## Fusion (12/24 MP)

Fusion to 12/24 MP is a **planned** objective only. No implementation exists yet. It depends
on multi-frame alignment, sensor characterization and a verified frame-acquisition path.

## Planned Live View

The 30D ROM contains the genuine `LiveviewImagePass` engine and `SetLvFrameRateTime`. The
20D and 20Da 2.0.3 firmware images are byte-identical, and Canon exposed Live View on the
20Da only as a 5×/10× cropped, 30-second, manual-focus focus aid. A full-field composition
preview is not demonstrated. Silver Lantern will not substitute a simulated preview for Live
View.

## Non-destructive RAM-resident architecture and power-loss resilience

- Current route runs in Canon's flasher context and writes nothing persistent.
- No bootflag, NVRAM, firmware flash or setting is modified by the verified route.
- Power loss during the verified route leaves the camera booting stock 1.0.6.
- The resident runtime is planned to occupy an 8 KB RAM reserve and use a cache hook.
- Bootflag-based autoload is blocked by M4 and remains unauthorized.
- Power loss during a future bootflag write could leave flash erased (enabled), so that
  path requires full battery/AC, a Skeptic pass and explicit authorization.

## Known limitations and unresolved engineering challenges

- The resident runtime has not achieved normal camera startup.
- `create_task_cmd_shell` cache-patch address is not pinned for the 30D.
- Bootflag and bootloader entry addresses are not fully verified on the 30D.
- Message-task stack headroom is unconfirmed.
- MENU and Main Dial send no key message in the flasher dialog.
- Full-field Live View is unproven.
- Film profiles are uncalibrated approximations.
- Performance budgets on DIGIC II are unbenchmarked.
- Fusion is unimplemented.
- No `[PHOTO]` validation exists.

## Build instructions

### Engine

```sh
cd engine
make test        # 38 assert-based checks
make             # build sl CLI and test runner
make cross       # compile all engine sources for ARM (armv5te soft-float)
./sl film profiles/velvia50.film in.ppm out.ppm
./sl expo add out.ppm a.ppm b.ppm
```

### Payload FIR (requires Canon firmware image, not committed)

```sh
python tools/sl_text_fir.py <30d00106.fir> <decrypted 30d00106> build/text/sl_text.bin out/30D00107.FIR
python tools/test_sl_text_fir.py <30d00106.fir> <decrypted 30d00106> build/text/sl_text.bin
```

### Verification

```sh
python -m pytest engine/tests
```

## Repository structure

```text
PROJECT_STATE.md HARDWARE_MAP.md RESEARCH.md ROADMAP.md
VERIFICATION.md  RISK_REGISTER.md AGENTS.md  THIRD_PARTY_LICENSES.md
FIR_MANIFEST.md
engine/     portable C image engine + 13 profiles + tests
payload/    camera-side diagnostic, text, input and runtime code
tools/      FIR decrypt/dissect/build/test tools and firmware analysis
firmware/   derived address maps (no Canon firmware bytes)
docs/       film engine, platform state, validation procedures, Skeptic reviews
artifacts/  local-only recovered research artifacts (git-ignored)
build/      local build outputs (git-ignored)
```

## Development pre-release

A development pre-release containing project-generated FIR artifacts is published through
GitHub Releases for this private repository. See `FIR_MANIFEST.md` for hashes,
classifications and safety notes. Failed and experimental candidates are clearly separated
from usable candidates and are not safe for deployment.

## Verification discipline

Every claim carries an evidence tag. Host and emulator success is never treated as proof of
camera behaviour. There are currently no `[PHOTO]` claims and no `[FEAT]` claims for film,
multiple exposure, low-light, fusion or Live View.