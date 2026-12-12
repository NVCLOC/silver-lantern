# RESEARCH â€” prior art, reuse, and the Live View question

## Virtual 30D and the E1 probe (2026-12-12, `[RE]` `[EMU]`)

Sources are the locally captured 64 KiB loader and the verified 1.0.6 MAIN_FIRMWARE.
`tools/eos30d/boot.py` runs the loader at `0xFFFF0000`. Stage 2 uses `0x107C74`
and `0x107CA4` for sector transfers and `0x1097A0` for completion. The virtual CF
supplies those services. The separate `0x101FD8` file-loader call decodes the official
package in memory. See [the runner](docs/EMULATOR_30D.md) for boundaries and inputs.

- In QEMU, menu entry `0xFF86823C` registers callback `0xFF8682B4`. The property pairs
  (`0x61`, `0x64`) of (1,1) and (0,0) reach error `0x9C`. (0,1) opens dialog `0x5D`.
  Handler `0xFF867FC4` accepts cancel (1) or OK (2). OK requests modes `0x13` and 0
  via `0xFF825930`. MainCtrl sets `[0x1CA4]` and sends `0x60,1,0` to the MPU.
  The model follows this command. It never sets the lock for the probe. `[0x8E78]`
  stays clear here. Shutdown notification `0xFF824494` and task `0xFF81D144` lead
  to unlock with the defect operation stubbed. This supersedes the E1b explanation.
- `IFControl` allocates and prefixes data at `0xFF81DA80`. It posts through
  `0xFF81B5E4` at `0xFF81DAD8`. This writes a 12-byte entry in the ring at `0xFA20`
  and queues the index. The MainCtrl loop at `0xFF81B470` can run immediately.
  Dispatch through `0xFF823EF0` frees the act copy at `0xFF823F5C`. IFControl
  reads byte 1 again at `0xFF81DAF8`. Immediate reuse in QEMU reproduces the
  unintended `0xFF8116E4` path. The probe queues the same heap-owned messages
  directly and never reads a successfully posted block again.
- Start `0xFF824044` → `0xFF821E74` calls `0xFFA06120` and reaches `0x400`
  without proving a completed readout. Worker `0xFFA05D20` calls `0xFFA0A790`
  to build the table at `0x1B648`. Slot 1 starts at base + `0x438` and slot 2
  another `0x98670` later. Both 1080 × 240 byte visible regions fit in the old
  1 MiB prefix. That prefix also contained unrelated data and lacked a frame check.
- The pass at `0xFFA083D0` receives modeled timing, read and error events through
  `0xFFA0834C`, `0xFFA082E0` and `0xFFA08378`. `0xFFA0A5C0` selects a slot
  (`[0x7718]`). RawToVram task `0xFFA09E98` uses a synthetic colour conversion
  at `0xFFA0A348`. Its display path goes through `0xFFA09F88`, `0xFFA12F08`
  and `0xFFA12BC0`. The emulator samples the requested plane at `0xFFA0A434`.
  The 704 × 240 dimensions and alternating addresses are observed in the ROM path.
  Colour packing, the input mosaic, physical DMA and timing remain model choices.
- Stop `0xFF8240A8` → `0xFF822100` and end task `0xFFA06278` run with cooperative
  event waits. The diagnostic variant calls `0xFFACD6D0` and `0xFFACD70C` directly.
  They clear/set GPIO `0xC02200A0` bit 1 with hold word `0xD254` left clear
  (see `payload/runtime/rom30d.h`). GPIO samples in QEMU have no bearing on the
  missing physical E1c result.

## Current research boundary (2026-12-03)

