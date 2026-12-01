# Host Release Pipeline (v0.1.0-alpha)

This document describes the reproducible **host-only** build and release pipeline
for Silver Lantern.

## Scope

The host release packages:

- Host engine binaries: `sl`, `slsim`
- Film profiles: `engine/profiles/*.film`
- Official V3 branding assets: `assets/branding/`
- Capability and release documentation
- Build manifests and SHA-256 component hashes

It intentionally does **not** package:

- Canon firmware/FIR images, decrypted firmware, or Canon updater tools
- Private RAW/CR2 fixtures
- Camera installation procedures
- Any claim of camera runtime readiness

## Build

Run from repository root (WSL/Linux, per AGENTS.md):

```bash
python3 tools/build_host_release.py
```

Options:

```bash
python3 tools/build_host_release.py --jobs 4
python3 tools/build_host_release.py --skip-build   # stage/hash existing engine binaries
python3 tools/build_host_release.py --skip-tests   # not recommended for release
```

The build script:

1. Builds the host engine (`make -C engine clean && make -C engine -jN`).
2. Runs host engine tests (`make -C engine test`) unless `--skip-tests`.
3. Stages release files under `dist/silver-lantern-v<VERSION>-host-<platform>/`.
4. Writes `MANIFEST.json`, `SHA256SUMS`, and `BUILD_INFO.json`.
5. Copies manifest files to `release/host/v<VERSION>/` for versioned tracking.

## Smoke tests

Run automated smoke tests against a staged release:

```bash
python3 tools/smoke_host_release.py dist/silver-lantern-v0.1.0-alpha-host-linux-x86_64
```

Smoke tests verify:

- Required release files exist.
- `MANIFEST.json` component hashes match files.
- `SHA256SUMS` entries match files.
- `sl` and `slsim` execute on host.
- `sl film` can process a generated PPM with an included profile.
- `sl expo` can composite generated PPM inputs.
- Capability documentation is present and contains host/camera boundary markers.

Smoke tests are **host-only**. They do not validate camera behavior.

## Reproducibility notes

- `BUILD_INFO.json` records git commit, source date epoch, platform, Python,
  compiler/make/uname output, and build commands.
- Binary hashes depend on host toolchain/libc/environment. Reproducing the same
  hashes requires the same environment.
- `SOURCE_DATE_EPOCH` is taken from the git commit timestamp when not set.
- The release is source-traceable through git commit + manifest hashes.

## Release verification checklist

- [ ] Built from clean `master` state (ignoring unrelated user changes).
- [ ] `python3 tools/build_host_release.py` completed.
- [ ] `python3 tools/smoke_host_release.py <stage>` passed.
- [ ] `docs/CAPABILITIES.md` distinguishes working host features from unverified camera features.
- [ ] No Canon firmware/decrypted/private fixtures included.
- [ ] `release/host/v0.1.0-alpha/MANIFEST.json` and `SHA256SUMS` updated.
- [ ] Changes committed and pushed (if requested).
