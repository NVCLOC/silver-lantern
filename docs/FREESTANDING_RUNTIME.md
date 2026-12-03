# Silver Lantern freestanding ARM runtime

**Status:** `[SRC]` `[HOST]` `[EMU]` only. Offline verification image for `qemu-arm` user
mode and the host. **Not a firmware image, not a payload, not deployable.**
**Date:** 2026-12-01. **Branch:** `platform/freestanding-arm-runtime-7d2c`, base
`47bde7f` plus the accepted baseline `d14546c` (concurrency, dependency, resource,
acceptance, CF-assessment and release-readiness corrections).
**Driver:** `tools/freestanding_check.py`. **Build:** `arm_alpha/freestanding/`.
**Records:** `release/arm-freestanding/v0.1.0-alpha/`.

## 1. What this image is

One static ARM ELF, linked `-nostdlib` with its own target support:

```
_start (start.S: static stack, .bss, guard)
  ft_main (ft_entry.c: the verification scenario over the product's entry points)
    product     runtime/sl_coexist.c, sl_runtime.c, sl_30d.c (+ sl_fio, sl_store),
                sl_input_30d.c, sl_input.c, the canonical GUI (gui/sl_gui_model.c,
                sl_gui_render.c, sl_gui_display.c) and the frozen engine
    emulated    runtime/sl_30d_emu.c (SIMULATED display/input/reserve/card slot) and
                gui/sl_gui_coexist.c (SIMULATED Canon stock menu and shutter)
    support     ft_libc.c (mem/str/format), ft_math.c (pow), ft_console.c
                (verification write/exit), start.S
```

There is **no** crt0, libc, libm, `rdimon`, semihosting, dynamic section, interpreter or
relocation. The only archive linked is the compiler runtime, `libgcc.a`.

The GUI is the canonical Silver Lantern GUI. The image links the same
`gui/sl_gui_model.c`, `gui/sl_gui_render.c` and `gui/sl_gui_display.c` as the accepted
alpha and the host/desktop builds. No updater-specific GUI is added, and no photographic
feature is added. The one new screen-independent code is the verification entry
(`ft_entry.c`), which plays Canon's MainCtrl/stock-menu/power-off tasks through the
product's own entry points and checks the result.

### Unsupported features stay disabled

* **Storage:** no CF volume (`sl_cf_emu.c` is not in the link set), no card
  (`g_emu.card = 0`) and no FIO service. The concurrent policy clears every file
  capability and `max_path_bytes = 0`; every file entry refuses without a card call. The
  image therefore cannot develop, save settings or write anything.
* **Live View and Fusion:** disabled in the canonical GUI with a reason
  (`sl_gui_app_t.capabilities` and `sl_gui_live_view_t`), and the platform claims no
  Live View, preview, fps or timing service.
* **No invented controls:** only the Quick Control Dial, SET and MENU-as-BACK drive the
  GUI; there is no LEFT/RIGHT or physical UP/DOWN mapping.

## 2. Dependency closure

**Image closure:** `arm-none-eabi-nm -u` is empty. Defined external helpers and their
class, verified by `tools/freestanding_check.py`:

| Class | Symbols | Supplied by |
|---|---|---|
| compiler runtime | `__aeabi_*` (soft-float, integer/64-bit division) | `libgcc.a` (the only archive) |
| memory/string | `memcpy memmove memset memcmp strchr strcmp strncmp strlen strncpy strpbrk` | `ft_libc.c` |
| format | `snprintf vsnprintf` | `ft_libc.c` |
| C library helper | `abs` | `ft_libc.c` |
| math | `pow` | `ft_math.c` |
| verification console | `sl_ft_console_write str`, `sl_ft_exit` | `ft_console.c` (never in the product closure) |