The historical startup feasibility questions below are superseded in part by [the hardware-tested branch's research](https://github.com/NVCLOC/silver-lantern/blob/1758512/RESEARCH.md) and [physical verification ledger](https://github.com/NVCLOC/silver-lantern/blob/1758512/VERIFICATION.md). Q1-Q6b established CF configuration, native startup, task residency and interactive menu operation on one EOS 30D. Q7 engine placement, CF capture interlock, photographic correctness and full physical recovery remain open. Keep the functional-alpha branch's separate R-78 variant and its corrected photography decoder distinct from the tested platform. Live View is still research only. Older experiments below are retained as historical evidence.

### Q8.4 palette and Bayer binning (2026-12-07)

The Canon 1.0.6 palette entry at `0xFFA1173C` calls `0xFFA148E0`,
then copies 64 bytes with `0xFFB4CA08` at `0xFFA11774` to the table
address loaded from `0xFFA11950`. Q8.4 uses the 4bpp context already
qualified for the monochrome menu and Q8.3 Lab. A direct RGB photo plane
in this menu context still needs 30D evidence.

The pinned two-cursor CR2 source rounds the active crop to even offsets
and extents. The Q8.4 fast path reads every lossless RAW sample and gathers
one R, two G and one B from each RGGB quad. It uses the same black level,
as-shot gains, camera matrix and tone table as the full path. A red/blue
phase mutant exercises the comparison with a downsampled full render.

---



> **Historical RE & architecture sections (1 through 4t)** have been archived to [docs/archive/RESEARCH_pre_q7.md](docs/archive/RESEARCH_pre_q7.md).

## 6. Darkroom registration and fusion [HOST]

The integration tests use two kinds of evidence. Bridge tests decode genuine
Canon EOS 30D CR2s, including repeated bytes as a deterministic input for
registered exports. Numerical tests develop a genuine image, then apply known
bilinear translations and rotations plus deterministic RGB noise to create four
frames with ground-truth transforms. The two fixtures are independent scenes.

The half-resolution registration plane places its first sample at the centre
of the source block. The adapter scales translation and the rotation centre
back to input pixels, then inverts the affine map for super-resolution. Native
tests detect a missing scale factor, a reversed rotation and a missing
pixel-centre offset. The no-rotation gate for noisy translated inputs is
0.35 input px (0.175 plane px). The worst measured error across the two scenes
was 0.265 input px.

SR's back-projection uses a 0.55 px blur kernel and can amplify residual noise
in an already-developed input. The genuine-image native-scale test sets a
34 dB fidelity floor against the developed reference and requires a 1 px
displaced comparison to fail that floor and lose over 6 dB. A separate
known-truth, simulated sampling test measures recovered detail against bicubic.
An independently captured matched burst and measured optical ground truth
remain open. See the integration entry in `VERIFICATION.md`.

## 7. Optional Vulkan backend for the experimental SR engine [SRC] [HOST]

**Question.** Can the desktop multi-frame SR reconstruction use the RTX 4060
and the Radeon integrated GPU without moving camera code, changing the CPU
result, or making GPU support a build requirement?

**Design finding.** The tile-shaped split works cleanly: sr.c keeps frame
extraction, streaming readers, noise estimation, tiling and sRGB encoding, and
hands the padded high-resolution support to a portable job interface. The
Vulkan layer owns only device state, buffers, descriptors, dispatch and staging.
The embedded engine and the ARM alpha never include it, and make without the
Vulkan option is unchanged. The two expensive stages are stage-A splat and
stage-B residual/back-projection; the regulariser is small but is kept on the
device so a tile makes one round trip. On the CPU, stage B plus regularisation
is 1.027 s of the 1.064 s 2x run (96.5%, measured by running iterations=0).

**Numerical findings.** A gather formulation of stage A is not automatically
equivalent to the CPU's scatter. Two unit mistakes were found and fixed before
any speed claim:
1. The packed lin and 
es offsets are float indices, while confidence and
   weight offsets are pixel indices. Using pixel units for the RGB arrays made
   frame 1 read one third of the way into frame 0; the one-frame and constant
   tests passed while multi-frame textures failed.
2. The stage-A candidate radius must be the inverse-transform bound
   support/scale * ||inverse linear|| + 0.708, not support * ||inverse||.

After the fixes, the full 2x GPU image differs from the CPU by at most 4 codes
(RTX 4060) / 5 codes (Radeon iGPU), mean 0.0004 code and 80.67/81.35 dB; the
focused masked test reports 1 code and 90.96/89.71 dB. The difference is
accumulation order and transcendental rounding, not a different operator.

**Transfer finding.** Staging on write-combined host-visible memory spent
85% of a quick run's wall time in host copies. Selecting cached+coherent
host-visible memory moved the same bytes but cut that share to 13% and changed
the measured 2x speedup from about 5.9x to 100.05x (RTX 4060). Transfer remains
a measured cost: 10.6 MiB per 2x run, 10.3% of wall on the RTX and 3.0% on the
Radeon iGPU.

**Tile-plan finding.** sr_choose_tiles() was applying
sl_tile_height_for_ram() as a secondary cap, although that shared helper
already returns a height divided by row width. A 480x360 2x run therefore used
192x5 tiles and re-extracted halos 96 times. The experimental planner now uses
its own sr_estimate_tile_bytes(); the same CPU run fell from 4.287 s to
1.064 s. engine/src/tile.c was not modified, and the frozen photography
manifest remains 37/37.

**Result.** Measured median wall speedups for the complete reconstruction on
480x360, 8 frames, 5 iterations: 119.55x/34.75x at 1x, 87.87x/23.59x at 1.5x,
100.05x/27.19x at 2x and 151.69x/29.93x at 3x (RTX 4060 / Radeon iGPU). Peak
backend allocation is 3.4 MiB at 2x. Unsupported configurations refuse with a
reason and leave the CPU result byte-identical. Full tables:
engine/experimental/superresolution/gpu/vulkan/RESULTS_GPU.md; self-review:
VERIFICATION.md; residual risk: R-75. This is [HOST] only; no camera,
DIGIC II, ARM or deployment inference is made.
