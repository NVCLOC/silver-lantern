# Silver Lantern FIR release — v0.1.0-alpha

**Verdict: WITHHELD. No deployable alpha FIR exists for this release, by design.**

`GATE.json` is authoritative. This release was built and verified offline, but the release gate
refused to publish a deployable artifact because no evidenced normal-operation loading
architecture exists for the EOS 30D. The only working delivery channel on this body is Canon's
Firmware-update menu, and a FIR launched from that menu is not normal operation.

## Why there is no deployable artifact

Two independent blockers, both recorded in `GATE.json`:

1. **Loading architecture.** `LOADING_EVIDENCE.json` lists all four candidates from
   `docs/NORMAL_BOOT_FEASIBILITY.md`. Route A (menu-launched FIR) has no power-on trigger and
   cannot be resident while Canon shoots. Route B (bootflag / `AUTOEXEC.BIN`) is the only
   normal-boot candidate, and all nine of its required criteria lack `[EXEC]`
   (`docs/RELEASE_READINESS_LEDGER.md` §3). Route C is structurally rejected. Route D failed three times on
   hardware. The gate accepts only a normal-boot entry whose required prerequisites all carry
   `[EXEC]` evidence, so route A can never qualify, even if relabelled.
2. **Payload.** The container carries the reference diagnostic, not the alpha payload. The
   integrated runtime ARM build has no evidenced 30D loader (R-24), so it cannot be placed in
   a container today. A diagnostic or menu-only FIR is not the alpha and is not a substitute
   for it.

## What was verified in this run

| Stage | Result |
|---|---|
| Stock container | Canon 1.0.6 decrypt/re-encrypt **byte-identical** through the fw2 key tables; ModelID `0x80000234`; 12-item directory; checksum; Canon's own FIR check accepts it and rejects a corrupted copy |
| Compatibility | FIR load base `0x00800000` re-derived from the stock flasher's cstart; payload run base `0x00800030`; 4/4 identity fingerprint points match `MAIN_FIRMWARE` (one-word control rejected); version `1.0.7 > 1.0.6` |
| Container build | Two clean builds byte-identical; 432-byte payload, 480-byte container |
| ARM executable | `make -C runtime arm` + `make -C arm_alpha arm` twice, byte-identical; `armv5te`, soft-float, Version5 EABI; stack gate (≤1 KB/frame) and libc gate passed |
| Artifact integrity | Payload region byte-exact, checksum recomputed, self-re-encryption identical, no image-absolute literals; transition audit: 10/10 facts, 10/10 fact controls, 10/10 synthetic controls live; the container trips only rule `S` (it replaces Canon's flasher), with **0 flash writes and no boot handover** in emulation |
| Reproducibility | Rebuilt container equals the archived hardware-verified diagnostic `dfb5dc6f…9dbf`; the committed records reproduce byte-for-byte across runs |

## Artifacts (staged under `dist/`, git-ignored)

| Artifact | SHA-256 | Status |
|---|---|---|
| `reference/30D00107.FIR` | `dfb5dc6f2a1b38ecdda70c0124787491e1ec62dc2f9507464caa00ecf1029dbf` | withheld research fixture; **not the alpha** |
| `reference/sl_diag.bin` | `7d228a38d62a7009f5c6b5a243f1d78ec2727c5fa9302c532758e45156169533` | reference diagnostic payload |
| `arm/libslruntime.a` | `2226fbe393671af8e5750bae87c8c7bd56ed603bacb14051088eafc7b7e9664f` | portable runtime library, armv5te |
| `arm/sl_30d.o` | `419beaee0fa0d2ff7b2a05b3f34634abe1ee1b45948d84091d79c79bfa31a0e6` | 30D platform adapter |
| `arm/sl_alpha.elf` | `8edbcfa55c30f0c310ff66695eae4ae9e081c3023e0a2967ed22606a523cdaae` | integrated alpha executable (qemu-arm, SIMULATED services); not firmware |

## Reproduce

```bash
python3 tools/fir_release.py \
    --official-fir artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
    --official-dec artifacts/recovery/30d106.dec
# exit 2 = all checks passed, release withheld by the gate

python3 tools/test_fir_release.py \
    --official-fir artifacts/recovered_scratchpad/fw_dl/fir/30d00106.fir \
    --official-dec artifacts/recovery/30d106.dec
```

`python3 tools/fir_release.py --gate-only` re-evaluates the committed gate without any Canon
input and fails if `GATE.json` no longer matches `LOADING_EVIDENCE.json`.

`SOURCE_DATE_EPOCH` defaults to the commit time, so re-running at the same commit reproduces
`GATE.json`, `MANIFEST.json`, `BUILD_INFO.json` and `SHA256SUMS` byte-for-byte. `BUILD_INFO.json`
records the commit the tree was built from, so a rebuild after a new commit can differ only in
that field. `SHA256SUMS` lists the staged files; its paths are relative to
`dist/silver-lantern-v0.1.0-alpha-fir-<platform>/`.

## What would change the verdict

1. Route B evidence, all at `[EXEC]`, each cited: bootloader marker semantics, card markers,
   MPU acknowledgement in a bootloader-started session, the card-removal fallback, an observed
   `DisableBootDisk`, a sector-0/sector-1/ROM-manager backup, shooting coexistence, the alpha
   payload itself starting at normal power-on, and Canon's own shooting preserved.
2. The alpha payload built into a loader form that entry accepts (an autoload binary, not a FIR
   updater payload), with measured code space, RAM and stack (R-24).
3. Every persistent step behind the M4 gate (`AGENTS.md`), with a reversible path.

No camera, CF card, flash, NVRAM or MPU was accessed or written to produce this release.
Nothing here is a camera behaviour claim: see `docs/FIR_RELEASE.md` §6 for the evidence limits.
