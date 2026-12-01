# Silver Lantern portable runtime (Platform Contract v0.2)

Status: `[SRC][HOST]`, plus `[EMU]` for the ARM build run under `qemu-arm` user mode. No camera
adapter exists, and nothing here is evidence of EOS 30D behaviour. There are no firmware changes
and no deployment.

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
| Photography | CR2 (genuine RAW, `sl_cr2src.c`) or P6 PPM -> film profile + develop settings -> streaming film (per-pixel, halation, bloom, grain) -> streaming JPEG through `sl_jpeg_begin_sink`. Output is written through the contract and never overwrites a file. A partial output is removed. |
| Memory | Every runtime buffer comes from platform arenas: a session arena (~7.8 KB on ARM), a per-job arena sized to the image, and a second per-job arena sized to the streaming film pipeline (`O(width * radius)`). |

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
  push/pull, EV compensation, highlight tone, grain, halation and bloom. Halation, bloom and
  grain run in the arena-backed `sl_film_stream` row pipeline (fixed grain seed), so spatial
  effects never allocate a full image.
- **Saved but not rendered:** NR and hot pixel. They still need arena-backed multi-row buffers
  (denoise); a job logs this when they are set.
- **Display only:** zebra.

## Budgets enforced

- **RAM:** the platform grants arenas against `ram_budget_bytes`.
  - The simulator defaults to 64 KB. This is the documented target and has not been measured on
    the camera.
  - A job that does not fit fails with `SL_ERR_NOMEM` and leaves the UI running.
  - A 30D CR2 (3596 x 2360 samples) needs a 224 KB base job arena plus an 11 KB stream arena
    (235 KB total, 243 KB platform peak on ARM) with halation/bloom off. With both on and the
    default 3 px halation radius, the stream arena is 173 KB: 397 KB total, 405 KB platform peak
    on ARM. It is refused at 64 KB; the tests and the demo grant a SIMULATED 512 KB.
  - The stream footprint is `align(struct) + align(3*width) + sum(stage)`, where a stage is
    `align((r+1)*3*width) + align((2r+1)*width) + align(width)`. It grows with width and radius
    only, never with height.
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

    make test       # 236 host checks (264 with SL_TEST_CR2=<30D .CR2>); each with a control
    make controls   # 13 mutants of the runtime must fail `test` (17 with SL_TEST_CR2)
    make demo       # two sessions: dial input -> config -> storage -> restart -> identical JPEGs
    make arm        # libslruntime.a + runtime_demo.elf (armv5te soft-float), stack and libc gates
    make arm-run    # the ARM demo under qemu-arm; every JPEG must equal the host demo's

`demo` and `arm-run` also take `SL_TEST_CR2`, which adds a RAW job. Private CR2 files stay
outside Git (under `artifacts/`).

`sl_simpf.c` is the simulated platform. Its log lines and demo files are labelled `SIMULATED`.
It maps the 30D controls (Quick Control Dial -> DOWN/UP, Main Dial -> RIGHT/LEFT, SET, MENU,
INFO; JUMP is unmapped). This mapping is a proposal and has not been verified on hardware.
`sl_simpf_key` feeds 30D MPU key messages through `payload/text/sl_input.c`, whose dial and SET
decoding is hardware-tested.

## Not done yet

- **NR in jobs:** luma/chroma NR and hot-pixel removal are saved but not rendered (see Settings).
  Halation, bloom and grain are rendered by the streaming pipeline.
- **Camera fit:** the runtime library is about 103 KB of ARM text against an 8 KB image reserve.
  The 64 KB RAM figure is a target, not a measurement; a RAW job needs about 235 KB, or 397 KB
  with halation+bloom (R-24).
- **Camera storage:** no SL context has a filesystem yet (R-23). A camera adapter must leave the
  `SL_CAP_FILE_*` flags clear.
