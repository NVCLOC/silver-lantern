# Risk Register (Archive: Pre-Q7)

Archived from top-level `RISK_REGISTER.md`. For current risks, see [RISK_REGISTER.md](../../RISK_REGISTER.md).

## Risk ID reconciliation (2026-12-01, `integration/alpha-architecture-d41c`)

The six accepted branches each extended the register from the same base and reused IDs
(SL-005). The consolidated register keeps `4b97028`'s numbering and renumbers the others; every
reference added by a branch was rewritten with the same map when it was merged.

| Branch | Branch ID | Canonical ID | Subject |
|---|---|---|---|
| `b2f22cb` storage | R-28 | R-31 | 0x5C handler duration |
| `b2f22cb` storage | R-29 | R-29 | no file/card interlock (same risk) |
| `b2f22cb` storage | R-30 | R-32 | capture-start notification |
| `b2f22cb` storage | R-31 | R-30 | FIO service boundary |
| `b2f22cb` storage | R-32 | R-35 | arbitrated writes buffered in RAM |
| `1dffbcf` startup | R-28 | R-36 | startup lifecycle without a loader |
| `e8c015d` ARM alpha | R-28 | R-37 | offline executable mistaken for an installer |
| `e8c015d` ARM alpha | R-29 | R-38 | photography freeze bypass |
| `e8c015d` ARM alpha | R-30 | R-39 | emulated service body taken for camera code |
| `3f84941` FIR | R-28 | R-40 | no deployable FIR alpha |
| `334ce91` lifetime (`fix/runtime-lifetime-sl015-018-4b97`) | R-41 | R-42 | per-row authority re-check under Canon's GUI lock |
| `334ce91` lifetime (`fix/runtime-lifetime-sl015-018-4b97`) | R-42 | R-43 | RAM grant live across a mid-step power cut |
| `test/alpha-acceptance-sl024-025` | R-42 | R-48 | GUI capability flags are product-local |
| `test/alpha-acceptance-sl024-025` | R-43 | R-49 | no physical exit control in the integrated path |
| `research/30d-cf-startup-assess-a91e` | R-28 | R-50 | bootloader dump has no output channel |
| this branch | - | R-41 | host stdio in the frozen engine's product closure (closed 2026-12-01) |

## Photography risk renumbering (2026-12-02, `integration/desktop-photography-10`)

The photography branches consolidated here (`b732054`, `90898a8`, `614cabc`, `25cfa66`,
`c55732b`, `902e45f`, `7a5cce6`, all from `5c81b25`) each took the next free ID on their own
base, so R-67 was used five times and R-68 twice, and the platform branch (`cf7a033`) uses
R-62/R-63 for the CF boot-configuration risks. The platform keeps R-62/R-63; photography risks
move to the first IDs free on every branch. Every reference was rewritten line by line.

| Branch | Branch ID | Canonical ID | Subject |
|---|---|---|---|
| registration (`5c81b25` base) | R-62 | R-69 | subpixel registration is host-only |
| super-resolution (`5c81b25` base) | R-63 | R-70 | super-resolution is host-only and uncalibrated |
| `b732054` high-precision export | R-67 | R-67 | identity CCM, one WB for a blend (unchanged) |
| `b732054` high-precision export | R-68 | R-68 | denoise/SR remain 8-bit; 16-bit supports blend/HDR/film |
| `90898a8` registered preview | R-67 | R-71 | proxy preview is an approximation |
| `614cabc` film engine | R-67 | R-72 | frozen develop path mis-reconstructs 30D CR2s |
| `614cabc` film engine | R-68 | R-73 | film look engine is uncalibrated |
| `25cfa66` HDR | R-67 | R-74 | HDR is host-only; no genuine bracketed capture |
| `c55732b` Vulkan SR | R-67 | R-75 | Vulkan SR backend is host-only and driver-scoped |

## Identifier namespaces (2026-12-01)

IDs are unique within one namespace only. A cross-reference is written with its prefix, so a
bare number is never ambiguous.

| Prefix | Namespace | Authority |
|---|---|---|
| `R-nn` | project risks (this register, R-01â€“R-75) | `RISK_REGISTER.md` |
| `Rnn` (no hyphen) | roadmap milestones, e.g. R04, R07 | `ROADMAP.md` |
| `Pnn`, `Unn`, `Snn`, `Fnn`, `Enn`, `Nnn`, `Xnn`, `Lnn` | roadmap platform, interface, storage, film, exposure, low-light, fusion, Live View milestones | `ROADMAP.md` |
| `B-Rn` | boot and recovery evidence blockers | `docs/NORMAL_BOOT_FEASIBILITY.md`, `docs/FIRMWARE_RECOVERY_ASSESSMENT.md` |
| `Kn` | coexistence facts re-derived from the 1.0.6 image (K8/K9/K10) | `tools/coexist_check.py`, `docs/COEXISTENCE_ARCHITECTURE.md` |
| `SL-nnn` | audit findings and requirements | `ISSUES.md` |

