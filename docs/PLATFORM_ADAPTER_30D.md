# EOS 30D platform adapter — Platform Contract v0.2 (offline)

**Status:** `[SRC]` `[HOST]` only. No camera execution, no firmware change, no deployment.
**Date:** 2026-12-01
**Code:** `runtime/sl_30d.c`, `runtime/sl_30d_emu.c`, `runtime/test_30d.c`,
`runtime/sl_fio.c`, `runtime/sl_store.c`, `runtime/sl_cf_emu.c`, `runtime/test_cf.c`
**Related:** `docs/handover/PLATFORM_CONTRACT_V2.md`, `runtime/README.md`,
`docs/handover/NATIVE_DISPLAY.md`, `docs/SL_INPUT.md`, `docs/CF_READONLY_ACCESS.md`,
`docs/PLATFORM_RESOURCE_BUDGET.md`

## 1. What this is

`runtime/` contains the unified Silver Lantern runtime: one session
(`init -> step* -> shutdown`) over a `sl_platform_t` table of Platform Contract v0.2
functions. Until now the only table implementation was the host simulator
(`sl_simpf.c`), which uses stdio and `malloc`. This change adds the **EOS 30D adapter**:
the table implementation whose services are the 30D facilities the project has evidence
for, plus the explicitly disabled ones.

The adapter is deliberately separated from the body it runs on:

| Layer | File | Role |
|---|---|---|
| Adapter | `sl_30d.c` / `sl_30d.h` | Maps v0.2 calls onto camera services; owns capability reporting, arena bookkeeping and (when supplied) the file adapter. Portable C, no file I/O, no allocator. |
| Services | `sl_30d_services_t` | Normal-operation draw callback (window, bounds, live palette), MPU key queue, static RAM reserve, CF presence, optional normal-operation filesystem, log. |
| File adapter | `sl_fio.c` / `sl_fio.h` | Platform Contract file calls over the evidenced Canon FIO wrappers, used when the service supplies a mounted filesystem. See `docs/PLATFORM_ADAPTER_CF.md`. |
| Arbitration | `sl_store.c` / `sl_store.h` | One owner of the card: a capture signal makes every card call illegal, queues SL writes whole (4 KB) and drains them in order. See `docs/PLATFORM_ADAPTER_CF.md` S3.4. |
| Emulated body | `sl_30d_emu.c` / `sl_30d_emu.h` | Offline implementation of the services: packed 4bpp LCD, current window, 16-entry live palette, per-row ownership loss, stock redraw, key queue, 64 KB reserve, card flag. Host only. |
| Emulated card | `sl_cf_emu.c` / `sl_cf_emu.h` | Offline CF volume behind the optional filesystem service: blocks, block chains, absolute paths, fault injection. Host only. |
| Tests | `test_30d.c`, `test_cf.c` | Initialisation, shutdown, resource ownership, capability exactness, display/input/memory/storage behaviour, runtime integration, file scope and persistence. |

The same `sl_30d.c` is what a camera-side service implementation would link against; only
the body changes. Nothing about a host pass is camera evidence.

## 2. Facts the adapter uses, and their source

