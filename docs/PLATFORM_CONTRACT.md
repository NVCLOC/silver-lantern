# Platform Contract — Silver Lantern (v0.2, canonical)

The platform contract is the boundary between the camera platform and the portable runtime.
**The normative form is `runtime/sl_contract.h`, Platform Contract v0.2 (major 0, minor 2):** it
defines the function table, values and capability flags that the code and tests use. Its design
rationale is `docs/handover/PLATFORM_CONTRACT_V2.md` (proposal; where the two differ on names,
shapes or status, the header wins). A platform is a table of function pointers plus an opaque
context, so a camera adapter and the simulated platform are interchangeable and faults can be
injected.

`runtime/sl_runtime.c` refuses to start unless the platform reports a supported version
(`sl_runtime.c:548`), display and input capabilities in the expected format (`:552–563`), and a
non-zero RAM budget; the capability structure size is checked in `runtime/test_30d.c:171,210`
and contract-field completeness in `tools/arm_alpha_build.py:398`.

The camera hardware input model is unchanged: UP and DOWN are logical events from the rear
Quick Control Dial, never a physical UP/DOWN button (`runtime/sl_contract.h`, §S9.1;
`AGENTS.md`).

## Superseded: the v0.1 draft (2026-11-30, non-normative)

This file used to carry a v0.1 draft of individual `platform_*` functions (frame acquisition,
still capture, display, input, files, memory, timing, exposure, capabilities, logging). That
draft is **superseded** and must not be implemented against: it diverged from the v0.2 header
that every source and test now use (SL-004). Its full text remains in git history at
`6728c57:docs/PLATFORM_CONTRACT.md`. The mapping for anyone reading an old note:

| v0.1 draft | v0.2 canonical |
|---|---|
| `platform_acquire_frame` / `platform_release_frame` | `SL_CAP_FRAME_ACQUIRE`; not in the table (unused, left out rather than stubbed) |
| `platform_capture_raw` | `SL_CAP_RAW_CAPTURE`; not in the table |
| `platform_display_*` | `display_present_rect` with `SlFrame`/`SlPixelFormat` (the 30D adapter splits it per row through `display_begin`/`display_end`/`display_owned`) |
| `platform_poll_input` | `poll_input_event` with `SlInputEvent` (the 30D adapter decodes raw MPU keys through `sl_input_key`) |
| `platform_file_*` | `file_open`/`file_close`/`file_read`/`file_write`/`file_read_at`/`file_sync`/`file_exists`/`file_remove` |
| `platform_malloc`/`free`/`free_ram` | `arena_init`/`arena_release` plus `ram_budget_bytes`, `ram_budget_largest_block`, `allocator_mode` |
| `platform_msleep` / `platform_ticks_ms` | `SL_CAP_TIMING`; not in the table (unused) |
| `platform_get_exposure` | `SL_CAP_EXPOSURE_INFO`; not in the table |
| `CapabilitySet` | `SlCapabilitySet` with `struct_size` and per-property flags |
| `platform_log` / `platform_report_error` | `log` (one line, labelled by the platform) |

Rule that survives from v0.1: unavailable features are reported unavailable and simulated
inputs are labelled `SIMULATED`; a host or emulator pass is never camera evidence.
