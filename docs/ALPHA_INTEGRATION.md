# Embedded alpha integration build and acceptance checklist

**Status:** `[SRC]` `[HOST]` `[EMU]` only. Offline executable target; **not** a firmware
installer. No camera execution, no firmware change, no bootflag, no flash, no card write.
**Date:** 2026-12-01
**Base:** `master` `604b605`; work on branch `integration/embedded-alpha-e7b3`.
**Authority:** this document, `runtime/Makefile` (`alpha`, `alpha-arm`, `alpha-symbols`) and
`tools/alpha_integration.py` define the alpha integration build. Where they disagree, the
build and the gate script win and this document must be corrected.

## 1. What this build is

The embedded alpha integration target links the whole portable embedded stack into **one
offline executable** and runs it end to end:

```
logical input  ->  GUI model -> GUI renderer -> display_present_rect
                         ^                            |
                         |                            v
                 EOS 30D Platform Contract v0.2 adapter (sl_30d.c)
                         |
                 SIMULATED 30D service body (sl_30d_emu.c)
```

It exists to answer a narrow question: *does the embedded stack link, initialise, draw,
accept input, refuse what it cannot do, and shut down cleanly as one unit?* It does not
answer whether the same unit runs on a camera.

It is deliberately **not**:

- an FIR, `AUTOEXEC.BIN`, bootflag or flash installer;
- a payload for Canon's updater dialog;
- a camera service implementation;
- a photography-feature build (photography is frozen; see §7).

The executable prints one `GATE <id> PASS|FAIL <reason>` line per acceptance condition and
exits non-zero if any condition fails. The same source is built for the host and for
`armv5te` (DIGIC II integer/soft-float profile) and run under `qemu-arm`.

## 2. Build and run (WSL, per AGENTS.md)

```bash
# One command: provenance, freeze, inventory, services, symbols, host + arm runs, manifest.
python3 tools/alpha_integration.py

# Release-style run: also require a clean tracked tree.
python3 tools/alpha_integration.py --require-clean

# The build targets themselves (no Python):
make -C runtime alpha          # host executable, prints the gates
make -C runtime alpha-arm      # armv5te ELF under qemu-arm
make -C runtime alpha-symbols  # linked-ELF and object-level symbol gates
```

Outputs (git-ignored, never committed):

| Artifact | Path | Kind |
|---|---|---|
| Host integration executable | `runtime/build/host/alpha_integration` | host ELF/PE executable |
| Target integration ELF | `runtime/build/arm/alpha_integration.elf` | `armv5te` ELF |
| Recorded manifest | `release/alpha/v0.1.0-alpha-embedded/ALPHA_MANIFEST.json` | committed evidence |
| Artifact hashes | `release/alpha/v0.1.0-alpha-embedded/SHA256SUMS` | committed evidence (raw bytes) |
| Source hashes | `release/alpha/v0.1.0-alpha-embedded/SOURCE_SHA256SUMS` | committed evidence (LF-normalized) |

Nothing is written outside the build directory, standard output and the release manifest.

## 3. Module inventory (linked into the alpha)

Twenty source modules are linked. `tools/alpha_integration.py` parses the `PORTABLE` and
`SIM` lists from `runtime/Makefile`, checks that every module exists, and checks that each
basename appears in this table. Evidence tags describe the module, not this build.

| Module | Role in the alpha | Evidence | Note |
|---|---|---|---|
| `runtime/alpha_integration.c` | Acceptance harness; runs the gates | `[SRC]` `[HOST]` `[EMU]` | This build only; no camera path |
| `runtime/sl_runtime.c` | One session: input → GUI → display, config, jobs | `[SRC]` `[HOST]` `[EMU]` | Photography code stays linked but is not exercised |
| `runtime/sl_coexist.c` | Guest policy over `sl_platform_t` | `[SRC]` `[HOST]` `[EMU]` | Linked; its scheduler model is not run by this target |
| `runtime/sl_cr2src.c` | Streaming CR2 source through `file_read_at` | `[SRC]` `[HOST]` | Frozen; unreachable without storage |
| `runtime/sl_30d.c` | EOS 30D Platform Contract v0.2 adapter | `[SRC]` `[HOST]` | The table a camera build would link |
| `runtime/sl_30d_emu.c` | **SIMULATED** 30D service body | `[SRC]` `[HOST]` | Packed 4bpp LCD, key queue, 64 KB reserve, card flag |
| `payload/text/sl_input.c` | MPU key decoder (dial, SET) | `[RE]` `[EXEC]` `[FEAT]` | Hardware-tested decoder; MENU is not produced |
| `gui/sl_gui_model.c` | Portable GUI state machine | `[SRC]` `[HOST]` | No heap, no camera addresses |
| `gui/sl_gui_render.c` | Portable renderer | `[SRC]` `[HOST]` | Host PPM helper is dropped from the target image |
| `engine/src/film.c` | Film transform | `[SRC]` `[HOST]` | Frozen |
| `engine/src/color.c` | Linear-light / sRGB color math | `[SRC]` `[HOST]` | Frozen |
| `engine/src/grain.c` | Deterministic grain | `[SRC]` `[HOST]` | Frozen |
| `engine/src/profile_io.c` | `.film` profile parser | `[SRC]` `[HOST]` | Frozen |
| `engine/src/config.c` | Versioned v2 settings | `[SRC]` `[HOST]` | Dual-slot records; no storage here |
| `engine/src/jpeg.c` | Streaming baseline JPEG encoder | `[SRC]` `[HOST]` | Frozen; unreachable without storage |
| `engine/src/lj92.c` | Lossless-JPEG (CR2) entropy decode | `[SRC]` `[HOST]` | Frozen |
| `engine/src/cr2_decode.c` | CR2 tiled/streaming decode | `[SRC]` `[HOST]` | Frozen; host `FILE*` paths are dropped from the image |
| `engine/src/cr2_meta.c` | CR2/TIFF metadata | `[SRC]` `[HOST]` | Frozen |
| `engine/src/raw_dev.c` | Black level, demosaic row, WB, color | `[SRC]` `[HOST]` | Frozen |
| `engine/src/image.c` | Image buffers / PPM helpers | `[SRC]` `[HOST]` | Frozen; PPM helpers are host-only |

