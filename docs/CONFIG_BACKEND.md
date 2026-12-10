# Config / Film Recipe Backend (portable)

**Status:** `[HOST]` implementation + independently runnable host tests + ARM object cross-compile. No camera storage integration.  
**Branch:** `photography/config-backend-recovery` (recovered from local `photography/config-backend` commit `ecc96d6`; original preserved).

## Purpose

Portable, versioned configuration and custom film recipe backend for Silver Lantern.
It owns persistent user settings (profile selection, custom recipe, ME/output/preview
options), validates them, serializes/parses them with integrity checks, and provides
host-side persistence with interrupted-save recovery.

It reuses the existing `sl_profile_t` / film engine representation; it does not
create a competing film engine.

## Files

| File | Role |
|---|---|
| `engine/src/config.h` | Public API, types, status codes, format constants. |
| `engine/src/config.c` | Portable core: defaults, validation, CRC32, serialize/parse, profile selection/recipe helpers. No filesystem assumptions. |
| `engine/src/config_apply.c` | Optional sim/preview apply/capture glue (separate so core is independently buildable). |
| `engine/src/config_file.c` | Host-side persistence (`sl_config_save_file`, `sl_config_load_file`) with dual-slot sequence recovery + legacy backup/primary migration. |
| `engine/tests/config_test.c` | Independently runnable host tests (serialization, corruption, invalid values, missing files, interrupted saves, dual-slot recovery, deterministic behavior, allocation ownership). |
| `engine/tests/run.c` | Legacy integrated suite includes `test_config()` (pre-existing; full suite build may be blocked by unrelated missing engine sources in this snapshot). |

## Data model

`sl_config_t` (persistent fields only; transient menu cursor/open excluded):

- `version` — schema version (`SL_CONFIG_VERSION == 1`).
- `sequence` — monotonic save sequence used by dual-slot persistence recovery.
- `profile_name[SL_PROFILE_NAME_MAX]`, `profile_index` — film profile selection.
  Name preferred when found; index fallback; both stored.
- `use_custom_recipe`, `custom_recipe: sl_profile_t` — custom recipe settings.
  When active, `sl_config_resolve_profile()` returns the custom recipe.
- ME/composite: `me_mode` (`sl_blend_t` 0..4), `me_frames` (1..9),
  `blend_intensity` (Q16 0..1).
- Exposure/noise/output: `extended_iso_stops` (0..3), `nr_strength` (Q16 0..1),
  `raw_preserve` (0/1), `output_quality` (0=jpeg,1=raw,2=raw+jpeg).
- Preview/UI: `show_histogram`, `show_exposure`, `show_profile` (0/1),
  `downscale_mode` (0 nearest, 1 bilinear, 2 area).

## Serialization format (v1)

Little-endian binary, fixed field order, checksummed.

Header (16 bytes):

| Offset | Type | Field |
|---:|---|---|
| 0 | u32 | magic `0x534C4346` (`SLCF`) |
| 4 | u16 | version (`1`) |
| 6 | u16 | flags/reserved (0) |
| 8 | u32 | total_size (includes header) |
| 12 | u32 | CRC32 of bytes `[16..total_size)` |

Payload v1: profile name/index, custom recipe flag, serialized `sl_profile_t`
fields (explicit field order), ME/output/preview fields, 8 reserved u32s.
`reserved[0]` stores the save `sequence` for dual-slot recovery; `reserved[1..7]` are zero/reserved.
Total serialized size is fixed for v1 (`sl_config_serialized_size()`).

CRC32 uses the standard Ethernet polynomial `0xEDB88320`.

## Validation and error handling

- `sl_config_defaults()` always produces a valid default config.
- `sl_config_validate()` clamps/fixes all fields in-place; returns clamp count.
  It never fails closed by rejecting usable data unless the caller asks parse to.
- `sl_config_parse()` verifies magic, version, total size, bounds, and CRC32 before
  accepting payload. On any structural/integrity failure it sets `*c` to validated
  defaults and returns a negative `SL_CFG_ERR_*`. No partial apply.
