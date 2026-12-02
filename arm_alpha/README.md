# arm_alpha — the integrated alpha executable

Status: `[SRC]` `[HOST]` `[EMU]`. One static armv5te soft-float ELF that runs under `qemu-arm`
user mode, built from the same sources for the host. It is a normal executable, **not a
firmware image and not a payload**: nothing here is flashed, and nothing is loaded by Canon
code. Architecture: `docs/EMBEDDED_ARCHITECTURE.md`. Evidence record: `docs/ARM_ALPHA.md`.

This is the single integrated executable of the embedded application. It links the product
(`PORTABLE`: coexistence policy, runtime, 30D adapter with file adapter and storage arbiter,
key decoders, GUI, engine), the emulator infrastructure (`EMULATED`: SIMULATED 30D services,
SIMULATED CF volume, SIMULATED Canon stock menu/shutter) and the harness (`APP`:
`sl_alpha.c`). There is one platform (the 30D adapter) and one runtime, under the policy.
The build defines `SL_ENGINE_NO_HOST_IO` for the frozen engine: the product's JPEG encoder is
sink-only and its LJ92 bitstream is memory-only, so the product closure needs no host stdio or
allocator (`docs/EMBEDDED_ARCHITECTURE.md`, section 4). The desktop engine keeps every mode.

## Build and run (WSL/Linux)

```
make -C arm_alpha                 # build/sl_alpha.elf
make -C arm_alpha host            # build-host/sl_alpha_host, same sources
make -C arm_alpha check           # run both; every artifact must match byte for byte
make -C arm_alpha gate            # ELF, budget, stack, memory, dependency, closure gates
make -C arm_alpha controls        # 19 negative controls; each must be rejected
python3 tools/arm_alpha_build.py --require-clean   # release flow: two builds, all gates, records
```

Direct run (the directory must hold the `.film` profiles; artifacts are written there):

```
mkdir -p /tmp/sl_alpha && cp engine/profiles/*.film /tmp/sl_alpha/
qemu-arm -cpu arm926 arm_alpha/build/sl_alpha.elf /tmp/sl_alpha [path/to/30D.CR2]
```

A CR2 path adds a RAW job under a SIMULATED 512 KB reserve (`make check CR2=...`).

## What it does

The harness plays Canon's tasks through the product's own entry points
(`sl_cx_init_with_display`, `sl_cx_notify`, `sl_cx_filter_key`, `sl_cx_power_off`,
`sl_cx_iterate`) and prints one `[ok]`/`[FAIL]` line per acceptance condition:

| Gate | Subject |
|---|---|
| A0 | image initialisation and relocation |
| A1 | initialisation: services, contract, `WAIT_CANON` touches nothing |
| A2 | Canon's stock menus keep their keys and state |
| A3 | SL's menu: entry from Canon's item, LCD equals the GUI frame, INFO stays Canon's |
| A4 | stock photography first: capture or dialog between rows stops SL; no card call |
| A5 | resource ownership over 64 sessions; fail-closed memory and service table |
| A6 | shutdown: synchronous power-off, one session-lifetime owner |
| A7 | the frozen photography path in a sequential context over the emulated card |

Artifacts: `ALPHA_30D_LCD.PPM` (the emulated LCD through the live palette while SL's menu is
up), `ALPHA_CHART.JPG` (A7) and, with a CR2, `ALPHA_RAW.JPG`. ARM and host must produce the
same bytes.

## Independent acceptance suite (`accept_minimal.c`)

The alpha harness judges the product with checks written beside it. The acceptance suite is
the independent second opinion: a separate executable over the **same** product and emulator
objects (no new runtime, platform or product code), with its own MainCtrl driver, its own
stock-event accounting and its own LCD oracle. It plays Canon's tasks through the product's
own entry points and judges only what the product does.

```
make -C arm_alpha accept            # host; 172 checks
make -C arm_alpha accept-arm        # the same suite from an armv5te ELF under qemu-arm
make -C arm_alpha accept-check      # both; the transcripts must be identical
make -C arm_alpha accept-controls   # 12 behavioural mutants; each must be rejected
```

| Area | What it accepts (SL-024, SL-025) |
|---|---|
| INIT | adapter over the services, one card probe, contract 0.2, no claimed Live View/timing, `WAIT_CANON` touching no display/memory/card, Canon owning the screen after `CANON_READY` |
| MENU | normal-context entry and exit with one JUMP press each (`0xA2`, `sl_cx_jump`), playback keeping JUMP, a per-pixel LCD palette property after every draw, dial/SET/MENU-as-BACK navigation, exit returning the display and the arena, Canon's menu state unchanged, and the normal key map distinguished from the updater map (MENU is silent in the latter) |
| STOCK | every class Canon owns is consumed exactly once by Canon, SL takes only navigation while it owns the screen, a Canon key or a Canon dialog or a shutter press returns the screen without inventing a capture, and no card write occurs |
| CAPS | one capability view per layer, every file entry refused without a card call, the develop job refused before the card, Live View/Fusion disabled with an explicit reason and no platform operation, and no invented physical control (no LEFT/RIGHT, UP/DOWN only from the dials) |
| MEMORY | the exact session size accepted, one byte short and no reserve refused as `SL_ERR_NOMEM` faults that return the display, leak nothing and leave Canon usable |
| SHUTDOWN | synchronous power-off, deferred release when the handler preempts a step, no draw or key after `STOPPED`, no card write while Canon records, and an adapter that refuses to close while it still owns a grant |

The suite writes no file and touches no card, camera or flash. Its results are `[SRC]`
`[HOST]` `[EMU]` only; it does not claim that a camera provides any service. Evidence:
`docs/ARM_ALPHA.md` §7 and `VERIFICATION.md`, "Minimal-alpha acceptance suite".

## Freestanding runtime (no libc, no semihosting)

`arm_alpha/freestanding/` builds the second, freestanding image of the same product and
canonical GUI: `-nostdlib`, no newlib/`rdimon`/semihosting/libc/libm, with its own target
support and entry. It is the SL-034 offline build and is gated by
`tools/freestanding_check.py` (complete closure, memory, stack chains, reproducible builds,
11/11 controls). It is not a replacement for the alpha harness above and is not deployable;
see `docs/FREESTANDING_RUNTIME.md`.