Rules: a new risk takes the next free `R-nn`; a branch that renumbers risks records every
change in the table above; a milestone never carries a hyphen, so `R-07` (risk) and `R07`
(milestone) cannot collide. `R-41` was already the product-closure risk on this baseline when
`334ce91` used `R-41`/`R-42` for its two lifetime residuals, hence the shift to R-42/R-43.
| `test/alpha-acceptance-sl024-025` | R-42 | R-48 | GUI capability flags are product-local |
| `test/alpha-acceptance-sl024-025` | R-43 | R-49 | no physical exit control in the integrated path |
| `research/30d-cf-startup-assess-a91e` | R-28 | R-50 | bootloader dump has no output channel |
| R-50 | **The bootloader dump has no output channel.** B-R1, B-R3 and B2 are all to be closed by a read-only dump FIR that writes "to the card". A FIR runs in the flasher, which has no CF driver, FAT or `A:` (`[RE]`, R-23). So the step on the critical path cannot be implemented as written. **2026-12-02: run.** The capture ran on the 30D and the image decoded in full (`docs/BOOTLOADER_CAPTURE_30D.md` Â§10); it is assessed in `docs/BOOTLOADER_ASSESSMENT_30D.md`. | ðŸŸ§ | Before the dump FIR goes to M1, choose its channel: an SL-owned ATA/FAT writer (a card write, so a larger M1 item), LCD hash or hex output through the `[FEAT]` SL text path, or another traced channel (`docs/CF_STARTUP_ASSESSMENT.md` Â§3, N1). **2026-12-01 (`platform/normal-load-prereq-4d1a`): channel chosen and built offline.** Route B's go/no-go facts are read as 32 on-screen pages through the `[EXEC]` `[FEAT]` SL text and QCD/SET path, from exactly the 64 KB Canon's flasher digests (`0xF87F0000`, type-5 handler `0x8029D4`); no card write. FIR `cb04b836â€¦fbc6`, reproducible; 5 synthetic ROMs, 10/10 controls (`docs/BOOTLOADER_PROBE_30D.md`). A full image and the B-R3 parameter backup still need a card channel, chosen after the probe (if `AUTOEXEC.BIN` is absent, route B needs none). Residuals: R-60. **2026-12-02 (`platform/bootrom-video-capture-8e3d`): full-window channel built offline.** The same path shows the whole 64 KB as 2,428 CRC-16-checked pages that run automatically for filming, and `tools/bootcap_decode.py` rebuilds the image from video (`docs/BOOTLOADER_CAPTURE_30D.md`). This replaces a card channel for the bootloader image. B-R3 (parameter backup outside the window) still needs one. Residuals: R-61. | closed for the bootloader image (`[EXEC]` `[FEAT]`); B-R3 (sector 1, ROM-manager stores) still needs a channel. Canonical ID R-50 after the SL-005 renumbering (was R-28 on `research/30d-cf-startup-assess-a91e`). |
| R-51 | **The freestanding image's `pow` is a target implementation, not the host libm.** It reproduces the host reference's colour LUTs and two film tone LUTs byte for byte on the measured inputs, but the identity is checked at the tables, not proven for every double. A differently tuned profile could in principle land a 1-LSB table entry differently. | ðŸŸ¨ | `tools/freestanding_check.py` compares the colour and film table digests of the ARM image and the host reference (which uses the platform's libm), and the canonical LCD frame must equal the accepted `ALPHA_30D_LCD.PPM` hash. The freestanding image has no storage, so it produces no photographic output; any engine/profile change re-runs the digest comparison. | open (measured for the frozen engine and 13 profiles' default/toned compiles) |
| R-52 | **The freestanding stack bound is a direct-call lower bound.** The 2,152 B chain from `_start` and the 1,712 B product chain follow direct `bl` calls only; service-table calls, Canon hooks, interrupt nesting and platform/libc frames are not counted. The 8 KiB stack is the image's declared resource, not a camera task stack. | ðŸŸ¨ | The stack gate requires the worst direct chain + 256 B margin to fit 4,096 B and the declared 8 KiB stack; the guard canary is checked before and after the run. Camera task-stack headroom remains unmeasured (R-16, R-24, R-28, SL-021); do not read this as a residency claim. | open |
| R-53 | **The verification console is two Linux syscalls.** `ft_console.c` writes the transcript and exits through `write`/`exit` under `qemu-arm` user mode. A camera build has no such channel and must supply its own entry and log/exit mechanism. | ðŸŸ¨ | The console is defined only in `ft_console.o`; the closure gate forbids the three console symbols in the product closure, and no product source references them. The entry is a harness; the product still has no I/O of its own. | open (harness boundary, not a camera path) |
| R-54 | **The freestanding image is still an offline image over SIMULATED services.** It has no loader, no camera service body, no granted RAM, no capture/power-off notification and no recovery. Being freestanding removes the newlib/semihosting dependency; it does not create a camera bind. | ðŸŸ§ | Every service remains UNAVAILABLE in `docs/EMBEDDED_ARCHITECTURE.md` Â§5; the image is marked `deployable_firmware: false`; the FIR release stays WITHHELD (R-40); no `[EXEC]`/`[FEAT]`/`[PHOTO]` claim. SL-008..SL-013 and SL-019 stay open. | open |
