# FIR Manifest — Silver Lantern

## Current artifact status (2026-12-03)

This manifest remains the historical engineering archive inventory. It is not a list of current installers. The [hardware branch verification ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md) records the later Q2 bootflag FIR and native Q3-Q6b AUTOEXEC artifacts, with hashes and physical observations. The intended resident extension uses native CF startup rather than repeated updater launches. Both formal release gates remain WITHHELD. No release files, hashes or deployment authorizations are changed by this documentation update.

---


Development pre-release manifest for project-generated Canon EOS 30D firmware-update
(`30D00107.FIR`) artifacts. Canon firmware and proprietary firmware-update tools are
**not** redistributed. Only Silver Lantern's own generated FIR containers are included.

## Privacy and redistribution restrictions

- The repository remains private.
- Canon firmware bytes, decrypted firmware images, Canon manuals and Canon firmware-update
  tools are excluded from the repository and from this release.
- The FIRs below are Silver Lantern containers that reuse Canon's 1.0.6 flasher as a
  carrier. They are provided for research, verification and historical record only.
- No FIR here is safe to deploy merely because it is archived. Classifications below must
  be respected.

## Summary

| # | Archived path | SHA-256 | Size (bytes) | Classification |
|---|---|---|---:|---|
| 1 | `build/30D00107.FIR` | `dfb5dc6f2a1b38ecdda70c0124787491e1ec62dc2f9507464caa00ecf1029dbf` | 480 | Verified (volatile diagnostic only) |
| 2 | `build/runtime/30D00107.FIR` | `e78b56197ec21d0eeea18ebfb0446d6f8721d32a2834123af2260c325e3b943f` | 1638 | Failed (warm restart) |
| 3 | `artifacts/alt_builds/30D00107_DRAW1.FIR` | `c84367a34163d223a31aba1ad2c1e00c9a556e09c74c40b4c6f4652f111e5ac7` | 2050 | Failed/superseded |
| 4 | `artifacts/candidates/cfw/30D00107.FIR` | `92fdf14bfc2a9eb8d8d4d43728ee8949da331416df0679edbdec58bab6fbb9a1` | 1067464 | Verified (display method only) |
| 5 | `artifacts/candidates/draw0/30D00107.FIR` | `361de5487b86634d6bdc19d4c44d7e5ab6002d0fb8a2e00025de9efa19a1cc2e` | 1662 | Experimental (isolation evidence) |
| 6 | `artifacts/candidates/isolation/30D00107.FIR` | `349bb475575f1e0ee8e72ed092f7ac9520feb230ac57eae0fa0749c07cd4e7cb` | 392 | Experimental (hardware result not recorded) |
| 7 | `artifacts/candidates/resident/30D00107.FIR` | `e6a382d872cfc051f6fad2976751ed6210191ed6fd1406bc8dbb03b7613f3841` | 728 | Failed (no normal operation) |
| 8 | `artifacts/candidates/sl_input/30D00107.FIR` | `3206788aabe806c0e7971a358e36c17fb6a807696221cce4e53f47590b851990` | 1068608 | Verified with known defect (intermittent freezes) |
| 9 | `artifacts/candidates/sl_input_stack/30D00107.FIR` | `d4c272eb4242d76796cd3609fae59397b515db282ffaa02ac649e64257c85411` | 1068792 | Verified (input works; stack headroom unconfirmed) |
| 10 | `artifacts/candidates/sl_input_task/30D00107.FIR` | `84d85890c297155408b3aef431f45d57ccdf8a7f4fc45b8e929221977c694432` | 1068600 | Verified (freeze fix, no freeze reported) |
| 11 | `artifacts/candidates/sl_text/30D00107.FIR` | `f8f7a27b13d9b0f3078a5bc3a517146cbf091a0069d9f73d233c80ee41e0fd31` | 1068304 | Verified (run-time text) |
| 12 | `artifacts/recovered_scratchpad/sl_rt/30D00107.FIR` | `e78b56197ec21d0eeea18ebfb0446d6f8721d32a2834123af2260c325e3b943f` | 1638 | Duplicate of #2 (superseded recovery copy) |
| 13 | `artifacts/candidates/sl_input_stack_fix/30D00107.FIR` | `951ec3d69e4f9db8a2987276d780925b74c83369af10de31a8b15a28a3ba02f6` | 1068836 | Experimental (offline-verified; not run on camera; not in `dev-prerelease`) |

## Detailed entries

### 1. `build/30D00107.FIR`

