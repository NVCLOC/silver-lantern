# payload/ — camera-side bring-up (Phase 0/2)

`diag.c` is the **reversible hardware-validation payload** (mission §4). It proves code
executes on a real 30D and that the firmware signature matches, using **LED only** by
default, and **writes nothing persistent** — no bootflag, no NVRAM, no flash.

`startup/` is the normal-startup alpha bring-up: the cold-start replay plus the real
coexistence policy, validated by executing Canon's 1.0.6 startup code offline. It is
`[SRC]`/`[EMU]` only; nothing loads it at normal power-on. See `startup/README.md` and
`docs/NORMAL_STARTUP_ALPHA.md`.

## Status
`[SRC]` only. **Not built into a FIR, not run on hardware.** Addresses in
`stubs_30d_106.h` are `[RE]` (firmware-derived) and **unverified on hardware**.

## Hard rules baked in
- Refuses to proceed unless ModelID==`0x80000234` and version=="1.0.6" (anti-brick gate,
  the 350D bootflag pattern).
- Never calls `EnableBootDisk`/any NVRAM writer.
- FIO logging is behind `SL_ENABLE_FIO_LOG`, which intentionally fails to compile until
  the 30D `FIO_*` stub addresses are pinned on hardware.
- Returns to Canon firmware on success; the camera stays a normal DSLR.

## Build (once the loader + toolchain target is finalized)
This compiles to ARM but is **not** linked into a bootable image here, because the 30D
cache-patch site / flasher load base are not yet pinned (HARDWARE_MAP §5). The loader is
adapted from ML `platform/40d` (cache_hack) and the 5Dc `init.c` template.

## Delivery path (planned, needs user's supervised camera)
See `../docs/PHYSICAL_VALIDATION.md`. First run is a signed, volatile FIR that executes
`sl_diag_main` once; the bootflag is only considered **after** that reports success.
