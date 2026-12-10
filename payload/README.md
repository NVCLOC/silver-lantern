# payload/ — camera-side bring-up (Phase 0/2)

`diag.c` is the **reversible hardware-validation payload** (mission §4). It proves code
executes on a real 30D and that the firmware signature matches, using **LED only** by
default, and **writes nothing persistent** — no bootflag, no NVRAM, no flash.

`startup/` is the normal-startup alpha bring-up: the cold-start replay plus the real
coexistence policy, validated by executing Canon's 1.0.6 startup code offline. It is
`[SRC]`/`[EMU]` only; nothing loads it at normal power-on. See `startup/README.md` and
`docs/NORMAL_STARTUP_ALPHA.md`.

## Status
`[SRC]` only. **Not run on hardware.** Addresses in `stubs_30d_106.h` are `[RE]`
(firmware-derived) and **unverified on hardware**.

## Hard rules baked in
- The identity check is a read-only fingerprint of four 1.0.6 instruction words (not a
  ModelID read); a mismatch only changes the LED pattern.
- Never calls `EnableBootDisk`/any NVRAM writer and writes nothing persistent.
- The only hardware register touched is the CF access-lamp data bit at `0xC02200A0`.
- The payload never returns to Canon: it loops in its LED pattern until the camera is
  powered off, so a power cycle restores stock.
- FIO logging is behind `SL_ENABLE_FIO_LOG`, which intentionally fails to compile until
  the 30D `FIO_*` stub addresses are pinned on hardware.

## Build
`payload/build.sh` builds `diag.c` for ARM and, when `OFFICIAL_DEC`/`K1`/`K2` are set,
packages it into a flashable FIR with `tools/fir_build.py`; `payload/*/build.sh` builds the
other payload images. The FIR contains Canon-derived header/encryption material and is
written to `$OUT` (default `/tmp/sl_build`), never to the repo.

## Delivery path (planned, needs user's supervised camera)
See `../docs/PHYSICAL_VALIDATION.md`. First run is a signed, volatile FIR that executes
`sl_diag_main` once; the bootflag is only considered **after** that reports success.