- **SHA-256:** `dfb5dc6f2a1b38ecdda70c0124787491e1ec62dc2f9507464caa00ecf1029dbf`
- **Size:** 480 bytes
- **Source commit:** master history; diagnostic payload present in initial commit and unchanged in current master.
- **Build configuration:** `payload/src/diag.c`, freestanding ARM, diagnostic only; writes only CF lamp `0xC02200A0` bit 1 plus stack.
- **Purpose/functionality:** volatile diagnostic: fingerprint check for 30D firmware 1.0.6, LED heartbeat, no persistent writes.
- **Physical/offline verification:** `[EXEC]` on 2026-11-30 (volatile diagnostic only). `[HOST]` store audit confirms no ROM calls and no persistent writes.
- **Known defects/limitations:** scoped to diagnostic only; no resident runtime, no photography feature.
- **Classification:** Verified, but volatile diagnostic only.

### 2. `build/runtime/30D00107.FIR`

- **SHA-256:** `e78b56197ec21d0eeea18ebfb0446d6f8721d32a2834123af2260c325e3b943f`
- **Size:** 1638 bytes
- **Source commit:** `627faba` (master) / runtime source in `payload/runtime/`.
- **Build configuration:** `payload/runtime/{entry.S, boot.c, task.c, rom30d.h, link.ld}`, ARMv5TE soft-float.
- **Purpose/functionality:** warm restart of Canon firmware with a resident Silver Lantern task.
- **Physical/offline verification:** `[EMU]` reaches `usrInit`; hardware tests A/A2 failed to restore normal operation.
- **Known defects/limitations:** frozen menu or black LCD; no shooting; pool/sub-MCU cause unproven; superseded by cache-hook design.
- **Classification:** Failed.

### 3. `artifacts/alt_builds/30D00107_DRAW1.FIR`

- **SHA-256:** `c84367a34163d223a31aba1ad2c1e00c9a556e09c74c40b4c6f4652f111e5ac7`
- **Size:** 2050 bytes
- **Source commit:** runtime candidate family, DRAW=1 variant.
- **Build configuration:** same as #2 with `SL_DRAW_BANDS=1`.
- **Purpose/functionality:** alternative warm-restart build with framebuffer band drawing enabled.
- **Physical/offline verification:** not accepted as a successful camera run; retained as comparison build.
- **Known defects/limitations:** same warm-restart failure; band drawing was later isolated as not the sole cause.
- **Classification:** Failed/superseded.

### 4. `artifacts/candidates/cfw/30D00107.FIR`

- **SHA-256:** `92fdf14bfc2a9eb8d8d4d43728ee8949da331416df0679edbdec58bab6fbb9a1`
- **Size:** 1067464 bytes
- **Source commit:** `7394ae8` (tag `cfw-display-baseline`).
- **Build configuration:** Canon 1.0.6 flasher with 55 changed error-dialog string bytes only.
- **Purpose/functionality:** display "CFW" using Canon's own flasher GUI error path.
- **Physical/offline verification:** `[FEAT]` on 2026-11-30; photo `docs/evidence/cfw_lcd_2026-11-30.jpg`.
- **Known defects/limitations:** display method only; no custom instruction execution; no photography feature.
- **Classification:** Verified (display method only).

### 5. `artifacts/candidates/draw0/30D00107.FIR`

- **SHA-256:** `361de5487b86634d6bdc19d4c44d7e5ab6002d0fb8a2e00025de9efa19a1cc2e`
- **Size:** 1662 bytes
- **Source commit:** `40d8ba2` (tag context) / `97e3c68`.
- **Build configuration:** runtime build with `SL_DRAW_BANDS=0`.
- **Purpose/functionality:** isolation test determining whether framebuffer band writes caused the freeze.
- **Physical/offline verification:** `[EMU]` reproduces clone entry; hardware isolation test completed with clean recovery. Freeze not caused by band drawing.
- **Known defects/limitations:** runtime still did not restore normal shooting; heuristic 64-byte read remains.
- **Classification:** Experimental (isolation evidence).

### 6. `artifacts/candidates/isolation/30D00107.FIR`

- **SHA-256:** `349bb475575f1e0ee8e72ed092f7ac9520feb230ac57eae0fa0749c07cd4e7cb`
- **Size:** 392 bytes
- **Source commit:** `3ad9c1c`.
- **Build configuration:** MMIO setup plus jump to Canon reset vector `0xFF810000`; no cache fake.
- **Purpose/functionality:** determine whether jumping to Canon's reset vector from the FIR context works.
- **Physical/offline verification:** procedure documented; hardware result not recorded in the repository.
- **Known defects/limitations:** no normal-operation evidence recorded.
- **Classification:** Experimental.

### 7. `artifacts/candidates/resident/30D00107.FIR`

