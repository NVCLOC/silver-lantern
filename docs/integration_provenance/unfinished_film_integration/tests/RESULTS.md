# Host test results [HOST]

Last run: 2026-11-30, WSL Ubuntu 24.04, gcc 13.2, `make test`.

```
== 86 passed, 0 failed (91 with SL_TEST_CR2) ==
multi-frame SNR: var single=22379534 merged=1371444 ratio=16.3  (16 frames, expect ~16x)
```

Coverage: fixed-point ops, sRGB<->linear round-trip (<=2 codes), the linear-vs-gamma
compositing invariant, compositor add/avg/lighten/darken/weighted + clamp, 16-frame SNR,
tone-curve monotonicity + endpoints, push/pull + B&W + saturation behaviour, profile
parsing (incl. CCM + unknown-key tolerance), hot-pixel removal with edge preservation,
PPM round-trip.

ARM cross-compile: all 6 engine sources build for armv5te soft-float (`make cross`).
Payload: `payload/src/diag.c` compiles freestanding for ARM (592 B text).

These are [HOST] results. They are NOT evidence of EOS 30D behaviour.
