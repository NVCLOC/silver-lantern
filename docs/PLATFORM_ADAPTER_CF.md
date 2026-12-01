# CF filesystem adapter for normal-operation Canon FIO (offline)

**Status:** `[SRC]` `[HOST]` only. No camera execution, no firmware change, no card write.
**Date:** 2026-12-01
**Code:** `runtime/sl_fio.c`, `runtime/sl_store.c`, `runtime/sl_cf_emu.c`, `runtime/test_cf.c`;
wired into `runtime/sl_30d.c`
**Related:** `docs/CF_READONLY_ACCESS.md`, `docs/handover/PLATFORM_CONTRACT_V2.md` §6–§7,
`docs/PLATFORM_ADAPTER_30D.md`, `runtime/README.md`

## 1. What this is

The 30D adapter (`sl_30d.c`) previously reported storage as unavailable in every context,
because the only SL execution context there is (guest in Canon's updater) has no filesystem
(`[RE]`, `docs/CF_READONLY_ACCESS.md`, R-23). This change adds the other half of the same
adapter: the file path that exists in the **normal-operation main firmware**.

| Layer | File | Role |
|---|---|---|
| File adapter | `sl_fio.c` / `sl_fio.h` | Platform Contract v0.2 file calls over the evidenced Canon FIO wrappers: scope, handles, bounds, error mapping. Portable C, no libc I/O, no allocator, no stack over 80 B. |
| Arbitration | `sl_store.c` / `sl_store.h` | One owner of the card at a time. A capture signal (Canon's `SRec_Cf` is writing) makes every card call illegal; SL's writes are copied into a 4 KB pending queue and drained in order afterwards, and shutdown refuses until the queue and the handles are gone. Portable C, no libc I/O, no allocator. |
| Service shape | `sl_fio_services_t` | The eight FIO wrappers (`FIO_OpenFile`, `FIO_ReadFile`, `FIO_SeekFile`, `FIO_CloseFile`, `FIO_GetFileSize`, `FIO_CreateFile`, `FIO_WriteFile`, `FIO_RemoveFile`) plus the SL-only root prefix, with an SL status beside each call. |
| Emulated body | `sl_cf_emu.c` / `sl_cf_emu.h` | A CF volume: 512-byte blocks, FAT-style block chains, absolute `A:/` paths, open handles, and fault injection. Host only. |
| Wiring | `sl_30d.c` | Optional `fio` in `sl_30d_services_t`. Absent = updater context, storage disabled exactly as before. Present + card = the eight contract calls go to `sl_fio`; present + no card = nothing is mounted and no file capability is claimed. |
| Tests | `test_cf.c` | File adapter, scope, ownership, bounds, errors, adapter capabilities, config persistence, develop jobs, CR2 decoding over the card. |

The same `sl_fio.c` is what a camera-side service body would link against; only the body
changes. Passing tests are `[HOST]`; no result here is camera evidence.

## 2. Facts the adapter uses, and their source

| Fact | Tag | Source | Used for |
|---|---|---|---|
| `FIO_OpenFile(path, flags)` calls `open(path, flags, 0644)`; flags `0` = `O_RDONLY`; returns fd or −1 | `[RE]` | `docs/CF_READONLY_ACCESS.md` §2.1 | `file_open(SL_FILE_READ)` |
| `FIO_ReadFile(fd, buf, n)` returns bytes read or −1; short reads are possible | `[RE]` | same | `file_read`; callers loop |
| `FIO_SeekFile(fd, off, whence)` calls `lseek`; `SEEK_SET` via `ioctl(FIOSEEK)`, `SEEK_CUR`/`SEEK_END` via `FIOWHERE`/`FIONREAD` | `[RE]` | same | `file_read_at` (seek + read + seek back) |
| `FIO_CloseFile` returns 0 or −1 | `[RE]` | same | `file_close` |
| `FIO_GetFileSize(path, &size)` calls `stat`; 0 or −1 | `[RE]` | same | `file_exists` |
| `FIO_CreateFile` / `FIO_WriteFile` / `FIO_RemoveFile` call `creat` / `write` / `remove` | `[RE]` | same | `file_open(SL_FILE_WRITE)`, `file_write`, `file_remove` |
| Card paths are absolute and drive-qualified (`A:/NAME.EXT`, 15 `A:/` strings in the main firmware) | `[RE]` | `CF_STARTUP_LOADING.md` §2.1, `HARDWARE_MAP.md` | path construction and validation |
| The wrappers take no lock, so two users of one fd must serialise themselves | `[RE]` | `CF_READONLY_ACCESS.md` §2.1 | one Canon fd per SL handle; never shared |
| The updater has no filesystem, CF driver or `A:` device | `[RE]` | `CF_READONLY_ACCESS.md` §3 (C2–C5) | keep storage disabled when no service is supplied |
| CF slot is physically present (Type I/II); FAT16/FAT32 | `[DOC]` | `HARDWARE_MAP.md` §1 | `has_cf`; block-size model |

Not used: anything from a related model. `catFs` internals, LFN semantics and the exact
`off_t` width are **not** traced; see §7.

## 3. The contract mapping

| Contract call | Adapter behaviour |
|---|---|
| `file_open(name, SL_FILE_READ)` | `FIO_OpenFile(path, 0)`; returns an SL handle 0..3, or the service status. |
| `file_open(name, SL_FILE_WRITE)` | `FIO_CreateFile(path)` (create/truncate, as `creat`). |
| `file_open(name, APPEND/RDWR)` | `SL_ERR_UNSUPPORTED`: not evidenced, not needed. |
| `file_read` | `FIO_ReadFile`, at most `SL_FIO_MAX_IO` (4096) bytes per call; short reads are legal. `*out_read = 0` on any failure. |
| `file_write` | `FIO_WriteFile`, at most 4096 bytes per call; `*out_written` reports what landed even when the call then fails. |
| `file_read_at` | `lseek(CUR)` to save the position, `lseek(SET, off)`, `FIO_ReadFile`, `lseek(SET, pos)` to restore. The sequential position is preserved. Offsets above `0x7FFFFFFF` are refused: the evidenced `lseek` is 32-bit. At or past EOF is `SL_OK` with 0. |
| `file_sync` | `SL_ERR_UNSUPPORTED` always, and `SL_CAP_FILE_SYNC` stays clear: the evidence has no sync wrapper. The runtime logs degraded durability. |
| `file_exists` | `FIO_GetFileSize`; `SL_OK`, `SL_ERR_NOT_FOUND`, or the service's error. |
| `file_remove` | `FIO_RemoveFile`. |

### 3.1 Scope: SL names never reach Canon's files

The contract lets a platform restrict paths to an SL-owned prefix (§6.4), and this adapter
does. An SL name is flat: 1..31 bytes of `[A-Za-z0-9._-]`, not starting with `.`. `/`, `\`
and `:` are refused before any service call, so `..` traversal and `A:/...` cannot be
expressed at all.

The adapter maps `name` to `<root>name`, where the service supplies `root`. The root must be
an absolute, slash-terminated path below the card root with at least one directory component
(`A:/SL/` in the emulation). A plain `A:/` root is rejected at init, so even a mistaken name
cannot land in Canon's own card namespace. The directory's existence is the service body's
responsibility; the adapter never creates directories (no `mkdir` is in the evidence) and a
missing root simply yields `SL_ERR_NOT_FOUND`.

### 3.2 Error handling, and the one design addition

Canon's wrappers return only fd/bytes/−1. The contract needs deterministic statuses
(`SL_ERR_NOT_FOUND` for configuration load, `SL_ERR_EXISTS` before an output write,
`SL_ERR_NO_SPACE`, `SL_ERR_IO`); a bare −1 cannot express them. The service table therefore
carries an `sl_status_t` beside each FIO-shaped call.

That is an **SL-side service boundary decision**, not a Canon fact. A camera-side body must
derive the status (ioLib errno, `DrvMgr` state, or its own bookkeeping); that derivation is
untraced and is tracked as R-31. The emulated body derives it exactly, so the tests describe
the contract, not Canon's errno.

Statuses the adapter itself produces: `SL_ERR_INVALID_ARG` (bad name/handle/args, offset
range), `SL_ERR_UNSUPPORTED` (stopped adapter, append/RDWR, sync), `SL_ERR_BUSY` (handle
budget exhausted). A service status outside the contract range is reported as `SL_ERR_IO`.

### 3.3 Ownership

- Every handle belongs to the opener. `file_close` releases it; a failed close releases it
  anyway (the handle is spent, and the error is reported), and a second close is
  `SL_ERR_INVALID_ARG`.
- Each SL handle owns exactly one Canon fd. Nothing is shared, so the "no lock" caveat cannot
  cause interleaved positions.
- `sl_fio_shutdown` returns `SL_ERR_BUSY` while a handle is live; `sl_30d_shutdown` checks
  both arena grants and file handles before stopping. A leaked handle is surfaced, not
  silently closed.
- Removing a file that a handle still owns is `SL_ERR_BUSY` in the emulated body.

### 3.4 Arbitration: one owner of the card at a time

`sl_fio.c` serialises SL's own handles but cannot make a foreign task stop using the card.
Canon's `SRec_Cf` (priority 25) writes the card with no file-level lock shared with a guest
(R-29), so `sl_store.c` adds the missing half of the discipline on the SL side:

| Capture signal | SL call | What happens |
|---|---|---|
| off | any | straight through `sl_fio`, as before |
| on | `file_write` | copied whole into the 4 KB pending queue (`SL_STORE_PENDING_BYTES`); `*out_written` is the bytes the arbiter now owns. A write that does not fit whole is refused whole (`SL_ERR_BUSY`, 0 bytes), never half-taken. |
| on | read / read_at / exists / remove / sync / open / close | `SL_ERR_BUSY`, and **no card call at all**: these need the card now, and an open or a close would change handle ownership while data is queued. |
| off, queue non-empty | any | the queue is drained first, in the order it was accepted, so a handle's sequential position can never jump over unlanded bytes. A drain preempted by a new shot stops between service calls with the rest still queued. |
| off | `sl_store_drain` | applies the queue; a short or failed write keeps the remainder queued and reports the status. |

Consequences that are deliberate, not incidental:

- **Whole or nothing.** 4 KB is one full `SL_FIO_MAX_IO` write and one full configuration
  file, so an interruption cannot leave a half-accepted write behind. A configuration save
  either fits in the queue or fails cleanly, and the dual-slot protocol still has the live
  slot.
- **Bounded loss.** Buffered bytes live in RAM. A power cut loses at most 4 KB, which is the
  window the policy's "no card write while recording" rule exists to keep short (R-32). The
  count is observable (`sl_store_pending_bytes`).
- **Shutdown is explicit.** `sl_store_shutdown` refuses while Canon owns the card, while
  buffered bytes cannot be written, and while a handle is live. If the card is gone, the
  caller either retries or calls `sl_store_abandon`, which reports the bytes it discards.
  Nothing is dropped silently.
- **An interrupted job can leave a truncated SL output.** If the queue fills during a shot,
  the caller's write fails; the runtime then tries to remove the partial output, and that
  remove is itself a card write, so it is refused too. The bytes already queued still drain
  when the shot ends. The result is a truncated file in SL's own directory, which the next
  create of the same name truncates - never a Canon file, and never a damaged complete image,
  but not cleaned up automatically during a shot.
- **The capture signal is an integration point, not evidence.** `sl_30d_capture_signal` is
  O(1) and would be called from Canon's `SCap` path; that a loader may call SL there without
  delaying Canon is unproven (R-30), and it is still not a lock Canon honours. The guest
  policy therefore clears every file capability (R-29); the arbiter is what would make a
  future interlock testable.

## 4. Emulated CF body

`sl_cf_emu.c` models the card side of the service: a volume of 512-byte blocks (choose up to
20 MB), a FAT-style `next[]` chain per file, absolute `A:/...` paths, and file handles with a
position and a direction. It supports create/truncate, sequential and positional reads,
writes with block allocation, size, remove, and these faults:

| Fault | Field | Effect |
|---|---|---|
| Card removed | `card = 0` | every card call fails `SL_ERR_IO`; closing a handle still works |
| Canon is recording | `capture = 1` | every card call is refused before it touches the volume and counted in `blocked`, so a test can prove a path made no card call at all |
| Bad block | `fail_read_block` | any read touching that block fails `SL_ERR_IO` with 0 bytes |
| Power loss mid-write | `fail_write_after` | writes stop (and report what landed) after N bytes total |
| Short reads/writes | `max_io` | at most N bytes per call, exercising the caller's loop |

It does **not** model FAT boot sectors, FAT copies, directory entries, LFN rules, the ATA
driver, cacheLRU6 or Canon's FSU/catFs layers, and it is not a camera emulator. It exists to
give the adapter a real filesystem-shaped body with real space and error behaviour.

## 5. Wiring into the 30D adapter

`sl_30d_services_t` gains one optional field:

```c
sl_fio_services_t fio;    /* zeroed = no filesystem service (the updater context) */
```

| Context | `has_cf` | `storage_flags` | File caps | File calls |
|---|---|---|---|---|
| No service (updater) | slot state | `SL_STORAGE_UPDATER_CONTEXT` | none | `SL_ERR_UNSUPPORTED`, no service call |
| Service, card absent | 0 | 0 | none | `SL_ERR_UNSUPPORTED`, no service call |
| Service, card present | 1 | `FS_MOUNTED \| FIO_AVAILABLE \| WRITE_SAFE` | READ, WRITE, SEEK, READ_AT | through `sl_fio` |

`SL_STORAGE_WRITE_SAFE` is claimed because writes are confined to the SL root and never
target a Canon file, and because the arbiter keeps SL off the card while Canon records; it is
a claim about SL's own namespace and discipline, **not** that Canon shares a card lock with
SL (R-29). `SL_STORAGE_ATOMIC_RENAME` is not claimed (no rename in the evidence),
so the runtime keeps its dual-slot protocol. `max_path_bytes` is `SL_FIO_NAME_MAX` (32), the
SL name including NUL.

`sl_fio_init` failing (for example a root of `A:/`) fails `sl_30d_init` and retains nothing.
`sl_30d_capture_signal(a, 1|0)` is the arbitration entry point; with no card or no service it
is a no-op and no store exists.

## 6. Runtime integration

With a mounted filesystem the runtime needs no changes:

- **Configuration** (`v0.2` §7.3 step 5): `config_load` reads `SLCFG.A`/`SLCFG.B`, keeps the
  highest valid sequence, and falls back to defaults on any error. `config_save` writes the
  slot that does not hold the live config, never syncs (capability clear), and relies on the
  CRC/sequence check. Tested: first save, restart-and-reload, torn write in the other slot,
  and the newer sequence winning after a clean save.
- **Develop jobs**: profile files, the PPM read, `file_exists` before an output write, the
  streamed JPEG writes, and removal of a partial output all go through `sl_fio`.
- **RAW**: `sl_cr2src` reads the compressed segment with `file_read_at` in 4 KB windows; the
  adapter bounds each call to 4 KB, so a 7.5–12 MB CR2 is never read whole. The test decodes
  row 0–7 of a genuine 30D CR2 through the card and compares row 0 with
  `sl_raw_develop_stream`'s row (the engine's stdio path).

A full RAW **job** still does not run over the 30D adapter in these tests: its job arena is
~232 KB and the emulated 30D reserve is the documented 64 KB target, so the runtime refuses
with `SL_ERR_NOMEM` (R-24). That is the intended behaviour, not a workaround.

## 7. Verification (offline)

From `runtime/` under WSL:

```
make test        # 224 runtime + 188 30D adapter + 396 file-adapter/arbitration checks
make controls    # 11 runtime + 12 30D adapter + 26 file-adapter mutants, all rejected
make arm         # armv5te: sl_fio.c and sl_store.c are compiled and gated with the adapter
SL_TEST_CR2=<30D .CR2> ./build/host/test_cf    # +25 checks: RAW rows over the card
```

`test_cf` covers, with positive cases and controls:

- service validation: every wrapper and the root are required; bad roots (`A:/`, relative,
  unterminated, over-long) are refused; double init, idempotent shutdown, inert-after-stop;
- scope: a Canon file at the card root with the same base name is not the SL file; `../`,
  `A:/...`, `:` and `/` names are refused before the service is called; create/remove only
  touch `A:/SL/`, and the Canon bytes are unchanged;
- I/O: bounded chunks, short reads/writes, EOF, create truncation, read_at at 0/5000/4090
  (crossing a 512-byte block)/EOF/past EOF, position preservation after read_at and after a
  failed read, 32-bit offset refusal before any seek;
- ownership: handle budget, close/double close, unknown fd, read on write handle and write on
  read handle refused by the adapter (counted as rejects, no service call), shutdown refused
  while a handle is live, remove refused while open;
- errors: full card (`SL_ERR_NO_SPACE` with the bytes that fit), media failure mid-write
  (`SL_ERR_IO` with the bytes that landed), bad-block read (`SL_ERR_IO`, 0 bytes, handle still
  usable), card removal (`SL_ERR_IO`, close still works);
- adapter: exact capability set with and without a card, no sync bit, no Live View, RAW
  capture, exposure or timing bit, updater context unchanged when no service is supplied,
  shutdown ownership;
- arbitration: while the capture signal is on, a write is queued whole and the card counters
  do not move, reads/opens/closes/exists/removes/sync and shutdown are `SL_ERR_BUSY` with
  zero service calls; the next ordinary call drains in order; a 4 KB write fits, a second is
  refused whole; a shot that starts mid-drain stops it between service calls; a card that
  disappears keeps the queue and makes shutdown `SL_ERR_IO` until `sl_store_abandon`; a write
  on a read or unknown handle is `SL_ERR_INVALID_ARG` without touching the queue; a handle
  with queued bytes cannot be closed; the 30D capture signal quiesces the real adapter and is
  a no-op with no card;
- runtime: config persistence and dual-slot recovery through the card, PPM develop job,
  no-overwrite, partial-output removal on I/O failure, missing input, 20 clean cycles with no
  leaked handle;
- RAW (`SL_TEST_CR2`): probe, arena, row decoding and equality with the engine's row 0,
  bounded 4 KB reads, and continued decoding after a positional read.

Mutants rejected (26): SL prefix dropped (names reach the card root); leading-dot name
accepted; read_at leaves the position moved; read_at ignores the offset; close does not
release; per-call bound dropped; write-only handle readable; read-only handle writable;
exists always says present; failed write hides the landed bytes; unsupported modes accepted;
shutdown ignores live handles; service errors reported as success; filesystem claimed with no
card; updater context reported with a filesystem; sync advertised; 30D shutdown bypasses the
arbiter; filesystem mounted with no card; capture signal ignored by the adapter; deferred
write ignores the handle direction; queue overflow reported as accepted; deferred write drops
the per-call bound; queued bytes skipped by the next call; drain writes while Canon records;
shutdown ignores buffered bytes; shutdown while Canon records.

ARM (`arm-none-eabi-gcc 15:13.2.rel1-2 13.2.1`): `sl_fio.c` worst frame 80 B and `sl_store.c`
worst frame 56 B, both under the 1 KB gate; the libc gate passes (only
`memcpy`/`memmove`/`memset`/`strlen` and `sl_*`); `libslruntime.a` text 111 098 B, data 4 B,
bss 5 136 B, SHA-256 `77770fc6…0e16a5`; `runtime_demo.elf` SHA-256 `a3a88940…047b6c` (the demo
links no adapter path, so it is unchanged). Reference: `VERIFICATION.md`.

## 8. Self-review (AGENTS.md checklist)

| # | Check | Result |
|---|---|---|
| 1 | Hardware assumptions backed by 30D evidence | **Pass.** The call shape, return conventions, path form and the no-lock rule are `[RE]` from the 30D 1.0.6 main firmware and re-derived by `tools/cf_readonly_check.py`. The updater's lack of a filesystem stays `[RE]`. Nothing is carried over from a related model. |
| 2 | Addresses/registers traced | **Pass.** No new address or register is used. The wrappers and the `A:` device are those traced in `RESEARCH.md` §4b' and §4g. |
| 3 | Related-model compatibility labelled | **Pass.** None used. |
| 4 | Performance estimates measured or labelled | **Pass, scoped.** No throughput claim. Bounds (4 KB per call, 32-bit offsets) are design limits documented above; the emulated card's speed says nothing about a real card. |
| 5 | Reversibility / brick safety | **Pass.** No firmware, bootflag, NVRAM or camera change. The emulator writes host memory only. |
| 6 | Tests exercise real behaviour | **Pass, scoped.** Real runtime, GUI, config, profile, JPEG and RAW decoder over an emulated card and a modelled service; the arbiter quiesces a card that refuses every call while Canon "records", so a bypass is counted rather than served. The card and status channel are labelled emulation, and no result supports a tag above `[HOST]`. |
| 7 | Evidence tags | **Pass.** New claims are `[SRC]`/`[HOST]`. No `[EXEC]`/`[FEAT]`/`[PHOTO]`. |

## 9. Not proven / open

- **No normal-operation SL context exists (R-23).** The main firmware's FIO path cannot be
  called from the updater (its RAM globals overlap the flasher `.bss`), and no SL code runs
  alongside the main firmware. This adapter is ready for such a context; it does not create
  one.
- **Status derivation is untraced (R-31).** Canon's wrappers return −1; the SL status beside
  each call is a boundary design. A camera body must map errno/`DrvMgr` state, and that
  mapping has to be measured before any camera claim.
- **Root provisioning, case and length rules (R-31).** Whether `A:/SL/` can be provisioned
  from Canon's DCF/catalog layer without a directory-create call, whether catFs folds case,
  and whether the name budget fits the card's LFN rules are all untraced. The adapter refuses
  a bare `A:/` root on purpose.
- **32-bit offsets.** The evidenced `lseek` is 32-bit; files at or beyond 2 GB are outside the
  adapter's range even though FAT32 allows them (the 30D splits CR2s before that).
- **Locking.** The "no lock" rule is respected by never sharing an fd, and `sl_store` keeps
  SL off the card entirely between the capture signal and the end of the drain. But whether a
  foreign task's `FIO_*` call is safe while Canon runs `FR_*`/`FW_*` jobs (blocker B5) is
  still untraced, and the arbiter trusts a signal Canon does not itself honour (R-29, R-30);
  `SL_STORAGE_WRITE_SAFE` is a scoped claim about file naming and SL-side discipline, not
  about Canon concurrency.
- **Buffered bytes can be lost (R-32).** Up to `SL_STORE_PENDING_BYTES` (4 KB) may be queued
  when power is cut. The queue is intentional and bounded, but no camera has shown that the
  window is short enough for the policy's 300 ms shutdown budget.
- **A full RAW job** remains limited by RAM (R-24), not by this adapter.
