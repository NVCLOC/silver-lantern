# payload/autoload -- normal-power-on Silver Lantern image (route B)

Status: `[SRC]` `[HOST]` `[EMU]`. Offline only. No camera, CF card, flash, NVRAM or MPU
access. **Not deployable.** This directory implements the payload half of the only
normal-boot candidate the project has: the bootloader loads `AUTOEXEC.BIN`, the image
relocates itself, replays Canon's cold start, and creates the Silver Lantern task alongside
Canon's shooting tasks.

The entry is reconciled with Canon's cold path (R-63, `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md`
§4). It keeps the bootloader's CP15 state (PU, write-back caches, TCMs) and makes only the cold
path's two MMIO writes. It cleans the relocated image and the `usrInit` clone by D-cache line,
drains the write buffer and invalidates the I-cache before running them, and passes start type
`0xC0000000`. `boot.c` takes this path only under `-DSL_NATIVE_ENTRY`, which `build.sh` passes,
so `payload/runtime` and `payload/startup` build as before.
`tools/loader_contract_check.py` LC4–LC6 checks it.

## What it is

1. `entry.S` is linked at `0x0017E000` (the 8 KB reserve at the top of the VxWorks pool) but
   is loaded at `0x00800000` by the sibling DIGIC II `AUTOEXEC.BIN` convention. It has three
   harmless entry points (`0x00`, `0x30`, `0x40`) and copies itself with memmove semantics,
   so the load base is not baked in.
2. `../runtime/boot.c` copies Canon's `.data`, clones `usrInit` with exactly two changes
   (`memPoolEnd = 0x0017E000`, root routine = `sl_root`) and calls it with `0xC0000000`.
3. `sl_root` calls Canon's `usrRoot` unchanged, then creates `SilverLantern` at priority 30
   with a 4 KB stack.
4. `../startup/task.c` runs the real coexistence policy (`../../runtime/sl_coexist.c`). Its
   first step is `WAIT_CANON`: no display, input, file, arena or runtime call.

The image writes no ROM, flash, NVRAM or bootflag. It installs the policy only; the imaging
runtime is not linked (R-24).

## Why it exists

The menu-launched FIR is a guest of Canon's firmware-update session. It cannot become normal
operation: Canon's code ends that session only with an MPU power-off (`docs/VOLATILE_COEXISTENCE.md`).
This payload is the other form: a bootloader-loaded image that starts Canon's application
itself and attaches Silver Lantern to it.

It is still **blocked** on the 30D bootloader (B-R1/B2), the persistent bootflag write (M4,
R-01/R-18) and recovery (R-22). The card markers and the `0x00800000` load base are sibling
evidence, not 30D `[EXEC]`. See `docs/AUTOLOAD_PATH.md`.

## Build and check

```
ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/autoload/check.sh
```

`check.sh` builds `sl_autoload.bin`/`.elf`/`.syms` in `$OUT` (default `/tmp/sl_autoload`),
builds the bootable card image, and runs `tools/autoload_check.py`:

- the real payload and Canon's real 1.0.6 startup path at six load bases;
- 6 negative controls at every base (bad entry, no reserve, wrong priority, wrong task name,
  corrupted `usrInit` literal, removed Canon first task);
- the card image's MBR/VBR/markers/FAT chain/payload bytes, plus 14 card mutations;
- the loading gate, which must stay withheld, plus 7 gate controls.

`build.sh` alone writes the image and fails if the footprint exceeds 8192 B or the first word
is not `b sl_entry`.
