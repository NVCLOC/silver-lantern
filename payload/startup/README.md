# payload/startup — normal-startup Silver Lantern alpha bring-up

Status: `[SRC]` `[EMU]`. Offline only. No camera execution, no flash or NVRAM write, no
deployment. This is **not** a claim that the camera can load this payload at normal power-on;
the loader is the open blocker (`docs/NORMAL_STARTUP_ALPHA.md` §4).

## What it is

The smallest normal-operation bring-up the evidence supports: the cold-start replay from
`payload/runtime` plus the real coexistence policy (`runtime/sl_coexist.c`) as the task body.

1. `entry.S` (shared with `payload/runtime`) runs at the FIR-observed layout `0x00800030`.
2. `boot.c` (shared, compiled with `SL_TASK_PRIO=30`, `SL_TASK_STACK=0x1000`) copies Canon's
   `.data`, clones `usrInit` into RAM with exactly two changes, and calls `kernelInit`. The
   clone's `memPoolEnd` is `0x0017E000`, reserving the top 8 KB for this image.
3. `sl_root` calls Canon's `usrRoot` unchanged. When it returns (Canon has created its
   `Startup` task), SL creates `SilverLantern` at priority 30 — below every shooting, GUI and
   watchdog task in the 1.0.6 task set.
4. `task.c` runs the real coexistence policy. The first step is `WAIT_CANON`: no display, no
   input, no file, no arena, no runtime call. `sl_rt_*` are labelled stubs; the 104 KB imaging
   runtime does not fit the 8 KB reserve (`RISK_REGISTER.md` R-24).

The normal-context display/input/storage adapter, the Canon-side readiness signal and the
key-filter entry point do not exist yet, so the task stops at `WAIT_CANON` by design. Those
are blockers, not hidden claims.

## Build and check

```
ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/startup/check.sh
```

The check runs `tools/startup_lifecycle_emu.py`: the real payload and Canon's real 1.0.6
`usrRoot`, first-task site, `CreateTask`, `Startup` body and shooting-task wrappers are
executed under Unicorn. 14 positive checks and 7 negative controls must pass. See
`docs/NORMAL_STARTUP_ALPHA.md` for what runs, what is stubbed and what is not proven.

`build.sh` alone writes `$OUT/sl_startup.bin`, `.elf` and `.syms` (default `/tmp/sl_startup`)
and fails if the image footprint exceeds 8192 B.
