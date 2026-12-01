# Silver Lantern alpha executable for offline emulation

**Status:** `[SRC]` `[HOST]` `[EMU]`. One static ARM ELF executed by `qemu-arm` user mode.
No camera execution, no firmware image, no flash or bootflag change, not deployable.
**Date:** 2026-12-01
**Base:** `master` `604b605`; reconciles the standalone ARM executable (`fd9ea6a`) and the
embedded integration target (`6447c89`) into this single target.
**Code:** `arm_alpha/sl_alpha.c`, `arm_alpha/Makefile`, `arm_alpha/budgets.json`,
`tools/arm_alpha_build.py`
**Related:** `docs/EMBEDDED_ARCHITECTURE.md` (inventory, service ledger, freeze, dependency
gates), `docs/PLATFORM_ADAPTER_30D.md`, `docs/handover/PLATFORM_CONTRACT_V2.md`,
`docs/PLATFORM_RESOURCE_BUDGET.md`, `RISK_REGISTER.md` R-23/R-24/R-26

## 1. What this is, and why there is one target

`arm_alpha/` builds the whole product as it stands on `master` into a single executable:

| Group | Source | Role in the executable |
|---|---|---|
| Application harness | `arm_alpha/sl_alpha.c` | Startup self-check, two stations, acceptance gates, PPM/JPEG export |
| Portable runtime | `runtime/sl_runtime.c`, `runtime/sl_cr2src.c` | Session, GUI driving, config, develop jobs, RAW rows |
| 30D adapter | `runtime/sl_30d.c` | Platform Contract v0.2 table over 30D services |
| GUI | `gui/sl_gui_model.c`, `gui/sl_gui_render.c` | Model + renderer, one present call per row |
| Input decoding | `payload/text/sl_input.c` | MPU `0xA6`/`0xAA` → SET/UP/DOWN, as on hardware |
| Engine | `jpeg`, `film`, `color`, `grain`, `profile_io`, `config`, `raw_dev`, `cr2_decode`, `cr2_meta`, `lj92`, `image` | Develop path behind the runtime |
| Emulated 30D body | `runtime/sl_30d_emu.c` | Packed 4bpp LCD, MPU key queue, 64 KB reserve, CF flag |
| Simulated platform | `runtime/sl_simpf.c` | Storage-backed platform for the photography station |

The three build groups are declared in `arm_alpha/Makefile` and are what the size report
uses. The emulated platform is a separate group on purpose: its memory is simulator state,
not a runtime requirement (§5).

Station 1 runs the runtime and GUI over the same adapter a camera build would link, with
emulated services, and shows that storage is correctly refused. Station 2 runs the same
runtime over the simulated platform and produces a JPEG. The acceptance gates (contract,
input, fail-closed, lifecycle) run inside the same image between the stations. Two parallel
alpha builds previously existed on separate branches — a standalone ARM executable and a
separate `runtime/` integration target with its own harness. This target supersedes both:
one build system, one ELF, one gate driver, one release directory. The second build system
and its release directory were removed; its acceptance gates were carried over into
`sl_alpha.c` and its dependency gates into `tools/arm_alpha_build.py` (§11).

Nothing here is evidence about the EOS 30D beyond the adapter facts already recorded in
`docs/PLATFORM_ADAPTER_30D.md`. The emulated body is not a 30D model.

## 2. Dependencies and their resolution

| Dependency | Resolution |
|---|---|
| libc, `printf`, `fopen`, `malloc` | newlib `rdimon` (`--specs=rdimon.specs`); `qemu-arm` user mode implements the semihosting SVC the harness calls, which is why the image needs no OS and no host libc |
| engine stdio developer (`cr2_decode.c`, `image.c`) | linked objects are pulled in by `raw_dev.c` but are unreachable from the runtime; `--gc-sections` drops them and the stack gate ignores their `.su` records because their symbols are absent from the ELF. Verified: no `sl_cr2_decode*`/`sl_image_*` symbol is present |
| one global `sl_input_event` client | `sl_input.c` reports through one global callback and **both** platform bodies implement it, so the two were previously never linked together. The alpha compiles each body with its own symbol name (`-Dsl_input_event=sl_30d_input_event` / `sl_simpf_input_event`) and `sl_alpha.c` implements the single global client as a router to the active platform. No runtime source changes; the gate asserts all three symbols are present |
| profiles | the storage directory passed on the command line must hold `engine/profiles/*.film`; the release stage ships them |
| CR2 support | optional third argument; the RAW job needs the simulated 512 KB budget (R-24) |
| photography feature surface | frozen by `docs/PHOTOGRAPHY_FREEZE.sha256` (35 files); verified on every run and re-recorded only explicitly |
| linked module set | classified in `arm_alpha/Makefile`, verified against the object files and documented in `docs/EMBEDDED_ARCHITECTURE.md` |