| Fact | Tag | Source | Used for |
|---|---|---|---|
| The normal-operation GUI exposes a draw context (GUI_CTX) with width `+0x08`, height `+0x0C`, stride `+0x04`, buffer base `+0x10`, lock `+0x14`; `gui_redraw 0xFF9309BC` publishes window `*0x5C58` / task `*0x5C5C` around the callback and clears both to 7 after it | `[RE]` `[EMU]` | `docs/handover/NATIVE_GUI_NORMAL.md` §3; `tools/verify_native_gui.py` E1/E2 | `display_begin/end/owned`; present refuses with `SL_ERR_BUSY` outside a callback or after loss |
| The fast fill path (`0xFF926CB0`) addresses `buf + (x>>1) + y*(stride>>1)` and writes packed 4bpp nibbles, 2 pixels/byte, RMW at odd edges | `[RE]` `[EMU]` | same §4 and flasher §6.2, real code under Unicorn | LCD geometry (`320x240`, stride 320, 160 B/row, 38 400 B), even=low / odd=high nibble, RMW |
| A 4-bit pixel is an index into a live 16-entry palette (`colour&0xF` selects the entry at `0x1B908`), programmed as YUV or RGB (`0xFFA1173C`, `0xFFA119B0`); the default values are Canon runtime data | `[RE]` `[EMU]` | same §4, E7/E9/E10 | adapter takes the live palette from the service and maps RGB to the nearest entry; no luma assumption |
| The flasher's MPU dispatcher passes every class `0xA0..0xBF` to one key callback; Canon's relay handles `0xA9`/`0xAA` (dials, signed detent count) and `0xA6` (SET) | `[RE]` `[EMU]` | `docs/SL_INPUT.md` §1, §3; `RESEARCH.md` §4a | `input_pop` + `payload/text/sl_input.c` decode |
| Rear Quick Control Dial = `0xAA`, CW `01` = DOWN / CCW `FF` = UP; SET = `0xA6`; Main Dial and MENU send nothing in this context | `[EXEC]` `[FEAT]` on the 30D (2026-11-30) | `docs/SL_INPUT.md` §6, §11 | advertised logical events: UP, DOWN, SET only |
| MENU's code is unknown in the updater and unassigned (`SL_KEY_MENU = -1`); normal operation names it `0xA0` | `[RE]` (negative updater); `[RE]`/`[EMU]` normal | `docs/SL_INPUT.md` §1, R-17; `docs/NORMAL_INPUT_30D.md` | MENU is not advertised in the updater and BACK is dropped; `runtime/sl_input_30d.c` is the normal-operation map |
| The updater context has no filesystem: only the tty driver, `/null` and `/tyCo/0`; no catFs/ATA/FSU code, no CF controller constant; main-firmware `FIO_*` globals overlap the flasher `.bss` | `[RE]` | `docs/CF_READONLY_ACCESS.md`, `RESEARCH.md` §4b' | without a filesystem service: every file call returns `SL_ERR_UNSUPPORTED`, no file capability bit, `max_path_bytes = 0` |
| Normal-operation main firmware has Canon `FIO_*` wrappers over ioLib and `catFs`, with `A:/` paths | `[RE]` | `docs/CF_READONLY_ACCESS.md` §2.1, `RESEARCH.md` §4i | the optional `sl_fio` service; file capabilities and `SL_STORAGE_FS_MOUNTED`/`FIO_AVAILABLE` only when it is supplied **and** a card is present |
| The CF slot is physically present (Type I/II) | `[DOC]` | `HARDWARE_MAP.md` §1 | `has_cf`, from one presence probe at init |
| No granted range exists in normal operation; the 8 KB `[0x17E000,0x180000)` reserve is a retired warm-restart pool patch; Canon's 6 MB heap is live and its free capacity is unmeasured | `[RE]` | `docs/MEMORY_ARCHITECTURE.md`, `runtime/sl_30d_memmap.h` | the adapter grants only what its service supplies and reports that number; with no grant it reports 0 bytes (R-24, R-28) |
| Sensor nominal 3504×2336 | `[DOC]` | `HARDWARE_MAP.md` §1 | `raw_width/raw_height` (nominal; not a readout claim) |

Compatibility that comes from a related model is not used. The display facts are 30D 1.0.6
flasher code; the input facts are 30D hardware runs.

## 3. Enabled surface

| Service | Contract behaviour |
|---|---|
| Contract version | `0.2` |
| Display | 320×240, accepts `SL_FMT_RGB888` only, partial present. Each present enters one normal-operation draw callback, clips the rectangle to the window ∩ context ∩ LCD, maps RGB888 to the nearest live-palette entry, and re-checks ownership before every row. Rejects wrong format (`SL_ERR_UNSUPPORTED`), bad stride/context/frame or a rect outside the context (`SL_ERR_INVALID_ARG`), no draw context or mid-frame loss (`SL_ERR_BUSY`). A rect fully outside the window is accepted and draws nothing. Never leaves the GUI lock held and keeps no pointer between frames. |
| Input | Non-blocking. Raw MPU messages are decoded by the hardware-tested `sl_input_key()`. Logical UP/DOWN/SET only; `SL_INPUT_NONE` with `SL_OK` when nothing is pending. Timestamps are 0 and `tick_ms_resolution` is 0 (no timing service claimed). |
| Memory | Arenas granted inside the service reserve, 8-byte aligned, first-fit over the **whole** candidate range (a hole smaller than the request is skipped, never overlapped), recorded per grant and returned on release. `ram_budget_bytes`/`largest_block` = the reserve size; `SL_ALLOC_STATIC_ARENA`; with no reserve, `SL_ALLOC_NONE`/0. |
| Storage (normal operation) | When the service supplies a mounted filesystem, all eight contract file calls go to `sl_fio.h` through the `sl_store` arbiter: SL names map into an SL-only root below `A:/`, handles are owned, reads/writes are bounded to 4 KB, read_at preserves the position, a capture signal (`sl_30d_capture_signal`) stops every card call and queues writes for an in-order drain, and no sync is claimed. See `docs/PLATFORM_ADAPTER_CF.md`. |
| Logging | Forwarded to the service log, which labels its own output. |

## 4. Explicitly disabled

