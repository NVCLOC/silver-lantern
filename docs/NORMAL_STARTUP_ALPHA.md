# Normal-operation Silver Lantern alpha: startup lifecycle evidence (EOS 30D, fw 1.0.6)

Prepared 2026-12-01 on branch `platform/normal-startup-alpha`, worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/normal-startup-alpha-b7d1`, based on `master` at
`604b605`. Offline only: no camera, CF card, flash, NVRAM or MPU access, no deployment, no
subagents. Tags follow `PROJECT_STATE.md`. New facts here are `[SRC]`/`[EMU]`; no `[EXEC]`,
`[FEAT]` or `[PHOTO]` claim follows.

**Question.** Does the existing EOS 30D evidence support loading the integrated runtime during
normal startup, and can the startup lifecycle be checked against Canon's real firmware instead
of another hand-built scheduler model?

## 1. Answer

**Loading: not supported today.** The only normal-startup candidate that could become
supportable is route B: write the bootflag, put a bootable card image in the slot, and let
the bootloader load it. The loading
step is inside the bootloader, which is not in any image this project holds. Its
`AUTOEXEC.BIN` check, card markers, load base and no-card fallback are sibling inference, and
setting the flag is a persistent sector erase/program behind the M4 gate (R-01, R-18, R-22).
The firmware-update menu remains the only working delivery, and it is not normal operation.
The cache-fake hook at the first-task site is a sibling mechanism whose only 30D hardware run
crashed undiagnosed (R-14, R-21); it is not an evidenced install path.

**Lifecycle: validated in Canon's own code, conditional on a loader.** The new emulation
executes the real payload and the real 1.0.6 startup path:

- the cold-start replay reaches `kernelInit` with `memPoolEnd = 0x0017E000`, the 8 KB reserve;
- Canon's `usrRoot` reaches its first-task site and its own instructions call
  `CreateTask("Startup", 25, 0x2000, 0xFF810F9C)`;
- the payload creates `SilverLantern` at priority 30 with a 4 KB stack; Canon's real
  `CreateTask` accepts it and rejects priority 0/33 and entry 0;
- Canon's real `Startup` body calls `CreateTask("ShootMain", 21, ...)` and
  `CreateTask("MainCtrl", 21, 0x4000, ...)`, with the same trace before and after the payload;
- the SL task's first real policy step is `WAIT_CANON`, makes zero platform calls and sleeps
  100 ms;
- the payload makes zero writes to ROM or flash.

Result: 14/14 checks and 7/7 negative controls. This says the startup lifecycle is sound
**once a loader exists**. It does not say a loader exists.

## 2. Evidence audit: what the project already had

| Candidate | Starts at normal power-on | Loading step evidenced on the 30D | Verdict |
|---|---|---|---|
| A. Menu-launched FIR, guest of Canon's update session (current) | No | Yes (`[EXEC]` on this body) | Not normal operation. Flasher has no filesystem (R-23); the MPU session owns the camera (`docs/VOLATILE_COEXISTENCE.md`) |
| B. Bootflag + bootable card + `AUTOEXEC.BIN` | Yes, after the flag write | **No.** The flag has two writers and no reader in the image; the bootloader (`0xF87F0000`/`0xFFFF0000`) is not in any FIR the project holds | Only supportable normal-boot candidate; blocked on B-R1/B2 and M4 |
| C. Modified `MAIN_FIRMWARE` written by Canon's flasher | Yes | Installed-but-will-not-boot has no exit at any evidence level | Rejected on structure (B-R5) |
| D. FIR then warm restart into Canon | Would, but only from A | Three hardware runs froze; cause is the open MPU update session | Blocked (R-14) |
| E. Cache hook at the first task (`0xFF811328`) | Needs B or D to deliver it | Hook site is `[RE]`; the instruction-side install is a sibling mechanism, not a 30D demonstration; the one hardware run crashed | Not an evidenced install path (R-21) |
| F. Card file read by the main firmware at startup | No | `[RE]` negative: no `AUTOEXEC`/`BOOTDISK`/`EOS_DEVELOP`, and the `FIO_OpenFile` sites are data paths | Closed negative (`docs/CF_STARTUP_LOADING.md` §2.1) |

Sources in the existing record: `docs/NORMAL_BOOT_FEASIBILITY.md` (routes A-D and the B-R
blockers), `docs/CF_STARTUP_LOADING.md` (no card-only route; `EnableBootDisk` is a whole-block
erase/program), `docs/CACHE_HOOK_DESIGN.md` and `docs/SKEPTIC_REVIEW_RESIDENT.md` (removed from the
tree; findings kept in this record) (cache-fake
plausibility and the unverified lockdown/install gap), `docs/VOLATILE_COEXISTENCE.md` (MPU
session), `docs/PLATFORM_ADAPTER_30D.md` and `runtime/README.md` (the adapter is updater-only;
no normal-context display/input/storage).

The earlier lifecycle result in `docs/NORMAL_BOOT_FEASIBILITY.md` §4 comes from
`tools/lifecycle_check.py`, a hand-built state machine, and the coexistence timing result in
`docs/COEXISTENCE_ARCHITECTURE.md` §5 comes from `runtime/test_coexist.c`, a 1 ms scheduler
model. Both are labelled as models there. Neither is used as evidence for this document's
startup claim.

## 3. What the emulation executes

New files: `payload/startup/` (the payload) and `tools/startup_lifecycle_emu.py` (the check).
The payload reuses `payload/runtime/entry.S` and `payload/runtime/boot.c`; the only build
differences are `SL_TASK_PRIO=30` and `SL_TASK_STACK=0x1000`. The task body is the real
`runtime/sl_coexist.c` over a capability-free platform, not a reimplementation.

`tools/startup_lifecycle_emu.py` runs Unicorn from Canon's decrypted `MAIN_FIRMWARE` and the
real built ARM image:

| Stage | Address | What executes |
|---|---|---|
| Payload entry and relocation | `0x00800030` -> `0x0017E000` | The payload's own ARM instructions; CP15 operations have no architectural effect here |
| Cold-boot `.data` copy | `0xFF8100BC` | Canon's routine is modelled as the copy it performs (`0xFFB58FD0` -> `0x1900`, `0xD5F0` B) |
| `usrInit` clone | `0xFF810B6C`-`0xFF810C64` | Real ROM words, real branch retargeting, the two documented patch words |
| `kernelInit` | `0xFFB3B104` | The scheduler body is replaced by the call it makes: `rootRtn(memPoolStart, memPoolEnd - memPoolStart)` |
| `usrRoot` | `0xFF810A10` -> `0xFF810B40` -> `0xFF8104B0` -> `0xFF8112E4` | Real control flow and real argument setup; library/driver init calls are stubbed and named |
| First task | `0xFF811328` | Canon's own `CreateTask("Startup", 25, 0x2000, 0xFF810F9C)` |
| SL task | `sl_root` in the payload | Real `CreateTask("SilverLantern", 30, 0x1000, sl_task)` |
| `CreateTask` acceptance | `0xFFB171C0` -> `0xFFB21A10` | Real bounds check for priority 1..32 and a non-zero entry |
| `Startup` body | `0xFF810F9C` -> `0xFF81109C`/`0xFF8110A8` | Real control flow to the shooting wrappers |
| `ShootMain` wrapper | `0xFF811460` -> `0xFF8114EC` | Real argument setup; `CreateTask("ShootMain", 21, ...)` |
| `MainCtrl` wrapper | `0xFF81B308` -> `0xFF81B3A8` | Real argument setup; `CreateTask("MainCtrl", 21, 0x4000, ...)` |
| SL policy step | `sl_task` -> `sl_cx_init`/`sl_cx_iterate` | The real coexistence policy; `WAIT_CANON`, zero platform calls, 100 ms |

Stubbed and named: driver/library init inside `usrInit`, `usrRoot` and `Startup`; the
VxWorks scheduler body behind `kernelInit`; the scheduler tail behind `CreateTask`; the
imaging runtime behind `sl_rt_*`. No timing is claimed.

Negative controls (each must make a positive check fail):

1. SL priority 30 -> 20: the task would outrank `MainCtrl`.
2. Canon's `Startup` priority 25 -> 24 in the executing ROM.
3. Corrupt the `usrInit` root literal: the payload's integrity gate must refuse.
4. Remove the 8 KB reserve: the SL image would sit inside the VxWorks pool.
5. Change the SL task name: the recorded task set must notice.
6. NOP Canon's `CreateTask` at `0xFF811328`: no `Startup` task.
7. Replace the payload entry with a branch-to-self: no task at all.

All seven are rejected; the liveness probe for the platform-call counter is separate and must
move it by one.

## 4. Concrete remaining blockers

1. **B-1, the loader.** No 30D bootloader image is held, so the `AUTOEXEC.BIN` check, card
   markers, load base and no-card fallback cannot be traced. B-R1/B2 stay open. The
   `0x00800000` + `0x30` layout used here is the FIR layout observed on this body, not the
   bootloader's `AUTOEXEC.BIN` base. Closing this needs the read-only dump FIR
   (`docs/CF_STARTUP_LOADING.md` §7) after an M1 review. The route-B image form now exists
   offline in `payload/autoload/` (linked at `0x0017E000`, loaded at the sibling
   `0x00800000`, checked at five load bases; `docs/AUTOLOAD_PATH.md`). It does not close B-1
   or B-2; it is what the loader would run once they are closed.
2. **B-2, the persistent trigger.** The only flag trigger is `EnableBootDisk`, a whole-sector
   erase and program of sector 0 (`0xF8000000`-`0xF8001FFF`). A power loss in that window loses
   the sector; erased flash reads enabled, so the failure is open. This is an M4 step with
   R-01/R-18 conditions and has not been run.
3. **B-3, the install mechanism.** The cache-fake hook is a sibling DIGIC II mechanism. The
   30D image proves the branch reach and the cache maintenance routines, not that a data-side
   store changes the instruction a fetch at `0xFF811328` returns; the only 30D run crashed
   undiagnosed (R-21). The cold-start replay used here avoids ROM patching, but it still needs
   B-1 to be delivered.
4. **B-4, the normal-context platform adapter.** `runtime/sl_30d.c` is the updater's adapter:
   storage, Live View, RAW capture, exposure and timing are explicitly disabled (R-23), and the
   GUI context's callable lifetime is proven only inside the flasher's draw callback (R-26).
   The main firmware's `FIO_*` path exists, but no normal-context adapter uses it, and MENU
   has no code in the flasher context (R-17). Display, input, arenas and settings storage for
   normal operation do not exist yet.
5. **B-5, size and memory.** The runtime library is 105,390 B of ARM text against an 8 KB
   image reserve. A 30D RAW job needs about 224 KB (232 KB platform peak on ARM); the 64 KB
   RAM figure is a target, not a measurement (R-24). This payload therefore installs the
   coexistence policy only; the imaging runtime is not linked.
6. **B-6, readiness and key routing.** The policy needs a `CANON_READY` source, a `MainCtrl`
   key-filter entry point and a power-off notification in the normal firmware. The emulation
   validates the `WAIT_CANON` first step only; the later states are covered by the host policy
   tests, not by this startup context.
7. **B-7, recovery.** There is no verified way back from an unbootable modified image; B-R3
   (per-body backup) is not done (R-22). No persistent step is authorized.
8. **B-8, hardware evidence.** Everything here is `[EMU]`. The resident cache-hook run and the
   warm restarts failed on hardware (R-14); normal operation has never been demonstrated on
   the 30D. No `[EXEC]` for this payload exists.

## 5. Decision

- **No normal-operation alpha is supportable from the current record.** The emulation removes
  the "is the startup lifecycle sound?" uncertainty from the list; it does not remove the
  loader, adapter, size or recovery blockers.
- **Keep route A as the only delivery.** P09, P10 and U05 stay BLOCKED. P11 stays BLOCKED.
- **Do not substitute route A for normal operation.** A menu-launched flasher session is not
  "SL running while the camera shoots"; it is the sequential guest mode already documented.
- **Next evidence step** remains the read-only dump FIR (bootloader, sector 0/1, the
  ROM-manager stores, the run-time block list), after an M1 review.
  The normal-context adapter and a measured RAM/code budget are the other two prerequisites.

## 6. Reproduce

```
ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/startup/check.sh
```

The toolchain and results on 2026-12-01 (WSL):

- `arm-none-eabi-gcc` 13.2.1 20231009; Python 3.12.3; Unicorn 2.1.4; Capstone 5.0.7.
- `payload/startup/build.sh`: image footprint 4,636 B of the 8,192 B reserve.
- `sl_startup.bin` sha256 `8f675f0867727ade66c66802e36024ed6dd0fd3d3eebeda4e0f9aa2db9a22e7b`
  (`sl_startup.elf` `8978aa2e71689559391660b07ec96f1d94ebe054f1ff10cbcd29d9ce1869d84b`).
- `item1_MAIN_FIRMWARE.bin` sha256 `0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3`
  (git-ignored; the 4.7 MB `30d106.dec` has a 48-byte header and is not mapped at
  `0xFF810000`).
- `tools/startup_lifecycle_emu.py`: `RESULT: PASS (14 positive checks, 7/7 controls
  rejected)`.

Existing suites rerun from this branch: `runtime` `make test` 224 + 188 pass; `make controls`
23/23 mutants rejected; `make arm` stack and libc gates pass (text 105,390 B); `make coexist`
and `make coexist-arm-run` pass; `tools/coexist_check.py` 8/8 facts and 12/12 controls;
`tools/cf_startup_check.py` positive + 4 controls; `tools/recovery_check.py` positive + 13
controls; `tools/lifecycle_check.py` positive + 5 controls; `payload/runtime/build.sh` builds.

## 7. Self-review (AGENTS.md checklist)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass, scoped.** The hook site, `CreateTask`, priorities, `usrRoot` path and `Startup` wrappers are re-derived from the 1.0.6 image and executed. The loader's behaviour is explicitly unknown, not assumed |
| 2 | Addresses traced | **Pass.** Every executed address is a Canon 1.0.6 address or a symbol from the built payload; the image hash is recorded |
| 3 | No carry-over from related models | **Pass.** The cache-fake mechanism is labelled a sibling mechanism and is not used as the loader. The `0x00800000` + `0x30` base is labelled the FIR layout, not the `AUTOEXEC.BIN` base |
| 4 | Performance estimates measured or labelled | **Pass, labelled.** No timing is claimed; the scheduler and task CPU costs are not modelled |
| 5 | Reversibility / brick safety | **Pass.** Offline only; no flash, NVRAM, bootflag, card or camera write; the payload writes no ROM/flash (checked) |
| 6 | Real behaviour, not mocks | **Pass, scoped.** The payload, `CreateTask`, `usrRoot`, the `Startup` body and the shooting wrappers are real code. Driver init, the scheduler and the imaging runtime are stubbed and named, so the result is `[EMU]`, never `[EXEC]` |
| 7 | Evidence tags | **Pass.** `[SRC]` `[EMU]` only; the loader and camera claims stay `[RE]`/unknown |