## 3. Linker requirements and the produced image

| Property | Measured |
|---|---|
| Class / machine | `ELF32`, little-endian, `ARM` |
| Type | `ET_EXEC`, linked at `0x8000`, entry `_start` at `0x8a78` |
| Dynamic section | none; no `DT_NEEDED`; no program interpreter |
| Relocations | none (`R_ARM_*` absent): the image is fully resolved at link time |
| Undefined symbols | none |
| ABI | EABI5, `Tag_CPU_arch: v5TE`, soft-float ABI, no `Tag_ABI_VFP_args` |
| Build flags | `-march=armv5te -marm -mfloat-abi=soft -O2 -fno-pie`, `-ffunction-sections -fdata-sections`, `--gc-sections`, `--build-id=none` |
| Extras | `-fstack-usage` (`.su` files feed the stack gate), link map retained |

The image contains no process-spawn, mount, chmod, truncate, symlink or unlink symbol.
`remove`/`rename` are present because the SIMULATED storage platform implements its contract
`file_remove` with host `remove()` and the unreachable JPEG file developer uses `rename()`;
the core-object gate proves the runtime, CR2 source, adapter, GUI model and key decoder
reference none of them, only the contract and allowlisted libc helpers.

## 4. Initialisation and relocation

A static `ET_EXEC` needs no runtime relocation, but it does need the C runtime to copy
`.data`, zero `.bss` and run the initialisers. newlib's `_start` does that and is linked (the
gate requires `_start` at the entry address and `__libc_init_array` present). The executable
then checks the result itself before doing any work:

* `.data` sentinel `0x5A5AA5A5` — copied, not zero;
* `.bss` sentinel `0` — zeroed, and no reliance on uninitialised memory;
* `.rodata` sentinel `0xC3C33C3C` — the read-only section is mapped and readable;
* an indirect call through a `const` function-pointer table — the tables were fixed up;
* the contract's 32-bit types keep their ABI (`sl_status_t`, `sl_contract_version_t`).

The `.data`/`.bss`/`.rodata` sentinels are the negative control for a broken startup: a
missing copy or zero-fill fails the first checks in the transcript.

## 5. Code, data and BSS, and the memory split

`arm_alpha/budgets.json` holds the ceilings; `tools/arm_alpha_build.py` measures the loadable
sections of the linked ELF (not `size` totals) and fails the build when a ceiling is crossed.
Values below are from the release build.

| Region | Measured | Ceiling | Headroom |
|---|---:|---:|---:|
| text (`.init` `.text` `.fini` `.rodata` `.ARM.exidx` `.eh_frame`) | 166,408 B | 196,608 B (192 KiB) | 15.4% |
| data (`.data` `.init_array` `.fini_array` `.persistent`) | 2,024 B | 4,096 B (4 KiB) | 50.6% |
| BSS | 348,528 B | 360,448 B (352 KiB) | 3.3% |
| static total | 516,960 B | 557,056 B (544 KiB) | 7.2% |
| worst stack frame | 920 B (`draw_detail_screen`) | 1,024 B | 10.2% |

The ceilings are regression gates with roughly 10% headroom over the figures measured when the
reconciled executable was introduced. They are **not** a hardware claim.

The BSS figure is mostly *emulator* memory, so the driver attributes every loadable byte to a
group. Each linked symbol is charged to the group of the object that defines it; the two
statically declared device instances (`g_emu`, `g_sim`) are charged to the emulated platform
even though the harness hosts their storage. Toolchain aliases that share one address and one
body (`__aeabi_dsub`/`__subdf3`, `__eqdf2`/`__nedf2`/…) are charged once. Bytes no symbol
covers are reported as unattributed, and the groups plus that residual equal the section
totals exactly, with a non-negative residual so an alias cannot be counted twice.

| Group | text | data | BSS | memory (data+BSS) |
|---|---:|---:|---:|---:|
| portable runtime | 75,354 B | 0 B | 5,132 B | **5,132 B** |
| emulated platform | 3,488 B | 0 B | 334,792 B | **334,792 B** |
| application harness | 6,040 B | 4 B | 7,613 B | 7,617 B |
| C library | 66,109 B | 1,720 B | 952 B | 2,672 B |
| unattributed | 15,417 B | 300 B | 39 B | 339 B |
| **total** | **166,408 B** | **2,024 B** | **348,528 B** | **350,552 B** |