| Capability | Reported | Behaviour |
|---|---|---|
| Live View / frame acquisition | `has_live_view = 0`, `SL_CAP_FRAME_ACQUIRE` clear | No acquire function exists in the table; nothing simulates frames |
| Full-field preview / preview fps | `has_full_field_preview = 0`, `max_preview_fps = 0` | — |
| Still RAW capture | `SL_CAP_RAW_CAPTURE` clear | — |
| Exposure information | `SL_CAP_EXPOSURE_INFO` clear | — |
| Storage read/write/seek/read-at/sync | without a filesystem service: `SL_CAP_FILE_*` all clear, `max_path_bytes = 0` | All eight file entry points return `SL_ERR_UNSUPPORTED` and make no service call; `storage_flags` is `SL_STORAGE_UPDATER_CONTEXT` only. With the service but no card, `storage_flags` is 0 and the same refusal applies. |
| Sync and atomic rename | `SL_CAP_FILE_SYNC` and `SL_STORAGE_ATOMIC_RENAME` always clear | The evidenced FIO interface has no sync or rename wrapper; the runtime's dual-slot config protocol is used instead. |
| Timing | `SL_CAP_TIMING` clear | No tick/msleep service; the adapter does not invent one |
| MENU / LEFT / RIGHT / PLAY / DELETE / shutter events | Absent from `input_flags` | Codes other than the dials and SET decode to nothing |
| Native LCD pixel format | Not advertised (`SL_FMT_NATIVE_LCD` unset) | The adapter takes RGB888 and does the packing itself |

Unknown capability is treated as unavailable, per v0.2 §4.3.

## 5. Lifecycle and ownership

- `sl_30d_init` validates the service table (display begin/end/owned, input pop, card
  presence and log are required; the reserve pair may be absent, which means no memory; the
  filesystem service may be absent, which means storage disabled), asks the card service
  **once**, records the reserve, and, if a filesystem service is supplied and a card is
  present, initialises `sl_fio`. A failure retains nothing.
- `sl_30d_platform` returns the full v0.2 table. Before init and after shutdown every service
  call returns `SL_ERR_UNSUPPORTED` and the capability set is empty.
- Arena grants are first-fit in the reserve. `arena_release` only releases a grant whose base
  matches; unknown or already-released arenas are ignored, never double-counted.
- `sl_30d_shutdown` returns `SL_ERR_BUSY` while a grant is live, Canon owns the card,
  buffered writes cannot be drained, or a file handle is open, so a
  caller that forgot `sl_rt_shutdown` or `file_close` is told rather than silently forgiven.
  It is idempotent, and a second call after success returns `SL_OK`.
- A display present always pairs `display_begin` with `display_end`, including on the
  stride-mismatch and mid-frame-loss paths. Ownership is Canon's: the adapter draws only in
  the callback's window, never restores stock pixels itself, and leaves a partial frame to
  Canon's next `gui_redraw` (NATIVE_GUI_NORMAL.md §5, O1–O6).

## 6. Verification (offline)

Commands (WSL, from `runtime/`):

```
make test        # test_runtime + test_30d + test_cf checks (counts in VERIFICATION.md)
make controls    # runtime + 30D adapter + file adapter mutants, all rejected
make arm         # armv5te: adapter and file adapter objects compiled; stack and libc gates pass
```

`test_30d` covers, with positive cases and controls:

- init rejection for NULL/incomplete service tables (including a missing `display_owned`),
  one-sided reserve pairs, double init, shutdown idempotence, re-init after shutdown, and
  the stopped-adapter surface;
- exact capability contents: enabled flags, disabled flags, formats, geometry, input bits,
  storage flags, RAM numbers, `tick_ms_resolution`, and no write past a smaller
  `struct_size`;
- display: palette-index packing and RMW at even/odd x, all rejected bound/format/stride/
  frame cases without touching the framebuffer, no lock taken for rejected calls, release on
  a bad stride, refusal outside a draw context, and a full-frame packed golden;
- window clipping: a window smaller than the request draws only the intersection, a fully
  outside rect is a no-op, the right/bottom edge does not wrap, and screen bounds are still
  rejected before the context is taken;
- palette: red/green/blue/white select their live entries, and the grey-ramp control maps
  the same red to a different index;
- context loss: ownership lost after two rows returns `SL_ERR_BUSY`, writes no later row,
  releases the lock, and refuses after Canon takes the display;
- stock restoration: a guest frame changes the LCD, nothing restores it without Canon, and
  `sl_30d_emu_stock_redraw` restores the pristine screen byte-for-byte;
- input: dial counts in both directions, SET, ignored codes, a full sweep of `0xA0..0xBF`
  that must never emit an unadvertised event, queue bound behaviour, and the stopped state;
