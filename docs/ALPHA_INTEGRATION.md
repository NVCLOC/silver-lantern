# Alpha dependency surface: inventory, service ledger and freeze

**Status:** `[SRC]` `[HOST]` `[EMU]` only. Offline executable target; **not** a firmware
installer. No camera execution, no firmware change, no bootflag, no flash, no card write.
**Date:** 2026-12-01
**Authority:** the single alpha target is defined by `arm_alpha/Makefile`,
`arm_alpha/sl_alpha.c`, `arm_alpha/budgets.json` and `tools/arm_alpha_build.py`; the build and
its evidence are described in `docs/ARM_ALPHA.md`. This document is the dependency surface
those gates read: which modules are linked and why, which services exist, what is frozen, and
what the executable's acceptance gates cover. Where this document and the build disagree, the
build and the gate driver win and this document must be corrected.

There is **one** alpha build. The earlier standalone ARM executable branch and the embedded
integration-target branch were reconciled into this target; the second build system (a
separate `runtime/` alpha target with its own harness) no longer exists.

## 1. Module inventory

Twenty source modules are linked into the one image. `tools/arm_alpha_build.py` parses the
three lists in `arm_alpha/Makefile` (`PORTABLE`, `EMULATED`, `APP`), requires every linked
object to belong to exactly one list, and requires every module name to appear in this table.
An unlisted or undocumented module fails the run.

| Module | Group | Role | Evidence |
|---|---|---|---|
| `sl_alpha.c` | application-harness | Startup self-check, the two stations, the acceptance gates, PPM/JPEG export | `[SRC]` `[HOST]` `[EMU]` |
| `sl_runtime.c` | portable-runtime | Session, arena grants, GUI driving, config, develop jobs | `[SRC]` `[HOST]` |
| `sl_cr2src.c` | portable-runtime | CR2 row source over the contract | `[SRC]` `[HOST]` |
| `sl_30d.c` | portable-runtime | EOS 30D Platform Contract v0.2 adapter | `[SRC]` `[HOST]` |
| `sl_input.c` | portable-runtime | MPU `0xA6`/`0xAA` decode to SET/UP/DOWN | `[SRC]` `[EXEC]` |
| `sl_gui_model.c` | portable-runtime | GUI model and navigation | `[SRC]` `[HOST]` |
| `sl_gui_render.c` | portable-runtime | RGB renderer, one present call per row | `[SRC]` `[HOST]` |
| `jpeg.c` | portable-runtime | Baseline JPEG encoder | `[SRC]` `[HOST]` |
| `film.c` | portable-runtime | Film emulation | `[SRC]` `[HOST]` |
| `color.c` | portable-runtime | Colour transforms | `[SRC]` `[HOST]` |
| `grain.c` | portable-runtime | Grain synthesis | `[SRC]` `[HOST]` |
| `profile_io.c` | portable-runtime | `.film` profile parsing | `[SRC]` `[HOST]` |
| `config.c` | portable-runtime | Settings serialisation | `[SRC]` `[HOST]` |
| `raw_dev.c` | portable-runtime | Stdio RAW developer (linked, unreachable, dropped by `--gc-sections`) | `[SRC]` `[HOST]` |
| `cr2_decode.c` | portable-runtime | RAW decode pulled in by `raw_dev.c` (unreachable, dropped) | `[SRC]` `[HOST]` |
| `cr2_meta.c` | portable-runtime | CR2 metadata | `[SRC]` `[HOST]` |
| `lj92.c` | portable-runtime | Lossless JPEG (RAW) codec | `[SRC]` `[HOST]` |
| `image.c` | portable-runtime | Image buffers pulled in by `raw_dev.c` (unreachable, dropped) | `[SRC]` `[HOST]` |
| `sl_simpf.c` | emulated-platform | Simulated storage-backed platform (SIMULATED, host/emu only) | `[HOST]` `[EMU]` |
| `sl_30d_emu.c` | emulated-platform | Emulated 30D services: packed LCD, key queue, reserve, CF flag | `[HOST]` `[EMU]` |

The group split is also what the size report uses. Emulated platform code and the device
state it drives are reported separately from the portable runtime, so emulator memory is
never mistaken for a runtime requirement (`docs/ARM_ALPHA.md` §5).

Two linkage facts this build resolves (unchanged from the reconciled target):

* `payload/text/sl_input.c` reports through one global `sl_input_event()`, and both platform
  bodies implement it. Each body is compiled under its own symbol name
  (`-Dsl_input_event=sl_30d_input_event` / `sl_simpf_input_event`) and `sl_alpha.c` forwards
  to the active platform. The ELF gate asserts all three symbols are present.
* The stdio RAW developer is linked in but unreachable; `--gc-sections` drops `cr2_decode.c`
  and `image.c`, and the stack gate reads `.su` records only for functions present in the ELF.

## 2. Service ledger

The adapter (`sl_30d.c`) fills the Platform Contract v0.2 table (`sl_contract.h`,
`sl_platform_t`) from the seven services in `sl_30d_services_t` (`sl_30d.h`). The dependency
gate re-reads both headers on every run:

| Check | Expected | Enforced by |
|---|---|---|
| Service table | `display_begin`, `display_end`, `input_pop`, `reserve_base`, `reserve_size`, `card_present`, `log` | `check_services` |
| Emulated body | all seven assigned by `sl_30d_emu.c`; no other C file assigns five or more | `check_services` |
| Camera body | absent: no camera-side service implementation exists in this repository | `check_services` |
| Contract entries | 15/15 assigned by `sl_30d.c` | `check_services` |

