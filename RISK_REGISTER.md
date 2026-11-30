# RISK_REGISTER

Severity: 🟥 high / 🟧 medium / 🟨 low. Status: open / mitigated / accepted.

| ID | Risk | Sev | Mitigation | Status |
|---|---|---|---|---|
| R-01 | **Bricking via bootflag / NVRAM write.** Calling Canon bootloader flag routines on wrong firmware soft-bricked 350Ds. | 🟥 | Only ever write the flag after a *volatile* diagnostic FIR has run once and reported correct card/flag state. Always provide the toggle-back path. Require explicit user authorization (AGENTS M4). Never write on firmware ≠ 1.0.6 without re-verifying addresses. | open |
| R-02 | **Wrong 30D addresses** borrowed from 5Dc/40D/400D. | 🟥 | Treat every sibling address as a template, not a value. Pin on a 30D ROM dump via `tools/fw_analyze.py` + QEMU before use. Diagnostic payload verifies a signature word before calling any ROM routine (the 350D/5Dc pattern). | mitigated (RE done; exec pending) |
| R-03 | **Claiming camera compatibility from host/emulator success.** | 🟧 | Verification tags; Skeptic gate at M2/M3. No `[FEAT]`/`[PHOTO]` without a real 30D. | mitigated by process |
| R-04 | **Cross-flashing another model's firmware.** | 🟥 | Forbidden. Payloads carry ModelID `0x80000234` and refuse mismatches. | mitigated |
| R-05 | **Unrealistic performance on DIGIC II** (floating point, fps). | 🟧 | Fixed-point + LUT engine; benchmark each stage on hardware; budgets from measurement not guesses. | open (bench pending) |
| R-06 | **Digital gain mistaken for sensitivity.** 30D ISO 3200 = 1600 pushed. | 🟧 | Characterize sensor from RAW; label native vs effective ISO in UI + EXIF. | open |
| R-07 | **Live View only as 5×/10× crop, not full-field composition.** | 🟧 | Phase 1 first-exec measures the real readout window before any LV claim. Investigate reduced-res full-frame TG modes / stitching before declaring infeasible. Never pass a simulated preview off as Live View. | open |
| R-08 | **Thermal / mechanical limits of continuous sensor readout.** 20Da capped focus at ~30 s "or noise rises." | 🟧 | Conservative duty cycle; no sustained readout until thermal behaviour is measured under supervision; keep mirror/shutter state explicit. | open |
| R-09 | **CF/Eye-Fi stalls with bootflag set** (reported on 350D-era bodies). | 🟨 | Document supported card types; test plan uses a plain CF card. | accepted |
| R-10 | **License contamination** (GPLv2 reuse). | 🟨 | Silver Lantern ships GPLv2; `THIRD_PARTY_LICENSES.md` tracks provenance; no Canon firmware bytes committed. | mitigated |
| R-11 | **Memory exhaustion** doing full-res multi-exposure on limited RAM. | 🟧 | Tiled/streamed compositor; keep originals on CF; cap exposure count by available RAM at runtime. | open (host path done) |
| R-12 | **Destroying originals.** | 🟥 | CR2 preservation is mandatory and non-optional in the output path; composites are new files. | mitigated in design |
| R-13 | **Runtime crash from large memory probe.** An 86400-byte bitmap scan in `task.c` (uncommitted) crashed the camera; reduced to a 64-byte probe. | 🟥 | Never dereference unvalidated pointers for more than a small probe; treat any new scan as a crash risk until proven. Log incidents in VERIFICATION. | open |
| R-14 | **Non-functional warm restart.** Two warm-restart tests failed to bring the camera to normal operation (frozen menu / black LCD; no shooting). Cause unverified (pool size vs. sub-MCU vs. transcription). | 🟥 | Do not advance Phase 2 or touch the bootflag until a warm restart ends with the camera shooting normally, with the cause measured and a Skeptic sign-off. | open |
| R-15 | **Heuristic framebuffer writes.** `task.c` selects a buffer via a 64-byte distinct-nibble heuristic and writes bands into it; a misidentification corrupts RAM and may be the actual cause of the frozen menu. Not covered by R-13 (large probes). | 🟥 | Make band writes opt-in via `SL_DRAW_BANDS` build flag (default on); provide a `DRAW=0` build for the isolation test. Remove the write entirely once a safe buffer is proven. | open |