- memory: two live grants, NOMEM at the reserve edge, gap reuse, double release, unknown
  base, `SL_ERR_BUSY` on shutdown with a live grant, and no-reserve behaviour;
- storage: all eight entry points return `SL_ERR_UNSUPPORTED`, no file calls, and the card
  service is probed only once;
- the file adapter over the emulated card: scope, ownership, bounds, error mapping, capture
  arbitration (queueing, interrupted drain, shutdown, abandon) and config
  persistence (`test_cf`, `docs/PLATFORM_ADAPTER_CF.md`);
- the runtime over the adapter: session arena accounting, GUI redraw into the emulated LCD
  compared against an independently packed golden, input driving the GUI, develop refused
  with no file/card access, config-save refusal, a too-small reserve and no reserve
  (`SL_ERR_NOMEM`), display-context loss surfacing as `SL_ERR_BUSY`, and 100 full
  init/shutdown cycles with no grant, lock or counter growth.

Adapter mutants rejected: Live View claimed; mounted filesystem claimed; RAM budget
overclaimed; LEFT advertised; SET emitted as MENU; storage stub reports success; released
grant stays allocated; live grant not counted; right/bottom display bounds dropped; nibble
order swapped; display context never released; contract minor reported as 1; window clipping
ignored; per-row ownership not rechecked; live palette ignored.

Deliberate fault injection is supplied by the emulated body: draw context absent, ownership
lost after N rows, display taken by Canon, stride/context mismatch, smaller window, too-small
reserve, empty reserve, absent card.

`python3 tools/verify_native_gui.py <item1_MAIN_FIRMWARE.bin>` re-derives the normal-operation
facts from Canon's image: 19 checks and 11/11 mutation controls (including guard removal,
uniform palette and forced chroma).

## 7. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** Display facts are 30D 1.0.6 flasher code (`[RE]`/`[EMU]`); input is 30D hardware (`[EXEC]`/`[FEAT]`); storage absence is `[RE]`. No DIGIC-family inference. |
| 2 | Addresses/registers traced | **Pass.** No new address is used; the facts are GUI_CTX fields and MPU key codes already traced in `RESEARCH.md` §4a (§ 4f added) and `docs/handover/NATIVE_DISPLAY.md`. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** No new performance claim. The emulator's 64 KB reserve is labelled as the unmeasured target; the adapter would report whatever a real service grants. |
| 5 | Reversibility/brick safety | **Pass.** No firmware, bootflag, NVRAM or camera write. Host-only tests. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** The real runtime, GUI, engine, `sl_input.c` decoder and adapter run against the emulated body; the emulator is explicitly labelled, and no test result supports a tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** New claims are `[SRC]`/`[HOST]`. No `[EXEC]`/`[FEAT]`/`[PHOTO]` added. |

## 8. Not proven / open

- **Palette values.** The interpretation is proven: a 4-bit pixel indexes Canon's 16-entry
  palette, programmed as YUV/RGB (`NATIVE_GUI_NORMAL.md` §4). The *values* Canon loads at
  boot are runtime data and are not in the firmware image. The adapter uses the live palette
  its service supplies and maps RGB to the nearest entry; host tests use a labelled emulated
  palette. On-camera output needs visual confirmation before any `[FEAT]` claim (R-26).
- **GUI context lifetime on hardware.** The normal-operation lifetime is proven from the
  image and under emulation: `gui_redraw` publishes window/task, the callback runs, both are
  cleared to 7. Whether SL can run in a `GuiMainTask` callback, with which task/stack, and
  what a full-window nearest-colour blit costs, is unverified (R-16, R-24, R-27).
- **RAM budget.** No measured on-camera reserve exists, so the real adapter reports 0
  bytes / `SL_ALLOC_NONE` and the runtime refuses to start (`SL_ERR_NOMEM`). The emulated
  64 KB is a labelled test reserve, not a camera budget: the runtime's measured peak is
  205,120 B at the 3596-sample CR2 width (430,224 B at the largest accepted image), so the
  emulated reserve cannot host one (`docs/MEMORY_ARCHITECTURE.md` §5, R-28).
- **Storage.** Still none in any SL context (R-23). The adapter serves the normal-operation
  FIO interface when a service supplies it, but no SL context runs alongside the main
  firmware, and the updater has no filesystem. The runtime therefore runs configuration-free
  and refuses develop jobs in the updater context; over the emulated card it persists
  configuration and develops PPM/CR2 (`docs/PLATFORM_ADAPTER_CF.md`). The `sl_store` arbiter
  binds SL to a capture signal, not Canon to a lock: with no file/card interlock evidenced
  (R-29) the guest policy still withholds storage, and up to 4 KB of queued writes can be lost
  at a power cut (R-35). The service's error
  status derivation and the `A:/SL/` root provisioning are untraced (R-30).
