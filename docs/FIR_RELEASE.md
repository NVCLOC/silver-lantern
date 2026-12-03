# Offline FIR Release Pipeline (v0.1.0-alpha)

Pipeline: `tools/fir_release.py`. Regression and negative controls:
`tools/test_fir_release.py`. Release request: `release/fir/v0.1.0-alpha/RELEASE.json`.
Loading-architecture evidence: `release/fir/v0.1.0-alpha/LOADING_EVIDENCE.json`.

This document describes the **offline** FIR release path and the gate that decides whether a
release may be published. Nothing here accesses a camera, a CF card, the flash, NVRAM or the
MPU. No artifact in this pipeline has run on hardware.

## 1. What the pipeline does

| Stage | Check | Reused tooling |
|---|---|---|
| 1. Stock container | The operator's Canon 1.0.6 FIR is the pinned file; ModelID `0x80000234`, `0x30` header, version `1.0.6`, checksum, and a decrypt/re-encrypt that is **byte-identical** through the published fw2 key tables. Canon's own FIR check (`0x801624`, Unicorn) must accept the stock image and reject a corrupted copy | `tools/cfw_fir.py` (`load`, `fsum`, `emulate_check`), `tools/fir_build.py` (`roundtrip_ok`) |
| 2. Compatibility | The FIR load base is re-derived from the stock flasher's own cstart (`SP=0x1900`, `ldr pc,=0x008000BC`) instead of being assumed; the payload run address is `load_base + 0x30`; the runtime identity fingerprint (`payload/src/stubs_30d_106.h`) must match the `MAIN_FIRMWARE` item, with a one-word negative control; the candidate version must pass the update version gate (`1.0.7 > 1.0.6`) | `payload/src/stubs_30d_106.h`, `HARDWARE_MAP.md` §3 |
| 3. Container build | The reference payload is built by the existing `payload/build.sh`; the container is assembled by `fir_build.build` (stock `0x30` header, payload in the flasher slot, version string, `~sum` checksum, re-encryption). **Two clean builds must be byte-identical** | `payload/build.sh`, `tools/fir_build.py` |
| 4. ARM executable | The portable runtime build (`make -C runtime arm`, stack and libc gates) and the one integrated alpha executable (`make -C arm_alpha arm`, `docs/EMBEDDED_ARCHITECTURE.md`) are built twice; `sl_30d.o` must be `Tag_CPU_arch: v5TE` and `sl_alpha.elf` must be ARM, Version5 EABI, soft-float. Both builds must hash identically | `runtime/Makefile`, `arm_alpha/Makefile`, `arm-none-eabi-gcc` |
| 5. Artifact integrity | The built container is decrypted again and re-checked: ModelID, checksum, header fields, `data_offset == 0x30 + payload`, payload region byte-for-byte, size against the stock flasher region, self-re-encryption. `transition_audit` must find exactly `S` (it replaces Canon's flasher by design) and no `H` (boot hand-over), `F` (flash store), `M` (intercom) or `C` (cache state) violation. The auditor's own facts, fact controls and synthetic controls must pass on the same run | `tools/transition_audit.py` |
| 6. Reproducibility | Payload, container and ARM artifacts are compared across two clean builds. The rebuilt container is also compared with the archived hardware-verified diagnostic (`dfb5dc6f…9dbf`); drift fails the run unless `--allow-reference-drift` is given, and is recorded either way | `FIR_MANIFEST.md` entry 1 |
| 7. Loading gate | The artifact's **own** loading route must be an evidenced normal-operation route, and the container must carry the alpha payload. See §3 | `release/fir/v0.1.0-alpha/*.json` |

Run from the repository root (WSL/Linux, per `AGENTS.md`):

```bash
python3 tools/fir_release.py \
    --official-fir artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
    --official-dec artifacts/recovery/30d106.dec
python3 tools/test_fir_release.py \
    --official-fir artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
    --official-dec artifacts/recovery/30d106.dec
python3 tools/fir_release.py --gate-only     # re-evaluate the committed gate, no Canon files
```

Exit status: `0` deployable artifact published, `2` every check passed but the release is
**withheld** by the gate, `1` a check failed.

## 2. Inputs and what is never committed

The stock FIR, its decryption and the fw2 key tables are the operator's own Canon files. They
are read at run time and never stored in the repository (`.gitignore`: `*.FIR`, `*.fir`,
`*.dec`, `artifacts/`). `tools/cfw_fir.py` pins their SHA-256 values, so a different or
modified file is refused rather than silently accepted.

The staged tree under `dist/` is git-ignored. Only the release **records** are committed:
`GATE.json`, `MANIFEST.json`, `BUILD_INFO.json`, `SHA256SUMS` in `release/fir/v0.1.0-alpha/`.

## 3. The loading gate

`LOADING_EVIDENCE.json` lists the four loading candidates from
`docs/NORMAL_BOOT_FEASIBILITY.md` with their required prerequisites and the evidence level of
each. The gate is structural, not a flag:

1. The route's entry must be the normal-operation entry (`bootflag-autoload`). A route that
   starts from the Firmware-update menu can never qualify, regardless of what it displays.
2. The route must start at normal power-on.
3. **Every** required prerequisite must carry `[EXEC]` evidence (custom code demonstrably ran
   on a physical 30D). `RE`, `HOST`, `EMU`, `SIBLING`, `COMMUNITY`, `UNKNOWN`, `FAILED` and
   `BLOCKED` do not count.
4. Every required prerequisite must cite a file that exists in this repository.
5. The declared artifact form must be the form that entry requires.
6. The container must carry the **alpha** payload (`runtime-arm`). A container carrying the
   reference diagnostic — or any menu or updater-session payload — is not the alpha.
7. The normal-operation entry's minimum acceptance criteria (`ALPHA_CRITERIA`,
   `docs/RELEASE_READINESS_LEDGER.md` §3) are fixed in code. Each must be listed in the
   evidence file, counts as required whatever its `required` flag says, and must carry `EXEC`.
