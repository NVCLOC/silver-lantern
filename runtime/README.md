# Silver Lantern portable runtime (Platform Contract v0.2)

Status: `[SRC][HOST]`, plus `[EMU]` for the ARM build run under `qemu-arm` user mode. An
offline **EOS 30D adapter** (`sl_30d.c`) exists over emulated camera services; it has not run
on a camera and nothing here is evidence of EOS 30D behaviour. There are no firmware changes
and no deployment. The adapter is described in `docs/PLATFORM_ADAPTER_30D.md`.

This is the one authoritative runtime. It replaces the earlier `alpha/` runtime and the earlier
`runtime/` lifecycle adapter. It keeps alpha's contract table, arenas and cooperative step, and
adds genuine RAW input and the current (v2) configuration settings.

## What it is

`sl_runtime.c` runs one session: `init -> step* -> shutdown`. It uses only the v0.2 platform
table in `sl_contract.h` (from `docs/handover/PLATFORM_CONTRACT_V2.md`):

| Service | Path through the contract |
|---|---|
| Logical input | `poll_input_event` -> GUI model (`gui/sl_gui.h`). UP/DOWN/SET/MENU map to UP/DOWN/SET/BACK. Other events are ignored. |
| Display | GUI render callbacks -> `display_present_rect`, one row at a time. Needs RGB888 and partial present. There is no framebuffer. |
| Configuration | `engine/src/config.h` v2 records in two slots, `SLCFG.A` and `SLCFG.B` (v0.2 §7.3 step 5). The live slot is never overwritten. Corrupt or torn records fall back to the other slot or to defaults. Every GUI item with a config field is loaded, shown and saved. |
| Photography | CR2 (genuine RAW, `sl_cr2src.c`) or P6 PPM -> film profile + develop settings -> grain -> streaming JPEG through `sl_jpeg_begin_sink`. Output is written through the contract and never overwrites a file. A partial output is removed. |
| Memory | Every runtime buffer comes from platform arenas: a session arena (~7.8 KB on ARM) and one per-job arena sized to the image. |

### RAW input

`sl_cr2src.c` decodes a CR2 a row at a time. It reads only through `file_read_at`, which is new
in the table (`SL_CAP_FILE_READ_AT`, v0.2 §6), and pulls compressed data through a 4 KB window.
It reuses the engine's code:

- metadata: `sl_cr2_parse_tiff`, the callback form of `cr2_meta.c`;
- decoding: the LJ92 Huffman decoder;
- development: `raw_dev.c`'s demosaic row, levels and white balance.

Its rows therefore match `sl_raw_develop_stream`. With the same settings, the job's JPEG is
byte-identical to the engine's stdio pipeline (`sl_raw_develop_stream` -> `sl_film_stream` ->
JPEG). The tests check this.

Without `SL_CAP_FILE_READ_AT`, RAW jobs return `SL_ERR_UNSUPPORTED`. Restart intervals and
multi-slice CR2 are refused, as in the engine.

### Settings

`sl_rt_settings` maps each of these GUI items to its `sl_config_t` v2 field:

- Emulsion: profile, grain, halation, bloom, push/pull
- Exposure: EV compensation, highlight tone, zebra
- Low Light: NR strength, chroma NR, hot pixel
- Develop: white balance, contrast, saturation, tone curve

Jobs build the effective profile with `sl_config_build_effective_profile` (the engine function
host_alpha uses). The rendering status of each setting:

- **Rendered:** profile (or the custom recipe), WB preset, contrast, saturation, tone curve,
  push/pull, EV compensation, highlight tone, and grain (`sl_film_grain_row`, fixed seed).
- **Saved but not rendered:** halation, bloom, NR and hot pixel. They need multi-row buffers
  (film stream, denoise) that are not arena-backed yet. A job logs this when they are set.
- **Display only:** zebra.

## Simulated camera platform (runtime + GUI coexistence)

`sl_camera.c` composes the runtime, the stock/Silver Lantern arbitration model
(`gui/sl_gui_coexist.c`) and the SIMULATED Canon services into one camera body. The runtime
starts through `sl_rt_init_gui` on the coexistence model's GUI application, so one menu holds
the settings that are rendered and persisted. The camera arbitrates every physical control:
the runtime's contract input always reports `SL_INPUT_NONE`, and display presents are refused
while stock owns the LCD. `sl_rt_sync_gui` copies guest changes into the configuration.

```
make camera     # startup, menu, guest navigation, shooting, persistence, shutdown + screenshots
```

The Canon menu, shutter, LCD and card are SIMULATED. Details, screenshots list, negative
controls and the self-review are in `docs/CAMERA_SIMULATION.md`. This adds no camera claim:
U05 stays BLOCKED.

## EOS 30D adapter (offline)