- Unsupported major/version outside supported range returns
  `SL_CFG_ERR_UNSUPPORTED` with defaults.
- Unknown trailing bytes inside `total_size` are ignored and reported as
  `report.unknown_fields=1` (forward compatible).
- Unknown keys in `.film` profile text remain handled by existing `sl_profile_parse`.

Status codes: `SL_CFG_OK`, `SL_CFG_ERR_INVALID_ARG`, `SL_CFG_ERR_BAD_MAGIC`,
`SL_CFG_ERR_UNSUPPORTED`, `SL_CFG_ERR_TOO_SMALL`, `SL_CFG_ERR_TOO_LARGE`,
`SL_CFG_ERR_CHECKSUM`, `SL_CFG_ERR_MALFORMED`, `SL_CFG_ERR_IO`,
`SL_CFG_ERR_NOT_FOUND`, `SL_CFG_ERR_STORAGE`.

## Persistence and interrupted-save recovery

Host persistence (`config_file.c`) is intentionally separate from portable core and
does **not** assume unverified FAT rename atomicity.

### Dual-slot design

- Two slots: `<path>.s0` and `<path>.s1`, each a complete serialized config file.
- Each saved config carries an incrementing `sequence` (payload `reserved[0]`).
- Save: read slot headers/sequences, select the inactive/older slot, serialize with
  `sequence = latest_valid + 1`, write `<path>.tmp`, `fflush`+`fsync`, then rename temp
  to the target slot. If rename fails, fall back to direct slot write.
- If rename is not atomic, the target slot may be corrupted/torn, but the other slot
  remains untouched. This is the recovery property: at most one slot is at risk.
- Best-effort compatibility/redundancy: also writes `<path>.bak` (or `backup_path`) and
  legacy `<path>` after a successful slot save.

### Load path

- Read both slots; pick the highest-sequence valid config.
- If no slot is valid, try `backup_path`/`<path>.bak`, then legacy `<path>`.
- Missing data returns `SL_CFG_ERR_NOT_FOUND` and defaults.
- Corrupt/unsupported data returns negative error and defaults. No partial apply.

This provides interrupted-save recovery without assuming FAT atomic rename. Camera
power-loss/storage semantics remain **unverified** until a camera storage backend proves
its behavior per Platform Contract v0.2.

## Platform Contract v0.2 alignment

Reviewed: `docs/handover/PLATFORM_CONTRACT_V2.md` (commit `9f4908e`, master, `[DOC]`
proposal; not an implemented camera API).

Aligned where practical:

- Versioned config, magic, checksum, bounded size, defaults on missing/corrupt,
  unknown-major rejection, no partial apply, no NVRAM/bootflag writes.
- Forward-compatible unknown trailing data tolerated.
- Host persistence keeps storage concerns outside the portable core.
- No assumption of updater-context filesystem access; file persistence is host-side.

Intentional differences / incompatibilities (documented, no platform code modified):

- **Naming/style:** uses engine `sl_*`/snake_case types (`sl_config_t`,
  `sl_config_report_t`) instead of proposed `Sl*` v0.2 names.
- **Capability gating:** v0.2 proposes `sl_config_load/save(const SlConfig*, const SlCapabilitySet*)`.
  This implementation provides buffer serialize/parse plus host file load/save. A
  camera/platform adapter should gate on `SL_CAP_FILE_READ/WRITE` and storage flags
  before calling file persistence, or use buffer APIs over a platform-provided storage
  backend. No `SlCapabilitySet` dependency is introduced here.
- **Custom recipe:** v0.2 sample `SlConfig` omits embedded recipe; this task requires
  custom recipe settings. `sl_profile_t` is embedded/serialized as explicit fields.
- **Atomicity/persistence:** v0.2 suggests temp+sync+atomic rename or dual-slot sequence files
  and does not assume updater-context filesystem access. Host implementation uses dual-slot
  sequence files (`.s0`/`.s1`, sequence in payload `reserved[0]`) plus temp+fsync+rename into
  the inactive slot and best-effort legacy backup/primary writes. This does not assume FAT
  atomic rename: a torn rename/write risks only the target slot while the other remains valid.
