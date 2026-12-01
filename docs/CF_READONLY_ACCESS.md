# CF read-only file access: normal firmware vs updater (EOS 30D, fw 1.0.6)

Prepared 2026-12-01 on branch `research/cf-readonly-fs`. Offline reverse engineering only: no
camera access, no card or flash writes, no firmware changes, no subagents. It completes the
interrupted investigation recorded as "reported" in `docs/handover/CF_STORAGE.md`.

Inputs: `item1_MAIN_FIRMWARE.bin` (ROM at `0xFF810000`, SHA-256 `0eb3bf7f…88e3`) and
`flasher.bin` (Canon's updater, loaded at `0x800030`, SHA-256 `71c4b3ad…1eb3`), both extracted
from the official 1.0.6 FIR. Both are git-ignored. Every fact marked **C1–C7** below is
re-derived by `tools/cf_readonly_check.py`, which also has 6 negative controls.

## 1. Answer

| Question | Normal firmware (main ROM) | Updater (Canon flasher, where SL runs) |
|---|---|---|
| Is a FAT volume mounted? | **Yes**, once the card manager mounts the card as `A:` (`[RE]`) | **No.** No filesystem driver is installed and no `A:` device exists (`[RE]`, C2, C4) |
| Open / read / seek / close | **Present**: Canon `FIO_*` wrappers over VxWorks ioLib, backed by Canon's `catFs` FAT driver (`[RE]`, C3, C6) | ioLib entry points are linked (C1), but no device is backed by the card, so they cannot reach it |
| CF hardware driver | ATA driver on the CF controller block `0xC0600000–0xC0608FFF` (`[RE]`) | **Absent.** No reference to that block, as a literal or as a computed constant (C5) |
| Can SL code use it? | No path yet: SL never runs alongside the main firmware (R-14, `docs/VOLATILE_COEXISTENCE.md`) | Not by calling the ROM's code: its RAM globals sit inside the flasher's `.bss` (C7) |

The reported finding "no mounted filesystem in the updater" is now **`[RE]`-confirmed** for the
flasher. No `[EXEC]` claim is made, and none is needed for the negative result: the updater
has no code that could mount or read the card.

## 2. Normal firmware: what exists

### 2.1 File interface (`[RE]`, C6)

The `FIO_*` wrappers are thin calls into VxWorks 5.5.1 ioLib. Names come from Canon's own error
strings at the call sites (for example `FP_GetFileSize : FIO_GetFileSize Err`).

| Wrapper | Address | Calls | Behaviour | Call sites |
|---|---|---|---|---|
| `FIO_OpenFile(path, flags)` | `0xFFAAEBA4` | `open(path, flags, 0644)` `0xFFB4715C` | returns fd or −1; flags `0` = `O_RDONLY` (Canon uses this, e.g. `0xFF9595AC`, `0xFFA7F938`) | 12 |
| `FIO_ReadFile(fd, buf, n)` | `0xFFAAEBDC` | `read` `0xFFB46CD4` | bytes read or −1; short reads possible | 8 |
| `FIO_SeekFile(fd, off, whence)` | `0xFFAAEBE8` | `lseek` `0xFFB46B90` | `SEEK_SET` → `ioctl(FIOSEEK)`, `SEEK_CUR`/`SEEK_END` via `FIOWHERE`/`FIONREAD` | 8 |
| `FIO_CloseFile(fd)` | `0xFFAAEC00` | `close` `0xFFB46DC8` | 0 or −1 | 20 |
| `FIO_GetFileSize(path, &size)` | `0xFFAAEC18` | `stat` `0xFFB4A268` | 0 or −1; writes size | 27 |
| `FIO_CreateFile` / `FIO_WriteFile` / `FIO_RemoveFile` | `0xFFAAEBB4` / `0xFFAAEBF4` / `0xFFAAEBC4` | `creat` / `write` / `remove` | write side; out of scope here | 5 / 6 / 23 |

`seek` is the name we give `0xFFAAEBE8`; the firmware does not name it. "Tell" is
`lseek(fd, 0, SEEK_CUR)`. A `read_at` is `lseek` + `read`. The wrappers take no lock, so two
tasks sharing one fd must serialise themselves.

### 2.2 Layers under the wrappers (`[RE]`)

```
FIO_* (0xFFAAEBxx) ──> VxWorks ioLib open/read/lseek/close (0xFFB46B90–0xFFB4716C)
   └─ device "A:" ──> catFs driver, Kobe Steel FAT12/16/32 "1.41t"
                         installed by catFsInit 0xFFAD2B84 → iosDrvInstall 0xFFB464F0
                         (create 0xFFADD3CC, delete 0xFFAD32DC, open 0xFFAD36F0, close 0xFFAD4210,
                          read 0xFFAD469C, write 0xFFAD48B4, ioctl 0xFFAD4DB8)
                         device added by catFsDevCreate 0xFFAD2DCC → iosDevAdd 0xFFB46334
      └─ cacheLRU6 block cache (cacheLRU6DevCreate, in 0xFFACDB8C)
         └─ ATA CF driver (ataDevCreate, ataReset 0xFFAC9568, identifyDrive, CIS tuples,
            access timing; controller 0xC0608040/44/48, 4 KB windows 0xC0600000/2000/4000/6000
            from the table at 0xFFACEE8C)
            └─ FSU card manager (tasks tCsMgrd/tCsPoll, EV_CARD_INSERTION, "Card Power is Off")
```

Above the wrappers sit Canon's job layers: `FR_*` read jobs (`FR_SyncReadFile`,
`FR_AsyncReadFile`), `FW_*` write jobs, the DCF catalog (`FC_*`), `FH_*`/`FP_*`/`FM_*`, and the
drive manager (`DrvMgr*`).