The emulated platform's 334,792 B is the device state the alpha must carry:

| Object | Bytes |
|---|---:|
| packed 4bpp 30D LCD (`g_emu.fb`) | 38,400 |
| adapter reserve (`g_emu.reserve`) | 65,536 |
| simulated RGB LCD (`g_sim.fb`) | 230,400 |
| emulated service/queue state | 452 |
| subtotal | 334,788 |

Those bytes are simulator state and never ship; they must not be read as a runtime
requirement. The portable runtime's own static memory is **5,132 B**, dominated by the two
colour lookup tables in `color.c`. The camera-side image reserve is 8 KiB of code+data+BSS
(`docs/PLATFORM_RESOURCE_BUDGET.md`); the whole image is **63x** that and is not sized for the
camera. No part of this report is a camera fit claim, and R-24 stays open.

Stack: the gate reads every `.su` frame whose function is present in the ELF (165 functions)
and fails above 1 KB. The stdio RAW developer's 2 KB frames are absent from the image
(section 2), so they are not counted.

## 6. Reproducibility

* Two builds are produced in different directories (`build`, `build_repro`) from the same
  sources and must have the same SHA-256; the driver fails otherwise.
* `SOURCE_DATE_EPOCH` comes from the commit time and is recorded. The ELF embeds no time and
  no build path: project objects carry no DWARF, and the retained newlib DWARF is fixed by the
  toolchain.
* `-frandom-seed` is fixed per object so compiler-generated names are stable.
* `source_tree_sha256` hashes every project-owned input (sources, headers on the include
  path, profiles, `VERSION`, the build driver, the budget file and the photography freeze),
  so a rebuild can be verified without depending on the commit id. This matters because the
  manifests are committed after the build: like `release/host/`, the committed `git_commit`
  names the commit the tree was built from, while the digest names the exact inputs.
* Reproducibility is itself gated: a negative control builds with `-O1` and requires the hash
  to differ from the release image.
* Release image: `48e122a249e46026171c82b4af89b4038cfa541fb254395dafa8ba69379929f6`.
  Source tree digest: `c5bfd8ec8008cb7fbdf724484d4d09a367d49fe6d01081b01856bf80e68fe090`.

## 7. Emulated results

Command: `qemu-arm -cpu arm926 build/sl_alpha.elf <storage-dir>`.

* 66 checks, 0 failures, `ALPHA OK`; the host build runs the same 66 checks.
* `.data`/`.bss`/`.rodata` and the function-pointer table verified at startup.
* Contract: all 15 table entries non-NULL, version 0.2, capabilities exactly display + input
  + logging, no Live View/preview/fps, nominal 3504x2336 geometry, card present with the
  updater context only, RAM budget exactly the SIMULATED reserve, input exactly UP/DOWN/SET.
* Station 1: adapter initialised, CF probed once, session arena granted inside the reserve,
  no storage capability, Portra 400 selected by dial input, present calls with 0 rejects,
  draw lock balanced, the packed LCD equals the GUI frame under the documented packing,
  develop refused with 0 file calls, arena released, adapter shutdown idempotent.
* Input gate: one dial detent moves focus once, emits one event and forces one redraw; SET
  opens the focused tile screen.
* Fail-closed: an incomplete service table, a reserve one byte short, a zero reserve and a
  missing draw context are each refused with no grant or lock leaked.
* Cycles: eight init/step/shutdown cycles accumulate no grants, memory or locks.
* Station 2: chart developed through the contract into a 20,742 B JPEG, simulated LCD
  exported, every arena and file released.
* Artifacts (ARM run == host build, byte for byte):

| Artifact | Size | SHA-256 |
|---|---:|---|
| `ALPHA_CHART.JPG` | 20,742 B | `b96ad28cd2d8b768026ba341334ea548edb3eb4723f619daeb336b7e1dc21a78` |
| `ALPHA_30D_LCD.PPM` | 230,415 B | `1f72e078cddd7da44f9beaf734ee2b35e6682106e9403b940fbe6e6c63e3aa65` |
| `ALPHA_SIMULATED_LCD.PPM` | 230,415 B | `edb3b37377a54021b8b7df595b9f67b8b32424c88d688c4806260d4fc48d6a1d` |

The artifacts are identical to the pre-reconciliation alpha build: adding the acceptance
gates changed no product behaviour. The 30D LCD export is the profile detail page rendered in
the adapter's 4-bit luma convention (R-26); the simulated export is the coloured home screen.
A second emulated run must reproduce the same transcript and the same artifacts.

## 8. Dependency gates