The 64 KB reserve is the documented target, not a measurement. The adapter reports exactly
what the service supplies: with no reserve it reports `SL_ALLOC_NONE` and zero bytes, and the
executable's `FAIL-CLOSED` gates prove a short or absent reserve is refused, not padded.

## 3. Photography freeze

`docs/PHOTOGRAPHY_FREEZE.sha256` freezes the photography feature surface for this alpha: the
film/colour/grain/JPEG/RAW modules plus `sl_cr2src.c`/`.h` and the 13 `.film` profiles, 35
files in total. The gate hashes each file with CRLF folded to LF and fails on any change,
addition or stale entry.

Photography stays linked (the image must carry the real develop path) but is **not
exercised** in the camera-facing station: the adapter has no storage, so a develop job is
refused. That refusal is itself a gate. Station 2 exercises the same develop path over the
simulated platform and produces the JPEG artifact.

Changing a frozen file is a photography feature change. It requires an explicit re-freeze and
a recorded rationale:

```
python3 tools/arm_alpha_build.py --refreeze-photography
```

Review the resulting diff and commit it with the rationale; never re-freeze to silence a
failure.

## 4. Persistence and dependency constraints

The alpha is an offline executable, and the gates enforce that from three directions:

| Constraint | Check |
|---|---|
| No flash, bootflag or file token in camera-facing sources (`sl_runtime.c`, `sl_coexist.c`, `sl_cr2src.c`, `sl_30d.c`, `sl_30d_emu.c`, `sl_gui_model.c`, `sl_input.c`) | `FORBIDDEN_PERSISTENCE` scan |
| No process-spawn or persistence symbol in the linked image (`system`, `popen`, `exec*`, `rename`, `remove`, `unlink`, `truncate`, `chmod`, `mount`) | ELF symbol gate |
| The runtime, CR2 source and adapter objects reference the contract and allowlisted libc helpers only — no file I/O, no allocator, no process call | `nm -u` on `sl_runtime.o`, `sl_cr2src.o`, `sl_30d.o` |

The harness (`arm_alpha/sl_alpha.c`) is deliberately not in the persistence scan: it writes
PPM/JPEG artifacts with stdio, which is how the emulated run is observed. The linked-image
symbol gate still covers it.

## 5. Acceptance gates inside the executable

`arm_alpha/sl_alpha.c` prints one `[ok]`/`[FAIL]` line per condition and exits non-zero if any
condition fails. The same source builds for the host and for `armv5te` and both must agree.

| Station | What is proven |
|---|---|
| Startup | `.data` copied, `.bss` zeroed, `.rodata` readable, indirect call through a const table, contract types keep their 32-bit ABI |
| Contract | All 15 table entries non-NULL; version 0.2; capabilities exactly display + input + logging; 320x240 RGB888 with partial present; no Live View/preview/fps; nominal 3504x2336 geometry; card slot present with updater context only and no path; RAM budget equals the SIMULATED reserve; logical input exactly UP/DOWN/SET; no timing service |
| Station 1 | Adapter init, one CF probe, session arena inside the reserve, no storage capability, dial selects Portra 400, packs the LCD, LCD equals the GUI frame under the documented packing, develop refused with zero file calls, arena released, shutdown idempotent |
| Input | One dial detent moves focus once, emits one event and forces one redraw; the redrawn LCD equals the GUI frame; SET opens the focused tile screen through the adapter |
| Fail-closed | Incomplete service table rejected; reserve one byte short rejected with no grant; zero reserve reported as `SL_ALLOC_NONE` and refused; present outside a draw context returns `SL_ERR_BUSY` with no lock or grant leak |
| Cycles | Eight init/step/shutdown cycles do not accumulate grants, memory or locks; session size is bounded by the reported reserve |
| Station 2 | Chart developed to JPEG through the contract over the simulated platform; simulated LCD exported; every arena and file released |

## 6. Build and release gates

`tools/arm_alpha_build.py` is the only gate driver. It builds the image twice in different
directories and requires identical SHA-256, then runs:

| Gate group | Checks |
|---|---|
| ELF | `ELF32`/`ARM`, `ET_EXEC`, EABI5 soft-float with no VFP argument ABI, no dynamic section or interpreter, no relocations, no undefined symbols, entry is `_start` inside `.text`, both platform input clients named |
| Budget | text/data/BSS/static-total ceilings and the linked-function stack frame limit |
| Memory | every loadable byte attributed to a group; groups plus the unattributed residual equal the section totals; residual non-negative (aliases charged once); unattributed memory within its limit; device state charged to the emulated platform |
| Dependency | module inventory, photography freeze, service boundary, persistence-free camera sources, contract-only core objects |
| Run | two emulated runs with an identical transcript and artifacts; host build with byte-identical artifacts |

The manifests (`BUDGETS.json`, `MANIFEST.json`, `BUILD_INFO.json`, `EMU_RUN.json`,
`SHA256SUMS`) record the memory split, the dependency result and `deployable_firmware: false`.

## 7. Acceptance checklist (run before a release claim)

```
python3 tools/arm_alpha_build.py --require-clean   # full gates, two builds, emulated + host runs
make -C arm_alpha controls                          # every negative control must be rejected
```

A release claim requires both to pass on a clean tree, with the resulting hashes and the
toolchain recorded in `VERIFICATION.md`. Everything here is `[SRC]` `[HOST]` `[EMU]`; none of
it is camera evidence, and none of it installs anything.
