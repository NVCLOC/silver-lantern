# Silver Lantern alpha runtime (Platform Contract v0.2)

Status: `[SRC][HOST]`, plus `[EMU]` for the ARM build run under `qemu-arm` user mode. No camera
adapter exists, and nothing here is evidence of EOS 30D behaviour. There are no firmware changes
and no deployment.

## What it is

`sl_alpha.c` is a portable runtime: one session runs `init -> step* -> shutdown`. It uses only
the v0.2 platform table in `sl_contract.h` (from `docs/handover/PLATFORM_CONTRACT_V2.md`):

| Service | Path through the contract |
|---|---|
| Logical input | `poll_input_event` -> GUI model (`gui/sl_gui.h`). Mapping: UP/DOWN/SET/MENU -> UP/DOWN/SET/BACK; other events are ignored. |
| Display | GUI render callbacks -> `display_present_rect`, one row at a time. Needs RGB888 and partial present; there is no framebuffer. |
| Configuration | `engine/src/config.h` records in two slots, `SLCFG.A` and `SLCFG.B` (v0.2 §7.3 step 5). The live slot is never overwritten, and corrupt or torn records fall back to the other slot or to defaults. |
| Photography | PPM (P6) -> film profile (`*.film` from storage) -> streaming JPEG through `sl_jpeg_begin_sink`. The output is written through the contract and is never overwritten; a partial output is removed. |
| Memory | Every runtime buffer comes from platform arenas: a session arena (~7.7 KB on ARM) and a per-job arena sized to the image. |

The GUI's Emulsion > Profile item is the persisted setting that the photography jobs use.

## Budgets enforced

- **RAM:** the platform grants arenas against `ram_budget_bytes`. The simulator enforces 64 KB,
  the documented target (unmeasured on the camera). A job that does not fit fails with
  `SL_ERR_NOMEM` and leaves the UI running. The largest that fits is about 850 px wide; a
  3504-wide frame needs about 190 KB.
- **CPU:** at most 8 input events and 16 job rows per step.
- **Queue and input sizes:** a 4-job queue, profiles up to 2 KB, config up to 4 KB.
- **Stack:** `make arm` fails if any runtime frame exceeds 1 KB (worst today: 920 B, GUI detail screen).
- **Storage:** with storage capabilities clear (the updater context, R-23), the runtime makes
  no file calls. Configuration falls back to defaults, and save and jobs return
  `SL_ERR_UNSUPPORTED`.

## Build and run (WSL)

    make test      # 107 host checks; each behaviour has a negative control
    make demo      # two sessions: dial input -> config -> storage -> restart -> identical JPEGs
    make arm       # libslalpha.a + alpha_demo.elf (armv5te soft-float), stack gate, sizes, hashes
    make arm-run   # the ARM demo under qemu-arm (output byte-identical to the host demo)

`sl_simpf.c` is the simulated platform. Its log lines and demo files are labelled `SIMULATED`.
It maps the 30D controls (Quick Control Dial -> DOWN/UP, Main Dial -> RIGHT/LEFT, SET, MENU,
INFO; JUMP is unmapped) as a proposal that has not been verified on hardware.

## Not done yet

- **RAW input:** the CR2 decoder still reads through stdio, so jobs take developed RGB (v0.2 §13
  gate 6).
- **Spatial film effects:** grain, halation and bloom are not applied (per-pixel film only, as in
  the film row adapter).
- **Camera fit:** the runtime is about 100 KB of ARM text against an 8 KB image reserve, and the
  64 KB RAM figure is a target, not a measurement (R-24).
