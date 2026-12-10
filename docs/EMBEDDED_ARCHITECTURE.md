# Silver Lantern embedded application architecture (alpha)

**Status:** `[SRC]` `[HOST]` `[EMU]` only. This is the one authoritative description of the
embedded application: what the product is, which code is emulator infrastructure, and which
physical platform services do not exist yet. No part of it is camera evidence, and nothing here
installs, flashes or writes a camera, card, bootflag or NVRAM.
**Date:** 2026-12-01. **Baseline:** master `604b605` plus the accepted branches `4b97028`
(platform consolidation), `9fed738` (imaging), `b2f22cb` (storage arbitration), `1dffbcf`
(normal-startup lifecycle), `e8c015d` (ARM alpha build), `3f84941` (FIR pipeline), integrated
on `integration/alpha-architecture-d41c` (`6728c57`), and `integration/product-dep-closure-6728`
(R-41: the product closure needs no host stdio or allocator).
**Authority:** where this document and the build disagree, the build wins and this document is
corrected. The build is `arm_alpha/Makefile` (link lists), `arm_alpha/sl_alpha.c` (gates in the
executable) and `tools/arm_alpha_build.py` (build, dependency and release gates). The module
table in section 3 is read by the inventory gate: a linked module missing from it fails the build.

## 1. One application, three kinds of code

```
            Canon EOS 30D main firmware (not in this repository)
   MainCtrl key dispatch | SCap capture | GuiMainTask | 0x5C power handler | FIO | heap
                 |  hooks and services: UNAVAILABLE on a camera (section 5)
 ----------------+-------------------------------------------------------------------
  PRODUCT        |  sl_coexist   lifecycle owner: WAIT_CANON/BACKGROUND/FOREGROUND/YIELD/STOPPED,
  (portable,     |               the display authority, the key filter, shutdown
   camera-side)  |  sl_runtime   one SL session: GUI menus, configuration, develop jobs
                 |  sl_30d       Platform Contract v0.2 over sl_30d_services_t
                 |   + sl_fio + sl_store   file adapter and capture arbiter (when a FS exists)
                 |  sl_input_30d / sl_input   normal-operation and updater key decoders
                 |  gui/ (model, render, display authority), engine/ (frozen photography)
 ----------------+-------------------------------------------------------------------
  EMULATOR       |  sl_30d_emu   SIMULATED 30D services: packed LCD, keys, reserve, card slot
  (host/qemu)    |  sl_cf_emu    SIMULATED CF volume behind the FIO service table
                 |  sl_gui_coexist   SIMULATED Canon side: stock menu and shutter state
 ----------------+-------------------------------------------------------------------
  HARNESS        |  arm_alpha/sl_alpha.c   plays Canon's tasks through the product's entry
                 |  points and checks the acceptance gates; stdio artifacts via semihosting.
                 |  accept_minimal.c is a second, independent application over the same
                 |  objects (acceptance suite, §8.4).
```

The product has exactly one runtime (`runtime/sl_runtime.c`), one lifecycle owner
(`runtime/sl_coexist.c`), one display authority (`gui/sl_gui_display.c`) and one platform
(`runtime/sl_30d.c`). The integrated executable links exactly that product over the emulator,
so the alpha and the camera build differ only below `sl_30d_services_t` and above the hooks.

### 1.1 Entry surface

A loader task and Canon's hooks call only these (`runtime/sl_coexist.h`, `runtime/sl_30d.h`):

| Entry | Caller (Canon context) | Contract |
|---|---|---|
| `sl_30d_init`, `sl_30d_platform` | SL task start | validate the service table; no grant, one card probe |
| `sl_cx_init_with_display` | SL task start | touches no service; `WAIT_CANON` |
| `sl_cx_iterate` | SL's own task, priority 30, loop | one bounded step, returns the sleep in ms; `-1` once stopped |
| `sl_cx_notify(CANON_READY / CANON_GUI / SHOOT_BEGIN / SHOOT_END)` | Canon task context | O(1), no platform call |
| `sl_cx_filter_key` | MainCtrl key dispatch | O(1); 1 = SL took the key, 0 = Canon's |
| `sl_cx_jump` | MainCtrl key dispatch, JUMP (`0xA2`) | O(1); opens/closes SL, 1 = SL took it; playback keeps it |
| `sl_cx_power_off` | the MPU `0x5C` handler (MainCtrl, 21) | display back to Canon before it returns; see 2.4 |
| `sl_30d_capture_signal` | Canon's capture path | storage arbitration (only when storage is ever granted) |
| `sl_30d_shutdown` | SL task exit | refuses while a grant, handle or buffered write is live |