- **SHA-256:** `e6a382d872cfc051f6fad2976751ed6210191ed6fd1406bc8dbb03b7613f3841`
- **Size:** 728 bytes
- **Source commit:** `40d8ba2` / resident candidate family.
- **Build configuration:** cache-hook build, hook at `0xFF811328`, no warm restart.
- **Purpose/functionality:** resident payload with I-cache hook and LED heartbeat only.
- **Physical/offline verification:** Skeptic review approved for FIR-first test; no normal-operation evidence recorded.
- **Known defects/limitations:** no hardware cache lockdown; task in image-buffer RAM; bootflag not used.
- **Classification:** Failed/experimental (no normal operation recorded).

### 8. `artifacts/candidates/sl_input/30D00107.FIR`

- **SHA-256:** `3206788aabe806c0e7971a358e36c17fb6a807696221cce4e53f47590b851990`
- **Size:** 1068608 bytes
- **Source commit:** `2d52a21` (tag `sl-input-keylog-1`).
- **Build configuration:** SL text interface plus key logging in the interrupt path.
- **Purpose/functionality:** log Quick Control Dial, SET, Main Dial and MENU events.
- **Physical/offline verification:** `[EXEC]`/`[FEAT]` for Quick Control Dial and SET; intermittent freezes; Main Dial and MENU send no message.
- **Known defects/limitations:** redraw in SIO3 interrupt causes freezes; superseded by message-task candidate.
- **Classification:** Verified with known defect.

### 9. `artifacts/candidates/sl_input_stack/30D00107.FIR`

- **SHA-256:** `d4c272eb4242d76796cd3609fae59397b515db282ffaa02ac649e64257c85411`
- **Size:** 1068792 bytes
- **Source commit:** `605f32a`.
- **Build configuration:** message-task input plus on-screen stack readout.
- **Purpose/functionality:** measure message-task stack headroom.
- **Physical/offline verification:** ran on 30D; display, SET and rear dial worked; no freeze reported; `F` value not recorded.
- **Known defects/limitations:** stack headroom unconfirmed; soak result not reported.
- **Classification:** Verified (input works; measurement open).

### 10. `artifacts/candidates/sl_input_task/30D00107.FIR`

- **SHA-256:** `84d85890c297155408b3aef431f45d57ccdf8a7f4fc45b8e929221977c694432`
- **Size:** 1068600 bytes
- **Source commit:** `a924096` (tag `sl-input-task-1`).
- **Build configuration:** SL input moved to Canon's message task; key callback stays Canon's.
- **Purpose/functionality:** freeze fix for SL input.
- **Physical/offline verification:** ran on 30D; Quick Control Dial and SET worked; no freeze reported.
- **Known defects/limitations:** Main Dial and MENU send nothing; headroom unconfirmed.
- **Classification:** Verified (freeze fix).

### 11. `artifacts/candidates/sl_text/30D00107.FIR`

- **SHA-256:** `f8f7a27b13d9b0f3078a5bc3a517146cbf091a0069d9f73d233c80ee41e0fd31`
- **Size:** 1068304 bytes
- **Source commit:** `9cbd75c` (tags `sl-text-candidate-1`, `sl-text-verified-1`).
- **Build configuration:** Canon flasher with draw callback redirected to `0x904A00`; 784-byte SL blob.
- **Purpose/functionality:** run-time text on the 30D LCD.
- **Physical/offline verification:** `[EXEC]`/`[FEAT]` on 2026-11-30; photo pending.
- **Known defects/limitations:** flasher-context only; no main-firmware integration; MPU state not fully characterized.
- **Classification:** Verified (run-time text).

### 12. `artifacts/recovered_scratchpad/sl_rt/30D00107.FIR`

- **SHA-256:** `e78b56197ec21d0eeea18ebfb0446d6f8721d32a2834123af2260c325e3b943f`
- **Size:** 1638 bytes
- **Source commit:** same runtime family as #2.
- **Build configuration:** same as #2.
- **Purpose/functionality:** recovered copy of the warm-restart candidate.
- **Physical/offline verification:** same as #2.
- **Known defects/limitations:** duplicate of #2; retained for provenance.
- **Classification:** Duplicate/superseded.

### 13. `artifacts/candidates/sl_input_stack_fix/30D00107.FIR`

