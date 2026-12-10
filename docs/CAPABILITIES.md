# Silver Lantern v0.2.0-alpha — Capability Matrix

This document defines what the **v0.2.0-alpha host-only release** can and cannot do.
It is a capability boundary, not a roadmap promise.

## Evidence tags

| Tag | Meaning | Camera/runtime implication |
|---|---|---|
| `[SRC]` | Source implemented / compiles | None by itself |
| `[HOST]` | Passed on a development host | No camera behavior implied |
| `[EMU]` | Passed in emulator / Unicorn harness | No camera behavior implied |
| `[EXEC]` | Custom code executed on physical EOS 30D | Scoped to tested artifact only |
| `[FEAT]` | Camera feature demonstrated on physical EOS 30D | Scoped to tested artifact only |
| `[PHOTO]` | Photographic output quality validated | Not present for this release |
| `[RE]` | Reverse-engineering fact from firmware/image | Not runtime proof |
| `[DOC]` | Documentation/manual fact | Not runtime proof |

**Rule:** host/emulator success is never evidence of camera compatibility.

## Working host features (this release)

These features are built and smoke-tested in the host release pipeline.

| Capability | Status | Evidence | Notes |
|---|---|---|---|
| Host build pipeline produces staged release artifacts | Working host | `[HOST]` `tools/build_host_release.py` | Builds engine, runs engine tests, stages dist, emits manifests/hashes. |
| Build manifest and component SHA-256 hashes | Working host | `[HOST]` `MANIFEST.json`, `SHA256SUMS`, `BUILD_INFO.json` | Records git commit, toolchain, platform, component hashes. |
| Automated host smoke tests | Working host | `[HOST]` `tools/smoke_host_release.py` | Validates staged artifacts, manifest integrity, CLI execution, basic image operations. |
| Engine CLI `sl film` | Working host | `[HOST]` engine tests + smoke test | Applies `.film` profiles to PPM input. Portable image math only. |
| Engine CLI `sl expo` | Working host | `[HOST]` engine tests + smoke test | Multi-frame exposure composite in linear light. |
| Engine CLI `sl merge` | Working host | `[HOST]` engine tests + smoke test | Multi-frame average merge / NR foundation. |
| Engine CLI `slsim` | Working host | `[HOST]` build + smoke test | Host simulator CLI built; behavior limited to implemented host paths. |
| Film profile loading (`engine/profiles/*.film`) | Working host | `[HOST]` engine tests | 13 film-inspired profiles included. Profiles are uncalibrated approximations, not calibrated physical-film emulation. |
| Portable color/fixed-point/image math | Working host | `[HOST]` `engine/tests/run` | Includes linear-light invariants, tone/profile checks, fixed-point bounds. |
| RAW decode/development host path (where tested) | Working host (scoped) | `[HOST]` engine tests; fixture-dependent tests marked/handled by suite | Genuine Canon CR2 fixture validation is environment-dependent; no private fixtures are packaged. |
| JPEG encoder host path | Working host | `[HOST]` `test_jpeg_stream`, `test_film_jpeg` | Baseline 4:2:0 JPEG encode/decode checks on host. |
| Official V3 branding assets | Working host/package asset | `[DOC]`/asset inclusion | V3 Shutter Lantern mark included under `assets/branding/`; not a camera UI feature claim. |
| Offline ARM alpha executable | Working host + emulated target | `[SRC]` `[HOST]` `[EMU]` `tools/arm_alpha_build.py` | One authoritative target linking the portable runtime, 30D adapter, GUI, MPU decoder, simulated platform and **emulated** service body. 82 checks on host and `armv5te`/qemu-arm, 17/17 negative controls, reproducible double build, memory split (portable runtime vs emulated platform). Photography frozen. Not a firmware installer. |

## Unverified / not claimed for camera

These items are **not** working camera features in this release. They must not be
marketed or documented as camera-ready.

| Capability | Status | Evidence boundary | Why not claimed |
|---|---|---|---|
| Normal camera boot with Silver Lantern resident | Unverified / not working | `[EMU]` partial, hardware warm restart failed | Warm-restart/resident runtime did not restore normal operation; physical testing paused. |
| Persistent install / bootflag / flash writing | Not authorized / unverified | `[DOC]`/`[RE]` only | No M4 self-review pass; no persistent install procedure is released. |
| Camera Live View | Unverified | `[RE]`/`[DOC]` presence only | ROM path exists; full-field composition preview, fps, thermal limits unproven. |
| Camera film simulation UI/runtime | Unverified | `[HOST]` engine only | Host math does not prove on-camera integration/performance/UI. |
| Camera multiple exposure / low-light / Fusion features | Unverified | `[HOST]`/`[SRC]` foundations | No end-to-end camera capture/develop workflow. |
| Automatic CF startup loading | Unverified / unsupported | `[RE]` research | No established normal-startup CF autoload path without protected internal changes. |
| Reliable camera input across all controls | Partial / unverified | `[FEAT]` scoped + `[RE]`/`[EMU]` map | Rear Quick Control Dial and SET demonstrated in updater context; the normal-operation map names MENU `0xA0`, INFO `0xA1`, PLAY `0xA4`, SET `0xA6`, dials `0xA9`/`0xAA`, with other controls unlabelled (`docs/NORMAL_INPUT_30D.md`); no normal-operation hardware key log; stack headroom/soak open. |
| Updater-context display/input as general runtime | Scoped only | `[EXEC]`/`[FEAT]` volatile experiments | Demonstrations occurred in Canon updater/diagnostic contexts, not normal shooting runtime. |
| Photographic quality / color calibration | Unverified | `[HOST]` only | Profiles are uncalibrated approximations; no `[PHOTO]` validation. |
| Safe recovery from arbitrary firmware/install failures | Not claimed | `[DOC]` risk register | Recovery matrix is incomplete; do not assume official updater can repair all states. |
| Camera-side 30D service body | Missing | `[RE]`/`[HOST]` boundary only | Only `sl_30d_emu.c` (SIMULATED) implements display/input/RAM/card/log; no camera GUI_CTX, MPU, reserve or storage implementation exists. |
| Persistent installation from the alpha build | Not provided | `[SRC]` manifest flag | The alpha output is a host executable and an armv5te ELF; it contains no FIR, bootflag, flash or card write path. |

## Release safety boundary

- This is an **alpha host release** for development and validation.
- Do **not** treat any included host artifact as a camera firmware installer.
- Do **not** treat archived FIRs in `FIR_MANIFEST.md` as deployment recommendations.
- Proprietary Canon firmware, decrypted firmware images, private RAW fixtures, and
  credentials are excluded.

## Verification summary

- Host engine tests: executed by `make -C engine test` during build (unless explicitly skipped).
- Host smoke tests: executed by `tools/smoke_host_release.py` against staged release artifacts.
- Camera claims: unchanged from `PROJECT_STATE.md` and `VERIFICATION.md`; this release adds no `[EXEC]`, `[FEAT]`, or `[PHOTO]` claims.