- **Display/input enums:** uses existing engine enums/types (`sl_blend_t`,
  `sl_simulator_t`, `sl_preview_opts_t`) for portability within the engine.

## Integration requirements

1. **GUI:** use `sl_config_defaults`, `sl_config_validate`, setters, and
   `sl_config_apply_sim/preview_opts` / `sl_config_from_sim/preview_opts`. GUI should
   edit a `sl_config_t` and persist through a storage adapter.
2. **CF/storage integration:** provide a platform storage adapter that maps config
   buffers to CF paths only when `SL_CAP_FILE_READ/WRITE` and required storage flags
   are proven. Use SL-owned paths only; never Canon paths, NVRAM, or bootflag.
3. **Film engine:** resolve active recipe via `sl_config_resolve_profile()`; pass the
   resulting `sl_profile_t` to existing `sl_film_compile/sl_film_render*`.
4. **Versioning:** bump `SL_CONFIG_VERSION` only with compatible reader/writer rules.
   New fields should be appended and covered by total_size + CRC32 so older readers
   can ignore them when policy allows; incompatible changes require a new major policy.
5. **Validation:** call `sl_config_validate()` after loading external/untrusted data
   or GUI edits; treat parse errors as defaults/no-partial-apply.

## Verification

### Independently runnable host tests (`[HOST]`)

`engine/tests/config_test.c` compiles and runs independently of the full engine test suite.

Covers: defaults, deterministic serialize/round-trip, invalid args, bad magic/checksum,
truncated, too-small, too-large, malformed total_size, unsupported version, forward-compatible
unknown trailing fields, boundary/range validation, profile selection/name fallback, custom
recipe resolution, file round-trip, missing file defaults, corrupt primary with backup
fallback, both corrupt/missing defaults, interrupted-save with temp left behind, dual-slot
sequence recovery after newest slot corruption, and allocation ownership (caller-provided
buffers/structs, no heap ownership transfer).

Commands run (WSL, in the `config-backend-recovery` worktree, since merged and removed; the paths
below are historical, run the same commands from the repository's `engine/` today):

```sh
cd /mnt/c/Users/Ari/.t3/worktrees/silver-lantern/config-backend-recovery/engine
cc -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter -I./src -o /tmp/sl_config_test \
  tests/config_test.c src/config.c src/config_file.c src/film.c src/color.c src/grain.c -lm
/tmp/sl_config_test
# => config_test (independent)
# => == 110 passed, 0 failed ==
```

### ARM cross-compilation (`[HOST]` build sanity)

```sh
cd /mnt/c/Users/Ari/.t3/worktrees/silver-lantern/config-backend-recovery/engine
arm-none-eabi-gcc -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra -Wno-unused-parameter \
  -c src/config.c -I src -o /tmp/sl_config.arm.o
arm-none-eabi-gcc -march=armv5te -mfloat-abi=soft -std=c99 -Wall -Wextra -Wno-unused-parameter \
  -c src/config_apply.c -I src -o /tmp/sl_config_apply.arm.o
file /tmp/sl_config.arm.o /tmp/sl_config_apply.arm.o
# => /tmp/sl_config.arm.o:       ELF 32-bit LSB relocatable, ARM, EABI5 version 1 (SYSV), not stripped
# => /tmp/sl_config_apply.arm.o: ELF 32-bit LSB relocatable, ARM, EABI5 version 1 (SYSV), not stripped
```

`config_file.c` is host-side persistence (stdio/POSIX/Win32) and is not part of the ARM bare-metal
cross target.

### Existing integrated config tests

`engine/tests/run.c` still contains `test_config()` from the recovered work. The full
`make test` in this recovered snapshot is blocked by pre-existing missing engine sources
referenced by the Makefile/tests (`preview.c`, `simulator.c`, `platform_host.c`, `tile.c`,
`calib.c`, `lut3d.c`, `align.c`), not by config backend changes. The independently runnable
`config_test.c` is the authoritative verification for this assignment.

No camera/firmware/NVRAM/bootflag operations performed.
