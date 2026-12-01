# Config / Film Recipe Backend (portable)

**Status:** `[HOST]` implementation + host tests. No camera storage integration.  
**Branch:** `photography/config-backend` (based on `photography/engine`).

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
| `engine/src/config.c` | Portable core: defaults, validation, CRC32, serialize/parse, profile selection, sim/preview apply/capture. No filesystem assumptions. |
| `engine/src/config_file.c` | Host-side persistence (`sl_config_save_file`, `sl_config_load_file`) using stdio temp+fsync+rename+backup. |
| `engine/tests/run.c` | `test_config()` — round-trip, corruption, boundary, forward-compat, persistence/recovery, negative controls. |

## Data model

`sl_config_t` (persistent fields only; transient menu cursor/open excluded):

- `version` — schema version (`SL_CONFIG_VERSION == 1`).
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

Host persistence (`config_file.c`) is intentionally separate from portable core:

1. Serialize validated config to a bounded buffer.
2. Write to `<path>.tmp`, `fflush` + `fsync`.
3. Best-effort backup existing primary to backup path (`backup_path` or `<path>.bak`).
4. Rename temp over primary (`rename` on POSIX, `MoveFileExA(REPLACE_EXISTING|WRITE_THROUGH)` on Windows).
5. Write updated backup with new known-good content.

Load path:

- Missing primary returns `SL_CFG_ERR_NOT_FOUND` and defaults.
- Corrupt/malformed/unsupported primary falls back to backup.
- If both fail, returns negative error and defaults. No partial apply.

This gives interrupted-save recovery for common host failure modes. It does not claim
camera power-loss safety until a camera storage backend proves fsync/rename/atomicity
semantics per Platform Contract v0.2.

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
- **Atomicity:** v0.2 suggests temp+sync+atomic rename or dual-slot sequence files.
  Host implementation uses temp+fsync+rename+backup. Dual-slot sequence scheme can be
  added in a platform-specific storage adapter if rename/atomicity is unavailable.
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

Host tests added in `engine/tests/run.c` (`test_config`, 100 checks):

- Defaults, serialized size, round-trip equality.
- Forward-compatible unknown trailing bytes with CRC/size update.
- Bad magic, bad checksum, truncated, too-small, malformed total_size,
  unsupported version — all return defaults/no partial apply.
- Boundary-value clamping for all configurable ranges.
- Profile selection by index/name fallback and custom recipe resolution.
- Apply/from simulator and preview options.
- Host persistence round-trip, backup validity, missing-file defaults.
- Corrupt primary with valid backup fallback.
- Both corrupt/missing -> defaults.
- Interrupted-save simulation: temp file left behind, primary remains loadable.
- Save overwrite updates backup.
- NULL/invalid argument negative controls.

Commands run (WSL, worktree `photography-config-backend-c4f2a1b8d9e0f3a7`):

```sh
cd engine
cc ... -c src/config.c src/config_file.c   # host compile (via make/object build)
# isolated config harness (links existing engine objs + config objs)
cc -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter -I. -o /tmp/sl_cfg_test /tmp/sl_cfg_harness.c <objs> -lm
/tmp/sl_cfg_test
# => config
# => == 100 passed, 0 failed ==

arm-none-eabi-gcc -march=armv5te -mfloat-abi=soft -std=c99 -Wall -c src/config.c -I src -o /tmp/config.arm.o
# => ELF 32-bit LSB relocatable, ARM, EABI5
```

Notes: full `make test` on this branch state is blocked by pre-existing missing
engine sources referenced by the Makefile/tests (preview/simulator/platform_host/tile/
calib/lut3d/align/cr2_meta). This change was verified with a config-focused harness
and ARM object compilation for the portable config core. No camera/firmware/NVRAM
operations performed.
