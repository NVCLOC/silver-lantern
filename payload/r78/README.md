# payload/r78 -- offline native-startup R-78 image

Status: `[SRC]` `[RE]` `[EMU]`. Offline only. No camera, CF card, flash, NVRAM or MPU
access. **Not deployable.**

`build.sh` compiles deterministic named `.o` objects with `-fstack-usage`,
`-ffile-prefix-map`, and `-Wl,--build-id=none`, linking the reviewed route-B native
startup (`../autoload/entry.S`, `../runtime/boot.c` with
`-DSL_TASK_PRIO=30 -DSL_TASK_STACK=0x1000 -DSL_NATIVE_ENTRY`, and `../autoload/link.ld`)
directly with the EOS 30D 1.0.6 R-78 task (`../../runtime/sl_r78_30d.c`) inside the 8 KiB
reserve `[0x0017E000, 0x00180000)`. `../../gui/sl_gui_render.c` is still compiled, but since
Q5c (own compact font, Canon 720x240 geometry, live diagnostic strip) nothing references it
and `--gc-sections` drops it.
It pads `r78.bin` to `_image_end` (word-aligned for relocation and `tools/autoload_card.py`),
enforces zero undefined symbols and static per-function stack frames `<= 128 B` (worst
linked frame 72 B in Q5c), and produces byte-identical `.bin` and `.elf` outputs across
independent source and output directories.

It stays outside the FIR and autoload release pipelines. Both `payload/autoload/build.sh`
and `payload/startup/build.sh` retain their existing outputs and release gates remain
`WITHHELD`.

## Build and verify (WSL)

```sh
OUT=/tmp/sl-r78-native bash payload/r78/build.sh
python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/loader_contract_check.py /path/to/30D_F87F0000_64K.bin \
    --main /path/to/item1_MAIN_FIRMWARE.bin \
    --payload /tmp/sl-r78-native/r78.bin \
    --symbols /tmp/sl-r78-native/r78.syms
python3 tools/autoload_card.py self-test --payload /tmp/sl-r78-native/r78.bin
```

The Q5c operator sheet (what the on-screen strip means) is
`docs/Q5C_LIVE_DIAGNOSTIC_30D.md`. See `docs/R78_COEXISTENCE_30D.md`, `docs/RECOVERY_PAYLOADS_30D.md`, and
`docs/NATIVE_STARTUP_REVIEW_30D.md` for the traced firmware interfaces, concurrency and
stack-headroom verification, offline recovery images, and remaining physical qualification
requirements.
