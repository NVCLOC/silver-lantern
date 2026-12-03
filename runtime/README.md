# Silver Lantern portable runtime (Platform Contract v0.2)

Status: `[SRC][HOST]`, plus `[EMU]` for the ARM build run under `qemu-arm` user mode. An
offline **EOS 30D adapter** (`sl_30d.c`) exists over emulated camera services; it has not run
on a camera and nothing here is evidence of EOS 30D behaviour. Its optional filesystem path
(`sl_fio.c` over the emulated CF volume `sl_cf_emu.c`) implements the evidenced
normal-operation Canon FIO interface, and `sl_store.c` arbitrates that card against Canon's
capture path (a shot quiesces the card; SL's writes are queued and drained afterwards).
There are no firmware changes and no deployment. The
adapters are described in `docs/PLATFORM_ADAPTER_30D.md` and `docs/PLATFORM_ADAPTER_CF.md`.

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
| Photography | CR2 (genuine RAW, `sl_cr2src.c`) or P6 PPM -> bounded streaming NR (hot pixel, chroma, luma) -> film profile + develop settings -> streaming film (per-pixel, halation, bloom, grain) -> streaming JPEG through `sl_jpeg_begin_sink`. Output is written through the contract and never overwrites a file. A partial output is removed. |
| Memory | Every runtime buffer comes from platform arenas: a session arena (~7.8 KB on ARM), a per-job arena sized to the image and the bounded NR window, and a second per-job arena sized to the streaming film pipeline (`O(width * radius)`). |

### RAW input

`sl_cr2src.c` decodes a CR2 a row at a time. It reads only through `file_read_at`, which is new
in the table (`SL_CAP_FILE_READ_AT`, v0.2 §6), and pulls compressed data through a 1 KB window.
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
  push/pull, EV compensation, highlight tone, grain, halation, bloom, and the Low Light trio
  (NR strength, chroma NR, hot pixel). NR/hot-pixel run first in the bounded `sl_denoise_stream`
  stage; film, halation, bloom and grain then run in the arena-backed `sl_film_stream` row
  pipeline (fixed grain seed). No stage allocates a full image.
- **Display only:** zebra.

## EOS 30D adapter (offline)

`sl_30d.c` is the Platform Contract v0.2 table implemented against 30D services instead of
host stdio. It is the same adapter a camera build would link; only the service body changes.

| Service | 30D adapter |
|---|---|
| Display | 320x240 RGB888 in, packed 4bpp out inside a normal-operation `gui_redraw` callback: window, bounds, stride, live 16-entry palette and ownership are supplied per frame. The rect is clipped to the window, RGB maps to the nearest palette entry, ownership is re-checked per row, and the lock is always released. A lost window returns `SL_ERR_BUSY` and Canon's next redraw restores its own screen. |
| Input | Updater: MPU key messages decoded with `payload/text/sl_input.c` (hardware-tested). Logical UP/DOWN/SET only; MENU is not sent in that context (R-17). Normal operation: `sl_input_30d.c` encodes Canon's own map (MENU `0xA0`, INFO `0xA1`, PLAY `0xA4`, SET `0xA6`, dials `0xA9`/`0xAA`; others unlabelled), `[RE]`/`[EMU]`. JUMP `0xA2` is SL's open/close key: `sl_cx_jump` toggles SL with one press and passes it to Canon in playback (Canon's image jump), `[RE]`/`[EMU]`. |
| Memory | Arenas granted inside the service's static reserve; the reported budget is exactly that reserve, or 0. |
| Storage (updater) | No filesystem service: every file call returns `SL_ERR_UNSUPPORTED`, no file capability bit, and the card is probed once for `has_cf` only (R-23). |
| Storage (normal operation) | Optional `sl_fio` service: all eight file calls go to `sl_fio`, SL names map into an SL-only root (`A:/SL/`), handles are owned, reads/writes are bounded to 4 KB, and read_at keeps the sequential position. `sl_store` arbitrates the card against Canon's capture path: a capture signal makes the adapter touch nothing, queues writes (whole, up to 4 KB) and drains them in order afterwards. No sync or rename is claimed. See `docs/PLATFORM_ADAPTER_CF.md`. |
| Disabled | Live View, full-field preview, RAW capture, exposure info, timing. |

`sl_gui_d30.c` is the callback-side display adapter for the canonical GUI: the camera
integration calls `sl_gui_d30_present()` from Canon's window draw callback, and it renders the
portable GUI through the same packed-4bpp mapping (`sl_30d_pixel.c`). It draws nothing unless
the display authority says SL owns the screen, nothing while a capture is active, clips to the
window, re-checks ownership and capture before every row, releases the GUI lock on every path,
and returns the display to Canon when it stops. `close()` disables all further drawing; Canon's
next redraw restores its own screen. Missing display services or a missing capture signal make
init fail closed. See `docs/GUI_DISPLAY_30D.md`; it is host-tested only (R-26).

`sl_30d_emu.c` is the emulated body used by `test_30d` and `test_gui_d30`: packed 4bpp LCD,
current draw window, live 16-entry palette, per-row ownership loss, stock redraw, MPU queue,
64 KB reserve (the documented, unmeasured target), CF presence flag, and fault injection for
draw context, stride, reserve size and card state. `sl_cf_emu.c` is the emulated card used by `test_cf`:
512-byte blocks, block chains, `A:/` paths, open handles and I/O fault injection. Both are
labelled SIMULATED and are host only.

```
make test       # test_runtime + test_30d + test_cf + test_input_30d + test_gui_d30 checks
make controls   # runtime + 30D adapter + file adapter + integrated + GUI display mutants
make normal-input  # normal-operation key map, routing and custom-menu navigation
make arm        # the adapters are also cross-compiled and gated (stack <= 1 KB, contract only)
```

With a mounted card the runtime loads profiles and config from it, saves the configuration to
the non-live slot, and writes JPEGs; `SL_TEST_CR2` adds genuine RAW row decoding over the
card (bounded 4 KB reads). A full RAW job still needs ~232 KB of job arena and is refused by
the 64 KB emulated 30D reserve (R-24).

Evidence, per-fact sources, the disabled list and the self-review are in
`docs/PLATFORM_ADAPTER_30D.md` and `docs/PLATFORM_ADAPTER_CF.md`; the normal-operation GUI
trace is `docs/handover/NATIVE_GUI_NORMAL.md`. No camera claim: the palette's real values,
the callback's on-camera task/stack, the FIO service's status derivation and any measured RAM
budget remain open (R-24, R-26, R-30).

## Coexistence policy (offline)

`sl_coexist.c` is the guest policy for running next to Canon's own tasks: when SL may touch
the platform, who owns the LCD, which keys SL may take, and what SL does while Canon shoots or
powers off. It wraps any `sl_platform_t` — the 30D adapter or the simulator — and gates the
display, the input queue and storage.

| State | SL | LCD |
|---|---|---|
| `WAIT_CANON` | touches nothing until Canon's start-up finished | Canon |
| `BACKGROUND` | session closed (arena released), idles | Canon |
| `FOREGROUND` | one runtime step per 20 ms | SL |
| `YIELD` | one no-op step per 100 ms while Canon's capture task works | Canon |
| `STOPPED` | task exits | Canon |

`MainCtrl` asks `sl_cx_filter_key` before Canon handles a key: shutter keys always pass and give
the screen back, navigation keys go to SL only while it owns the screen, and any other key
returns it. **Capture is not a key**: `SCap_Power` consumes `CaptureEventFlag` (K10), so the
integration calls `sl_cx_notify(SL_CX_EV_SHOOT_BEGIN/END)` from that path. **Power-off is
synchronous**: `sl_cx_power_off` is called from `MainCtrl`'s MPU `0x5C` handler (K8/K9), because
SL at priority 30 cannot run while that handler runs and the power is cut at its end.

The runtime sees a gated platform: display is per-row and epoch-checked, input only contains
the keys `MainCtrl` handed over, and every file entry point refuses (`SL_ERR_UNSUPPORTED`) with
all file capabilities cleared. Capture-side services are withheld as well: frame acquire, RAW
capture and exposure info are cleared, live view/preview/fps are zero, so a base adapter that
claims them cannot make SL use them. Concurrent storage waits for a file/card interlock with
`SRec_Cf` (R-29); settings and develop jobs are not claimed in this mode. All constants come
from Canon's 1.0.6 image and are re-derived by `tools/coexist_check.py` (11 facts, 19 controls).

Readiness is latched: a shot that starts and ends before `CANON_READY` returns the policy to
`WAIT_CANON`, so nothing opens a session before start-up is known complete. A Canon event that
preempts `sl_rt_init` (arena grant or config read) stops the resumed pass before `sl_rt_step`;
the session is released by the following pass (SL-015).

Display ownership is one `sl_gui_display_t` (`gui/sl_gui_display.h`). By default the policy
owns its own authority; `sl_cx_init_with_display` binds the GUI coexistence model's authority
so both read and write one object. The per-row gate reads it, and the policy reconciles its
session state to it before each step: a Canon revocation that arrives while the runtime is
drawing stops SL within one row, and a step error releases the display.

```
make coexist           # lifecycle emulation next to modelled Canon tasks
make coexist-controls  # five policy mutants must fail it
make coexist-arm-run   # the same test built armv5te, under qemu-arm
make integrated        # 30D adapter + policy + GUI ownership, one authority
make lifecycle         # normal-operation ordering, hidden idle, ownership and shutdown
make lifecycle-controls  # six lifecycle mutants must fail it
```

Requirements, evidence and the emulated results are in `docs/COEXISTENCE_ARCHITECTURE.md`;
the integrated behaviour, its negative controls and the cleanup/repeated-session checks are
in `docs/INTEGRATION_30D_COEXIST_GUI.md`. No camera claim: concurrent coexistence still needs
an MPU session resume Canon does not define (R-14, R-20), there is no loader, and the task
costs are placeholders (R-27). The integrated test's storage is a labelled in-memory graft:
the policy strips it, proving concurrent storage is withheld because no file/card interlock
exists (R-29), not because the adapter could not serve it.

## Budgets enforced

- **RAM:** the platform grants arenas against `ram_budget_bytes`.
  - The simulator defaults to 64 KB. This is the documented target and has not been measured on
    the camera.
  - A job that does not fit fails with `SL_ERR_NOMEM` and leaves the UI running.
  - A 30D CR2 (3596 x 2360 samples) needs a 284 KB base job arena (planar JPEG band + 147.6 KB
    streaming NR workspace + RAW decoder) plus an 11 KB stream arena: 296 KB total, 305 KB
    platform peak on host. With halation+bloom on (default 3 px radius) the stream arena is
    173 KB: 458 KB total, 467 KB platform peak on host (465 KB measured ARM peak, 9fed738).
    It is refused at 64 KB; the tests and the alpha's RAW job grant a SIMULATED 512 KB.
  - The stream footprint is `align(struct) + align(3*width) + sum(stage)`, where a stage is
    `align((r+1)*3*width) + align((2r+1)*width) + align(width)`. It grows with width and radius
    only, never with height.
    See `docs/MEMORY_ARCHITECTURE.md` and `docs/handover/PHOTO_MEMORY.md`.
- **CPU:** at most 8 input events and 16 job rows per step. A RAW row decodes at most 2 raw rows.
- **Queue and input sizes:** a 4-job queue, profiles up to 512 B, config up to 4 KB, and at most
  8192 px per side.
- **Stack:** `make arm` fails if any frame on the runtime's paths exceeds 1 KB. The worst today is
  920 B (the GUI detail screen); `sl_fio.c`'s worst frame is 80 B and the
  streaming NR frames are well below it.
- **libc:** `make arm` fails if `sl_runtime.o`, `sl_cr2src.o`, `sl_30d.o` or `sl_fio.o` reference
  anything beyond `sl_*`, `mem*`, `strlen/strcmp`, `(v)snprintf` and compiler helpers. This means
  no file I/O and no allocator; the NR stage takes its workspace from the job arena.
- **Storage:** when the storage capabilities are clear (the updater context R-23, and the
  concurrent coexistence policy R-29), the runtime makes no file calls. Configuration falls back
  to defaults, and save and jobs return `SL_ERR_UNSUPPORTED`. With a mounted filesystem, config,
  profiles, outputs and RAW reads go through `sl_fio` in 4 KB-bounded calls, with `sl_store`
  quiescing the card and queueing SL's writes while Canon records. An output is created with
  atomic create-if-absent (`SL_FILE_CREATE_EXCL`), so a file another writer just made is never
  truncated; a platform without that service (clear `SL_CAP_FILE_CREATE_EXCL`) refuses the job
  instead. A job's handles and partial output stay owned across a refused teardown
  (`sl_rt_idle` is false until the close/removal succeeds), and a failed close keeps the handle
  unless the adapter reports it spent. A capture signal delivered inside a card call cannot be
  obeyed: the arbiter reports it and the written output is closed as `SL_ERR_UNTRUSTED`, so it
  is removed instead of being claimed as clean.

## Build and run (WSL)

    make test       # host checks across runtime, 30D adapter, CF adapter and integration
    make controls   # every mutant (runtime, adapters, policy, integration) must fail `test`
    make arm        # libslruntime.a + the adapter objects; stack and libc gates
    make coexist    # SL's task next to modelled Canon tasks; lifecycle, timing and shutdown checks
    make coexist-controls  # five policy mutants must fail the coexistence test
    make integrated # 30D adapter + policy + GUI ownership over simulated services

`test` also takes `SL_TEST_CR2`, which adds RAW jobs. Private CR2 files stay outside Git
(under `artifacts/`).

`sl_simpf.c` is the simulated platform used by the unit tests; it is not linked into the alpha.
Its log lines are labelled `SIMULATED`. The one integrated executable is `arm_alpha/`
(`docs/EMBEDDED_ARCHITECTURE.md`); the former `runtime_demo` was retired into its gate A7.
The simulator maps the 30D controls (Quick Control Dial -> DOWN/UP, Main Dial -> RIGHT/LEFT, SET, MENU,
INFO; JUMP is unmapped). The LEFT/RIGHT part remains a proposal and has not been verified on
hardware; the normal-operation map (`docs/NORMAL_INPUT_30D.md`) evidences both dials as
next/previous (`UP`/`DOWN`) and MENU as `0xA0`. `sl_simpf_key` feeds 30D MPU key messages
through `payload/text/sl_input.c`, whose dial and SET decoding is hardware-tested.

## Not done yet

- **Camera fit:** the runtime library is about 111 KB of ARM text (before `--gc-sections`).
  A 30D RAW job needs about 296 KB of arenas, or 458 KB with halation+bloom; there is no
  granted range in normal operation and the 64 KB figure is a test target, not a measurement
  (`docs/MEMORY_ARCHITECTURE.md`, R-24, R-28).
- **Camera storage:** no SL context runs with a filesystem yet (R-23). The adapter's FIO path
  is ready for a normal-operation context, but its service-status derivation, the `A:/SL/`
  root provisioning and Canon-side locking are untraced (R-30); the updater must keep the
  `SL_CAP_FILE_*` flags clear.