No symbol from libc, libm, `rdimon`, semihosting, the host allocator, stdio or errno is
present. `pow` is used only while baking one-time tables (`color.c` LUTs,
`film.c` tone LUT and push/pull gain); every per-pixel path is integer/LUT. The table
digests of the ARM image and the host reference (which uses the platform's libm pow) are
identical for the measured inputs, including the colour LUTs and two film profiles.

**Product closure** (the PORTABLE objects alone, product entry points as roots, no library
and no harness): 106,656 B text, 0 B data, 5,132 B bss. Its undefined symbols are exactly
the classified target helpers above (`pow` is reached from `color:sl_color_init` and
`film:sl_film_compile`). It does not reach the verification console or any emulator
symbol.

## 3. Memory

Measured from the linked ELF (loadable sections; `.stack` and `.stack_guard` are separate):

| Item | Bytes |
|---|---:|
| `.text` (+ `.ARM.exidx`) | 128,568 |
| `.data` | 4 |
| `.bss` (device state, product instances, harness buffers) | 197,400 |
| static total (text + data + bss, excluding stack) | 325,972 |
| declared stack | 8,192 |
| stack guard | 64 |
| **image file** | 162,580 |

Attribution of static state (`g_*` symbols):

| Symbol | Bytes | Group |
|---|---:|---|
| `g_emu` | 142,752 | emulated 30D device state (packed LCD 38,400, stock 38,400, 64 KiB reserve) |
| `g_expect` | 38,400 | harness expected packed frame (never ships) |
| `g_ad` `g_pf` `g_cx` `g_co` `g_stock` | 9,116 | product instances + Canon-side model |

There is no allocator in the image. The emulated platform grants a **64 KiB SIMULATED**
reserve (`SL_30D_EMU_RESERVE_MAX`); the one runtime session and its GUI arena fit it
(the image's own check refuses a session that does not). No heap capacity and no camera
memory availability are assumed.

## 4. Stack

| Measurement | Value |
|---|---:|
| declared static stack (`link.ld`) | 8,192 B |
| guard below the stack | 64 B, canary checked at entry and after the run |
| worst linked frame (`.su`, linked functions only) | 912 B (`draw_detail_screen`) |
| worst static chain from `_start` (direct calls) | 2,152 B |
| worst from `sl_rt_step` | 1,688 B |
| worst from `sl_cx_iterate` | 1,712 B |

The chain is a **lower bound**: it follows direct `bl` calls from `_start` and each product
entry point. Calls through the service table, Canon hooks and interrupt nesting are not
counted (residual R-52), exactly as the accepted offline resource report states for the
alpha. The 8 KiB stack is the image's declared resource; a camera task-stack figure is
still unmeasured (R-24/R-28).

## 5. Reproducibility

| Item | Value |
|---|---|
| toolchain | `arm-none-eabi-gcc` 13.2.1 20231009, host `cc` 13.3.0, `qemu-arm` 8.2.2, GNU Make 4.3 |
| flags | `-march=armv5te -marm -mfloat-abi=soft -O2 -std=c99 -ffreestanding -fno-builtin -fno-pie -ffunction-sections -fdata-sections -fstack-usage`, `-nostdlib -nostartfiles -Wl,-T,link.ld -Wl,--gc-sections -Wl,--build-id=none` |
| seed | `SOURCE_DATE_EPOCH` from the commit; `-frandom-seed=<object>` per object |
| `sl_rt_ft.elf` | `927bfaa6fb90f71bf0294e3494b12c155b0ff8b325fbdba903024edf79e7848c` |
| two builds in separate directories | byte-identical (same hash) |
| run output | `34e813e5f79e9e01b1d6c7dfb96d53219103e75d3c282d2a3d6341d354a51a9a` (transcript + frame) |
| canonical LCD frame | `ae54b8282801b024b66730d3a625f2fdf786e729c035da39ce89cd157fae3c71` — **the accepted alpha's `ALPHA_30D_LCD.PPM` hash**, byte for byte |

Debug sections in the ELF come from the prebuilt `libgcc.a` members (toolchain paths) and
are identical for a given toolchain; the project objects carry no build-directory path.

## 6. Verification results

```
make -C arm_alpha/freestanding check
python3 tools/freestanding_check.py --gate-only
python3 tools/freestanding_check.py --controls
```

| Run | Result |
|---|---|
| build (ARM + host) | OK |
| ELF/initialisation gates | static ET_EXEC, EABI5 soft-float, `_start` entry, no dynamic/interp/relocations, v5TE, no hosted C runtime |
| dependency closure | no undefined symbols; `libgcc.a` only; no libc/libm/rdimon/semihosting; support ownership and product closure pass |
| memory | text 128,568 B, data 4 B, bss 197,400 B, stack 8,192 B; no allocator; device state attributed |
| stack | worst frame 912 B; worst chain 2,152 B + 256 B margin ≤ 4,096 B and ≤ 8,192 B stack |
| behaviour | 49 checks, 0 failures, qemu-arm and host transcript + frame identical; frame equals the accepted canonical LCD artifact |
| unsupported features | no CF backend, no card, no file capability, Live View/Fusion disabled with a reason |
| reproducibility | two builds byte-identical |
| negative controls | **11/11** mutants rejected: hosted allocator; libc/rdimon link; product closure reaching the console; text budget; 64 B frame ceiling; 512 B chain ceiling; changed image; card present; corrupted LCD; Live View advertised; Fusion advertised |

## 7. What this is not

It runs over SIMULATED services. It is no evidence that a 30D provides a draw callback, a
key filter hook, a memory reserve, capture or power-off notifications, or a loader. The
verification console uses two Linux syscalls under `qemu-arm` user mode; a camera build
must supply its own entry/channel. The FIR release remains withheld (R-40). No
`[EXEC]`/`[FEAT]`/`[PHOTO]` claim is made.

## 8. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** No new hardware assumption. Every service is emulated and listed as unavailable in `docs/EMBEDDED_ARCHITECTURE.md` §5. |
| 2 | Identities, addresses, registers traced | **Pass.** No address or register is added; the image uses the contract only. |
| 3 | Related-model carry-over labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass.** Sizes, frames and chains are measured by `tools/freestanding_check.py`; the chain is labelled a direct-call lower bound, and timing/physical headroom remain unmeasured. |
| 5 | Reversibility / brick safety | **Pass.** Builds and runs are host/qemu only; nothing is written to a camera, card, flash or NVRAM. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real product code through its entry points; the platform and Canon side are labelled emulations; 11/11 negative controls prove each gate fails without the behaviour. |
| 7 | Evidence tags | **Pass.** `[SRC]`/`[HOST]`/`[EMU]` only. |

Residuals: R-51 (target `pow` accuracy is measured on the used inputs, not proven for all
inputs), R-52 (stack chain excludes indirect/platform frames and interrupt nesting), R-53
(the verification console is a harness channel, not a camera service), R-54 (no camera
loader/service body; the image is not deployable).