8. The request must declare what the pipeline actually builds (`reference-diag`, `fir-updater`).
   Relabelling the payload or the form is a check failure, in full and `--gate-only` mode.

Today: route A (menu-launched FIR) starts only inside Canon's update session and cannot be
resident while Canon shoots; route B (bootflag/AUTOEXEC.BIN) is the only normal-boot candidate
but all nine of its required criteria lack `EXEC` (`UNKNOWN`, `SIBLING`, `RE` or `BLOCKED`); route C is
structurally rejected; route D failed three times on hardware. **No route passes, so no
deployable alpha is produced.** `GATE.json` records the verdict, the per-route missing
evidence and eight controls, including one that proves the gate *can* pass (a synthetic route B
with all prerequisites at `EXEC`) and one that proves a fully evidenced route still does not
publish the reference container. `--gate-only` re-evaluates the committed record and fails if
`GATE.json` no longer agrees with the evidence file; it needs no Canon inputs.

### Why a menu demonstration is not a substitute

The one working delivery channel on this body is Canon's update session, which is exactly why
the earlier text/input experiments ran there. Packaging that channel as "the alpha" would claim
a normal-operation product from a mode that has no power-on trigger, no shooting coexistence
and no evidenced way back. The gate blocks it mechanically in two independent ways: the route
entry requirement (1) and the payload requirement (6). The `not_a_substitute` field in
`GATE.json` states the same rule in the release record.

## 4. What this release contains when withheld

```
dist/silver-lantern-v0.1.0-alpha-fir-<platform>/
  reference/30D00107.FIR      reference diagnostic container (fixture, not the alpha)
  reference/sl_diag.bin|.elf  the payload it carries
  arm/libslruntime.a          integrated runtime, armv5te, stack + libc gates passed
  arm/sl_alpha.elf            integrated alpha executable (qemu-arm; not firmware)
  arm/sl_30d.o                30D platform adapter object
  checks/*.json               derived facts: stock container, compatibility, container audit
  logs/*.log                  build logs
  GATE.json MANIFEST.json BUILD_INFO.json SHA256SUMS

The release records cover only build outputs and derived facts, so editing a document cannot
change an artifact hash. The method document stays in `docs/FIR_RELEASE.md`.
```

The directory name is the same whether the gate passes or withholds; `GATE.json` and
`MANIFEST.json` carry the verdict. The pipeline never stages a deployable container: it can
only build the reference diagnostic, so a deployable verdict is unreachable until an alpha
payload builder and its autoload form exist. The reference container is staged under
`reference/` precisely so it is never mistaken for a deliverable.

## 5. Reproducibility

- The container embeds no timestamp. Its bytes depend only on the pinned stock file, the
  payload build and the version string, so it reproduces bit-for-bit across hosts with the same
  `arm-none-eabi-gcc`. This run reproduces the archived hardware-verified diagnostic exactly.
- ARM artifact hashes depend on `arm-none-eabi-gcc`; the version is recorded in
  `BUILD_INFO.json`. The build is deterministic for a given toolchain (`ar` writes
  deterministic archives; no path or time is embedded).
- `SOURCE_DATE_EPOCH` (default: the commit time) affects only `BUILD_INFO.json`, never an
  artifact, so a rebuild at the same commit reproduces the committed records.
- Records are built from a **clean committed tree** (`git_tree_clean: true`), then committed
  alone in the next commit, so `git_commit` names a tree that contains the pipeline. Build
  logs drop the checkout path. A rebuild in another checkout differs only in `git_branch`
  (`docs/RELEASE_READINESS_LEDGER.md` §7).
- The release records, this document and the two pipeline tools are pinned to LF in
  `.gitattributes`, so their hashes do not depend on the checkout's line-ending conversion.

## 6. Evidence limits

- Every check here is `[HOST]`/`[RE]`: Unicorn emulation, static parsing and cross-compilation.
  Host or emulator success is never evidence of camera compatibility (`AGENTS.md`,
  `PROJECT_STATE.md`).
- The update version gate, the identity fingerprint and the load-base derivation are checked
  against the firmware image, not against a camera. The stock FIR being accepted by Canon's own
  emulated check is a model of that check, not a hardware run.
- No deployment, no flash write, no NVRAM write, no card write and no MPU message is performed
  or proposed by this pipeline.
- Self-review for this pipeline: `VERIFICATION.md`, "Offline FIR release pipeline"; open risks
  `R-24` (no loader) and `R-40` (release gate blocks the alpha).