- **SHA-256:** `951ec3d69e4f9db8a2987276d780925b74c83369af10de31a8b15a28a3ba02f6`
- **Size:** 1068836 bytes
- **Blob:** `sl_input.bin`, 1316 bytes, `3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321` (copy and `SHA256SUMS` in the same directory).
- **Source commit:** the commit on branch `diag/stack-readout-fix` that adds this entry (stack-readout correction on top of `605f32a`'s code).
- **Build configuration:** as #9; the readout also accepts the 12-byte task-name reservation at the bottom of the stack (`docs/SL_INPUT.md` §9).
- **Purpose/functionality:** measure message-task stack headroom; #9's readout shows `F----` on Canon's real task layout.
- **Physical/offline verification:** `[HOST]` `[EMU]` only (`VERIFICATION.md`, 2026-12-01): reproducible build, Canon-task emulation + 13 layout cases, 17/17 mutants rejected + unmodified-build acceptance, input path unchanged from #9. Not deployed; not run on the camera.
- **Known defects/limitations:** stack headroom unverified; soak not run; Main Dial and MENU send nothing (as #9).
- **Classification:** Experimental (offline-verified diagnostic; no deployment endorsement).

## Missing artifacts

- Some intermediate builds are not archived as separate FIR files; their evidence is in
  git history, build scripts and documentation.
- The original Canon `30d00106.fir`, 20D/20Da FIRs, decrypted firmware and extracted
  firmware trees are deliberately excluded under `.gitignore` and redistribution rules.
- No FIR is provided for a functional camera runtime; the resident runtime remains
  unproven.
- **No alpha FIR is published.** `release/fir/v0.1.0-alpha/GATE.json` records the release as
  `WITHHELD`: no evidenced normal-operation loading route exists, and the container the offline
  pipeline rebuilds is the reference diagnostic, not the alpha payload. The staged
  `reference/30D00107.FIR` is regenerated and git-ignored; it is not a new archived entry.

## Safety statement

- Verified entries are limited to volatile, write-free FIR paths or display/input methods.
- Failed and experimental entries must not be presented as safe for deployment.
- No archived FIR writes the bootflag or persistent camera state.


## Reconciliation addendum (2026-11-30 snapshot)

This section supplements the 12-entry inventory above. Do not replace or delete the 12 verified entries above. The repository worker reported that all 12 downloaded assets match the existing SHA-256 inventory. The full original manifest was not re-generated from a release API in this revision, so no missing filenames or hashes are invented here.

This supplements the existing `FIR_MANIFEST.md`. Do not replace the existing 12-entry inventory. The repository worker reported that all 12 downloaded assets match its SHA-256 inventory. The full original manifest was not supplied for this revision, so no missing filenames or hashes are invented here.

## Release snapshot

- Tag: `dev-prerelease`
- Target: `2eaca21` (reported)
- Classification: private engineering prerelease; historical archive
- Asset count: 12 (reported)
- Downloaded hash set: reported exact match with the 12 existing manifest entries
- URL: https://github.com/NVCLOC/silver-lantern/releases/tag/dev-prerelease

The report does not establish that any of the 12 artifacts is a safe installation release. Do not distribute proprietary firmware beyond applicable permissions.

## Later diagnostic reconciliation

| Field | Deployed stack diagnostic | Corrected offline diagnostic |
|---|---|---|
| Source | `605f32a`; deployment record `a8b6776` | branch `diag/stack-readout-fix` (entry #13); handover `9238c85` |
| FIR name | `30D00107.FIR` (#9) | `30D00107.FIR` (#13) |
| Size | 1,068,792 bytes | 1,068,836 bytes |
| FIR SHA-256 | `d4c272eb4242d76796cd3609fae59397b515db282ffaa02ac649e64257c85411` | `951ec3d69e4f9db8a2987276d780925b74c83369af10de31a8b15a28a3ba02f6` |
| Blob SHA-256 | `ac54f16a23af720c7df373179ba7d0c663d36a0fed5d51db53d33e80641f6d54` (rebuilt from `master`, 2026-12-01) | `3daa0dbb19ac0928f5c54bc2b23600ea7489e6a30836d742708334cabc8dc321` |
| Purpose | Task-context input and stack watermark | Correct invalid stack readout while preserving input behavior |
| Hardware | Rear dial, SET, display worked; no freeze reported; `M`/`N`/`F` not recorded; soak unrecorded | Not run on camera |
| Offline | Input verifier and negative controls passed; the corrected verifier shows `F----` for it on Canon's real task layout | Reproducible build; Canon task emulation + 13 layout cases; 17/17 mutants rejected + one acceptance check (the "18" in earlier reports) |
| Classification | Historical experimental; invalid stack measurement | Unreleased, offline-verified research candidate; no deployment endorsement |

`F----` means validation failed, not that the stack is exhausted. The correction has not established physical stack headroom or sustained input reliability. The corrected build is archived as #13; the historical release does not contain it.

## Reconciliation procedure for the repository maintainer

- Preserve all 12 original rows and their exact hashes and source information.
- Compare any candidate discovered in project-local artifact directories against existing hashes; do not identify it by filename alone.
- Record a new entry only when its source state, build configuration, hash, size and evidence are confirmed. Do not package unfinished source as a completed release.
- Keep failed and superseded candidates clearly classified. A release snapshot must be immutable in meaning; use a separate versioned prerelease for later reviewed artifacts.
- Record physical and offline evidence separately. No firmware deployment, recovery assurance or change to protected camera state is implied.