`tools/arm_alpha_build.py` links the PORTABLE objects alone from these roots (the *product
closure*, section 4); anything the closure needs from outside is a dependency the target must
supply.

## 2. Ownership rules (the minimum alpha)

### 2.1 Initialisation
Before `CANON_READY` SL makes no platform call: `sl_cx_iterate` returns the idle period, every
key passes to Canon and the entry gesture is ignored. `CANON_READY` moves to `BACKGROUND` with
Canon owning the display. The adapter makes exactly one card-presence probe at init.

### 2.2 Menus
Canon's menus stay Canon's: while Canon owns the display every key passes (`MENU` 0xA0 opens
Canon's menu, the dials move Canon's cursor, INFO/PLAY/selector/status classes are never SL's).
SL is entered from Canon's own menu item (the entry hook sends `TOGGLE`). While SL owns the
display the Quick Control Dial, SET and MENU (as SL's BACK) are SL's; every other class is
Canon's and returns the screen. SL's session never edits Canon's menu state.

### 2.3 Stock photography first
Capture is a notification from Canon's SCap path (`SHOOT_BEGIN`), never inferred from a key.
It moves SL to `YIELD` and the display to Canon at once; the policy re-checks the authority,
the revocation epoch and its state before every presented row, so a capture or a Canon dialog
that arrives between two rows stops SL after the row in flight (R-33: fail-safe, not atomic).
While Canon shoots SL's task makes no platform call. A shutter key only returns the screen.

### 2.4 Resources and shutdown
* **Display:** one `sl_gui_display_t`; `sl_gui_display_grant` is the only writer.
* **Memory:** arenas only from the reserve the service reports; no reserve = `SL_ALLOC_NONE`
  and SL does not start. A session that does not fit is a fault that returns the display.
* **Storage:** withheld in concurrent mode. The policy clears every file capability and its file
  entry points refuse without touching the adapter (R-29). The adapter, file adapter and arbiter
  are linked and exercised only in the sequential context (A7).
* **Session lifetime (SL-015/SL-016):** `sl_cx_power_off` returns the display to Canon and stops
  SL before the handler returns. It releases the session only when SL's task is outside a step;
  when the handler preempted `sl_rt_step`, SL's own task releases it on its next
  `sl_cx_iterate`, which then returns -1. `in_step` is a word written only by SL's task.
  With storage withheld, power-off writes nothing.

## 3. Module inventory

Each linked translation unit belongs to exactly one list in `arm_alpha/Makefile`.

| Module | Group | Role |
|---|---|---|
| `sl_coexist.c` | portable-runtime | lifecycle owner, gated platform, key filter, power-off |
| `sl_runtime.c` | portable-runtime | the SL session: arenas, GUI driving, configuration, jobs |
| `sl_cr2src.c` | portable-runtime | CR2 row source over the contract (frozen) |
| `sl_denoise_stream.c` | portable-runtime | streaming hot-pixel/chroma/luma NR (frozen) |
| `sl_30d.c` | portable-runtime | EOS 30D Platform Contract v0.2 adapter |
| `sl_fio.c` | portable-runtime | file adapter over the Canon FIO service table |
| `sl_store.c` | portable-runtime | storage arbiter against Canon's capture path |
| `sl_input_30d.c` | portable-runtime | normal-operation MPU key classification |
| `sl_input.c` | portable-runtime | updater-context MPU decode used by the adapter's input poll |
| `sl_gui_model.c` | portable-runtime | GUI model and navigation |
| `sl_gui_render.c` | portable-runtime | RGB renderer, one present per row |
| `sl_gui_display.c` | portable-runtime | the display-ownership authority |
| `sl_gui_d30.c` | portable-runtime | normal-operation GUI display adapter: renders the canonical GUI inside Canon's window callback, clips to the window, maps through the live palette, gates on ownership and capture per row |
| `sl_30d_pixel.c` | portable-runtime | the one RGB888 -> packed 4bpp mapping and live-palette nearest entry, shared by both present paths |
| `jpeg.c` `film.c` `color.c` `grain.c` `profile_io.c` `config.c` | portable-runtime | engine (photography frozen; `config.c` is settings) |
| `raw_dev.c` `cr2_decode.c` `cr2_meta.c` `lj92.c` `image.c` | portable-runtime | RAW decode; the file-based developer is linked but unreachable, and the engine's FILE/heap output modes are host-only (section 4) |
| `sl_30d_emu.c` | emulated-platform | SIMULATED 30D services |
| `sl_cf_emu.c` | emulated-platform | SIMULATED CF volume (host `malloc`/stdio for fixtures) |
| `sl_gui_coexist.c` | emulated-platform | SIMULATED Canon stock menu and shutter |
| `sl_alpha.c` | application-harness | Canon's tasks, the gates, artifacts |

The memory report charges the harness-declared device state (`g_emu`, `g_cf`, `g_stock`,
`g_co`) to the emulated platform and the product instances (`g_ad`, `g_pf`, `g_cx`, `g_rt`) to
the product, so emulator memory is never read as a product requirement.
`arm_alpha/accept_minimal.c` is a second application over the same PORTABLE and EMULATED
object lists for independent acceptance testing (§8.4); it is not linked into `sl_alpha.elf`
and does not appear in this table.

## 4. Dependencies: no host stdio in the product, semihosting only in the harness

**Product closure** (PORTABLE objects, product entry points as the only roots, no library):
103,680 B text, 0 B data, 5,132 B bss on armv5te. Its undefined symbols, gated by class in
`tools/arm_alpha_build.py` (`PRODUCT_EXTERNAL`; an unclassified, host stdio/allocator or emulator
symbol fails):

| Class | Symbols | Reached from |
|---|---|---|
| compiler runtime | `__aeabi_*` soft-float and division helpers | engine arithmetic |
| libc memory/string | `memcpy memmove memset strchr strcmp strlen strncpy strpbrk` | throughout |
| libc format | `snprintf vsnprintf` | runtime log/paths, GUI text |
| libm | `pow` | `color:sl_color_init`, `film:sl_film_compile` |

The closure has no host stdio and no host allocator (R-41, closed). The alpha builds the frozen
engine with `SL_ENGINE_NO_HOST_IO` (`arm_alpha/Makefile`): the JPEG encoder writes through the
caller's sink only and the LJ92 bitstream reads caller memory only, so the FILE sink, the
heap-buffer encoder and the file-backed bitstream are compiled out of the code the product
reaches. A FILE or heap-buffer encoder selected in a product build fails closed at
`sl_jpeg_end`; it is never written. The desktop engine (`engine/Makefile`, `host_alpha`, the
engine tests) does not define the macro and keeps every mode, and the product's photographic
output is byte-identical across the change (`VERIFICATION.md`). The symbol gate is the
regression control: any host stdio/allocator symbol in the closure fails the build, and a build
without the profile is a negative control that must be rejected.

The closure's resource split — product code, product static state, arenas, stack chains, and
the emulator/harness bytes that are not product requirements — is measured by
`tools/resource_report.py` and recorded in `docs/OFFLINE_RESOURCES.md`.

**Semihosting:** only through newlib `rdimon` in the alpha image. The harness's stdio
(transcript, PPM/JPEG artifacts, CR2 and profile loading) uses it directly; the product closure
contains no host stdio symbol, so no product path can reach semihosting. A camera image has no
semihosting.

**Host libc in emulator code:** `sl_cf_emu.c` uses `malloc`/`free` and stdio to load fixtures;
`sl_30d_emu.c` uses `printf` when verbose. Neither is linked into a camera build.

**Simulated services:** every `sl_30d_services_t` entry and every FIO entry the alpha uses comes
from `sl_30d_emu.c`/`sl_cf_emu.c`; Canon's stock menu and shutter come from `sl_gui_coexist.c`;
Canon's notifications and hooks are called by the harness. Section 5 lists what is missing for
each on a camera.

**Freestanding runtime image (2026-12-01):** `arm_alpha/freestanding/` links the same product
and canonical GUI **without** newlib, `rdimon`, semihosting, libc or libm: `_start`, a target
support layer for `mem*`/`str*`/format/`pow` and two verification syscalls, plus the emulated
platform. It is the direct answer to the offline part of SL-034. Its dependency closure,
memory, stack chain and reproducibility gates are `tools/freestanding_check.py`; the report is
`docs/FREESTANDING_RUNTIME.md`. It has no CF backend and no card, so storage, Live View and
Fusion are disabled by construction, not only by the policy. The rdimon alpha above remains the
behavioural gate harness.

## 5. Physical platform services: unavailable

No camera-side implementation of any service exists in this repository (`check_services`
asserts it). Each line is an integration point with its evidence and the open risk.

| Service or hook | Needed for | Evidence today | Status |
|---|---|---|---|
| Loader + SL task creation (priority 30) | everything | `[RE]`/`[EMU]` startup lifecycle (`payload/startup`, 4m); no loader in any held image | UNAVAILABLE (R-14, R-20, R-36, SL-008) |
| `display_begin/end/owned` inside Canon's GUI draw callback | A3 | `[RE]` GUI globals and fast fill, `[EMU]` | UNAVAILABLE (R-26) |
| live 16-entry palette | A3 | `[RE]` palette setters; values are runtime data | UNAVAILABLE (R-26) |
| `input_pop` / MainCtrl key filter hook | A2, A3 | `[RE]` normal-operation key map, `[EMU]` | UNAVAILABLE (R-34) |
| `reserve_base/size` (a granted RAM range) | A3, A5 | `[RE]` memory map: no spare range; heap occupancy unmeasured | UNAVAILABLE (R-24, R-28) |
| `card_present` | A1 | `[RE]` | UNAVAILABLE |
| FIO table (`open create read write seek close size remove`) | A7 only | `[RE]` wrappers; status mapping untraced | UNAVAILABLE (R-30); withheld in concurrent mode (R-29) |
| `CANON_READY`, `CANON_GUI`, entry `TOGGLE` notifications | A1, A2, A4 | design integration points | UNAVAILABLE |
| `SHOOT_BEGIN/END` from SCap; capture signal | A4 | `[RE]` K10 capture path | UNAVAILABLE (R-32) |
| `0x5C` handler calling `sl_cx_power_off` | A6 | `[RE]` K8/K9 direct body; total duration unmeasured | UNAVAILABLE (R-31) |
| task stack, timing, scheduler costs | all | **offline 2026-12-01:** worst static chain 2,160 B (lower bound; GUI draw path, platform/libc frames excluded), step bounds 8 events / 16 rows / queue 4 (`docs/OFFLINE_RESOURCES.md` §6–§7); a camera task stack, wall-clock cost and interrupt nesting remain unmeasured | UNAVAILABLE for the physical part (R-27, R-28, SL-020, SL-021) |

## 6. Competing implementations: disposition

| Implementation | Was | Now |
|---|---|---|
| `runtime/runtime_demo.c` (+ `make demo`, `make arm-run`) | a second ARM integrated executable over `sl_simpf` | **removed**; its develop/ARM==host role is gate A7 of the alpha; the FIR pipeline's ARM stage builds `arm_alpha` |
| `arm_alpha` stations over `sl_simpf` + updater-context adapter | pre-consolidation alpha (two platforms, no policy) | **replaced** by the integrated executable (one platform, under the policy) |
| `runtime/sl_simpf.c` | simulated platform | unit-test infrastructure for `test_runtime`/`test_coexist` only; not linked into the alpha |
| `host_alpha/` | host desktop application over the stdio engine | host reference tool, not part of the embedded application and not the alpha |
| `payload/startup/task.c` | startup task with stub platform and stubbed `sl_rt_*` | emulation harness for Canon's cold start (Unicorn); links the real policy; not the application |
| `payload/runtime`, `payload/resident`, `payload/src`, `payload/text` | historical updater-context diagnostics | frozen history; only `payload/text/sl_input.c` is product code |
| `runtime/test_integrated.c` in-memory file service | test fake | stays a test fake (proves the policy strips storage) |
| per-row ownership/lifecycle copies at `c98235c`, `743a8a1` | earlier designs | superseded by `4b97028`'s one authority (SL-003) |

## 7. Photography freeze

`docs/PHOTOGRAPHY_FREEZE.sha256` (37 files) freezes the film, colour, grain, JPEG and RAW
modules, `sl_cr2src`, the streaming NR stage and the 13 `.film` profiles; the gate hashes each
with CRLF folded to LF. Re-frozen three times, each with a recorded rationale: on
`integration/alpha-architecture-d41c` the accepted imaging consolidation `9fed738` (planar JPEG
band, streaming NR, film stream) changed `film.c/.h`, `jpeg.c` and `sl_cr2src.h` and added
`sl_denoise_stream.c/.h`; on `integration/product-dep-closure-6728` the R-41 fix adds
`#if !defined(SL_ENGINE_NO_HOST_IO)` around the JPEG encoder's FILE/heap output branches and the
LJ92 file-bitstream refill, with no other change to either file (arithmetic, tables, band
layout and emitted bytes are untouched, and the desktop engine compiles the unguarded code); and
in nitpick round 1 (2026-12-10) two host-path correctness fixes: `cr2_decode.c` gives each
dcraw run its own temp file, removes it when dcraw fails and checks raw buffer sizes before
`malloc` (N-008, N-009), and `cr2_meta.c` widens the top byte before `<< 24` (N-014, signed-shift
UB). `ALPHA_CHART.JPG`/`ALPHA_30D_LCD.PPM` and every payload image are byte-identical. `python3 tools/arm_alpha_build.py --refreeze-photography` records a re-freeze; it must be
committed with its rationale and never used to silence a failure.

## 8. Acceptance gates

### 8.1 In the executable (`arm_alpha/sl_alpha.c`, ARM under qemu-arm and host, same sources)

| Gate | Proven over SIMULATED services |
|---|---|
| A0 image | `.data` copied, `.bss` zeroed, `.rodata` readable, indirect calls, 32-bit contract ABI |
| A1 init | adapter over services + mounted card; 15/15 table entries; contract 0.2; no Live View/timing; RAM budget = SIMULATED reserve; policy view has no file capability; `WAIT_CANON` touches no display/memory/card; keys and entry ignored before `CANON_READY` |
| A2 stock menus | MENU opens Canon's menu, QCD moves Canon's cursor, INFO/PLAY/Main Dial stay Canon's; SL draws nothing while Canon owns the screen |
| A3 SL menu | entry from Canon's SL item; one arena in the reserve; LCD equals the GUI frame through the live palette after each of draw, dial, SET, MENU-as-BACK; Canon's menu state untouched; INFO inside SL's menu is Canon's and returns the display; the exit gesture returns the display; Canon's redraw leaves no SL pixel |
| A4 photography | capture between two rows: no later row, `YIELD`, Canon owns the display; no platform call while shooting; no entry while shooting; develop refused; half press invents no capture; Canon dialog revocation between rows; no card call in concurrent mode |
| A5 resources | 64 sessions: one-session high water, two display transitions each, no fault, no nested lock; adapter closes idempotently; incomplete service table refused; one byte short and zero reserve refused as faults that return the display and leak nothing |
| A6 shutdown | direct power-off returns the display and releases (SL-016); afterwards no draw, every key Canon's, idempotent; power-off inside a step releases only on SL's next step (SL-015); power-off while recording writes nothing |
| A7 develop | sequential context over the emulated card: profiles, chart developed through the contract, 4 KB-bounded card calls, JPEG artifact, everything released; optional CR2 with a SIMULATED 512 KB reserve |

### 8.2 Build gates (`tools/arm_alpha_build.py`)
ELF (static ET_EXEC, EABI5 soft-float, no relocation/undefined/dynamic, one platform, no
simulated platform, no process/persistence symbol), budgets (`arm_alpha/budgets.json`), stack
(1 KB/frame), memory attribution (groups + residual = section totals), inventory (section 3),
freeze (section 7), service boundary (no camera body), persistence-free product sources,
contract-only core objects, product closure (section 4: by class, and explicitly no host
stdio/allocator), two byte-identical builds, two identical emulated runs, ARM == host
artifacts. `--controls` runs 19 negative controls: fourteen against the build gates and five
behavioural mutants of the product (storage gate, display gate, power-off display,
session-lifetime owner, Canon's INFO key), each of which must make the executable's own gate
fail. Two of the build controls cover the closure: a synthetic `fwrite`/`realloc`/`malloc`
dependency must be rejected, and an engine build without `SL_ENGINE_NO_HOST_IO` must fail the
same gate.

### 8.3 Suites that must stay green
`make -C engine test`, `make -C gui test`, `make -C runtime test controls coexist
coexist-controls normal-input arm`, `make -C arm_alpha accept-check accept-controls`, and with
the git-ignored ROM: `tools/coexist_check.py`, `tools/memory_map_check.py`,
`tools/loader_check.py`, `tools/normal_input_check.py`, `tools/verify_native_gui.py`,
`payload/startup/check.sh`. Results are in `VERIFICATION.md`, "Embedded alpha architecture"
and "Minimal-alpha acceptance suite".

### 8.4 Independent acceptance suite (`arm_alpha/accept_minimal.c`)

A second executable over the same PORTABLE and EMULATED objects, built only for testing. It
adds no runtime, platform or product behaviour, and it shares no helper or expected value
with `sl_alpha.c`; it has its own Canon-side driver, stock-event accounting and LCD oracle
(the packed nibble is checked per pixel against the nearest live palette entry). It accepts
the minimum alpha by area, addressing SL-024 and SL-025:

| Area | Acceptance |
|---|---|
| INIT | one card probe, contract table, no Live View/timing claim, `WAIT_CANON` touches nothing, Canon owns the screen after `CANON_READY` |
| MENU | normal-context entry from Canon's item, LCD equals the GUI frame through the palette after each draw, dial/SET/MENU-as-BACK, exit returns the display and the arena, Canon's state unchanged; the updater map stays silent on MENU |
| STOCK | Canon consumes each of its classes once, SL takes only navigation while it owns the screen, Canon key/dialog/shutter returns the screen, no invented capture, no card write |
| CAPS | file capabilities withheld at the policy and every entry refused without a card call, develop refused before the card, Live View/Fusion disabled with a reason and no platform operation, no LEFT/RIGHT or physical UP/DOWN |
| MEMORY | exact session size accepted; one byte short and no reserve refused as `SL_ERR_NOMEM` with the display returned, nothing held, Canon still usable |
| SHUTDOWN | synchronous power-off, deferred release under a suspended step, no draw or key after `STOPPED`, no card write during a shot, adapter refuses to close with a live grant |

`make -C arm_alpha accept-check` requires identical transcripts from the host and qemu-arm;
`make -C arm_alpha accept-controls` runs 12 behavioural mutants, each of which the suite must
reject. Results: `VERIFICATION.md`, "Minimal-alpha acceptance suite".

### 8.5 What the alpha does not claim
No `[EXEC]`, `[FEAT]` or `[PHOTO]`. Every physical service in section 5 is unavailable; the FIR
release stays withheld by its loading gate (R-40); P0 evidence gates SL-008..SL-013 and SL-019
remain open. The executable proves the product's behaviour over its declared interfaces, not
that a camera provides them.

```
python3 tools/arm_alpha_build.py --require-clean   # two builds, all gates, emulated + host runs
make -C arm_alpha controls                          # every negative control must be rejected
python3 tools/resource_report.py                    # offline code/static/arena/stack report
```
