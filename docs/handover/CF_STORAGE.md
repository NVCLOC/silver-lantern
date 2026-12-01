# CF storage: updater vs normal photography environments (EOS 30D, fw 1.0.6)

Prepared 2026-11-30. Documentation only: no payload changes, no camera deployment, no write to the camera, CF card, flash or NVRAM. No subagents were spawned; this is a lead-engineer synthesis of existing in-repo research.

Tags follow `PROJECT_STATE.md`: `[RE]` reverse-engineering fact from firmware images, `[EXEC]` observed on physical 30D hardware, `[EMU]` emulated, `[DOC]` vendor/sibling documentation, `[HOST]` host-side verification. Claims are scoped to the evidence named.

## Purpose

Review existing CF access research and document the differences between Canon's updater/FIR flasher environment and normal photography storage environments. This note records verified evidence, the interrupted Opus investigation finding reported in the task context, missing capabilities, supported alternatives, and unresolved questions.

## Executive summary

- **Normal photography / main firmware** has CF/FAT storage services. The 30D main firmware contains Canon FIO wrappers and `A:/` paths for data files such as `A:/MCTEST.BIN`, logs, TOF state, and debug image dumps (`[RE]`, `docs/CF_STARTUP_LOADING.md`, `HARDWARE_MAP.md`).
- **Updater/FIR flasher context** is a different VxWorks environment loaded by the bootloader at `0x800000` for the Firmware-update session. Existing evidence shows it is not the same as normal shooting storage: warm-restart/runtime tests reported `FIO never available` / no capture files written (`[EXEC]` operator reports, `docs/RUNTIME_FAILURE_DIAGNOSIS.md`, `docs/VOLATILE_COEXISTENCE.md`), and the flasher's card-facing behavior is not established as a mounted, general-purpose filesystem for SL payload use.
- **Interrupted Opus investigation: completed 2026-12-01, now `[RE]`.** `docs/CF_READONLY_ACCESS.md`, checked by `tools/cf_readonly_check.py` (6/6 negative controls), shows that the flasher links VxWorks ioLib but installs only the tty driver. It adds only `/null` and `/tyCo/0`, contains none of the ROM's catFs/cacheLRU6/ATA/FSU code, and never names the CF controller block. No `A:` device exists in the updater, so there is no mounted filesystem there. The ROM's `FIO_*` path cannot be borrowed either, because its RAM globals overlap the flasher's `.bss`.
- **Current supported alternative:** use the Firmware-update menu FIR launch (route A) for volatile SL sessions, with Canon's flasher kept as session owner. Do not assume file I/O from the flasher/updater context. For persistent data, use only mechanisms that have been separately verified on hardware; none are established here for updater-time CF writes.

## Verified evidence

### 1. Normal photography / main firmware storage environment

