# Integration Queue — Silver Lantern

Cross-thread coordination. Changes to the shared contract require review by both threads.

## Pending
- [ ] Platform: prove warm restart completes startup (or document irreducible failure).
- [ ] Platform: provide `platform_free_ram()` measurement on hardware.
- [ ] Platform: provide `platform_frame_available()` decision (likely 0 on 30D).
- [x] Photography: host simulator and 320x240 preview renderer scaffolding (84 host tests, ARM OK).
- [x] Photography: tiled processing, calibration, enhanced denoise, improved downscaling, benchmark, interactive simulator.
- [x] Photography: bounded-memory RAW development pipeline (black-level, bilinear demosaic, WB, color conversion) integrating streaming CR2 decoder; validated on EOS 30D fixture.
- [ ] Photography: preview-to-final consistency tests.
- [ ] Both: review platform contract v0.1; bump version on breaking changes.

## Completed
- [x] Platform contract v0.1 drafted.
- [x] Engine tests 38 passed, 0 failed.