### 2.3 Initialisation dependencies (`[RE]`)

Each step must have happened before an `FIO_*` call can reach the card:

1. **Card present and powered.** FSU reports `[CF] Card is not inserted` and
   `[FSU] Card Power is Off` (strings at `0xFFACFD04`, `0xFFACFCEC`).
2. **ATA device created.** `ataDevCreate` resets the card and runs IDENTIFY
   (`[CF] ataDevCreate : ataReset ERROR` / `identifyDrive ERROR`), then sets PIO access timing
   (`[CF] AccessTiming: I/O %dnS (CFA3.0)`).
3. **catFs driver installed once.** `catFsInit` (`0xFFAD2B84`) keeps the driver number at RAM
   `0xD2FC`; `-1` means not installed.
4. **Volume mounted.** The mount routine formats the device name with `"%c:"` and
   `'A' + drive` (`0xFFACB440`–`0xFFACB460`), then calls `0xFFACDB8C`, which creates the
   cacheLRU6 cache and the catFs device. That routine is reached through a function pointer
   in `.data` (RAM `0xD268`), not by a direct call.
5. **Drive manager state.** `DrvMgrMountCard` / `GetDriveStatusByPath` track mounted,
   protected and not-present states. Canon's higher layers refuse I/O when the drive is not
   mounted. A raw `FIO_*` call skips that check.
6. **Not suspended.** `DrvMgrSuspend` / `FW_Suspend` exist for power saving. Their effect on an
   open fd is not traced.

## 3. Updater (Canon flasher): what exists

- **VxWorks ioLib is linked** (C1): `open` `0x8EEECC`, `creat` `0x8EEEDC`, `read` `0x8EEA44`,
  `close` `0x8EEB38`, `ioctl` `0x8EE9C0`, `lseek` `0x8EE900`, `iosDevAdd` `0x8EE0A4`,
  `iosDrvInstall` `0x8EE260`. They match the ROM's code (masked signature; branch targets
  differ).
- **Only the tty driver is installed** (C2): `iosDrvInstall` has one caller, `ttyDrv`
  (`0x8E8118`). `iosDevAdd` has two: `iosInit(20, 50, "/null")` and `ttyDevCreate("/tyCo/0")`.
  Neither function is taken by pointer anywhere in the image.
- **No filesystem or CF driver code** (C4): none of catFs, cacheLRU6, the ATA driver or the CF
  timing setup matches anywhere in the flasher, and none of `catFs`, `cacheLRU6DevCreate`,
  `ataDevCreate`, `[FSU]`, `tCsMgrd`, `FAT32` or `FIO_OpenFile` appears in it.
