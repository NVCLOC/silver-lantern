# EOS 30D portable CR2 slice replacement proposal

Status `[SRC] [HOST] [EMU]`. Base `96176b6aba12b7e2494b84a06c4ded45b96a3e89`, branch `photo/30d-cr2-slice-proposal-68b4`. Coordinator approval is required before re-freezing. The production freeze manifest and release artifacts remain tied to the baseline. No camera deployment or hardware-readiness claim.

## Decoder and pipeline

The desktop implementation at `e25c03334b7675a3d51b0b8172c136fa48e4eba1` in `desktop/native/cr2_frame.c` places each decoded sample in a full sensor frame. The tested 30D stores a 12-bit SOF3 stream with JPEG width 1798, JPEG height 2360, and two components. Tag `0xC640 = [1, 1798, 1798]` describes two vertical slices, 1798 sensor samples wide and 2360 rows tall. Canon writes the entire left slice before the right slice. A JPEG prediction row contains 3596 samples, so a sensor slice row ends midway through every JPEG row. The raster assumption rearranged samples across both axes.

The portable cursor retains the JPEG column, per-component first-column and horizontal predictors, and partial-byte state. Both cursors start at SOS. The right cursor advances through exactly 2360 left-slice spans, then resumes from that exact entropy position. Each raster row is assembled from one span from each cursor. The full 3596×2360 sensor raster is available for comparison. Production retains three consecutive rows and feeds the existing demosaic, white balance, NR, film and JPEG stages.

The SensorInfo bounds on all four fixtures are (84,19) with size 3504×2336. Rounding both edges inward to the RGGB grid gives (84,20) and 3504×2334. Demosaic uses the crop-relative row number and clamps at the active edges. This is sensor orientation, as in the desktop correction. The comparison disables automatic EXIF rotation, including on the two files with a rotation tag.

The two-slice path is limited to the verified EOS 30D profile. It checks the slice widths, scan component order, 1×1 sampling, predictor and DC tables, crop bounds and EOI. Files with unsupported slice layouts or restart intervals are refused. The file reads stop at the declared strip end and accept successful short reads while replenishing entropy lookahead. The source verifies the trailing masked rows and EOI before handing the final RGB row to the JPEG pipeline.

The processor handles at most 16 source calls per runtime step. The fixtures take 4720 calls and 295 runtime processing steps including priming and border discard. There is one extra traversal of the left slice. The CPU decodes 12,729,840 samples per job, 1.5× one pass. The two compressed windows cache at most 2048 bytes together. Each fixture’s position-read volume is measured below. Camera CF latency, task timing and the cost of interleaving input remain unmeasured (R-23, R-24 and R-28).

## Evidence

Each full-frame comparison covers 8,486,560 samples, including the masked border. Each developed RGB comparison with the desktop path covers 24,535,008 bytes. Reference decoders are dcraw 9.28 and LibRaw 0.21.3 via rawpy 0.24.0. RGB correlations compare aligned 8×8 log-luma blocks after linearizing portable sRGB. The independent developed images use bilinear camera-space RGB with camera WB and linear output. Their different black and color processing makes this a structural comparison. The desktop developer supplies the exact RGB oracle under the same WB, demosaic, levels and crop rules.

| Genuine fixture | RAW diffs vs dcraw / LibRaw | RAW diffs with frozen layout | RGB byte diffs vs desktop | RGB correlation dcraw / LibRaw | Half-swap control dcraw / LibRaw | Entropy read bytes |
|---|---:|---:|---:|---:|---:|---:|
| IMG_8676 | 0 / 0 | 8,452,029 | 0 | 0.99999 / 1.00000 | 0.55095 / 0.55076 | 10,223,314 |
| IMG_9013 | 0 / 0 | 8,221,181 | 0 | 0.99980 / 0.99990 | 0.17466 / 0.17600 | 9,598,891 |
| IMG_9955 | 0 / 0 | 301,637 | 0 | undefined, constant active RAW | undefined | 8,031,713 |
| IMG_9963 | 0 / 0 | 7,957,572 | 0 | 0.99999 / 0.99999 | 0.10988 / 0.10984 | 16,736,597 |

The fixture hashes and exact commands are in [HANDOFF.md](../HANDOFF.md). Controls exercise the frozen layout, moved halves, a predictor reset, phase shift, bad slice placement, malformed TIFF or JPEG metadata, truncation, missing EOI, strip bounds, short successful reads, I/O failure and arena exhaustion. Host and ARM raw samples, developed RGB and runtime JPEG matched on IMG_8676. Existing runtime tests also compared the complete default, configurable and spatial JPEG paths to desktop-developed RGB.

## Memory accounting

| Component | Host bytes | ARMv5TE bytes |
|---|---:|---:|
| One shared JPEG decoder and Huffman tables | 1,928 | 1,904 |
| Three 3596-sample 16-bit rows | 21,576 | 21,576 |
| Two entropy cursors with bit and predictor state | 336 | 272 |
| Two 1024-byte entropy windows | 2,048 | 2,048 |
| **CR2 source in job arena** | **25,888** | **25,800** |
| Source object in runtime instance (included in static accounting) | 344 | 312 |
| JPEG band and encoder | 98,032 | 97,984 |
| Default NR workspace | 143,808 | 143,768 |
| RGB row | 10,512 | 10,512 |
| Film object and profile (with alignment) | 416 | 408 |
| Profile text (513 B aligned) | 520 | 520 |
| Arena slack | 64 | 64 |
| **Main job arena** | **279,240** | **279,056** |
| Film stream, default / halation and bloom | 11,024 / 168,704 | 10,944 / 168,624 |
| **Job arenas, default / spatial** | **290,264 / 447,944** | **290,000 / 447,680** |
| Session arena, including reused header buffer | 9,664 | 7,784 |
| **Session plus job arenas, default / spatial** | **299,928 / 457,608** | **297,784 / 455,464** |

The 2048-byte header uses existing session scratch in the 4096-byte configuration buffer. There is no temporary file, per-row seek index, full strip buffer, or 16,973,120-byte full sensor-frame allocation. The fixture comparators and CF emulators have separate test storage outside the product arenas. The isolated ARM resource probe uses the same runtime objects and measures the exact arena requests. The full emulated CF run reports a 299,928-byte reserve high-water mark on both hosts, which includes the adapter pool’s allocator and alignment behaviour.

The linked ARM alpha has 196,556 B text under the 196,608 B limit, 2,024 B data, and 206,108 B BSS. The gate attributes 95,009 B of text and 12,548 B of static memory to the product and separately accounts for the libc, emulator and harness. The pre-link resource estimate is 12,568 B static including product instances. The largest linked stack frame is 920 B. The static product chain estimate is 2,224 B and excludes indirect platform frames, libc callees and interrupt nesting. These figures establish offline requirements and leave physical heap and stack headroom open. ARM builds compile the changed CR2 source and runtime scheduler with `-Os` to retain the existing text limit. The freestanding image declares an 8192-byte stack and has no card capability.

## Review disposition

The positive baseline gate passes at `96176b6`. The proposal’s ARM alpha passes the size, dependency, persistence and other structural checks, and its unchanged freeze gate rejects the proposed source drift. The coordinator must review the evidence and explicitly authorize a re-freeze under R-38. A re-freeze would require a new record under `docs/PHOTOGRAPHY_STATE.md` and `VERIFICATION.md`, followed by the standard release gates.