### 3.1 Present but deliberately not linked

| Path | Why not in the alpha |
|---|---|
| `payload/src/diag.c`, `payload/resident/*`, `payload/runtime/*` | Payload/FIR experiments and loader scaffolding. An installer input, not part of this offline target. |
| `payload/text/sl_menu.c`, `payload/text/sl_text.c` | Text-menu experiments; not required by the integration target. |
| `runtime/sl_simpf.c` | Host simulator platform. The alpha uses the 30D adapter + emulated body instead. Still covered by `make -C runtime test`. |
| `runtime/test_runtime.c`, `runtime/test_30d.c`, `runtime/test_coexist.c` | Unit/regression tests, not the acceptance target. |
| `engine/src/denoise.c`, `expo.c`, `preview.c`, `simulator.c`, `tile.c`, `calib.c`, `lut3d.c`, `align.c`, `config_apply.c`, `config_file.c`, `film_jpeg.c`, `platform_host.c`, `cr2_dev.c`, `cr2_pipeline.c` | Photography features outside the frozen alpha subset, or host-only orchestration. Freezing photography means not expanding this set. |
| `engine/cli.c`, `engine/sim_cli.c`, `engine/bench.c`, `engine/tests/*`, `host_alpha/*` | Host tools and test runners. |

### 3.2 Platform tooling (not linked; used as evidence)

`tools/transition_audit.py`, `tools/cf_startup_check.py`, `tools/cf_readonly_check.py`,
`tools/recovery_check.py`, `tools/lifecycle_check.py`, `tools/coexist_check.py`,
`tools/m3_checks.py`, `tools/verify_native_display.py`. These re-derive firmware facts or
audit FIRs; `tools/alpha_integration.py` is the gate runner for this build.

## 4. Unresolved symbols

Definition used here: an **unresolved symbol** is a symbol referenced by the linked image
that has no definition. `make -C runtime alpha-symbols` enforces:

1. `arm-none-eabi-nm -u alpha_integration.elf` is empty — the image is fully linked.
2. The image contains no process-spawn or persistence symbol (`system`, `popen`, `exec*`,
   `rename`, `remove`, `unlink`, `symlink`, `truncate`, `chmod`, `mount`).
3. The core objects (`sl_runtime.o`, `sl_coexist.o`, `sl_cr2src.o`, `sl_gui_model.o`,
   `sl_30d.o`) reference only the contract and this allowlist:

| Allowed reference | Why |
|---|---|
| `sl_*` | Portable Silver Lantern definitions resolved by the linked objects |
| `memcpy`, `memmove`, `memset` | Compiler/library memory primitives |
| `strlen`, `strcmp` | Bounded string helpers used by the GUI/config |
| `(v)snprintf` | Bounded formatting in the GUI/config |
| `__aeabi_*` | ARM EABI compiler helpers |
| (empty) | Nothing else is accepted |

4. The host-only `sl_gui_render_ppm` helper is not present in the target image.

**Current result: zero unresolved symbols in the linked ELF; zero unexpected undefined
symbols in the core objects.** Engine sources keep host-only `fopen`/`malloc` paths for
unbuilt features; `--gc-sections` removes them from this image, and the linked-ELF and
source gates above verify the result rather than assuming it.

