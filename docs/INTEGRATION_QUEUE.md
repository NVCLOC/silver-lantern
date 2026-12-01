# Integration Queue — Silver Lantern

Cross-thread coordination. Changes to the shared contract require review by both threads.

## Pending
- [ ] Platform: prove warm restart completes startup (or document irreducible failure). (M4)
- [ ] Platform: `DRAW=0` isolation test (distinguish Canon freeze vs. our band write).
- [ ] Platform: provide `platform_free_ram()` measurement on hardware.
- [ ] Platform: provide `platform_frame_available()` decision (likely 0 on 30D).
- [ ] Platform: implement the seven 30D services (`display_begin/end`, `input_pop`,
      `reserve_base/size`, `card_present`, `log`) in a camera body; only `sl_30d_emu.c`
      exists today (R-39, R-24).
- [x] Photography: host simulator and 320x240 preview renderer scaffolding (84 host tests, ARM OK).
- [x] Photography: tiled processing, calibration, enhanced denoise, improved downscaling, benchmark, interactive simulator.
- [x] Photography: bounded-memory RAW development pipeline (black-level, bilinear demosaic, WB, color conversion) integrating streaming CR2 decoder; validated on EOS 30D fixture.
- [ ] Photography: preview-to-final consistency tests.
- [ ] Both: review platform contract v0.2 (`runtime/sl_contract.h`, the one versioned header);
      bump version on breaking changes.

## Completed (M3)
- [x] Platform: one authoritative offline ARM alpha executable + acceptance checklist
      (`arm_alpha/`, `docs/ARM_ALPHA.md`, `docs/EMBEDDED_ARCHITECTURE.md`,
      `tools/arm_alpha_build.py`); the two earlier alpha builds reconciled; photography frozen.
- [x] Runtime failure diagnosis: `docs/RUNTIME_FAILURE_DIAGNOSIS.md`.
- [x] Evidence matrix (8+1 candidate causes ranked).
- [x] Memory reconciliation: VxWorks pool ≈1.39 MB.
- [x] Boot-flag address confirmed [RE]: 0xF8000004.
- [x] Emulator [EMU] reproduced end-to-end.
- [x] Skeptic M3 review: `docs/SKEPTIC_REVIEW_M3.md` (conditional).
- [x] m3_checks.py + SL_DRAW_BANDS + R-15 + instrumentation.

## Completed
- [x] Platform contract v0.1 drafted.
- [x] Engine tests 38 passed, 0 failed.
- [x] Both: integrated 30D adapter, coexistence policy and GUI ownership over one
      `sl_gui_display_t`; asynchronous revocation, shutter priority, storage withholding,
      cleanup and 64 repeated sessions on simulated services, 1317 checks, 12/12 integrated
      controls (`docs/INTEGRATION_30D_COEXIST_GUI.md`). Host-only.
- [x] Platform: consolidated the seven platform branches (loader research, memory map and
      allocator fix, display ownership/palette, CF adapter, coexistence audit, integration,
      normal-input map) on `integration/platform-consolidate-9f21` from `604b605`; one adapter
      interface, one display authority, storage served below and withheld in concurrent mode,
      synchronous power-off, and all four host suites green.