| Evidence | Status | Source |
|---|---|---|
| 30D platform uses CF Type I/II, FAT16/FAT32. | `[DOC]` | `HARDWARE_MAP.md` §1 |
| Main firmware contains Canon FIO wrappers: `FIO_Remove 0xFFAAEBC4`, `FIO_Create 0xFFAAEBB4`, `FIO_Write 0xFFAAEBF4`, `FIO_Close 0xFFAAEC00`, `FIO_Open 0xFFAAEBA4`, `FIO_Read 0xFFAAEBDC`; paths like `A:/NAME.EXT`. | `[RE]` | `HARDWARE_MAP.md` "Runtime boot"; `payload/runtime/rom30d.h`; `payload/resident/rom30d.h` |
| Main firmware names card data files: `A:/MCTEST.BIN` (CFTestTask write/read-back pattern test), `A:/log%03d.log` (debug log), `A:/comstate.tof` (transfer-order state), `A:\C.IMG`/`M.IMG`/`Y.IMG` (debug image dumps). | `[RE]` | `docs/CF_STARTUP_LOADING.md` §2.1 |
| Canon FIO open wrapper `0xFFAAEBA4` has exactly 12 call sites in main firmware; classified call sites include CFTestTask, adapter-firmware check, TOF read/write, and generic FR_*/FW_* jobs. No inspected call site hands data to an execution path found. | `[RE]`, checked by script | `docs/CF_STARTUP_LOADING.md` §2.1 (F5), `tools/cf_startup_check.py` |
| Main firmware string/marker scan (local git-ignored artifact `artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin`, 3,499,456 B, read-only inspection 2026-11-30): contains `A:/` (15), `A:\` (5), `CFTestTask` (1), `FAT16` (2), `FAT32` (3), `FIO` (45). | `[RE]` observation, local artifact | WSL `python3` string scan; artifacts are git-ignored and not committed |
| CF access lamp is GPIO `0xC02200A0` bit 1, RMW. | `[EXEC]` / `[RE]` | `HARDWARE_MAP.md` §3, `VERIFICATION.md` |
| Diagnostic payload planned optional FIO log `A:/SL_DIAG.TXT` only behind `SL_ENABLE_FIO_LOG`; FIO addresses are not pinned/verified for use by the diagnostic. | `[SRC]`/doc constraint | `docs/PHYSICAL_VALIDATION.md`, `payload/src/stubs_30d_106.h` |

### 2. Updater / FIR flasher environment

| Evidence | Status | Source |
|---|---|---|
| Canon FIR flasher is a separate VxWorks updater loaded/run in the firmware-update context; whole FIR file is loaded at `0x800000`, flasher code starts at `0x800030`. | `[RE]` + `[EMU]` | `docs/CFW_DISPLAY_POC.md` §1 evidence chain |
| Flasher runs Canon's GUI/LCD code and message/task machinery in updater session; SL text/input builds run as guests in Canon flasher task contexts. | `[RE]`/`[EXEC]`/`[FEAT]` | `docs/CFW_DISPLAY_POC.md`, `docs/SL_TEXT.md`, `docs/SL_INPUT.md`, `docs/VOLATILE_COEXISTENCE.md` |
| Firmware-update is an MPU-supervised session; Canon's flasher is the session owner on the ICU side for the error/update UI path. Replacing flasher/session-owner behavior breaks the session contract. | `[RE]` + `[EMU]` | `docs/VOLATILE_COEXISTENCE.md` §2, §3, §5; `tools/transition_audit.py` |
| Warm restart/runtime attempts that left the updater session model did not reach normal operation; no capture files were written and FIO was never available. | `[EXEC]` operator report | `docs/RUNTIME_FAILURE_DIAGNOSIS.md` §1, §6, §9a; `docs/VOLATILE_COEXISTENCE.md` §3 |
| "FIO/filesystem unavailable (expected)" is recorded as a known consequence of the warm restart context, not a root cause of the freeze. | `[RE]`/analysis note | `docs/RUNTIME_FAILURE_DIAGNOSIS.md` §6 |
| Canon flasher string/marker scan (local git-ignored artifact `artifacts/recovered_scratchpad/fw_dl/30d106/flasher.bin`, 1,067,392 B, read-only inspection 2026-11-30): contains `A:/log%03d.log` / `[DM] ERROR : dmGetLogName over 999` and no `FIO`, `CFTestTask`, `FAT16`, `FAT32`, `dosFs` string markers found by that scan. | `[RE]` observation, local artifact | WSL `python3` scan; presence/absence of strings is not proof of mount/runtime capability |
| Main firmware and flasher contain no `AUTOEXEC`, `BOOTDISK`, or `EOS_DEVELOP` string. | `[RE]`, checked by script | `docs/CF_STARTUP_LOADING.md` §2.1 (F1), `tools/cf_startup_check.py` |

### 3. Differences between updater and normal photography storage environments

| Dimension | Normal photography / main firmware | Updater / FIR flasher session |
|---|---|---|
| Primary purpose | Normal camera operation, shooting, file management, image writing. | Firmware update/session UI and update flow owned by Canon flasher; SL currently runs as a guest in this session. |
| Execution owner | Canon main firmware/application on normal boot. | Canon flasher code loaded at `0x800000` by bootloader during update session. |
| CF/FAT service expectation | Present/expected. FIO wrappers and card-data paths exist in main firmware (`[RE]`). | Not established as generally available for SL use. Runtime tests observed no FIO/capture files (`[EXEC]`); filesystem mount state in updater not proven in-repo. |
| Known card paths | `A:/MCTEST.BIN`, `A:/log%03d.log`, `A:/comstate.tof`, `A:\C.IMG/M.IMG/Y.IMG`, generic FIO users. | Flasher contains at least `A:/log%03d.log` debug-log string, but this does not establish a mounted, usable general filesystem for SL payload file I/O. |
| File I/O evidence for SL | Optional FIO logging is conceptually possible in main firmware context only after pinning/verifying addresses; not enabled. | No successful SL capture/file write in updater-session runtime tests; FIO unavailable in those tests. |
| Session constraints | Normal MPU/ICU shooting operation. | MPU-supervised update session; replacing session owner or handing into main boot path caused failure/battery-pull recovery patterns (`R-14`, R-20). |
| Safe recovery model | Normal power cycle / stock operation. | Hosted builds that keep Canon flasher owner have returned through Canon path; replacement/handover builds required battery pull. |
| Suitable SL use | Target for eventual coexistence, but no concurrent path exists. | Suitable for volatile, guest-in-flasher UI/input experiments; not a proven storage-capable runtime for arbitrary file operations. |

## Interrupted Opus investigation (reported)

> **Resolved 2026-12-01.** Confirmed as `[RE]` in `docs/CF_READONLY_ACCESS.md`. Questions 1–4
> and 7 below are answered there: 1, no volume is mounted; 2, the log path is dead DbgMgr code;
> 3, the ROM FIO path cannot be called from the flasher; 4, no CF driver exists in the flasher,
> and an SL-owned reader would be new code (blocker B2). The text below is kept as the
> original record.

The task context reports: **"The interrupted Opus investigation found no mounted filesystem in the updater."**

Treatment in this document:

- **Status:** reported finding from an interrupted investigation; **not** a committed in-repo artifact, test log, or reproduced script output.
- **What it means operationally:** do not design SL updater-session features around an assumption that a normal mounted CF filesystem is available.
- **Corroborating in-repo evidence:** warm-restart/runtime tests observed `FIO never available` / no capture files (`docs/RUNTIME_FAILURE_DIAGNOSIS.md`, `docs/VOLATILE_COEXISTENCE.md`); CF_STARTUP_LOADING shows main-firmware card access is through specific FIO paths/call sites, while flasher card execution/autoload behavior is constrained; flasher has minimal A:/ string evidence compared to main firmware.
- **Caveat:** the flasher does contain `A:/log%03d.log`, so "no mounted filesystem" should be interpreted carefully. The precise claim to confirm is whether the updater context has a mounted DOSFS/FAT volume and working Canon FIO services usable by SL code at the points where SL runs. Until reproduced and recorded, keep this as an unresolved/reported observation.

## Missing capabilities in updater context

| Missing / unproven capability | Impact | Evidence / note |
|---|---|---|
| Proven mounted DOSFS/FAT filesystem available to SL guest code | Cannot rely on reading/writing config, logs, profiles, or captures from updater session. | Reported Opus finding; no in-repo mount proof; runtime tests saw no FIO/files. |
| Verified working Canon FIO wrappers in flasher context | Cannot safely call `FIO_Create/Write/Close/Open/Read` from updater payloads. | FIO wrappers are documented in main-firmware/runtime headers; `SL_ENABLE_FIO_LOG` intentionally gated in diagnostic stubs. |
| A defined card-write path for SL data during FIR session | No persistent storage channel for SL state in current volatile mode. | No `[EXEC]` evidence of successful SL file write in updater session. |
| Card-read execution/loading path for arbitrary files in updater | Cannot autoload SL modules/data by filesystem scan in updater, beyond the FIR the bootloader already loaded. | CF_STARTUP_LOADING F1/F5 negative evidence; no mounted filesystem finding reported. |
| Safe low-level CF block access contract for SL | Raw CF access would bypass missing filesystem but is unverified and risky in updater context. | Not traced; lower-level access outside FIO wrapper not exhaustively analyzed. |
| Coexistence with normal shooting app while preserving storage semantics | Cannot treat updater session as normal photography environment. | VOLATILE_COEXISTENCE: concurrent coexistence blocked; sequential session only. |

## Supported alternatives

| Alternative | What it supports | Limits | Status |
|---|---|---|---|
| **Route A: Firmware-update menu FIR launch (current)** | Volatile SL code execution as guest of Canon flasher; LCD text/input experiments; no persistent flash/NVRAM write by design of hosted builds. | Manual launch each session; no normal photography concurrently; no proven CF filesystem/FIO for SL; exit/recovery behavior depends on keeping Canon session owner. | `[EXEC]`/`[FEAT]` for specific hosted builds; storage not available |
| **Pre-provisioned card contents before launch** | User can place selected FIR on CF card for bootloader to offer in Firmware-update menu. | Bootloader/FIR loading is not a general mounted-filesystem API for SL runtime; only the FIR selection/update flow is relevant. | `[DOC]`/observed operationally |
| **Compile-time embedded assets** | Small assets/UI text/code can be embedded in the FIR payload image. | Increases FIR size; no runtime file updates; still must fit updater/session constraints. | `[SRC]` feasible design pattern, not a storage substitute |
| **Future read-only memory dump to card (design only, not done)** | Could dump bootloader/flash/block-list for RE. | Requires a verified card-write mechanism in flasher context and M1 review; currently unproven. | Proposed in `docs/CF_STARTUP_LOADING.md` §7, not implemented |
| **Normal photography/main-firmware context (future)** | Real CF/FAT/FIO services are expected to exist. | No concurrent coexistence path; warm restart/handover attempts failed; bootflag/autoload path has M4/R-01/R-18 risks. | `[RE]` services exist; SL use not established |

## Unresolved questions

1. **Is any DOSFS/FAT volume actually mounted in the Canon updater on 30D 1.0.6?** The interrupted Opus investigation reported none; this needs a reproducible `[RE]`/`[EXEC]` confirmation recorded in-repo.
2. **Does the flasher's `A:/log%03d.log` reference indicate a working file-write path, dead/debug code, or a path unavailable in the observed session state?** The string exists in `flasher.bin`; behavior is unknown.
3. **Can Canon FIO wrappers at `0xFFAAEBxx` be called safely from the flasher context, or are they main-firmware-only services?** Headers record addresses as `[RE]`; context validity is unproven.
4. **If FIO is unavailable, is there a lower-level CF/ATA/PIO path usable from updater context without destabilizing the session?** Not traced exhaustively (`docs/CF_STARTUP_LOADING.md` scope note).
5. **What storage capability, if any, exists after a hypothetical future handover to main firmware?** Concurrent/resident coexistence is blocked by the MPU session model (`docs/VOLATILE_COEXISTENCE.md`); no storage-capable handover is available.
6. **Can a read-only or write-only diagnostic prove filesystem mount state without persistent risk?** Any candidate would need M1 review, explicit evidence plan, and must not assume FIO.
7. **Where should the interrupted Opus investigation notes/artifacts live if recovered?** Currently only the task-context finding is recorded here; recovering logs/scripts would upgrade confidence.

## Recommendations

- Treat **updater/flasher CF storage as unavailable** until a specific mechanism is proven on hardware and documented with evidence.
- Keep SL payloads **guest-in-flasher** and **write-free** unless a storage path is explicitly verified.
- Do not use FIO wrappers from `payload/runtime/rom30d.h` / `payload/resident/rom30d.h` in updater-session code without first proving context compatibility.
- If storage is needed, prefer **embedded assets** for static data and defer runtime file I/O until a dedicated, reviewed storage proof exists.
- Any future investigation should record: firmware/context, exact entry point, mount/FIO call results, card state before/after, recovery path, and negative controls.

## References

- `docs/CF_STARTUP_LOADING.md` — CF startup/loading feasibility, FIO/F1-F5 checks, bootflag block behavior.
- `docs/VOLATILE_COEXISTENCE.md` — updater session model, why warm restart/handover failed, guest-in-flasher rules.
- `docs/RUNTIME_FAILURE_DIAGNOSIS.md` — runtime test outcomes, `FIO never available` observations.
- `docs/CFW_DISPLAY_POC.md` — flasher load/layout and GUI reuse evidence.
- `docs/SL_TEXT.md`, `docs/SL_INPUT.md` — hosted guest-in-flasher builds that work.
- `docs/PHYSICAL_VALIDATION.md` — diagnostic FIO logging intentionally gated.
- `HARDWARE_MAP.md` — CF/FIO addresses, platform/storage facts.
- `PROJECT_STATE.md`, `RISK_REGISTER.md` — current status and R-14/R-18/R-20 constraints.
- `payload/src/stubs_30d_106.h`, `payload/runtime/rom30d.h`, `payload/resident/rom30d.h` — FIO stub/gating state.
- `tools/cf_startup_check.py` — read-only check for CF_STARTUP_LOADING `[RE]` facts.
- `tools/transition_audit.py` — checks guest-in-flasher/session-owner rules for FIR candidates.