`tools/arm_alpha_build.py` also enforces the dependency surface on every run; details are in
`docs/EMBEDDED_ARCHITECTURE.md`:

| Gate | What it rejects |
|---|---|
| Module inventory | a linked object in no group, a source that does not exist, a module absent from the documented inventory |
| Photography freeze | any change to the 35 frozen photography files, a missing entry, a stale entry |
| Service boundary | a service not implemented by the emulated body, a second service body, an unset contract entry |
| Persistence scan | `0xF8000004`, `0xFF800000`, `EnableBootDisk`/`DisableBootDisk`, `fopen(`, `fwrite(`, `system(`, `rename(`, `remove(` in camera-facing sources |
| Core dependencies | a file, allocator or process reference from `sl_runtime.o`, `sl_cr2src.o`, `sl_30d.o`, `sl_gui_model.o` or `sl_input.o` |

## 9. Negative controls

`make -C arm_alpha controls` — each gate must reject a mutant that lacks the property. All
ten must be rejected:

| Control | Mutant |
|---|---|
| text budget | ceiling reduced to 1 KiB |
| stack budget | limit reduced to 64 B |
| static/relocation gate | host PIE binary instead of the static ARM ELF |
| reproducibility comparison | `-O1` build vs `-O2` build |
| memory split | device symbols charged to the harness instead of the emulated platform |
| photography freeze | a forged hash in the recorded freeze |
| module inventory | an object that belongs to no source and no group |
| persistence scan | an `fopen(` planted in a camera-facing source |
| core dependencies | a `system` reference injected into the core symbol set |
| service boundary | one service assignment removed from the emulated body |

## 10. What this is not, and what stays open

* Not a firmware image: no Canon code is modified, nothing is flashed, no bootflag is touched.
* Not camera evidence: the 30D side is the adapter over emulated services; the packed-nibble
  palette mapping (R-26) and any on-camera RAM budget (R-24) are still unverified, and no SL
  context has a filesystem (R-23).
* The simulated platform is host-only by design and is linked here only for the photography
  station; it is not a 30D model and its presence says nothing about the camera.
* The image is far above the 8 KiB camera reserve; it exists to run under an emulator.

## 11. Reconciliation record

Both parent commits descend from `master` `604b605` and were merged here:

| Parent | What it contributed | What happened to it |
|---|---|---|
| `fd9ea6a` — standalone ARM executable | the `arm_alpha/` build, the single-router input linkage, the startup self-check, ELF/stack/budget gates, double-build reproducibility, the release driver | became the authoritative build |
| `6447c89` — embedded integration target | the contract/capability/input/fail-closed/cycle acceptance gates, the module inventory, the service ledger, the photography freeze, the persistence and core-dependency gates | the gates were ported into `sl_alpha.c` and the driver; the duplicate `runtime/` build, its harness, its gate runner and its release directory were removed |

Preserved from both: reproducibility (two byte-identical builds, fixed seed and epoch,
recorded source digest), the dependency checks (inventory, service boundary, freeze,
persistence, core symbols), the host/emulated artifact comparison, and every negative
control, extended from four to ten. The one thing neither parent did is the memory split:
emulated platform memory is now reported apart from portable runtime memory, so emulator
buffers are never mistaken for a camera requirement.

## 12. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions supported by evidence for this camera | Pass — no new hardware claim. The adapter's display/input facts remain `[RE]`/`[EXEC]` as recorded in `docs/PLATFORM_ADAPTER_30D.md`; this build adds no chip-level assumption. |
| 2 | Firmware identities traced to a source or dump | Pass — no new firmware call site is introduced. The `0xA6`/`0xAA` decode keeps its existing `docs/SL_INPUT.md` trace. |
| 3 | Related-model compatibility labelled | Pass — no related-model fact is used; the emulated body is explicitly not a 30D model. |
| 4 | Performance estimates measured or labelled | Pass — all sizes and stack frames are measured from the built ELF and `.su` files; no timing or throughput is claimed. |
| 5 | Install/flash reversibility | Pass — no install or flash step exists; the output is a normal emulator executable. |
| 6 | Tests exercise real behaviour | Pass with scope — a real ARM ELF runs under a real emulator against real profile files, and every artifact is compared with the host build. The 30D services are emulated, so this supports `[EMU]`, not camera evidence. |
| 7 | Evidence tags match the evidence | Pass — `[SRC]` `[HOST]` `[EMU]` only. `[EXEC]`/`[FEAT]`/`[PHOTO]` are not claimed. |

Unresolved limitations are R-23, R-24 and R-26 in `RISK_REGISTER.md`; no new risk is opened
because this build changes nothing on the camera and claims nothing beyond the emulator.