Important consequence: the **camera service body is not a link symbol**. The adapter takes
a `sl_30d_services_t` table of function pointers, so a missing camera service cannot fail
the linker. That is why §5 is a separate, explicit gate (A4) rather than a symbol check.

## 5. Missing service implementations

### 5.1 The 30D service boundary (7 entries)

The adapter needs these seven services. All seven are implemented by `sl_30d_emu.c` for
this offline build. **No camera-side implementation exists in the repository.**

| Service | 30D facility it represents | Offline implementation | Camera implementation |
|---|---|---|---|
| `display_begin` | GUI_CTX draw context, buffer base, stride | `sl_30d_emu.c` (packed 4bpp) | **absent** |
| `display_end` | Release the GUI lock | `sl_30d_emu.c` | **absent** |
| `input_pop` | MPU key message queue (`0xA0..0xBF`) | `sl_30d_emu.c` | **absent** |
| `reserve_base` | Static RAM reserve for arenas | `sl_30d_emu.c` (64 KB target) | **absent** |
| `reserve_size` | Size of that reserve | `sl_30d_emu.c` | **absent** |
| `card_present` | Physical CF slot presence only | `sl_30d_emu.c` | **absent** |
| `log` | Labelled diagnostics | `sl_30d_emu.c` (stdout) | **absent** |

The gate verifies that the header declares exactly these seven fields, the emulated body
assigns all seven, and no other runtime source assigns them. A table with a missing
required service is rejected at init (`SL_ERR_INVALID_ARG`), and that refusal is itself a
gate.

### 5.2 The contract surface (15 entries)

`sl_30d_platform()` fills every entry, so no contract call is a NULL pointer. What each
entry can actually do is narrower:

| Group | Entries | Adapter behaviour | Camera backing |
|---|---|---|---|
| Version / capabilities | `contract_version`, `get_capabilities` | Exact v0.2 capability set | Emulated facts only |
| Memory | `arena_init`, `arena_release` | First-fit inside the service reserve | Emulated 64 KB target |
| Display | `display_present_rect` | RGB888 → packed 4bpp, bounds/stride checked | Emulated GUI_CTX |
| Input | `poll_input_event` | Non-blocking; UP/DOWN/SET only | Emulated MPU |
| Storage | `file_open`, `file_close`, `file_read`, `file_write`, `file_read_at`, `file_sync`, `file_exists`, `file_remove` | Every call returns `SL_ERR_UNSUPPORTED`; no file capability bit; `max_path_bytes = 0` | **none** (R-23) |
| Logging | `log` | Forwarded and labelled | Emulated stdout |

Deliberately absent from the table (not stubbed, per contract v0.2): frame acquisition,
still RAW capture, exposure information, timing. The capability set reports them as
unavailable and the alpha never fabricates them.

## 6. Photography feature freeze

**Policy:** the photography surface is frozen for this alpha. No new photography feature,
profile, calibration or rendering path is part of the embedded alpha integration build.
The modules remain linked (the runtime still contains them) but the alpha neither exercises
nor extends them: with no storage capability, `sl_rt_submit_develop` is refused and no file
or card access is made. This is a feature freeze, not a deletion.

**Manifest:** `docs/PHOTOGRAPHY_FREEZE.sha256` records line-ending-independent SHA-256 for
35 files: the film/color/grain/profile/RAW/JPEG/image/CR2 sources, their headers,
`runtime/sl_cr2src.[ch]`, and all 13 `.film` profiles. Gate A3 fails on any change, missing
file, or unrecorded addition.

**Re-freezing is an explicit act, not a build step.** A legitimate photography change must:

1. update the code and its evidence;
2. run `python3 tools/alpha_integration.py --refreeze`;
3. record the change and rationale in `docs/PHOTOGRAPHY_STATE.md` and `VERIFICATION.md`;
4. pass the full gate again.

The alpha gate itself never re-freezes.

## 7. Integration gates

`tools/alpha_integration.py` runs the gates below. Each gate is a real check; none is a
report of intent.

| Gate | Acceptance condition | Failure blocks |
|---|---|---|
| **A1 Provenance** | Branch and base commit recorded; release run requires a clean tracked tree | Any release claim from uncommitted state |
| **A2 Module inventory** | Every linked module exists and is documented in this table | Adding/removing a module silently |
| **A3 Photography freeze** | All 35 frozen files match `docs/PHOTOGRAPHY_FREEZE.sha256`; no missing/extra entries | Any unrecorded photography change |
| **A4 Service boundary** | 7/7 services supplied by the emulated body; no second body; 15/15 contract entries assigned; missing service rejected at init | Claiming a camera service exists when it does not |
| **A5 Persistence-free sources** | Seven camera-facing sources contain no `0xF8000004`, `0xFF800000`, bootflag name, or file/process call | An installer path appearing in the alpha |
| **A6 Host target** | `make -C runtime alpha` exits 0; all 48 gate checks pass | Any behavioural regression on the host |
| **A7 Target build** | `make -C runtime alpha-arm` builds `armv5te` and all 48 checks pass under `qemu-arm` | Host-only code or 64-bit assumptions |
| **A8 Symbol surface** | ELF fully resolved; no process/persistence symbol; core objects contract/libc only; host PPM helper absent | A missing definition or a smuggled host dependency |

