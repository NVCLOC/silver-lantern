# arm_alpha — the alpha executable for offline emulation

Status: `[SRC]` `[HOST]` `[EMU]`. One ARM ELF that runs under `qemu-arm` user mode. It is a
normal executable, **not a firmware image and not a payload**: nothing here is flashed, and
nothing is loaded by Canon code. See `docs/ARM_ALPHA.md` for the evidence record.

The executable links the whole product as it stands today:

| Layer | Source |
|---|---|
| Application | `arm_alpha/sl_alpha.c` |
| Runtime | `runtime/sl_runtime.c`, `runtime/sl_cr2src.c` |
| GUI | `gui/sl_gui_model.c`, `gui/sl_gui_render.c` |
| EOS 30D platform adapter | `runtime/sl_30d.c` over emulated services (`runtime/sl_30d_emu.c`) |
| Simulated platform | `runtime/sl_simpf.c` (storage-backed, for the photography path) |
| Input decoding | `payload/text/sl_input.c` |
| Engine | `jpeg`, `film`, `color`, `grain`, `profile_io`, `config`, `raw_dev` from `engine/src` |

## Build and run (WSL/Linux)

```
make -C arm_alpha                 # build/sl_alpha.elf
make -C arm_alpha host            # build-host/sl_alpha_host, same sources
make -C arm_alpha check           # run both; every produced artifact must match byte-for-byte
make -C arm_alpha gate            # ELF, relocation, stack and code/data/BSS gates
make -C arm_alpha controls        # four negative controls; each gate must reject its mutant
```

Direct run:

```
mkdir -p /tmp/sl_alpha && cp engine/profiles/*.film /tmp/sl_alpha/
qemu-arm -cpu arm926 build/sl_alpha.elf /tmp/sl_alpha [cr2]
```

The storage directory must exist and hold the `.film` profiles (station 2 loads them through
the contract). A CR2 path as the third argument adds a RAW job under a simulated 512 KB budget.

## What it does

1. **Startup self-check** — sentinels in `.data`, `.bss` and `.rodata`, and an indirect call
   through a const function table. This is the initialisation/relocation check of the image.
2. **Station 1, the 30D adapter** — MPU key messages (`0xA6` SET, `0xAA` Quick Control Dial)
   are decoded by the hardware-tested `sl_input.c`, the GUI moves to Portra 400, and every
   present call is packed into the emulated 4bpp LCD. Storage is disabled by design, so a
   develop job must be refused with no file call reaching the services. The packed LCD is
   exported as `ALPHA_30D_LCD.PPM`.
3. **Station 2, the simulated platform** — a P6 chart is developed to `ALPHA_CHART.JPG`
   through the contract, and the simulated LCD is exported as `ALPHA_SIMULATED_LCD.PPM`.

## Two linkage facts this build has to resolve

* **One global input client.** `payload/text/sl_input.c` reports decoded buttons through the
  single global `sl_input_event()`, and both platform bodies implement it. The two were
  previously never linked together. This build compiles each body with its own symbol name
  (`-Dsl_input_event=sl_30d_input_event` / `sl_simpf_input_event`) and `sl_alpha.c` implements
  the one global client as a router to the active platform. No runtime source changes.
* **The stdio RAW developer is dead weight.** `raw_dev.c` pulls in `cr2_decode.c` and
  `image.c`, whose frames exceed the stack gate. They are unreachable from the runtime, so
  `--gc-sections` drops them; the stack gate only reads `.su` records of functions that are
  actually present in the ELF symbol table.

## Budgets

`arm_alpha/budgets.json` holds the ceilings; `tools/arm_alpha_build.py` enforces them and
writes the measured values to `BUDGETS.json` in the release stage. Ceilings are regression
gates, not a camera fit claim. The camera image reserve is 8 KiB code+data+BSS; this
executable is about 62x that by design and must not be installed on a camera.

## Release artifacts

`python3 tools/arm_alpha_build.py` from the repository root builds twice, requires the two
images to be identical, runs the gates, runs the image under `qemu-arm` twice (identical
transcript and artifacts), compares every artifact with the host build, and stages
`dist/stage/` with `MANIFEST.json`, `SHA256SUMS`, `BUILD_INFO.json`, `BUDGETS.json`,
`EMU_RUN.json`, the link map, the profiles, the emulated run artifacts and the docs. The
four manifest files are copied to `release/arm/v<version>/` for commit.