- **No CF controller access** (C5): zero words in the CF windows or registers, as literal or
  as `mov`/`mvn` plus `add`/`orr`/`sub` constants. The same scan finds the ROM's
  driver (positive control).
- **The `A:/log%03d.log` string is dead in this context.** It belongs to Canon's shared
  `DbgMgr` library (`dmGetLogName` `0x8D3DF4` calls `opendir("A:")`, and `OpenLogFile`
  `0x8CB17C` calls `creat`). The flasher registers no `A:` device, so these calls
  cannot reach the card. The handler is reached through the DbgMgr state table at `0x8D392C`.
  Whatever VxWorks' default-device fallback resolves to, no registered device reads the card.

### 3.1 Why the flasher cannot borrow the ROM's driver (C7)

The ROM is still mapped while the flasher runs, but its FS code uses RAM globals laid out for
the main firmware: `0xD2FC` (catFs driver number), `0xD240` (ATA driver), `0x24728`, `0x2AE80`,
`0x2BEC0` (ioLib driver table). The flasher's `.bss` is `0x5570..0x15510` (zeroed at
`0x800F5C`) and its heap and stacks run to `0x200000`, so those addresses are flasher state.
The ROM code would also use the ROM's VxWorks objects, which were never initialised in this
boot. Calling it from SL would corrupt the session owner, which is the failure class behind
R-14.

### 3.2 What does read the card in the updater path

The **bootloader** reads the FIR from the card before the flasher starts. Its code is not in
any FIR item, and we have no dump. Whether it leaves the controller powered and configured, and
whether any of its routines could be reused, is **unknown**.

## 4. Fit with the bounded RAW input (`56f4d91`)

`docs/handover/PHOTO_MEMORY.md` (bounded compressed input) needs `open(read)`, `read`, `seek`
(or `read_at`) and `close`, with short reads reported, and `size` only when the length is
unknown. In the **normal firmware** the interface shape exists exactly: `FIO_OpenFile(…, 0)`,
`FIO_ReadFile`, `FIO_SeekFile`, `FIO_CloseFile`, `FIO_GetFileSize`. In the **updater** none of it
reaches the card. So `SL_CAP_FILE_READ/SEEK/READ_AT` must stay clear in updater context, and
`SL_STORAGE_FS_MOUNTED` / `SL_STORAGE_FIO_AVAILABLE` must not be set (Platform Contract v0.2
§6). The engine's bounded RAW path is host-only until a storage-capable SL context exists.

## 5. Blockers

| # | Blocker | Kind | What would clear it |
|---|---|---|---|
| B1 | No SL execution context shares the CPU with the main firmware, where `FIO_*` works | architecture (R-14) | A verified concurrent or post-boot SL context. None exists. Bootflag and handover routes carry R-01, R-18 and R-20. |
| B2 | The updater has no FS or CF driver | `[RE]`, C2–C5 | SL brings its own read-only stack: CF ATA PIO reads on the ROM-documented controller, and a FAT reader. This is new code on unverified hardware init (power, timing, reset), so it needs M1 review and a hardware plan. Not proposed here. |
| B3 | ROM driver code cannot be called from the updater | `[RE]`, C7 | Relocating its globals is not practical. Treat as closed. |
| B4 | Bootloader card-read state and routines unknown | no dump | A read-only bootloader dump. Its CF state could inform B2. |
| B5 | Normal-firmware `FIO_*` from a foreign task: locking against Canon's `FR`/`FW` jobs, and suspend behaviour | not traced | Trace `DrvMgr` and `FW_Suspend` before any normal-firmware design relies on raw `FIO_*`. |

## 6. Re-check

```
wsl python3 -I tools/cf_readonly_check.py <dir with item1_MAIN_FIRMWARE.bin + flasher.bin>
```

Expected output: `positive: PASS` and 6/6 negative controls `rejected`, exit 0. The controls:
- a second `iosDrvInstall` caller in the flasher (C2);
- a CF register literal in the flasher (C5);
- a CF register built by `mov`/`add` (C5);
- a `catFs` marker in the flasher (C4);
- ROM `lseek` without `FIOSEEK` (C6);
- a ROM FS global moved outside the flasher `.bss` (C7).

Each control trips only its own check.