### 7.1 Gate coverage inside the executable (48 checks)

| Group | What it proves |
|---|---|
| `CONTRACT` (3) | Adapter starts; all 15 table entries non-NULL; version is 0.2 |
| `CAPS` (8) | Exact enabled/disabled capabilities; no Live View, preview, RAW, exposure, storage or timing claim; RAM equals the simulated reserve |
| `SESSION` (6) | Runtime init, one grant, first step, paired display begin/end, lock released, no rejected present |
| `DISPLAY` (2) | Emulated LCD equals the GUI frame under the documented packing; frame is not blank |
| `INPUT` (4) | Dial DOWN reaches the model and redraws; SET opens a tile; each redraw matches |
| `PHOTO-FROZEN` (2) | Develop refused; no file call; no further card access |
| `SHUTDOWN` (5) | Unsaved settings reported, no I/O, grant returned, adapter idempotent, lock clean |
| `FAIL-CLOSED` (14) | Missing service rejected; reserve one byte short → NOMEM with no grant; no reserve → zero budget; no draw context → BUSY with no leak |
| `CYCLES` (4) | Eight sessions; no grant/memory/lock growth; session bounded by the reserve |

## 8. Acceptance checklist

The alpha integration build is accepted when all of the following hold. "PASS" is recorded
by the gate run; "N/A" is an explicit non-goal, not a missing item.

| # | Item | Status |
|---|---|---|
| 1 | Work is isolated on `integration/embedded-alpha-e7b3`, based on `604b605`; shared `master` is not edited | PASS |
| 2 | Linked module inventory is complete and documented (§3) | PASS |
| 3 | Photography freeze manifest matches (35 files) | PASS |
| 4 | Missing camera services are enumerated, not faked (§5) | PASS |
| 5 | No unresolved symbols in the linked image; core objects contract/libc only | PASS |
| 6 | Host integration target passes every gate | PASS |
| 7 | `armv5te` integration target passes every gate under `qemu-arm` | PASS |
| 8 | Camera-facing sources contain no flash/bootflag/file path | PASS |
| 9 | Build is reproducible: scripted, hashed, toolchain recorded (§9) | PASS |
| 10 | Self-review against the AGENTS.md checklist (§10) | PASS |
| 11 | Camera execution / camera service body | **N/A** — no loader, no camera body, out of scope (R-24) |
| 12 | Persistent installation / bootflag / flash | **N/A** — not authorized, no M4 pass, not part of this target (R-18, R-22) |
| 13 | Photography feature delivery | **N/A** — frozen for this alpha (§6) |
| 14 | Any `[EXEC]`, `[FEAT]` or `[PHOTO]` claim | **N/A** — none is made |

## 9. Evidence and reproducibility

All commands run in WSL from the worktree root. The manifest records the commit, toolchain
versions, module and artifact hashes, and the gate results. Source hashes are computed over
LF-normalized bytes so a Windows and a Linux checkout agree.

```bash
python3 tools/alpha_integration.py --require-clean
make -C runtime test        # 224 runtime + 188 adapter checks (unchanged)
make -C runtime controls    # 11 runtime + 12 adapter mutants rejected (unchanged)
```

Tags for this build: `[SRC]` `[HOST]` `[EMU]`. It adds **no** `[EXEC]`, `[FEAT]` or
`[PHOTO]` claim. The emulated body is labelled `SIMULATED` in code and output.

## 10. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** Display facts are 30D 1.0.6 flasher code; input is 30D hardware; storage absence is `[RE]`. The alpha runs none of them on hardware. |
| 2 | Addresses/register meanings traced | **Pass.** No new address. The build adds no register or ROM access; it consumes the existing adapter contract. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** The 64 KB reserve is labelled the unmeasured target; the gate reports the emulated size only. |
| 5 | Reversibility / brick safety | **Pass.** Host and qemu-arm only. No firmware, bootflag, NVRAM, flash or card write path. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real runtime, GUI, adapter, key decoder and engine objects link and run; the service body is an explicitly labelled emulator. No tag above `[HOST]`/`[EMU]`. |
| 7 | Evidence tags | **Pass.** `[SRC]` `[HOST]` `[EMU]` only; no `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

Open items carried forward: R-17 (MENU code unknown), R-23 (no CF file access), R-24 (no
measured camera RAM/code/stack context), R-26 (nibble-to-colour mapping and GUI-context
lifetime unproven), R-27 (coexistence scheduler is a model).