`sl_30d.c` is the Platform Contract v0.2 table implemented against 30D services instead of
host stdio. It is the same adapter a camera build would link; only the service body changes.

| Service | 30D adapter |
|---|---|
| Display | 320x240 RGB888 in, packed 4bpp out through the GUI draw context (GUI_CTX buffer, stride, lock). Bounds, stride, format and context are validated; the lock is always released. |
| Input | MPU key messages decoded with `payload/text/sl_input.c` (hardware-tested). Logical UP/DOWN/SET only; MENU is not sent in this context (R-17). |
| Memory | Arenas granted inside the service's static reserve; the reported budget is exactly that reserve, or 0. |
| Storage | Disabled: every file call returns `SL_ERR_UNSUPPORTED`, no file capability bit, and the card is probed once for `has_cf` only (R-23). |
| Disabled | Live View, full-field preview, RAW capture, exposure info, timing. |

`sl_30d_emu.c` is the emulated body used by `test_30d`: packed 4bpp LCD, MPU queue, 64 KB
reserve (the documented, unmeasured target), CF presence flag, and fault injection for draw
context, stride, reserve size and card state. It is labelled SIMULATED and is host only.

```
make test       # test_runtime 224 + test_30d 188 + test_camera 161 checks
make controls   # 11 runtime + 12 adapter + 8 camera mutants
make arm        # adapter is also cross-compiled and gated (stack <= 1 KB, contract only)
```

Evidence, per-fact sources, the disabled list and the self-review are in
`docs/PLATFORM_ADAPTER_30D.md`. No camera claim: the packed-nibble palette mapping,
the GUI context's callable lifetime on hardware and any on-camera RAM budget remain open
(R-24, R-25).

## Budgets enforced

- **RAM:** the platform grants arenas against `ram_budget_bytes`.
  - The simulator defaults to 64 KB. This is the documented target and has not been measured on
    the camera.
  - A job that does not fit fails with `SL_ERR_NOMEM` and leaves the UI running.
  - A 30D CR2 (3596 x 2360 samples) needs a 224 KB job arena (232 KB platform peak on ARM), so it
    is refused at 64 KB. The tests and the demo grant a SIMULATED 512 KB for it.
- **CPU:** at most 8 input events and 16 job rows per step. A RAW row decodes at most 2 raw rows.
- **Queue and input sizes:** a 4-job queue, profiles up to 2 KB, config up to 4 KB, and at most
  8192 px per side.
- **Stack:** `make arm` fails if any frame on the runtime's paths exceeds 1 KB. The worst today is
  920 B (the GUI detail screen).
- **libc:** `make arm` fails if `sl_runtime.o` or `sl_cr2src.o` references anything beyond
  `sl_*`, `mem*`, `strlen/strcmp`, `(v)snprintf` and compiler helpers. This means no file I/O and
  no allocator.
- **Storage:** when the storage capabilities are clear (the updater context, R-23), the runtime
  makes no file calls. Configuration falls back to defaults, and save and jobs return
  `SL_ERR_UNSUPPORTED`.

## Build and run (WSL)

    make test       # 573 host checks (596 with SL_TEST_CR2=<30D .CR2>); each with a control
    make controls   # 31 mutants (11 runtime + 12 adapter + 8 camera) must fail `test`
    make demo       # two sessions: dial input -> config -> storage -> restart -> identical JPEGs
    make camera     # one SIMULATED camera: startup, menu, shooting, persistence, shutdown
    make arm        # libslruntime.a + runtime_demo.elf + the adapter object; stack and libc gates
    make arm-run    # the ARM demo under qemu-arm; every JPEG must equal the host demo's

`demo` and `arm-run` also take `SL_TEST_CR2`, which adds a RAW job. Private CR2 files stay
outside Git (under `artifacts/`).

`sl_simpf.c` is the simulated platform. Its log lines and demo files are labelled `SIMULATED`.
It maps the 30D controls (Quick Control Dial -> DOWN/UP, Main Dial -> RIGHT/LEFT, SET, MENU,
INFO, shutter half/full; JUMP is unmapped). This mapping is a proposal and has not been
verified on hardware.
`sl_simpf_key` feeds 30D MPU key messages through `payload/text/sl_input.c`, whose dial and SET
decoding is hardware-tested.

## Not done yet

- **Spatial effects and NR in jobs:** halation, bloom, luma/chroma NR and hot-pixel removal are
  saved but not rendered (see Settings).
- **Camera fit:** the runtime library is about 103 KB of ARM text against an 8 KB image reserve.
  The 64 KB RAM figure is a target, not a measurement, and a RAW job needs about 232 KB (R-24).
- **Camera storage:** no SL context has a filesystem yet (R-23). A camera adapter must leave the
  `SL_CAP_FILE_*` flags clear.
